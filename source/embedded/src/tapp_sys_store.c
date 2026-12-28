#include "tapp_embedded.h"
#include "tapp_font.h"
#include "tal_api.h"
#include "tal_kv.h"
#include "tal_memory.h"
#include "tal_network.h"
#include "tal_thread.h"
#include "lv_vendor.h"
#include "cJSON.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WATCH_SIZE       466
#define MAX_REMOTE_APPS  16

typedef struct {
    char id[64];
    char name[48];
    char version[24];
    char url[192];
} remote_app_t;

static lv_obj_t     *g_scr = NULL;
static lv_obj_t     *g_url_scr = NULL;
static lv_obj_t     *g_url_ta = NULL;
static lv_obj_t     *g_status_lbl = NULL;
static lv_obj_t     *g_remote_list = NULL;
static lv_obj_t     *g_local_list = NULL;
static char          g_store_url[128] = "http://192.168.31.8:9000";
static remote_app_t  g_remote[MAX_REMOTE_APPS];
static int           g_remote_cnt = 0;
static volatile bool g_busy = false;

static void apply_store_curve(lv_obj_t *scroll_cont)
{
    if (!scroll_cont) return;
    lv_area_t ca;
    lv_obj_get_coords(scroll_cont, &ca);
    int32_t mid_y = (ca.y1 + ca.y2) / 2;

    lv_obj_t *lists[2] = { g_remote_list, g_local_list };
    for (int l = 0; l < 2; l++) {
        if (!lists[l]) continue;
        uint32_t cnt = lv_obj_get_child_count(lists[l]);
        for (uint32_t i = 0; i < cnt; i++) {
            lv_obj_t *row = lv_obj_get_child(lists[l], i);
            if (!row) continue;
            lv_area_t ra;
            lv_obj_get_coords(row, &ra);
            if (ra.y2 < -24 || ra.y1 > WATCH_SIZE + 24) continue;
            int32_t dist = ((ra.y1 + ra.y2) / 2) - mid_y;
            if (dist < 0) dist = -dist;
            int32_t w = 328;
            if (dist > 72) {
                int32_t over = dist - 72;
                if (over > 148) over = 148;
                w = 328 - (over * 40) / 148;
                w = (w + 2) & ~3;
            }
            if (lv_obj_get_width(row) != w) lv_obj_set_width(row, w);
        }
    }
}

static void on_store_scroll(lv_event_t *e)
{
    apply_store_curve((lv_obj_t *)lv_event_get_target(e));
}

static const tapp_builtin_app_t *find_sd_override(const char *id)
{
    int sd_n = tapp_sdcard_get_app_count();
    for (int i = 0; i < sd_n; i++) {
        const tapp_builtin_app_t *a = tapp_sdcard_get_app(i);
        if (a && a->id && id && strcmp(a->id, id) == 0) return a;
    }
    return NULL;
}

static bool is_builtin_id(const char *id)
{
    if (!id) return false;
    for (int i = 0; i < TAPP_BUILTIN_APP_COUNT; i++) {
        if (strcmp(g_builtin_apps[i].id, id) == 0) return true;
    }
    return false;
}

int tapp_store_get_app_count(void)
{
    int extra = 0;
    int sd_n = tapp_sdcard_get_app_count();
    for (int i = 0; i < sd_n; i++) {
        const tapp_builtin_app_t *a = tapp_sdcard_get_app(i);
        if (a && !is_builtin_id(a->id)) extra++;
    }
    return TAPP_BUILTIN_APP_COUNT + extra;
}

const tapp_builtin_app_t *tapp_store_get_app(int index)
{
    if (index < 0) return NULL;
    if (index < TAPP_BUILTIN_APP_COUNT) {
        const tapp_builtin_app_t *sd = find_sd_override(g_builtin_apps[index].id);
        return sd ? sd : &g_builtin_apps[index];
    }
    int target = index - TAPP_BUILTIN_APP_COUNT;
    int sd_n = tapp_sdcard_get_app_count();
    for (int i = 0; i < sd_n; i++) {
        const tapp_builtin_app_t *a = tapp_sdcard_get_app(i);
        if (a && !is_builtin_id(a->id)) {
            if (target == 0) return a;
            target--;
        }
    }
    return NULL;
}

static void load_store_url(void)
{
    uint8_t *v = NULL; size_t l = 0;
    if (tal_kv_get("tb_store_url", &v, &l) == OPRT_OK && v && l > 4) {
        if (l >= sizeof(g_store_url)) l = sizeof(g_store_url) - 1;
        memcpy(g_store_url, v, l);
        g_store_url[l] = '\0';
        tal_kv_free(v);
    }
}

static uint8_t *http_download_psram(const char *full_url, uint32_t *out_len)
{
    if (out_len) *out_len = 0;
    if (!full_url) return NULL;

    char host[96] = {0}, path[160] = "/";
    int port = 80;
    const char *p = full_url;
    if (strncmp(p, "http://", 7) == 0) p += 7;
    const char *sl = strchr(p, '/');
    size_t hl = sl ? (size_t)(sl - p) : strlen(p);
    if (hl >= sizeof(host)) hl = sizeof(host) - 1;
    memcpy(host, p, hl);
    host[hl] = '\0';
    if (sl) snprintf(path, sizeof(path), "%s", sl);
    char *col = strchr(host, ':');
    if (col) { *col = '\0'; port = atoi(col + 1); }

    TUYA_IP_ADDR_T ip = 0;
    bool digits = true;
    for (const char *c = host; *c; c++) {
        if ((*c < '0' || *c > '9') && *c != '.') { digits = false; break; }
    }
    if (digits) ip = tal_net_str2addr(host);
    else if (tal_net_gethostbyname(host, &ip) != OPRT_OK) return NULL;
    if (ip == 0) return NULL;

    int fd = tal_net_socket_create(PROTOCOL_TCP);
    if (fd < 0) return NULL;
    tal_net_set_timeout(fd, 5000, TRANS_RECV);
    if (tal_net_connect(fd, ip, (uint16_t)port) < 0) {
        tal_net_close(fd);
        return NULL;
    }

    char req[320];
    int rl = snprintf(req, sizeof(req),
        "GET %s HTTP/1.1\r\nHost: %s\r\nConnection: close\r\n\r\n", path, host);
    tal_net_send(fd, req, (uint32_t)rl);

    uint32_t cap = 512 * 1024;
    uint8_t *buf = (uint8_t *)tal_psram_malloc(cap);
    if (!buf) { tal_net_close(fd); return NULL; }

    uint32_t tot = 0;
    while (tot < cap - 1) {
        uint32_t want = cap - 1 - tot;
        if (want > 4096) want = 4096;
        int r = tal_net_recv(fd, buf + tot, want);
        if (r <= 0) break;
        tot += (uint32_t)r;
    }
    tal_net_close(fd);
    buf[tot] = 0;

    uint8_t *sep = (uint8_t *)strstr((char *)buf, "\r\n\r\n");
    if (!sep) { tal_psram_free(buf); return NULL; }
    uint32_t hlen = (uint32_t)((sep + 4) - buf);
    uint32_t blen = tot - hlen;
    memmove(buf, sep + 4, blen);
    buf[blen] = 0;
    if (out_len) *out_len = blen;
    return buf;
}

static void populate_local_list(void);
static void populate_remote_list(void);

static void close_url_editor(void)
{
    if (!g_url_scr) return;
    lv_obj_t *old = g_url_scr;
    g_url_scr = NULL;
    g_url_ta = NULL;
    if (g_scr) lv_screen_load(g_scr);
    lv_obj_delete_async(old);
}

bool tapp_sys_store_is_open(void) { return g_scr != NULL; }

void tapp_sys_store_close(void)
{
    close_url_editor();
    if (!g_scr) return;
    lv_obj_t *old = g_scr;
    g_scr = NULL;
    g_status_lbl = g_remote_list = g_local_list = NULL;
    tapp_launcher_show(NULL);
    if (old) lv_obj_delete_async(old);
}

static void on_back_click(lv_event_t *e) { (void)e; tapp_sys_store_close(); }
static void on_url_back_click(lv_event_t *e) { (void)e; close_url_editor(); }

static void on_launch_app_click(lv_event_t *e)
{
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    const tapp_builtin_app_t *app = tapp_store_get_app(idx);
    if (!app) return;
    lv_obj_t *old = g_scr;
    g_scr = NULL;
    g_status_lbl = g_remote_list = g_local_list = NULL;
    char err[128] = {0};
    if (!tapp_runtime_launch(app, err, sizeof(err))) {
        tapp_launcher_show(err);
    }
    if (old) lv_obj_delete_async(old);
}

typedef struct {
    bool ok;
    char msg[96];
} store_async_msg_t;

static void store_done_lv_cb(void *ud)
{
    store_async_msg_t *m = (store_async_msg_t *)ud;
    g_busy = false;
    if (!m) return;
    if (g_scr) {
        if (g_status_lbl) {
            lv_label_set_text(g_status_lbl, m->msg);
            lv_obj_set_style_text_color(g_status_lbl, lv_color_hex(m->ok ? 0x34D399 : 0xF87171), 0);
        }
        populate_remote_list();
        populate_local_list();
    }
    if (m->ok) tapp_launcher_refresh_cloud();
    tal_free(m);
}

static void install_remote_thread(void *arg)
{
    int idx = (int)(intptr_t)arg;
    store_async_msg_t *m = (store_async_msg_t *)tal_malloc(sizeof(store_async_msg_t));
    if (m) {
        memset(m, 0, sizeof(*m));
        if (idx >= 0 && idx < g_remote_cnt) {
            char url[256];
            if (strncmp(g_remote[idx].url, "http://", 7) == 0) {
                snprintf(url, sizeof(url), "%s", g_remote[idx].url);
            } else {
                snprintf(url, sizeof(url), "%s/%s", g_store_url,
                         g_remote[idx].url[0] == '/' ? g_remote[idx].url + 1 : g_remote[idx].url);
            }
            uint32_t sz = 0;
            uint8_t *pkg = http_download_psram(url, &sz);
            if (!pkg || sz < 16) {
                if (pkg) tal_psram_free(pkg);
                snprintf(m->msg, sizeof(m->msg), "下载安装包失败");
            } else {
                char id[64] = {0}, err[96] = {0};
                if (tapp_sdcard_install_tapp(pkg, sz, id, sizeof(id), err, sizeof(err))) {
                    m->ok = true;
                    snprintf(m->msg, sizeof(m->msg), "已安装 %s 到存储卡", g_remote[idx].name);
                } else {
                    snprintf(m->msg, sizeof(m->msg), "%s", err[0] ? err : "安装失败");
                }
                tal_psram_free(pkg);
            }
        }
        lv_vendor_disp_lock();
        lv_async_call(store_done_lv_cb, m);
        lv_vendor_disp_unlock();
    } else {
        g_busy = false;
    }
    tal_thread_delete(NULL);
}

static void on_install_remote_click(lv_event_t *e)
{
    if (g_busy) return;
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    g_busy = true;
    if (g_status_lbl) {
        lv_label_set_text(g_status_lbl, "正在下载安装包...");
        lv_obj_set_style_text_color(g_status_lbl, lv_color_hex(0xFACC15), 0);
    }
    THREAD_HANDLE th = NULL;
    THREAD_CFG_T cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.stackDepth = 1024 * 6;
    cfg.priority   = THREAD_PRIO_3;
    cfg.thrdname   = "tapp_dl";
    if (tal_thread_create_and_start(&th, NULL, NULL, install_remote_thread, (void *)(intptr_t)idx, &cfg) != OPRT_OK) {
        g_busy = false;
    }
}

static void fetch_catalog_thread(void *arg)
{
    (void)arg;
    store_async_msg_t *m = (store_async_msg_t *)tal_malloc(sizeof(store_async_msg_t));
    if (m) {
        memset(m, 0, sizeof(*m));
        char url[220];
        snprintf(url, sizeof(url), "%s/index.json", g_store_url);
        uint32_t sz = 0;
        uint8_t *json = http_download_psram(url, &sz);
        if (!json || sz < 2) {
            if (json) tal_psram_free(json);
            snprintf(m->msg, sizeof(m->msg), "无法连接商店服务器");
        } else {
            g_remote_cnt = 0;
            cJSON *root = cJSON_Parse((const char *)json);
            tal_psram_free(json);
            if (root) {
                cJSON *arr = cJSON_GetObjectItem(root, "apps");
                if (arr && cJSON_IsArray(arr)) {
                    int n = cJSON_GetArraySize(arr);
                    for (int i = 0; i < n && g_remote_cnt < MAX_REMOTE_APPS; i++) {
                        cJSON *it = cJSON_GetArrayItem(arr, i);
                        cJSON *jid = cJSON_GetObjectItem(it, "id");
                        cJSON *jnm = cJSON_GetObjectItem(it, "name");
                        cJSON *jvr = cJSON_GetObjectItem(it, "version");
                        cJSON *jur = cJSON_GetObjectItem(it, "url");
                        if (!jur) jur = cJSON_GetObjectItem(it, "package");
                        if (jid && cJSON_IsString(jid) && jnm && cJSON_IsString(jnm) && jur && cJSON_IsString(jur)) {
                            remote_app_t *r = &g_remote[g_remote_cnt++];
                            snprintf(r->id, sizeof(r->id), "%s", jid->valuestring);
                            snprintf(r->name, sizeof(r->name), "%s", jnm->valuestring);
                            snprintf(r->version, sizeof(r->version), "%s",
                                     (jvr && cJSON_IsString(jvr)) ? jvr->valuestring : "1.0.0");
                            snprintf(r->url, sizeof(r->url), "%s", jur->valuestring);
                        }
                    }
                }
                cJSON_Delete(root);
                m->ok = true;
                snprintf(m->msg, sizeof(m->msg), "在线商店：发现 %d 个应用", g_remote_cnt);
            } else {
                snprintf(m->msg, sizeof(m->msg), "商店索引格式错误");
            }
        }
        lv_vendor_disp_lock();
        lv_async_call(store_done_lv_cb, m);
        lv_vendor_disp_unlock();
    } else {
        g_busy = false;
    }
    tal_thread_delete(NULL);
}

static void on_fetch_click(lv_event_t *e)
{
    (void)e;
    if (g_busy) return;
    g_busy = true;
    if (g_status_lbl) {
        lv_label_set_text(g_status_lbl, "正在刷新在线商店...");
        lv_obj_set_style_text_color(g_status_lbl, lv_color_hex(0xFACC15), 0);
    }
    THREAD_HANDLE th = NULL;
    THREAD_CFG_T cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.stackDepth = 1024 * 6;
    cfg.priority   = THREAD_PRIO_3;
    cfg.thrdname   = "tapp_cat";
    if (tal_thread_create_and_start(&th, NULL, NULL, fetch_catalog_thread, NULL, &cfg) != OPRT_OK) {
        g_busy = false;
    }
}

static void on_url_kb_evt(lv_event_t *e)
{
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_READY && g_url_ta) {
        const char *txt = lv_textarea_get_text(g_url_ta);
        if (txt && txt[0]) {
            snprintf(g_store_url, sizeof(g_store_url), "%s", txt);
            tal_kv_set("tb_store_url", (const uint8_t *)g_store_url, strlen(g_store_url));
        }
        close_url_editor();
        on_fetch_click(NULL);
    } else if (c == LV_EVENT_CANCEL) {
        close_url_editor();
    }
}

static void on_url_edit_click(lv_event_t *e)
{
    (void)e;
    close_url_editor();
    g_url_scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(g_url_scr, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(g_url_scr, LV_OPA_COVER, 0);
    lv_obj_remove_flag(g_url_scr, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *bp = lv_button_create(g_url_scr);
    lv_obj_set_size(bp, 84, 28);
    lv_obj_align(bp, LV_ALIGN_TOP_MID, 0, 10);
    lv_obj_set_style_radius(bp, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(bp, lv_color_hex(0x0F172A), 0);
    lv_obj_set_style_border_width(bp, 1, 0);
    lv_obj_set_style_border_color(bp, lv_color_hex(0x334155), 0);
    lv_obj_set_style_shadow_width(bp, 0, 0);
    lv_obj_add_event_cb(bp, on_url_back_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t *bpl = lv_label_create(bp);
    lv_label_set_text(bpl, LV_SYMBOL_LEFT " 返回");
    lv_obj_center(bpl);

    lv_obj_t *t = lv_label_create(g_url_scr);
    lv_label_set_text(t, "商店服务器地址");
    lv_obj_set_style_text_color(t, lv_color_hex(0x34D399), 0);
    lv_obj_align(t, LV_ALIGN_TOP_MID, 0, 48);

    g_url_ta = lv_textarea_create(g_url_scr);
    lv_obj_set_size(g_url_ta, 286, 40);
    lv_obj_align(g_url_ta, LV_ALIGN_TOP_MID, 0, 78);
    lv_obj_set_style_radius(g_url_ta, 14, 0);
    lv_textarea_set_one_line(g_url_ta, true);
    lv_textarea_set_text(g_url_ta, g_store_url);

    lv_obj_t *kb = lv_keyboard_create(g_url_scr);
    lv_obj_set_size(kb, 356, 196);
    lv_obj_align(kb, LV_ALIGN_BOTTOM_MID, 0, -56);
    lv_obj_set_style_radius(kb, 14, 0);
    lv_keyboard_set_textarea(kb, g_url_ta);
    lv_obj_add_event_cb(kb, on_url_kb_evt, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(kb, on_url_kb_evt, LV_EVENT_CANCEL, NULL);

    lv_screen_load(g_url_scr);
}

static void populate_remote_list(void)
{
    if (!g_remote_list) return;
    lv_obj_clean(g_remote_list);
    for (int i = 0; i < g_remote_cnt; i++) {
        lv_obj_t *row = lv_obj_create(g_remote_list);
        lv_obj_remove_style_all(row);
        lv_obj_set_size(row, 326, 60);
        lv_obj_set_style_radius(row, 20, 0);
        lv_obj_set_style_bg_color(row, lv_color_hex(0x09221D), 0);
        lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(row, 1, 0);
        lv_obj_set_style_border_color(row, lv_color_hex(0x059669), 0);
        lv_obj_set_style_pad_hor(row, 14, 0);
        lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t *nm = lv_label_create(row);
        lv_label_set_text(nm, g_remote[i].name);
        lv_obj_set_style_text_color(nm, lv_color_hex(0xF8FAFC), 0);
        lv_label_set_long_mode(nm, LV_LABEL_LONG_DOT);
        lv_obj_set_width(nm, 186);
        lv_obj_align(nm, LV_ALIGN_TOP_LEFT, 0, 8);

        lv_obj_t *vr = lv_label_create(row);
        char vb[48];
        snprintf(vb, sizeof(vb), "v%s · 在线安装包", g_remote[i].version);
        lv_label_set_text(vr, vb);
        lv_obj_set_style_text_color(vr, lv_color_hex(0x6EE7B7), 0);
        lv_obj_align(vr, LV_ALIGN_BOTTOM_LEFT, 0, -7);

        lv_obj_t *ib = lv_button_create(row);
        lv_obj_set_size(ib, 72, 32);
        lv_obj_align(ib, LV_ALIGN_RIGHT_MID, 0, 0);
        lv_obj_set_style_radius(ib, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(ib, lv_color_hex(0x10B981), 0);
        lv_obj_set_style_shadow_width(ib, 0, 0);
        lv_obj_add_event_cb(ib, on_install_remote_click, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_t *il = lv_label_create(ib);
        lv_label_set_text(il, "安装");
        lv_obj_center(il);
    }
}

static void populate_local_list(void)
{
    if (!g_local_list) return;
    lv_obj_clean(g_local_list);
    int count = tapp_store_get_app_count();
    for (int i = 0; i < count; i++) {
        const tapp_builtin_app_t *app = tapp_store_get_app(i);
        lv_obj_t *row = lv_obj_create(g_local_list);
        lv_obj_remove_style_all(row);
        lv_obj_set_size(row, 326, 62);
        lv_obj_set_style_radius(row, 20, 0);
        lv_obj_set_style_bg_color(row, lv_color_hex(0x0F172A), 0);
        lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(row, 1, 0);
        lv_obj_set_style_border_color(row, lv_color_hex(0x1E2E4A), 0);
        lv_obj_set_style_pad_hor(row, 14, 0);
        lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t *nm = lv_label_create(row);
        lv_label_set_text(nm, app->name);
        lv_obj_set_style_text_color(nm, lv_color_hex(0xF8FAFC), 0);
        lv_label_set_long_mode(nm, LV_LABEL_LONG_DOT);
        lv_obj_set_width(nm, 186);
        lv_obj_align(nm, LV_ALIGN_TOP_LEFT, 0, 9);

        lv_obj_t *meta = lv_label_create(row);
        char mbuf[64];
        snprintf(mbuf, sizeof(mbuf), "v%s · %.1fKB · %s",
                 app->version, (float)app->wasm_size / 1024.0f,
                 app->sd_dir ? "存储卡" : "内置");
        lv_label_set_text(meta, mbuf);
        lv_obj_set_style_text_color(meta, lv_color_hex(app->sd_dir ? 0x38BDF8 : 0x64748B), 0);
        lv_obj_align(meta, LV_ALIGN_BOTTOM_LEFT, 0, -8);

        lv_obj_t *open_btn = lv_button_create(row);
        lv_obj_set_size(open_btn, 72, 32);
        lv_obj_align(open_btn, LV_ALIGN_RIGHT_MID, 0, 0);
        lv_obj_set_style_radius(open_btn, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(open_btn, lv_color_hex(0x2563EB), 0);
        lv_obj_set_style_shadow_width(open_btn, 0, 0);
        lv_obj_add_event_cb(open_btn, on_launch_app_click, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_t *ol = lv_label_create(open_btn);
        lv_label_set_text(ol, "打开");
        lv_obj_center(ol);
    }
}

void tapp_sys_store_open(void)
{
    if (g_scr) tapp_sys_store_close();
    load_store_url();

    g_scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(g_scr, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(g_scr, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(g_scr, 0, 0);
    lv_obj_remove_flag(g_scr, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *list = lv_obj_create(g_scr);
    lv_obj_remove_style_all(list);
    lv_obj_set_size(list, WATCH_SIZE, WATCH_SIZE);
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(list, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_top(list, 52, 0);
    lv_obj_set_style_pad_bottom(list, 80, 0);
    lv_obj_set_style_pad_row(list, 10, 0);
    lv_obj_set_scroll_dir(list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_event_cb(list, on_store_scroll, LV_EVENT_SCROLL, NULL);

    lv_obj_t *title = lv_label_create(list);
    lv_label_set_text(title, LV_SYMBOL_DOWNLOAD "  应用商店");
    lv_obj_set_style_text_color(title, lv_color_hex(0x34D399), 0);

    g_status_lbl = lv_label_create(list);
    char sbuf[80];
    snprintf(sbuf, sizeof(sbuf), "已安装 %d 个 · 存储卡：%s",
             tapp_store_get_app_count(), tapp_sdcard_is_mounted() ? "就绪" : "未插入");
    lv_label_set_text(g_status_lbl, sbuf);
    lv_obj_set_style_text_color(g_status_lbl, lv_color_hex(0x94A3B8), 0);

    lv_obj_t *bar = lv_obj_create(list);
    lv_obj_remove_style_all(bar);
    lv_obj_set_size(bar, 306, 38);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *bf = lv_button_create(bar);
    lv_obj_set_size(bf, 146, 36);
    lv_obj_set_style_radius(bf, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(bf, lv_color_hex(0x059669), 0);
    lv_obj_set_style_shadow_width(bf, 0, 0);
    lv_obj_add_event_cb(bf, on_fetch_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t *bfl = lv_label_create(bf);
    lv_label_set_text(bfl, LV_SYMBOL_REFRESH " 在线刷新");
    lv_obj_center(bfl);

    lv_obj_t *bu = lv_button_create(bar);
    lv_obj_set_size(bu, 146, 36);
    lv_obj_set_style_radius(bu, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(bu, lv_color_hex(0x1E293B), 0);
    lv_obj_set_style_border_width(bu, 1, 0);
    lv_obj_set_style_border_color(bu, lv_color_hex(0x334155), 0);
    lv_obj_set_style_shadow_width(bu, 0, 0);
    lv_obj_add_event_cb(bu, on_url_edit_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t *bul = lv_label_create(bu);
    lv_label_set_text(bul, LV_SYMBOL_EDIT " 商店地址");
    lv_obj_center(bul);

    g_remote_list = lv_obj_create(list);
    lv_obj_remove_style_all(g_remote_list);
    lv_obj_set_size(g_remote_list, 336, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(g_remote_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(g_remote_list, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(g_remote_list, 8, 0);
    lv_obj_remove_flag(g_remote_list, LV_OBJ_FLAG_SCROLLABLE);

    g_local_list = lv_obj_create(list);
    lv_obj_remove_style_all(g_local_list);
    lv_obj_set_size(g_local_list, 336, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(g_local_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(g_local_list, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(g_local_list, 8, 0);
    lv_obj_remove_flag(g_local_list, LV_OBJ_FLAG_SCROLLABLE);

    populate_remote_list();
    populate_local_list();

    lv_obj_t *bp = lv_button_create(g_scr);
    lv_obj_set_size(bp, 84, 28);
    lv_obj_align(bp, LV_ALIGN_TOP_MID, 0, 10);
    lv_obj_set_style_radius(bp, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(bp, lv_color_hex(0x0F172A), 0);
    lv_obj_set_style_bg_opa(bp, LV_OPA_90, 0);
    lv_obj_set_style_border_width(bp, 1, 0);
    lv_obj_set_style_border_color(bp, lv_color_hex(0x334155), 0);
    lv_obj_set_style_shadow_width(bp, 0, 0);
    lv_obj_add_event_cb(bp, on_back_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t *bpl = lv_label_create(bp);
    lv_label_set_text(bpl, LV_SYMBOL_LEFT " 返回");
    lv_obj_set_style_text_color(bpl, lv_color_hex(0xE2E8F0), 0);
    lv_obj_center(bpl);

    lv_obj_update_layout(list);
    apply_store_curve(list);
    lv_screen_load(g_scr);
}
