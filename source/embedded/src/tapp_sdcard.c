#include "tapp_embedded.h"
#include "tal_api.h"
#include "tkl_fs.h"
#include "tal_memory.h"
#include "cJSON.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_SD_APPS 24

typedef struct {
    bool               used;
    char               id[64];
    char               name[48];
    char               version[24];
    char               sd_dir[160];
    tapp_builtin_app_t desc;
} sd_app_entry_t;

static bool           g_sd_mounted = false;
static sd_app_entry_t g_sd_apps[MAX_SD_APPS];
static int            g_sd_app_count = 0;

bool tapp_sdcard_is_mounted(void) { return g_sd_mounted; }

bool tapp_sdcard_init(void)
{
    if (g_sd_mounted) return true;
    if (tkl_fs_mount("/sdcard", DEV_SDCARD) == OPRT_OK) {
        g_sd_mounted = true;
        tkl_fs_mkdir("/sdcard/apps");
        PR_NOTICE("[TappSD] /sdcard mounted OK");
        tapp_sdcard_scan_apps();
        return true;
    }
    PR_WARN("[TappSD] /sdcard not present or mount failed");
    return false;
}

bool tapp_sdcard_remount(void)
{
    g_sd_mounted = false;
    return tapp_sdcard_init();
}

uint8_t *tapp_sdcard_read_file(const char *path, uint32_t *out_size)
{
    if (out_size) *out_size = 0;
    if (!g_sd_mounted || !path) return NULL;
    int fsz = tkl_fgetsize(path);
    if (fsz <= 0 || fsz > 2 * 1024 * 1024) return NULL;
    TUYA_FILE f = tkl_fopen(path, "r");
    if (!f) return NULL;
    uint8_t *buf = (uint8_t *)tal_psram_malloc((size_t)fsz + 1);
    if (!buf) { tkl_fclose(f); return NULL; }
    int rd = tkl_fread(buf, fsz, f);
    tkl_fclose(f);
    if (rd <= 0) { tal_psram_free(buf); return NULL; }
    buf[rd] = 0;
    if (out_size) *out_size = (uint32_t)rd;
    return buf;
}

static bool write_all_file(const char *path, const uint8_t *data, uint32_t len)
{
    TUYA_FILE f = tkl_fopen(path, "w");
    if (!f) return false;
    uint32_t off = 0;
    while (off < len) {
        uint32_t chunk = len - off;
        if (chunk > 4096) chunk = 4096;
        int w = tkl_fwrite((void *)(data + off), (int)chunk, f);
        if (w <= 0) { tkl_fclose(f); return false; }
        off += (uint32_t)w;
    }
    tkl_fclose(f);
    return true;
}

static void ensure_parent_dirs(const char *base_dir, const char *rel_path)
{
    char tmp[256];
    snprintf(tmp, sizeof(tmp), "%s/%s", base_dir, rel_path);
    for (char *p = tmp + strlen(base_dir) + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            tkl_fs_mkdir(tmp);
            *p = '/';
        }
    }
}

/* Install a .tapp v1/v2 package buffer directly into /sdcard/apps/<id>/ */
bool tapp_sdcard_install_tapp(const uint8_t *buf, uint32_t len,
                              char *out_id, size_t id_sz,
                              char *err, size_t err_sz)
{
    if (!g_sd_mounted && !tapp_sdcard_init()) {
        if (err) snprintf(err, err_sz, "No SD card mounted");
        return false;
    }
    if (!buf || len < 16 || memcmp(buf, "TAPP", 4) != 0) {
        if (err) snprintf(err, err_sz, "Invalid .tapp header");
        return false;
    }

    uint16_t ver   = (uint16_t)(buf[4] | ((uint16_t)buf[5] << 8));
    uint16_t flags = (uint16_t)(buf[6] | ((uint16_t)buf[7] << 8));
    uint16_t count = (uint16_t)(buf[8] | ((uint16_t)buf[9] << 8));
    (void)flags;
    uint32_t entry_sz = (ver >= 2) ? 72u : 40u;
    uint32_t name_sz  = (ver >= 2) ? 64u : 32u;
    if (count == 0 || count > 64 || 16u + (uint32_t)count * entry_sz > len) {
        if (err) snprintf(err, err_sz, "Corrupt .tapp table");
        return false;
    }

    /* Pass 1: locate manifest.json to extract app id */
    char app_id[64] = {0};
    for (uint16_t i = 0; i < count; i++) {
        const uint8_t *e = buf + 16u + i * entry_sz;
        char rel[68] = {0};
        memcpy(rel, e, name_sz);
        uint32_t off = (uint32_t)e[name_sz] | ((uint32_t)e[name_sz + 1] << 8) |
                       ((uint32_t)e[name_sz + 2] << 16) | ((uint32_t)e[name_sz + 3] << 24);
        uint32_t sz  = (uint32_t)e[name_sz + 4] | ((uint32_t)e[name_sz + 5] << 8) |
                       ((uint32_t)e[name_sz + 6] << 16) | ((uint32_t)e[name_sz + 7] << 24);
        if (strcmp(rel, "manifest.json") == 0 && off + sz <= len && sz > 2 && sz < 8192) {
            char *jstr = (char *)tal_psram_malloc(sz + 1);
            if (jstr) {
                memcpy(jstr, buf + off, sz);
                jstr[sz] = '\0';
                cJSON *root = cJSON_Parse(jstr);
                if (root) {
                    cJSON *jid = cJSON_GetObjectItem(root, "id");
                    if (jid && cJSON_IsString(jid) && jid->valuestring[0]) {
                        snprintf(app_id, sizeof(app_id), "%s", jid->valuestring);
                    }
                    cJSON_Delete(root);
                }
                tal_psram_free(jstr);
            }
            break;
        }
    }
    if (!app_id[0]) {
        if (err) snprintf(err, err_sz, "Missing manifest.json id");
        return false;
    }

    char base_dir[160];
    tkl_fs_mkdir("/sdcard/apps");
    snprintf(base_dir, sizeof(base_dir), "/sdcard/apps/%s", app_id);
    tkl_fs_mkdir(base_dir);

    /* Pass 2: write all entries to SD card */
    for (uint16_t i = 0; i < count; i++) {
        const uint8_t *e = buf + 16u + i * entry_sz;
        char rel[68] = {0};
        memcpy(rel, e, name_sz);
        if (strstr(rel, "..") != NULL) continue;
        uint32_t off = (uint32_t)e[name_sz] | ((uint32_t)e[name_sz + 1] << 8) |
                       ((uint32_t)e[name_sz + 2] << 16) | ((uint32_t)e[name_sz + 3] << 24);
        uint32_t sz  = (uint32_t)e[name_sz + 4] | ((uint32_t)e[name_sz + 5] << 8) |
                       ((uint32_t)e[name_sz + 6] << 16) | ((uint32_t)e[name_sz + 7] << 24);
        if (off + sz > len) {
            if (err) snprintf(err, err_sz, "Truncated .tapp (%s)", rel);
            return false;
        }
        ensure_parent_dirs(base_dir, rel);
        char full[256];
        snprintf(full, sizeof(full), "%s/%s", base_dir, rel);
        if (!write_all_file(full, buf + off, sz)) {
            if (err) snprintf(err, err_sz, "Write failed: %s", rel);
            return false;
        }
    }

    if (out_id && id_sz > 0) snprintf(out_id, id_sz, "%s", app_id);
    tapp_sdcard_scan_apps();
    PR_NOTICE("[TappSD] Installed %s -> %s", app_id, base_dir);
    return true;
}

bool tapp_sdcard_install_tapp_file(const char *tapp_path,
                                   char *out_id, size_t id_sz,
                                   char *err, size_t err_sz)
{
    uint32_t sz = 0;
    uint8_t *buf = tapp_sdcard_read_file(tapp_path, &sz);
    if (!buf) {
        if (err) snprintf(err, err_sz, "Cannot read %s", tapp_path ? tapp_path : "");
        return false;
    }
    bool ok = tapp_sdcard_install_tapp(buf, sz, out_id, id_sz, err, err_sz);
    tal_psram_free(buf);
    return ok;
}

void tapp_sdcard_scan_apps(void)
{
    memset(g_sd_apps, 0, sizeof(g_sd_apps));
    g_sd_app_count = 0;
    if (!g_sd_mounted) return;

    TUYA_DIR dir = NULL;
    if (tkl_dir_open("/sdcard/apps", &dir) != OPRT_OK || !dir) return;

    TUYA_FILEINFO info = NULL;
    while (tkl_dir_read(dir, &info) == OPRT_OK && info && g_sd_app_count < MAX_SD_APPS) {
        BOOL_T is_dir = FALSE;
        const char *dname = NULL;
        tkl_dir_is_directory(info, &is_dir);
        tkl_dir_name(info, &dname);
        if (!is_dir || !dname || dname[0] == '.') continue;

        char mpath[220];
        snprintf(mpath, sizeof(mpath), "/sdcard/apps/%s/manifest.json", dname);
        uint32_t msz = 0;
        uint8_t *mdata = tapp_sdcard_read_file(mpath, &msz);
        if (!mdata) continue;

        cJSON *root = cJSON_Parse((const char *)mdata);
        tal_psram_free(mdata);
        if (!root) continue;

        cJSON *jid   = cJSON_GetObjectItem(root, "id");
        cJSON *jname = cJSON_GetObjectItem(root, "name");
        cJSON *jver  = cJSON_GetObjectItem(root, "version");
        cJSON *jmem  = cJSON_GetObjectItem(root, "memoryPages");
        cJSON *jstk  = cJSON_GetObjectItem(root, "stackSizeKB");
        cJSON *jtick = cJSON_GetObjectItem(root, "tickMs");

        if (jid && cJSON_IsString(jid) && jname && cJSON_IsString(jname)) {
            sd_app_entry_t *e = &g_sd_apps[g_sd_app_count];
            e->used = true;
            snprintf(e->id, sizeof(e->id), "%s", jid->valuestring);
            snprintf(e->name, sizeof(e->name), "%s", jname->valuestring);
            snprintf(e->version, sizeof(e->version), "%s",
                     (jver && cJSON_IsString(jver)) ? jver->valuestring : "1.0.0");
            snprintf(e->sd_dir, sizeof(e->sd_dir), "/sdcard/apps/%s", dname);

            char wpath[220];
            snprintf(wpath, sizeof(wpath), "%s/app.wasm", e->sd_dir);
            int wsz = tkl_fgetsize(wpath);
            if (wsz > 0) {
                e->desc.id            = e->id;
                e->desc.name          = e->name;
                e->desc.version       = e->version;
                e->desc.memory_pages  = (jmem && cJSON_IsNumber(jmem)) ? jmem->valueint : 2;
                e->desc.stack_size_kb = (jstk && cJSON_IsNumber(jstk)) ? jstk->valueint : 16;
                e->desc.tick_ms       = (jtick && cJSON_IsNumber(jtick)) ? jtick->valueint : 0;
                e->desc.wasm_data     = NULL;
                e->desc.wasm_size     = (uint32_t)wsz;
                e->desc.assets        = NULL;
                e->desc.asset_count   = 0;
                e->desc.sd_dir        = e->sd_dir;
                g_sd_app_count++;
            }
        }
        cJSON_Delete(root);
    }
    tkl_dir_close(dir);
    PR_NOTICE("[TappSD] Found %d SD card apps", g_sd_app_count);
}

int tapp_sdcard_get_app_count(void) { return g_sd_app_count; }

const tapp_builtin_app_t *tapp_sdcard_get_app(int index)
{
    if (index < 0 || index >= g_sd_app_count) return NULL;
    return &g_sd_apps[index].desc;
}
