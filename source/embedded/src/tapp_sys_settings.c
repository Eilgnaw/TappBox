#include "tapp_embedded.h"
#include "tapp_font.h"
#include "tal_api.h"
#include "tal_kv.h"
#include "tal_memory.h"
#include "tal_thread.h"
#include "lv_vendor.h"
#include "lv_port_disp.h"
#if defined(ENABLE_WIFI) && (ENABLE_WIFI == 1)
#include "netmgr.h"
#include "netconn_wifi.h"
#include "tal_wifi.h"
#endif

#include <stdio.h>
#include <string.h>

#define WATCH_SIZE   466
#define MAX_SCAN_APS 10

/* ---- Display Brightness ---- */
static uint8_t g_bright = 85;

void tapp_display_set_brightness(uint8_t pct)
{
    if (pct < 10) pct = 10;
    if (pct > 100) pct = 100;
    g_bright = pct;
    if (!tapp_power_is_screen_off()) {
        disp_set_backlight(NULL, tapp_power_effective_brightness(g_bright));
    }
}

uint8_t tapp_display_get_brightness(void)
{
    return g_bright;
}

/* ---- Display & Touch Rotation (0=0°, 1=90° USB-C top, 2=180°, 3=270°) ---- */
static uint8_t g_rot_idx = 1;

void tapp_display_set_rotation(uint8_t rot_idx)
{
    rot_idx &= 3u;
    g_rot_idx = rot_idx;
    lv_display_t *disp = lv_display_get_default();
    if (disp) {
        static const lv_display_rotation_t k_rots[4] = {
            LV_DISPLAY_ROTATION_0,
            LV_DISPLAY_ROTATION_90,
            LV_DISPLAY_ROTATION_180,
            LV_DISPLAY_ROTATION_270,
        };
        lv_display_set_rotation(disp, k_rots[g_rot_idx]);
    }
}

uint8_t tapp_display_get_rotation(void)
{
    return g_rot_idx;
}

/* ---- MCU-Optimized Circular Scroll Curvature Helper ---- */
static void apply_circular_scroll_curve(lv_obj_t *list)
{
    if (!list) return;
    lv_area_t ca;
    lv_obj_get_coords(list, &ca);
    int32_t mid_y = (ca.y1 + ca.y2) / 2;
    uint32_t cnt = lv_obj_get_child_count(list);
    for (uint32_t i = 0; i < cnt; i++) {
        lv_obj_t *ch = lv_obj_get_child(list, i);
        if (!ch || lv_obj_check_type(ch, &lv_label_class)) continue;
        lv_area_t ra;
        lv_obj_get_coords(ch, &ra);
        if (ra.y2 < -24 || ra.y1 > WATCH_SIZE + 24) continue;
        int32_t dist = ((ra.y1 + ra.y2) / 2) - mid_y;
        if (dist < 0) dist = -dist;
        int32_t w = 326;
        if (dist > 72) {
            int32_t over = dist - 72;
            if (over > 148) over = 148;
            w = 326 - (over * 68) / 148;
            w = (w + 2) & ~3;
        }
        if (lv_obj_get_width(ch) != w) lv_obj_set_width(ch, w);
    }
}

static void on_list_scroll(lv_event_t *e)
{
    apply_circular_scroll_curve((lv_obj_t *)lv_event_get_target(e));
}

static lv_obj_t *create_top_back_pill(lv_obj_t *scr, lv_event_cb_t cb)
{
    lv_obj_t *bp = lv_button_create(scr);
    lv_obj_set_size(bp, 84, 28);
    lv_obj_align(bp, LV_ALIGN_TOP_MID, 0, 10);
    lv_obj_set_style_radius(bp, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(bp, lv_color_hex(0x0F172A), 0);
    lv_obj_set_style_bg_color(bp, lv_color_hex(0x1E293B), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(bp, LV_OPA_90, 0);
    lv_obj_set_style_border_width(bp, 1, 0);
    lv_obj_set_style_border_color(bp, lv_color_hex(0x334155), 0);
    lv_obj_set_style_shadow_width(bp, 0, 0);
    lv_obj_add_event_cb(bp, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *bpl = lv_label_create(bp);
    lv_label_set_text(bpl, LV_SYMBOL_LEFT " 返回");
    lv_obj_set_style_text_color(bpl, lv_color_hex(0xE2E8F0), 0);
    lv_obj_center(bpl);
    return bp;
}

/* ---- Settings & Wi-Fi Subview State ---- */
static lv_obj_t   *g_scr = NULL;
static lv_obj_t   *g_wifi_scr = NULL;
static lv_obj_t   *g_pwd_scr = NULL;
static lv_timer_t *g_live_tmr = NULL;

static lv_obj_t   *g_bright_lbl = NULL;
static lv_obj_t   *g_vol_lbl = NULL;
static lv_obj_t   *g_wifi_lbl = NULL;
static lv_obj_t   *g_mic_bar = NULL;
static lv_obj_t   *g_mic_lbl = NULL;
static lv_obj_t   *g_imu_lbl = NULL;
static lv_obj_t   *g_lock_val_lbl = NULL;
static lv_obj_t   *g_view_val_lbl = NULL;
static lv_obj_t   *g_standby_val_lbl = NULL;
static lv_obj_t   *g_rot_val_lbl = NULL;
static lv_obj_t   *g_bat_lbl = NULL;
static lv_obj_t   *g_scroff_val_lbl = NULL;

static const char *k_rot_labels[4] = { "0°", "90°", "180°", "270°" };

static void on_rot_click(lv_event_t *e)
{
    (void)e;
    uint8_t next = (uint8_t)((tapp_display_get_rotation() + 1u) & 3u);
    tapp_display_set_rotation(next);
    tal_kv_set("tb_sys_rot", &next, 1);
    if (g_rot_val_lbl) {
        lv_label_set_text(g_rot_val_lbl, k_rot_labels[next]);
    }
}

static void on_standby_mode_click(lv_event_t *e)
{
    (void)e;
    uint8_t next = (tapp_launcher_get_standby_mode() == TAPP_STANDBY_PET)
                   ? TAPP_STANDBY_CLOCK : TAPP_STANDBY_PET;
    tapp_launcher_set_standby_mode(next);
    if (g_standby_val_lbl) {
        lv_label_set_text(g_standby_val_lbl, (next == TAPP_STANDBY_PET) ? "表情待机" : "时钟表盘");
    }
}

static void on_ai_proactive_switch(lv_event_t *e)
{
    lv_obj_t *sw = lv_event_get_target(e);
    tapp_ai_set_proactive(lv_obj_has_state(sw, LV_STATE_CHECKED));
}

static void on_pwr_save_switch(lv_event_t *e)
{
    lv_obj_t *sw = lv_event_get_target(e);
    tapp_power_set_save_mode(lv_obj_has_state(sw, LV_STATE_CHECKED));
}

static void on_pwr_kws_sleep_switch(lv_event_t *e)
{
    lv_obj_t *sw = lv_event_get_target(e);
    tapp_power_set_kws_in_sleep(lv_obj_has_state(sw, LV_STATE_CHECKED));
}

static void on_scroff_click(lv_event_t *e)
{
    (void)e;
    uint32_t cur = tapp_power_get_screen_off_sec();
    uint32_t next = (cur == 15) ? 30 : (cur == 30) ? 60 : (cur == 60) ? 120 : (cur == 120) ? 0 : 15;
    tapp_power_set_screen_off_sec(next);
    if (g_scroff_val_lbl) {
        char buf[24];
        if (next == 0) snprintf(buf, sizeof(buf), "从不");
        else snprintf(buf, sizeof(buf), "%u 秒", (unsigned)next);
        lv_label_set_text(g_scroff_val_lbl, buf);
    }
}

static void on_view_style_click(lv_event_t *e)
{
    (void)e;
    bool next = !tapp_launcher_get_honeycomb_mode();
    tapp_launcher_set_honeycomb_mode(next);
    if (g_view_val_lbl) {
        lv_label_set_text(g_view_val_lbl, next ? "蜂窝云" : "环形列表");
    }
}

static void on_ai_cont_switch(lv_event_t *e)
{
    lv_obj_t *sw = lv_event_get_target(e);
    tapp_ai_set_continuous(lv_obj_has_state(sw, LV_STATE_CHECKED));
}

static void on_ai_sys_switch(lv_event_t *e)
{
    lv_obj_t *sw = lv_event_get_target(e);
    tapp_ai_set_sys_assistant(lv_obj_has_state(sw, LV_STATE_CHECKED));
}

/* Wi-Fi scan state */
static lv_obj_t     *g_wifi_st_lbl = NULL;
static lv_obj_t     *g_wifi_ap_list = NULL;
static lv_obj_t     *g_pwd_ta = NULL;
static char          g_sel_ssid[36] = {0};
static volatile bool g_scanning = false;

typedef struct {
    char   ssid[33];
    int8_t rssi;
} scan_ap_item_t;

typedef struct {
    int            count;
    scan_ap_item_t aps[MAX_SCAN_APS];
} scan_result_t;

static void close_pwd_view(void)
{
    if (!g_pwd_scr) return;
    lv_obj_t *old = g_pwd_scr;
    g_pwd_scr = NULL;
    g_pwd_ta = NULL;
    if (g_wifi_scr) lv_screen_load_anim(g_wifi_scr, LV_SCR_LOAD_ANIM_OVER_RIGHT, 200, 0, true);
    else if (g_scr) lv_screen_load_anim(g_scr, LV_SCR_LOAD_ANIM_OVER_RIGHT, 200, 0, true);
    else lv_obj_delete_async(old);
}

static void close_wifi_view(void)
{
    close_pwd_view();
    if (!g_wifi_scr) return;
    lv_obj_t *old = g_wifi_scr;
    g_wifi_scr = NULL;
    g_wifi_st_lbl = NULL;
    g_wifi_ap_list = NULL;
    if (g_scr) lv_screen_load_anim(g_scr, LV_SCR_LOAD_ANIM_OVER_RIGHT, 200, 0, true);
    else lv_obj_delete_async(old);
}

bool tapp_sys_settings_is_open(void) { return g_scr != NULL; }

void tapp_sys_settings_close(void)
{
    close_wifi_view();
    if (!g_scr) return;
    if (g_live_tmr) { lv_timer_delete(g_live_tmr); g_live_tmr = NULL; }
    tapp_audio_mic_stop();
    tapp_audio_stop();
    lv_obj_t *old = g_scr;
    g_scr = NULL;
    g_bright_lbl = g_vol_lbl = g_wifi_lbl = g_mic_bar = g_mic_lbl = g_imu_lbl = g_lock_val_lbl = g_view_val_lbl = g_standby_val_lbl = g_rot_val_lbl = g_bat_lbl = g_scroff_val_lbl = NULL;
    tapp_launcher_show(NULL);
    if (old) lv_obj_delete_async(old);
}

static void on_back_click(lv_event_t *e) { (void)e; tapp_sys_settings_close(); }

static void on_gesture_cb(lv_event_t *e)
{
    (void)e;
    lv_dir_t dir = lv_indev_get_gesture_dir(lv_indev_active());
    if (dir == LV_DIR_RIGHT) {
        if (g_pwd_scr) close_pwd_view();
        else if (g_wifi_scr) close_wifi_view();
    }
}

static void format_wifi_summary(char *out, size_t sz)
{
#if defined(ENABLE_WIFI) && (ENABLE_WIFI == 1)
    netmgr_status_e st = NETMGR_LINK_DOWN;
    netmgr_conn_get(NETCONN_WIFI, NETCONN_CMD_STATUS, &st);
    if (st == NETMGR_LINK_UP || st == NETMGR_LINK_UP_SWITH) {
        NW_IP_S ip;
        memset(&ip, 0, sizeof(ip));
        netmgr_conn_get(NETCONN_WIFI, NETCONN_CMD_IP, &ip);
        snprintf(out, sz, "无线网络：%s", ip.ip[0] ? ip.ip : "已连接");
    } else {
        snprintf(out, sz, "无线网络：未连接");
    }
#else
    snprintf(out, sz, "无线网络：已禁用");
#endif
}

/* ---- Wi-Fi Password & Connect ---- */
static void connect_wifi_ssid_pswd(const char *ssid, const char *pswd)
{
#if defined(ENABLE_WIFI) && (ENABLE_WIFI == 1)
    if (!ssid || !ssid[0]) return;
    netconn_wifi_info_t wi;
    memset(&wi, 0, sizeof(wi));
    snprintf(wi.ssid, sizeof(wi.ssid), "%s", ssid);
    if (pswd) snprintf(wi.pswd, sizeof(wi.pswd), "%s", pswd);
    tal_kv_set("tb_wifi_ssid", (const uint8_t *)wi.ssid, strlen(wi.ssid));
    tal_kv_set("tb_wifi_pswd", (const uint8_t *)wi.pswd, strlen(wi.pswd));
    netmgr_conn_set(NETCONN_WIFI, NETCONN_CMD_SSID_PSWD, &wi);
    PR_NOTICE("[TappWiFi] Connecting to SSID: %s", wi.ssid);
#else
    (void)ssid; (void)pswd;
#endif
}

static void on_pwd_kb_event(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_READY) {
        const char *pwd = g_pwd_ta ? lv_textarea_get_text(g_pwd_ta) : "";
        connect_wifi_ssid_pswd(g_sel_ssid, pwd);
        close_pwd_view();
        if (g_wifi_st_lbl) {
            char buf[64];
            snprintf(buf, sizeof(buf), "正在连接：%s...", g_sel_ssid);
            lv_label_set_text(g_wifi_st_lbl, buf);
            lv_obj_set_style_text_color(g_wifi_st_lbl, lv_color_hex(0xFACC15), 0);
        }
    } else if (code == LV_EVENT_CANCEL) {
        close_pwd_view();
    }
}

static void on_pwd_back(lv_event_t *e) { (void)e; close_pwd_view(); }

static void open_pwd_view(const char *ssid)
{
    close_pwd_view();
    snprintf(g_sel_ssid, sizeof(g_sel_ssid), "%s", ssid ? ssid : "");

    g_pwd_scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(g_pwd_scr, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(g_pwd_scr, LV_OPA_COVER, 0);
    lv_obj_remove_flag(g_pwd_scr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(g_pwd_scr, on_gesture_cb, LV_EVENT_GESTURE, NULL);

    create_top_back_pill(g_pwd_scr, on_pwd_back);

    lv_obj_t *t = lv_label_create(g_pwd_scr);
    char tbuf[56];
    snprintf(tbuf, sizeof(tbuf), "连接：%.20s", g_sel_ssid);
    lv_label_set_text(t, tbuf);
    lv_obj_set_style_text_color(t, lv_color_hex(0x38BDF8), 0);
    lv_obj_align(t, LV_ALIGN_TOP_MID, 0, 48);

    g_pwd_ta = lv_textarea_create(g_pwd_scr);
    lv_obj_set_size(g_pwd_ta, 286, 40);
    lv_obj_align(g_pwd_ta, LV_ALIGN_TOP_MID, 0, 78);
    lv_obj_set_style_radius(g_pwd_ta, 14, 0);
    lv_textarea_set_one_line(g_pwd_ta, true);
    lv_textarea_set_placeholder_text(g_pwd_ta, "输入密码（开放网络留空）");

    lv_obj_t *kb = lv_keyboard_create(g_pwd_scr);
    lv_obj_set_size(kb, 356, 196);
    lv_obj_align(kb, LV_ALIGN_BOTTOM_MID, 0, -56);
    lv_obj_set_style_radius(kb, 14, 0);
    lv_keyboard_set_textarea(kb, g_pwd_ta);
    lv_obj_add_event_cb(kb, on_pwd_kb_event, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(kb, on_pwd_kb_event, LV_EVENT_CANCEL, NULL);

    lv_screen_load_anim(g_pwd_scr, LV_SCR_LOAD_ANIM_OVER_LEFT, 200, 0, false);
}

static void on_ap_item_click(lv_event_t *e)
{
    const char *ssid = (const char *)lv_event_get_user_data(e);
    if (ssid && ssid[0]) open_pwd_view(ssid);
}

static char g_ap_ssids[MAX_SCAN_APS][33];

static void apply_scan_result_lv(void *ud)
{
    scan_result_t *res = (scan_result_t *)ud;
    g_scanning = false;
    if (!res) return;
    if (g_wifi_scr && g_wifi_ap_list) {
        lv_obj_clean(g_wifi_ap_list);
        if (g_wifi_st_lbl) {
            char sb[64];
            snprintf(sb, sizeof(sb), "发现 %d 个网络，点击连接", res->count);
            lv_label_set_text(g_wifi_st_lbl, sb);
            lv_obj_set_style_text_color(g_wifi_st_lbl, lv_color_hex(0x94A3B8), 0);
        }
        for (int i = 0; i < res->count; i++) {
            snprintf(g_ap_ssids[i], sizeof(g_ap_ssids[i]), "%s", res->aps[i].ssid);
            lv_obj_t *btn = lv_button_create(g_wifi_ap_list);
            lv_obj_set_size(btn, 316, 48);
            lv_obj_set_style_radius(btn, 18, 0);
            lv_obj_set_style_bg_color(btn, lv_color_hex(0x0F172A), 0);
            lv_obj_set_style_bg_color(btn, lv_color_hex(0x1E293B), LV_STATE_PRESSED);
            lv_obj_set_style_border_width(btn, 1, 0);
            lv_obj_set_style_border_color(btn, lv_color_hex(0x1E2E4A), 0);
            lv_obj_set_style_shadow_width(btn, 0, 0);
            lv_obj_add_event_cb(btn, on_ap_item_click, LV_EVENT_CLICKED, g_ap_ssids[i]);

            lv_obj_t *l = lv_label_create(btn);
            char row[64];
            snprintf(row, sizeof(row), LV_SYMBOL_WIFI "  %.18s  (%ddBm)", g_ap_ssids[i], (int)res->aps[i].rssi);
            lv_label_set_text(l, row);
            lv_obj_set_style_text_color(l, lv_color_hex(0xF1F5F9), 0);
            lv_obj_align(l, LV_ALIGN_LEFT_MID, 8, 0);
        }
    }
    tal_free(res);
}

static void wifi_scan_thread(void *arg)
{
    (void)arg;
    scan_result_t *res = (scan_result_t *)tal_malloc(sizeof(scan_result_t));
    if (res) {
        memset(res, 0, sizeof(*res));
#if defined(ENABLE_WIFI) && (ENABLE_WIFI == 1)
        AP_IF_S *aps = NULL;
        uint32_t num = 0;
        if (tal_wifi_all_ap_scan(&aps, &num) == OPRT_OK && aps) {
            for (uint32_t i = 0; i < num && res->count < MAX_SCAN_APS; i++) {
                if (aps[i].ssid[0] == '\0') continue;
                snprintf(res->aps[res->count].ssid, sizeof(res->aps[res->count].ssid), "%s", (const char *)aps[i].ssid);
                res->aps[res->count].rssi = aps[i].rssi;
                res->count++;
            }
            tal_wifi_release_ap(aps);
        }
#endif
        lv_vendor_disp_lock();
        lv_async_call(apply_scan_result_lv, res);
        lv_vendor_disp_unlock();
    } else {
        g_scanning = false;
    }
    tal_thread_delete(NULL);
}

static void on_wifi_scan_click(lv_event_t *e)
{
    (void)e;
    if (g_scanning) return;
    g_scanning = true;
    if (g_wifi_st_lbl) {
        lv_label_set_text(g_wifi_st_lbl, "正在扫描附近无线网络...");
        lv_obj_set_style_text_color(g_wifi_st_lbl, lv_color_hex(0xFACC15), 0);
    }
    THREAD_HANDLE th = NULL;
    THREAD_CFG_T cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.stackDepth = 1024 * 4;
    cfg.priority   = THREAD_PRIO_3;
    cfg.thrdname   = "tapp_wscan";
    if (tal_thread_create_and_start(&th, NULL, NULL, wifi_scan_thread, NULL, &cfg) != OPRT_OK) {
        g_scanning = false;
    }
}

static void on_tuya_netcfg_click(lv_event_t *e)
{
    (void)e;
#if defined(ENABLE_WIFI) && (ENABLE_WIFI == 1)
    netcfg_args_t args;
    memset(&args, 0, sizeof(args));
    args.type = NETCFG_TUYA_BLE | NETCFG_TUYA_WIFI_AP;
    netmgr_conn_set(NETCONN_WIFI, NETCONN_CMD_NETCFG, &args);
    if (g_wifi_st_lbl) {
        lv_label_set_text(g_wifi_st_lbl, "涂鸦蓝牙/热点配网已开启");
        lv_obj_set_style_text_color(g_wifi_st_lbl, lv_color_hex(0x34D399), 0);
    }
#endif
}

static void on_wifi_forget_click(lv_event_t *e)
{
    (void)e;
#if defined(ENABLE_WIFI) && (ENABLE_WIFI == 1)
    tal_kv_del("tb_wifi_ssid");
    tal_kv_del("tb_wifi_pswd");
    netmgr_conn_set(NETCONN_WIFI, NETCONN_CMD_RESET, NULL);
    if (g_wifi_st_lbl) {
        lv_label_set_text(g_wifi_st_lbl, "已清除保存的网络配置");
        lv_obj_set_style_text_color(g_wifi_st_lbl, lv_color_hex(0xF87171), 0);
    }
#endif
}

static void on_wifi_back_click(lv_event_t *e) { (void)e; close_wifi_view(); }

static void open_wifi_view(lv_event_t *e)
{
    (void)e;
    close_wifi_view();

    g_wifi_scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(g_wifi_scr, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(g_wifi_scr, LV_OPA_COVER, 0);
    lv_obj_remove_flag(g_wifi_scr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(g_wifi_scr, on_gesture_cb, LV_EVENT_GESTURE, NULL);

    lv_obj_t *list = lv_obj_create(g_wifi_scr);
    lv_obj_remove_style_all(list);
    lv_obj_set_size(list, WATCH_SIZE, WATCH_SIZE);
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(list, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_top(list, 52, 0);
    lv_obj_set_style_pad_bottom(list, 76, 0);
    lv_obj_set_style_pad_row(list, 10, 0);
    lv_obj_set_scroll_dir(list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_event_cb(list, on_list_scroll, LV_EVENT_SCROLL, NULL);

    lv_obj_t *title = lv_label_create(list);
    lv_label_set_text(title, LV_SYMBOL_WIFI "  无线网络配置");
    lv_obj_set_style_text_color(title, lv_color_hex(0x38BDF8), 0);

    g_wifi_st_lbl = lv_label_create(list);
    char sbuf[64];
    format_wifi_summary(sbuf, sizeof(sbuf));
    lv_label_set_text(g_wifi_st_lbl, sbuf);
    lv_obj_set_style_text_color(g_wifi_st_lbl, lv_color_hex(0x94A3B8), 0);

    lv_obj_t *row = lv_obj_create(list);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, 316, 40);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *b1 = lv_button_create(row);
    lv_obj_set_size(b1, 94, 36);
    lv_obj_set_style_radius(b1, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(b1, lv_color_hex(0x2563EB), 0);
    lv_obj_set_style_shadow_width(b1, 0, 0);
    lv_obj_add_event_cb(b1, on_wifi_scan_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l1 = lv_label_create(b1);
    lv_label_set_text(l1, "扫描");
    lv_obj_center(l1);

    lv_obj_t *b2 = lv_button_create(row);
    lv_obj_set_size(b2, 118, 36);
    lv_obj_set_style_radius(b2, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(b2, lv_color_hex(0x059669), 0);
    lv_obj_set_style_shadow_width(b2, 0, 0);
    lv_obj_add_event_cb(b2, on_tuya_netcfg_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l2 = lv_label_create(b2);
    lv_label_set_text(l2, "涂鸦配网");
    lv_obj_center(l2);

    lv_obj_t *b3 = lv_button_create(row);
    lv_obj_set_size(b3, 86, 36);
    lv_obj_set_style_radius(b3, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(b3, lv_color_hex(0x7F1D1D), 0);
    lv_obj_set_style_shadow_width(b3, 0, 0);
    lv_obj_add_event_cb(b3, on_wifi_forget_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l3 = lv_label_create(b3);
    lv_label_set_text(l3, "清除");
    lv_obj_center(l3);

    g_wifi_ap_list = lv_obj_create(list);
    lv_obj_remove_style_all(g_wifi_ap_list);
    lv_obj_set_size(g_wifi_ap_list, 320, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(g_wifi_ap_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(g_wifi_ap_list, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(g_wifi_ap_list, 8, 0);

    create_top_back_pill(g_wifi_scr, on_wifi_back_click);

    lv_screen_load_anim(g_wifi_scr, LV_SCR_LOAD_ANIM_OVER_LEFT, 200, 0, false);
    on_wifi_scan_click(NULL);
}

/* ---- Main Settings Controls ---- */
static void on_bright_change(lv_event_t *e)
{
    lv_obj_t *sl = lv_event_get_target(e);
    int32_t v = lv_slider_get_value(sl);
    tapp_display_set_brightness((uint8_t)v);
    if (g_bright_lbl) {
        char buf[24];
        snprintf(buf, sizeof(buf), "%d%%", (int)v);
        lv_label_set_text(g_bright_lbl, buf);
    }
    uint8_t bv = (uint8_t)v;
    tal_kv_set("tb_sys_bright", &bv, 1);
}

static void on_vol_change(lv_event_t *e)
{
    lv_obj_t *sl = lv_event_get_target(e);
    int32_t v = lv_slider_get_value(sl);
    tapp_audio_set_volume(v);
    if (g_vol_lbl) {
        char buf[24];
        snprintf(buf, sizeof(buf), "%d%%", (int)v);
        lv_label_set_text(g_vol_lbl, buf);
    }
    uint8_t vb = (uint8_t)v;
    tal_kv_set("tb_sys_vol", &vb, 1);
}

static void on_beep_click(lv_event_t *e)
{
    (void)e;
    tapp_audio_play_tone(880, 140);
}

static void on_autolock_click(lv_event_t *e)
{
    (void)e;
    uint32_t cur = tapp_launcher_get_auto_lock_sec();
    uint32_t next = (cur == 0) ? 30 : (cur == 30) ? 60 : (cur == 60) ? 120 : 0;
    tapp_launcher_set_auto_lock_sec(next);
    if (g_lock_val_lbl) {
        char buf[24];
        if (next == 0) snprintf(buf, sizeof(buf), "关闭");
        else snprintf(buf, sizeof(buf), "%u 秒", (unsigned)next);
        lv_label_set_text(g_lock_val_lbl, buf);
    }
    tal_kv_set("tb_sys_autolock", (const uint8_t *)&next, sizeof(next));
}

static void live_sensor_cb(lv_timer_t *t)
{
    (void)t;
    if (!g_scr) return;
    if (g_wifi_lbl) {
        char wbuf[64];
        format_wifi_summary(wbuf, sizeof(wbuf));
        lv_label_set_text(g_wifi_lbl, wbuf);
    }
#if defined(ENABLE_WIFI) && (ENABLE_WIFI == 1)
    if (g_wifi_scr && g_wifi_st_lbl && !g_scanning) {
        netmgr_status_e st = NETMGR_LINK_DOWN;
        netmgr_conn_get(NETCONN_WIFI, NETCONN_CMD_STATUS, &st);
        if (st == NETMGR_LINK_UP || st == NETMGR_LINK_UP_SWITH) {
            NW_IP_S ip;
            memset(&ip, 0, sizeof(ip));
            netmgr_conn_get(NETCONN_WIFI, NETCONN_CMD_IP, &ip);
            char sb[64];
            snprintf(sb, sizeof(sb), "已连接：%s", ip.ip[0] ? ip.ip : "成功");
            lv_label_set_text(g_wifi_st_lbl, sb);
            lv_obj_set_style_text_color(g_wifi_st_lbl, lv_color_hex(0x34D399), 0);
            tapp_time_try_sync_async();
        }
    }
#endif
    if (g_bat_lbl) {
        tapp_power_info_t pi;
        tapp_power_get_info(&pi);
        const char *st_str = (pi.chg_state == TAPP_CHG_CHARGING) ? "充电中"
                           : (pi.chg_state == TAPP_CHG_FULL)     ? "已充满"
                                                                 : "电池供电";
        char bbuf[88];
        if (pi.valid && pi.bat_mv > 0) {
            snprintf(bbuf, sizeof(bbuf), "电池：%u%% (%d.%02dV) · %s\n短按电源键可一键息屏/亮屏",
                     (unsigned)pi.percent,
                     (int)(pi.bat_mv / 1000), (int)((pi.bat_mv % 1000) / 10),
                     st_str);
        } else {
            snprintf(bbuf, sizeof(bbuf), "电池：检测中... · %s\n短按电源键可一键息屏/亮屏", st_str);
        }
        lv_label_set_text(g_bat_lbl, bbuf);
        uint32_t bcol = (pi.chg_state != TAPP_CHG_NONE) ? 0x34D399
                      : (pi.low_battery ? 0xF87171 : 0x38BDF8);
        lv_obj_set_style_text_color(g_bat_lbl, lv_color_hex(bcol), 0);
    }
    int32_t lvl = tapp_audio_mic_get_level();
    if (g_mic_bar) lv_bar_set_value(g_mic_bar, lvl, LV_ANIM_OFF);
    if (g_mic_lbl) {
        char buf[32];
        snprintf(buf, sizeof(buf), "麦克风实时音量：%d%%", (int)lvl);
        lv_label_set_text(g_mic_lbl, buf);
    }
    if (g_imu_lbl) {
        tapp_imu_data_t d;
        char buf[88];
        if (tapp_imu_read(&d)) {
            snprintf(buf, sizeof(buf), "六轴：横滚 %d° 俯仰 %d° · %d.%d℃",
                     (int)(d.roll_ddeg / 10), (int)(d.pitch_ddeg / 10),
                     (int)(d.temp_dc / 10), (int)((d.temp_dc < 0 ? -d.temp_dc : d.temp_dc) % 10));
        } else {
            snprintf(buf, sizeof(buf), "六轴传感器：未检测到");
        }
        lv_label_set_text(g_imu_lbl, buf);
    }
}

static lv_obj_t *make_card(lv_obj_t *parent, int32_t h)
{
    lv_obj_t *c = lv_obj_create(parent);
    lv_obj_remove_style_all(c);
    lv_obj_set_size(c, 326, h);
    lv_obj_set_style_radius(c, 20, 0);
    lv_obj_set_style_bg_color(c, lv_color_hex(0x0F172A), 0);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(c, 1, 0);
    lv_obj_set_style_border_color(c, lv_color_hex(0x1E2E4A), 0);
    lv_obj_set_style_pad_hor(c, 14, 0);
    lv_obj_set_style_pad_ver(c, 10, 0);
    lv_obj_remove_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    return c;
}

static void make_switch_card(lv_obj_t *parent, const char *title, bool checked, lv_event_cb_t cb)
{
    lv_obj_t *c = make_card(parent, 54);
    lv_obj_t *lbl = lv_label_create(c);
    lv_label_set_text(lbl, title);
    lv_obj_set_style_text_color(lbl, lv_color_hex(0xF1F5F9), 0);
    lv_obj_align(lbl, LV_ALIGN_LEFT_MID, 0, 0);

    lv_obj_t *sw = lv_switch_create(c);
    lv_obj_set_size(sw, 48, 26);
    lv_obj_align(sw, LV_ALIGN_RIGHT_MID, 0, 0);
    if (checked) lv_obj_add_state(sw, LV_STATE_CHECKED);
    lv_obj_set_style_bg_color(sw, lv_color_hex(0x334155), LV_PART_MAIN);
    lv_obj_set_style_bg_color(sw, lv_color_hex(0x10B981), LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_add_event_cb(sw, cb, LV_EVENT_VALUE_CHANGED, NULL);
}

void tapp_sys_settings_open(void)
{
    if (g_scr) tapp_sys_settings_close();

    g_scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(g_scr, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(g_scr, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(g_scr, 0, 0);
    lv_obj_remove_flag(g_scr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(g_scr, on_gesture_cb, LV_EVENT_GESTURE, NULL);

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
    lv_obj_add_event_cb(list, on_list_scroll, LV_EVENT_SCROLL, NULL);

    lv_obj_t *title = lv_label_create(list);
    lv_label_set_text(title, LV_SYMBOL_SETTINGS "  系统设置");
    lv_obj_set_style_text_color(title, lv_color_hex(0x38BDF8), 0);

    /* Wi-Fi Card */
    lv_obj_t *c_wifi = make_card(list, 58);
    g_wifi_lbl = lv_label_create(c_wifi);
    char wbuf[64];
    format_wifi_summary(wbuf, sizeof(wbuf));
    lv_label_set_text(g_wifi_lbl, wbuf);
    lv_obj_set_style_text_color(g_wifi_lbl, lv_color_hex(0x38BDF8), 0);
    lv_obj_align(g_wifi_lbl, LV_ALIGN_LEFT_MID, 0, 0);

    lv_obj_t *wbtn = lv_button_create(c_wifi);
    lv_obj_set_size(wbtn, 76, 30);
    lv_obj_align(wbtn, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_set_style_radius(wbtn, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(wbtn, lv_color_hex(0x2563EB), 0);
    lv_obj_set_style_shadow_width(wbtn, 0, 0);
    lv_obj_add_event_cb(wbtn, open_wifi_view, LV_EVENT_CLICKED, NULL);
    lv_obj_t *wbl = lv_label_create(wbtn);
    lv_label_set_text(wbl, "配置");
    lv_obj_center(wbl);

    /* Tuya AI Cloud Status Card */
    lv_obj_t *c_ai = make_card(list, 66);
    lv_obj_t *ail = lv_label_create(c_ai);
    int32_t rm = tapp_ai_get_ready_mask();
    char aibuf[112];
    snprintf(aibuf, sizeof(aibuf), "涂鸦语音：%s  ·  云端：%s\n唤醒词：“你好涂鸦”",
             (rm & (1 << 3)) ? "已就绪" : "待命",
             (rm & (1 << 2)) ? "在线" : "离线");
    lv_label_set_text(ail, aibuf);
    lv_obj_set_style_text_color(ail, lv_color_hex((rm & (1 << 3)) ? 0x34D399 : 0xFBBF24), 0);
    lv_obj_align(ail, LV_ALIGN_LEFT_MID, 0, 0);

    /* Battery Status & Power-Saving Section */
    lv_obj_t *c_bat = make_card(list, 66);
    g_bat_lbl = lv_label_create(c_bat);
    lv_label_set_text(g_bat_lbl, "电池：检测中...\n短按电源键可一键息屏/亮屏");
    lv_obj_set_style_text_color(g_bat_lbl, lv_color_hex(0x34D399), 0);
    lv_obj_align(g_bat_lbl, LV_ALIGN_LEFT_MID, 0, 0);

    make_switch_card(list, "电池省电模式", tapp_power_get_save_mode(), on_pwr_save_switch);
    make_switch_card(list, "息屏语音唤醒", tapp_power_get_kws_in_sleep(), on_pwr_kws_sleep_switch);

    /* Auto Screen-Off Timeout Row */
    lv_obj_t *sob = lv_button_create(list);
    lv_obj_set_size(sob, 326, 54);
    lv_obj_set_style_radius(sob, 20, 0);
    lv_obj_set_style_bg_color(sob, lv_color_hex(0x0F172A), 0);
    lv_obj_set_style_bg_color(sob, lv_color_hex(0x1E293B), LV_STATE_PRESSED);
    lv_obj_set_style_border_width(sob, 1, 0);
    lv_obj_set_style_border_color(sob, lv_color_hex(0x1E2E4A), 0);
    lv_obj_set_style_shadow_width(sob, 0, 0);
    lv_obj_set_style_pad_hor(sob, 14, 0);
    lv_obj_add_event_cb(sob, on_scroff_click, LV_EVENT_CLICKED, NULL);

    lv_obj_t *sot = lv_label_create(sob);
    lv_label_set_text(sot, "自动息屏时间");
    lv_obj_set_style_text_color(sot, lv_color_hex(0xF1F5F9), 0);
    lv_obj_align(sot, LV_ALIGN_LEFT_MID, 0, 0);

    g_scroff_val_lbl = lv_label_create(sob);
    {
        uint32_t cur_so = tapp_power_get_screen_off_sec();
        char sobuf[24];
        if (cur_so == 0) snprintf(sobuf, sizeof(sobuf), "从不");
        else snprintf(sobuf, sizeof(sobuf), "%u 秒", (unsigned)cur_so);
        lv_label_set_text(g_scroff_val_lbl, sobuf);
    }
    lv_obj_set_style_text_color(g_scroff_val_lbl, lv_color_hex(0x38BDF8), 0);
    lv_obj_align(g_scroff_val_lbl, LV_ALIGN_RIGHT_MID, 0, 0);

    /* AI Switches */
    make_switch_card(list, "系统语音助手", tapp_ai_get_sys_assistant(), on_ai_sys_switch);
    make_switch_card(list, "唤醒后持续对话", tapp_ai_get_continuous(), on_ai_cont_switch);
    make_switch_card(list, "桌面主动搭话", tapp_ai_get_proactive(), on_ai_proactive_switch);

    /* Standby Face Style Row */
    lv_obj_t *sb = lv_button_create(list);
    lv_obj_set_size(sb, 326, 54);
    lv_obj_set_style_radius(sb, 20, 0);
    lv_obj_set_style_bg_color(sb, lv_color_hex(0x0F172A), 0);
    lv_obj_set_style_bg_color(sb, lv_color_hex(0x1E293B), LV_STATE_PRESSED);
    lv_obj_set_style_border_width(sb, 1, 0);
    lv_obj_set_style_border_color(sb, lv_color_hex(0x1E2E4A), 0);
    lv_obj_set_style_shadow_width(sb, 0, 0);
    lv_obj_set_style_pad_hor(sb, 14, 0);
    lv_obj_add_event_cb(sb, on_standby_mode_click, LV_EVENT_CLICKED, NULL);

    lv_obj_t *sbt = lv_label_create(sb);
    lv_label_set_text(sbt, "待机界面");
    lv_obj_set_style_text_color(sbt, lv_color_hex(0xF1F5F9), 0);
    lv_obj_align(sbt, LV_ALIGN_LEFT_MID, 0, 0);

    g_standby_val_lbl = lv_label_create(sb);
    lv_label_set_text(g_standby_val_lbl,
                      (tapp_launcher_get_standby_mode() == TAPP_STANDBY_PET) ? "表情待机" : "时钟表盘");
    lv_obj_set_style_text_color(g_standby_val_lbl, lv_color_hex(0x38BDF8), 0);
    lv_obj_align(g_standby_val_lbl, LV_ALIGN_RIGHT_MID, 0, 0);

    /* Screen Rotation Row */
    lv_obj_t *rb = lv_button_create(list);
    lv_obj_set_size(rb, 326, 54);
    lv_obj_set_style_radius(rb, 20, 0);
    lv_obj_set_style_bg_color(rb, lv_color_hex(0x0F172A), 0);
    lv_obj_set_style_bg_color(rb, lv_color_hex(0x1E293B), LV_STATE_PRESSED);
    lv_obj_set_style_border_width(rb, 1, 0);
    lv_obj_set_style_border_color(rb, lv_color_hex(0x1E2E4A), 0);
    lv_obj_set_style_shadow_width(rb, 0, 0);
    lv_obj_set_style_pad_hor(rb, 14, 0);
    lv_obj_add_event_cb(rb, on_rot_click, LV_EVENT_CLICKED, NULL);

    lv_obj_t *rbt = lv_label_create(rb);
    lv_label_set_text(rbt, "屏幕方向");
    lv_obj_set_style_text_color(rbt, lv_color_hex(0xF1F5F9), 0);
    lv_obj_align(rbt, LV_ALIGN_LEFT_MID, 0, 0);

    g_rot_val_lbl = lv_label_create(rb);
    lv_label_set_text(g_rot_val_lbl, k_rot_labels[tapp_display_get_rotation() & 3u]);
    lv_obj_set_style_text_color(g_rot_val_lbl, lv_color_hex(0x38BDF8), 0);
    lv_obj_align(g_rot_val_lbl, LV_ALIGN_RIGHT_MID, 0, 0);

    /* Screen Brightness Card */
    lv_obj_t *c_br = make_card(list, 76);
    lv_obj_t *br_t = lv_label_create(c_br);
    lv_label_set_text(br_t, "屏幕亮度");
    lv_obj_set_style_text_color(br_t, lv_color_hex(0xFBBF24), 0);
    lv_obj_align(br_t, LV_ALIGN_TOP_LEFT, 0, 0);

    g_bright_lbl = lv_label_create(c_br);
    char brbuf[24];
    snprintf(brbuf, sizeof(brbuf), "%u%%", (unsigned)tapp_display_get_brightness());
    lv_label_set_text(g_bright_lbl, brbuf);
    lv_obj_set_style_text_color(g_bright_lbl, lv_color_hex(0xE2E8F0), 0);
    lv_obj_align(g_bright_lbl, LV_ALIGN_TOP_RIGHT, 0, 0);

    lv_obj_t *sl_br = lv_slider_create(c_br);
    lv_obj_set_size(sl_br, LV_PCT(96), 10);
    lv_obj_align(sl_br, LV_ALIGN_BOTTOM_MID, 0, -4);
    lv_slider_set_range(sl_br, 10, 100);
    lv_slider_set_value(sl_br, tapp_display_get_brightness(), LV_ANIM_OFF);
    lv_obj_set_style_bg_color(sl_br, lv_color_hex(0x1E293B), LV_PART_MAIN);
    lv_obj_set_style_bg_color(sl_br, lv_color_hex(0xFBBF24), LV_PART_INDICATOR);
    lv_obj_add_event_cb(sl_br, on_bright_change, LV_EVENT_VALUE_CHANGED, NULL);

    /* Speaker Volume Card */
    lv_obj_t *c_vol = make_card(list, 84);
    lv_obj_t *vt = lv_label_create(c_vol);
    lv_label_set_text(vt, "扬声器音量");
    lv_obj_set_style_text_color(vt, lv_color_hex(0xF1F5F9), 0);
    lv_obj_align(vt, LV_ALIGN_TOP_LEFT, 0, 0);

    g_vol_lbl = lv_label_create(c_vol);
    char vbuf[24];
    snprintf(vbuf, sizeof(vbuf), "%u%%", (unsigned)tapp_audio_get_volume());
    lv_label_set_text(g_vol_lbl, vbuf);
    lv_obj_set_style_text_color(g_vol_lbl, lv_color_hex(0x38BDF8), 0);
    lv_obj_align(g_vol_lbl, LV_ALIGN_TOP_RIGHT, -76, 0);

    lv_obj_t *beep = lv_button_create(c_vol);
    lv_obj_set_size(beep, 66, 26);
    lv_obj_align(beep, LV_ALIGN_TOP_RIGHT, 0, -3);
    lv_obj_set_style_radius(beep, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(beep, lv_color_hex(0x2563EB), 0);
    lv_obj_set_style_shadow_width(beep, 0, 0);
    lv_obj_add_event_cb(beep, on_beep_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t *bl = lv_label_create(beep);
    lv_label_set_text(bl, "试音");
    lv_obj_center(bl);

    lv_obj_t *sl = lv_slider_create(c_vol);
    lv_obj_set_size(sl, LV_PCT(96), 10);
    lv_obj_align(sl, LV_ALIGN_BOTTOM_MID, 0, -4);
    lv_slider_set_range(sl, 0, 100);
    lv_slider_set_value(sl, tapp_audio_get_volume(), LV_ANIM_OFF);
    lv_obj_set_style_bg_color(sl, lv_color_hex(0x1E293B), LV_PART_MAIN);
    lv_obj_set_style_bg_color(sl, lv_color_hex(0x38BDF8), LV_PART_INDICATOR);
    lv_obj_add_event_cb(sl, on_vol_change, LV_EVENT_VALUE_CHANGED, NULL);

    /* Live Microphone Meter Card */
    lv_obj_t *c_mic = make_card(list, 64);
    g_mic_lbl = lv_label_create(c_mic);
    lv_label_set_text(g_mic_lbl, "麦克风实时音量：0%");
    lv_obj_set_style_text_color(g_mic_lbl, lv_color_hex(0x34D399), 0);
    lv_obj_align(g_mic_lbl, LV_ALIGN_TOP_LEFT, 0, 0);

    g_mic_bar = lv_bar_create(c_mic);
    lv_obj_set_size(g_mic_bar, LV_PCT(100), 10);
    lv_obj_align(g_mic_bar, LV_ALIGN_BOTTOM_MID, 0, -2);
    lv_bar_set_range(g_mic_bar, 0, 100);
    lv_obj_set_style_radius(g_mic_bar, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_radius(g_mic_bar, LV_RADIUS_CIRCLE, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(g_mic_bar, lv_color_hex(0x1E293B), LV_PART_MAIN);
    lv_obj_set_style_bg_color(g_mic_bar, lv_color_hex(0x34D399), LV_PART_INDICATOR);

    /* Desktop View Style Row */
    lv_obj_t *vb = lv_button_create(list);
    lv_obj_set_size(vb, 326, 54);
    lv_obj_set_style_radius(vb, 20, 0);
    lv_obj_set_style_bg_color(vb, lv_color_hex(0x0F172A), 0);
    lv_obj_set_style_bg_color(vb, lv_color_hex(0x1E293B), LV_STATE_PRESSED);
    lv_obj_set_style_border_width(vb, 1, 0);
    lv_obj_set_style_border_color(vb, lv_color_hex(0x1E2E4A), 0);
    lv_obj_set_style_shadow_width(vb, 0, 0);
    lv_obj_set_style_pad_hor(vb, 14, 0);
    lv_obj_add_event_cb(vb, on_view_style_click, LV_EVENT_CLICKED, NULL);

    lv_obj_t *vt_lbl = lv_label_create(vb);
    lv_label_set_text(vt_lbl, "桌面样式");
    lv_obj_set_style_text_color(vt_lbl, lv_color_hex(0xF1F5F9), 0);
    lv_obj_align(vt_lbl, LV_ALIGN_LEFT_MID, 0, 0);

    g_view_val_lbl = lv_label_create(vb);
    lv_label_set_text(g_view_val_lbl, tapp_launcher_get_honeycomb_mode() ? "蜂窝云" : "环形列表");
    lv_obj_set_style_text_color(g_view_val_lbl, lv_color_hex(0x38BDF8), 0);
    lv_obj_align(g_view_val_lbl, LV_ALIGN_RIGHT_MID, 0, 0);

    /* Auto-Lock Row */
    lv_obj_t *ab = lv_button_create(list);
    lv_obj_set_size(ab, 326, 54);
    lv_obj_set_style_radius(ab, 20, 0);
    lv_obj_set_style_bg_color(ab, lv_color_hex(0x0F172A), 0);
    lv_obj_set_style_bg_color(ab, lv_color_hex(0x1E293B), LV_STATE_PRESSED);
    lv_obj_set_style_border_width(ab, 1, 0);
    lv_obj_set_style_border_color(ab, lv_color_hex(0x1E2E4A), 0);
    lv_obj_set_style_shadow_width(ab, 0, 0);
    lv_obj_set_style_pad_hor(ab, 14, 0);
    lv_obj_add_event_cb(ab, on_autolock_click, LV_EVENT_CLICKED, NULL);

    lv_obj_t *at = lv_label_create(ab);
    lv_label_set_text(at, "自动锁屏时间");
    lv_obj_set_style_text_color(at, lv_color_hex(0xF1F5F9), 0);
    lv_obj_align(at, LV_ALIGN_LEFT_MID, 0, 0);

    g_lock_val_lbl = lv_label_create(ab);
    uint32_t cur = tapp_launcher_get_auto_lock_sec();
    char abuf[24];
    if (cur == 0) snprintf(abuf, sizeof(abuf), "关闭");
    else snprintf(abuf, sizeof(abuf), "%u 秒", (unsigned)cur);
    lv_label_set_text(g_lock_val_lbl, abuf);
    lv_obj_set_style_text_color(g_lock_val_lbl, lv_color_hex(0x38BDF8), 0);
    lv_obj_align(g_lock_val_lbl, LV_ALIGN_RIGHT_MID, 0, 0);

    /* 6-Axis IMU Card */
    lv_obj_t *c_imu = make_card(list, 54);
    g_imu_lbl = lv_label_create(c_imu);
    lv_label_set_text(g_imu_lbl, tapp_imu_is_ready() ? "六轴传感器：已就绪" : "六轴传感器：未检测到");
    lv_obj_set_style_text_color(g_imu_lbl, lv_color_hex(0xC084FC), 0);
    lv_obj_align(g_imu_lbl, LV_ALIGN_LEFT_MID, 0, 0);

    /* Hardware Info Card */
    lv_obj_t *c_hw = make_card(list, 66);
    lv_obj_t *hwl = lv_label_create(c_hw);
    char hbuf[112];
    snprintf(hbuf, sizeof(hbuf), "灵犀表盒 v1.0 · T5AI 芯片\n音频：%s  ·  陀螺仪：%s",
             tapp_audio_is_ready() ? "正常" : "关闭",
             tapp_imu_is_ready() ? "已连接" : "未检测");
    lv_label_set_text(hwl, hbuf);
    lv_obj_set_style_text_color(hwl, lv_color_hex(0x94A3B8), 0);
    lv_obj_align(hwl, LV_ALIGN_LEFT_MID, 0, 0);

    create_top_back_pill(g_scr, on_back_click);

    lv_obj_update_layout(list);
    apply_circular_scroll_curve(list);

    tapp_audio_mic_start();
    g_live_tmr = lv_timer_create(live_sensor_cb, 250, NULL);
    lv_screen_load(g_scr);
}
