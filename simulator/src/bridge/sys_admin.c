#include "bridge.h"
#include "app_manifest.h"
#include "cJSON.h"
#include "launcher.h"
#include "tapp_pkg.h"

#include <curl/curl.h>
#include <dirent.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define MAX_STORE_ITEMS 32
#define SYS_CFG_DIR     "./system"
#define SYS_CFG_PATH    "./system/settings.json"

typedef struct {
    bool is_remote;
    char source[512]; /* HTTP URL if is_remote, else local .tapp path */
    char id[64];
    char name[64];
    char version[32];
} store_item_t;

static pthread_mutex_t g_store_lock = PTHREAD_MUTEX_INITIALIZER;

static char g_apps_dir[512]  = "./apps";
static char g_store_dir[512] = "./store";
static char g_store_url[512] = "http://127.0.0.1:9000/index.json";

/* Global persisted system settings */
static int32_t g_wifi_on       = 1;
static char    g_wifi_ssid[64] = "Tuya-5G";
static int32_t g_auto_lock     = 30; /* seconds; 0 = off */
static int32_t g_sys_volume    = 80; /* 0..100 */

static store_item_t g_store_items[MAX_STORE_ITEMS];
static int          g_store_count = 0;

static void save_system_settings(void) {
    mkdir(SYS_CFG_DIR, 0755);
    cJSON *root = cJSON_CreateObject();
    if (!root) return;
    cJSON_AddNumberToObject(root, "wifi_on", g_wifi_on);
    cJSON_AddStringToObject(root, "wifi_ssid", g_wifi_ssid);
    cJSON_AddNumberToObject(root, "auto_lock", g_auto_lock);
    cJSON_AddNumberToObject(root, "volume", g_sys_volume);

    char *str = cJSON_Print(root);
    cJSON_Delete(root);
    if (!str) return;

    FILE *fp = fopen(SYS_CFG_PATH, "wb");
    if (fp) {
        fwrite(str, 1, strlen(str), fp);
        fclose(fp);
    }
    free(str);
}

static void load_system_settings(void) {
    FILE *fp = fopen(SYS_CFG_PATH, "rb");
    if (!fp) return;
    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (sz <= 0 || sz > 32 * 1024) {
        fclose(fp);
        return;
    }
    char *buf = (char *)malloc((size_t)sz + 1);
    if (!buf) { fclose(fp); return; }
    size_t n = fread(buf, 1, (size_t)sz, fp);
    fclose(fp);
    buf[n] = '\0';

    cJSON *root = cJSON_Parse(buf);
    free(buf);
    if (!root) return;

    cJSON *it = NULL;
    if (cJSON_IsNumber((it = cJSON_GetObjectItemCaseSensitive(root, "wifi_on"))))
        g_wifi_on = it->valueint ? 1 : 0;
    if (cJSON_IsString((it = cJSON_GetObjectItemCaseSensitive(root, "wifi_ssid"))) && it->valuestring)
        snprintf(g_wifi_ssid, sizeof(g_wifi_ssid), "%s", it->valuestring);
    if (cJSON_IsNumber((it = cJSON_GetObjectItemCaseSensitive(root, "auto_lock"))))
        g_auto_lock = it->valueint;
    if (cJSON_IsNumber((it = cJSON_GetObjectItemCaseSensitive(root, "volume"))))
        g_sys_volume = it->valueint;

    cJSON_Delete(root);
    sys_audio_set_global_volume(g_sys_volume);
}

void sys_admin_init_host(const char *apps_dir, const char *store_dir, const char *store_url) {
    if (apps_dir && apps_dir[0])   snprintf(g_apps_dir, sizeof(g_apps_dir), "%s", apps_dir);
    if (store_dir && store_dir[0]) snprintf(g_store_dir, sizeof(g_store_dir), "%s", store_dir);
    if (store_url && store_url[0]) snprintf(g_store_url, sizeof(g_store_url), "%s", store_url);
    load_system_settings();
}

bool sys_admin_is_wifi_enabled(void) { return g_wifi_on != 0; }
void sys_admin_set_wifi_enabled(bool enabled) {
    g_wifi_on = enabled ? 1 : 0;
    save_system_settings();
    launcher_refresh();
}

const char *sys_admin_get_wifi_ssid(void) { return g_wifi_ssid; }
int32_t sys_admin_get_auto_lock_sec(void) { return g_auto_lock; }
void sys_admin_set_auto_lock_sec(int32_t sec) {
    g_auto_lock = (sec < 0) ? 0 : sec;
    save_system_settings();
}

int32_t sys_admin_get_volume(void) { return g_sys_volume; }
void sys_admin_set_volume(int32_t vol) {
    if (vol < 0) vol = 0;
    if (vol > 100) vol = 100;
    g_sys_volume = vol;
    sys_audio_set_global_volume(vol);
    save_system_settings();
}

/* Local .tapp peek helper for offline fallback */
static bool peek_tapp_manifest(const char *tapp_path, store_item_t *out) {
    FILE *fp = fopen(tapp_path, "rb");
    if (!fp) return false;

    tapp_pkg_header_t hdr;
    if (fread(&hdr, 1, sizeof(hdr), fp) != sizeof(hdr) ||
        memcmp(hdr.magic, TAPP_MAGIC, 4) != 0 || hdr.version != TAPP_PKG_VERSION ||
        hdr.file_count == 0 || hdr.file_count > 128) {
        fclose(fp);
        return false;
    }

    tapp_pkg_entry_t *entries = (tapp_pkg_entry_t *)malloc(sizeof(tapp_pkg_entry_t) * hdr.file_count);
    if (!entries) { fclose(fp); return false; }
    if (fread(entries, sizeof(tapp_pkg_entry_t), hdr.file_count, fp) != hdr.file_count) {
        free(entries);
        fclose(fp);
        return false;
    }

    bool ok = false;
    for (uint16_t i = 0; i < hdr.file_count; i++) {
        char name[65];
        memcpy(name, entries[i].name, 64);
        name[64] = '\0';
        if (strcmp(name, "manifest.json") == 0 && entries[i].size > 0 && entries[i].size < 32768) {
            char *mstr = (char *)malloc(entries[i].size + 1);
            if (mstr && fseek(fp, (long)entries[i].offset, SEEK_SET) == 0 &&
                fread(mstr, 1, entries[i].size, fp) == entries[i].size) {
                mstr[entries[i].size] = '\0';
                tapp_manifest_t mf;
                if (tapp_manifest_parse_buf(mstr, "", &mf)) {
                    out->is_remote = false;
                    snprintf(out->source, sizeof(out->source), "%s", tapp_path);
                    snprintf(out->id, sizeof(out->id), "%s", mf.id);
                    snprintf(out->name, sizeof(out->name), "%s", mf.name);
                    snprintf(out->version, sizeof(out->version), "%s", mf.version);
                    ok = true;
                }
            }
            free(mstr);
            break;
        }
    }

    free(entries);
    fclose(fp);
    return ok;
}

static int scan_local_store_into(store_item_t *list, int max_n) {
    int cnt = 0;
    DIR *dir = opendir(g_store_dir);
    if (!dir) return 0;
    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL && cnt < max_n) {
        size_t len = strlen(ent->d_name);
        if (len < 6 || strcmp(ent->d_name + len - 5, ".tapp") != 0) continue;
        char full[512];
        snprintf(full, sizeof(full), "%s/%s", g_store_dir, ent->d_name);
        if (peek_tapp_manifest(full, &list[cnt])) cnt++;
    }
    closedir(dir);
    return cnt;
}

/* libcurl memory buffer for index.json */
typedef struct { char *data; size_t len; size_t cap; } mem_buf_t;

static size_t mem_write_cb(void *ptr, size_t size, size_t nmemb, void *ud) {
    mem_buf_t *b = (mem_buf_t *)ud;
    size_t n = size * nmemb;
    if (b->len + n + 1 > 128 * 1024) return 0;
    if (b->len + n + 1 > b->cap) {
        size_t nc = b->cap ? b->cap * 2 : 2048;
        while (nc < b->len + n + 1) nc *= 2;
        char *nb = (char *)realloc(b->data, nc);
        if (!nb) return 0;
        b->data = nb;
        b->cap = nc;
    }
    memcpy(b->data + b->len, ptr, n);
    b->len += n;
    b->data[b->len] = '\0';
    return n;
}

static size_t file_write_cb(void *ptr, size_t size, size_t nmemb, void *ud) {
    return fwrite(ptr, size, nmemb, (FILE *)ud);
}

typedef struct {
    store_cb_t cb;
    bool       ok;
    char       msg[160];
} store_ev_t;

static void store_ev_main(void *ud) {
    store_ev_t *ev = (store_ev_t *)ud;
    store_cb_t cb = ev->cb;
    bool ok = ev->ok;
    char msg[160];
    snprintf(msg, sizeof(msg), "%s", ev->msg);
    free(ev);
    if (cb) cb(ok, msg);
}

static void post_store_done(store_cb_t cb, bool ok, const char *msg) {
    store_ev_t *ev = (store_ev_t *)calloc(1, sizeof(store_ev_t));
    if (!ev) return;
    ev->cb = cb;
    ev->ok = ok;
    snprintf(ev->msg, sizeof(ev->msg), "%s", msg ? msg : "");
    bridge_post_event(store_ev_main, ev, 0); /* session_id=0 => host/firmware event */
}

static void *fetch_catalog_thread(void *arg) {
    store_cb_t cb = (store_cb_t)arg;
    store_item_t tmp[MAX_STORE_ITEMS];
    int count = 0;
    bool online_ok = false;

    if (g_wifi_on && g_store_url[0]) {
        mem_buf_t mb = {0};
        CURL *curl = curl_easy_init();
        if (curl) {
            curl_easy_setopt(curl, CURLOPT_URL, g_store_url);
            curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, mem_write_cb);
            curl_easy_setopt(curl, CURLOPT_WRITEDATA, &mb);
            curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 3L);
            curl_easy_setopt(curl, CURLOPT_TIMEOUT, 6L);
            curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
            long code = 0;
            if (curl_easy_perform(curl) == CURLE_OK) {
                curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
            }
            curl_easy_cleanup(curl);

            if (code == 200 && mb.data) {
                cJSON *root = cJSON_Parse(mb.data);
                if (root) {
                    cJSON *apps = cJSON_GetObjectItemCaseSensitive(root, "apps");
                    cJSON *it = NULL;
                    cJSON_ArrayForEach(it, apps) {
                        if (count >= MAX_STORE_ITEMS) break;
                        cJSON *jid  = cJSON_GetObjectItemCaseSensitive(it, "id");
                        cJSON *jnam = cJSON_GetObjectItemCaseSensitive(it, "name");
                        cJSON *jver = cJSON_GetObjectItemCaseSensitive(it, "version");
                        cJSON *jurl = cJSON_GetObjectItemCaseSensitive(it, "url");
                        if (cJSON_IsString(jid) && cJSON_IsString(jurl)) {
                            tmp[count].is_remote = true;
                            snprintf(tmp[count].id, sizeof(tmp[count].id), "%s", jid->valuestring);
                            snprintf(tmp[count].name, sizeof(tmp[count].name), "%s",
                                     cJSON_IsString(jnam) ? jnam->valuestring : jid->valuestring);
                            snprintf(tmp[count].version, sizeof(tmp[count].version), "%s",
                                     cJSON_IsString(jver) ? jver->valuestring : "1.0.0");
                            snprintf(tmp[count].source, sizeof(tmp[count].source), "%s", jurl->valuestring);
                            count++;
                        }
                    }
                    cJSON_Delete(root);
                    online_ok = true;
                }
            }
            free(mb.data);
        }
    }

    if (!online_ok) {
        count = scan_local_store_into(tmp, MAX_STORE_ITEMS);
    }

    pthread_mutex_lock(&g_store_lock);
    memcpy(g_store_items, tmp, sizeof(store_item_t) * (size_t)count);
    g_store_count = count;
    pthread_mutex_unlock(&g_store_lock);

    char msg[160];
    if (online_ok) {
        snprintf(msg, sizeof(msg), "Online Store (%d apps)", count);
    } else if (!g_wifi_on) {
        snprintf(msg, sizeof(msg), "Wi-Fi OFF  |  Local ./store (%d)", count);
    } else {
        snprintf(msg, sizeof(msg), "Offline  |  Local ./store (%d)", count);
    }
    post_store_done(cb, true, msg);
    return NULL;
}

void sys_admin_store_fetch_async(store_cb_t done_cb) {
    pthread_t th;
    if (pthread_create(&th, NULL, fetch_catalog_thread, (void *)done_cb) == 0) {
        pthread_detach(th);
    }
}

int sys_admin_store_count_cached(void) {
    int n = 0;
    pthread_mutex_lock(&g_store_lock);
    n = g_store_count;
    pthread_mutex_unlock(&g_store_lock);
    return n;
}

bool sys_admin_store_get(int idx, char *id_out, size_t id_sz,
                         char *name_out, size_t name_sz,
                         char *ver_out, size_t ver_sz,
                         char *inst_ver_out, size_t inst_sz,
                         bool *is_remote_out) {
    store_item_t it;
    pthread_mutex_lock(&g_store_lock);
    if (idx < 0 || idx >= g_store_count) {
        pthread_mutex_unlock(&g_store_lock);
        return false;
    }
    it = g_store_items[idx];
    pthread_mutex_unlock(&g_store_lock);

    snprintf(id_out, id_sz, "%s", it.id);
    snprintf(name_out, name_sz, "%s", it.name);
    snprintf(ver_out, ver_sz, "%s", it.version);
    if (is_remote_out) *is_remote_out = it.is_remote;

    snprintf(inst_ver_out, inst_sz, "none");
    char mf_path[600];
    snprintf(mf_path, sizeof(mf_path), "%s/%s/manifest.json", g_apps_dir, it.id);
    tapp_manifest_t cur_mf;
    if (tapp_manifest_parse_file(mf_path, "", &cur_mf)) {
        snprintf(inst_ver_out, inst_sz, "%s", cur_mf.version);
    }
    return true;
}

typedef struct {
    store_item_t item;
    store_cb_t   cb;
} install_job_t;

static void *install_worker_thread(void *arg) {
    install_job_t *job = (install_job_t *)arg;
    char local_tapp[512] = {0};
    bool temp_file = false;

    if (job->item.is_remote) {
        snprintf(local_tapp, sizeof(local_tapp), "/tmp/tapp_dl_%s.tapp", job->item.id);
        FILE *fp = fopen(local_tapp, "wb");
        if (!fp) {
            post_store_done(job->cb, false, "Cannot create temp file");
            free(job);
            return NULL;
        }
        CURL *curl = curl_easy_init();
        long code = 0;
        CURLcode res = CURLE_FAILED_INIT;
        if (curl) {
            curl_easy_setopt(curl, CURLOPT_URL, job->item.source);
            curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, file_write_cb);
            curl_easy_setopt(curl, CURLOPT_WRITEDATA, fp);
            curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
            curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 5L);
            curl_easy_setopt(curl, CURLOPT_TIMEOUT, 20L);
            curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
            res = curl_easy_perform(curl);
            if (res == CURLE_OK) curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
            curl_easy_cleanup(curl);
        }
        fclose(fp);
        temp_file = true;

        if (res != CURLE_OK || code != 200) {
            unlink(local_tapp);
            char err[128];
            snprintf(err, sizeof(err), "Download failed (HTTP %ld)", code);
            post_store_done(job->cb, false, err);
            free(job);
            return NULL;
        }
    } else {
        snprintf(local_tapp, sizeof(local_tapp), "%s", job->item.source);
    }

    char out_id[64] = {0};
    char err[160] = {0};
    bool ok = tapp_pkg_install(local_tapp, g_apps_dir, out_id, sizeof(out_id), err, sizeof(err));
    if (temp_file) unlink(local_tapp);

    if (ok) {
        char msg[160];
        snprintf(msg, sizeof(msg), "%s %s v%s OK!",
                 job->item.is_remote ? "Downloaded" : "Installed",
                 job->item.name, job->item.version);
        post_store_done(job->cb, true, msg);
    } else {
        post_store_done(job->cb, false, err[0] ? err : "Install failed");
    }
    free(job);
    return NULL;
}

void sys_admin_store_install_async(int idx, store_cb_t done_cb) {
    install_job_t *job = (install_job_t *)calloc(1, sizeof(install_job_t));
    if (!job) return;

    pthread_mutex_lock(&g_store_lock);
    if (idx < 0 || idx >= g_store_count) {
        pthread_mutex_unlock(&g_store_lock);
        free(job);
        return;
    }
    job->item = g_store_items[idx];
    pthread_mutex_unlock(&g_store_lock);
    job->cb = done_cb;

    pthread_t th;
    if (pthread_create(&th, NULL, install_worker_thread, job) != 0) {
        free(job);
    } else {
        pthread_detach(th);
    }
}

static void rm_rf_dir(const char *path) {
    DIR *dir = opendir(path);
    if (!dir) return;
    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
        char child[640];
        snprintf(child, sizeof(child), "%s/%s", path, ent->d_name);
        struct stat st;
        if (stat(child, &st) == 0 && S_ISDIR(st.st_mode)) rm_rf_dir(child);
        else unlink(child);
    }
    closedir(dir);
    rmdir(path);
}

bool sys_admin_uninstall_app(const char *app_id) {
    if (!app_id || !app_id[0]) return false;
    if (strstr(app_id, "..") || strchr(app_id, '/') || strchr(app_id, '\\')) return false;

    char target[600];
    snprintf(target, sizeof(target), "%s/%s", g_apps_dir, app_id);
    struct stat st;
    if (stat(target, &st) != 0 || !S_ISDIR(st.st_mode)) return false;

    rm_rf_dir(target);
    launcher_refresh();
    return true;
}
