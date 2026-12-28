#include "sys_apps.h"
#include "bridge/bridge.h"
#include "launcher.h"
#include "lvgl.h"

#include <stdio.h>

static lv_obj_t *g_settings_scr = NULL;
static lv_obj_t *g_wifi_lbl = NULL;
static lv_obj_t *g_wifi_sw = NULL;
static lv_obj_t *g_lock_val_lbl = NULL;
static lv_obj_t *g_view_val_lbl = NULL;
static lv_obj_t *g_vol_lbl  = NULL;

extern bool sys_app_store_is_open(void);
extern void sys_app_store_close(void);

static void refresh_labels(void) {
    if (g_wifi_lbl) {
        bool on = sys_admin_is_wifi_enabled();
        char buf[64];
        snprintf(buf, sizeof(buf), "无线网络（%s）", on ? "已连接" : "已关闭");
        lv_label_set_text(g_wifi_lbl, buf);
        lv_obj_set_style_text_color(g_wifi_lbl, lv_color_hex(on ? 0x38BDF8 : 0x94A3B8), 0);
    }
    if (g_wifi_sw) {
        if (sys_admin_is_wifi_enabled()) lv_obj_add_state(g_wifi_sw, LV_STATE_CHECKED);
        else lv_obj_remove_state(g_wifi_sw, LV_STATE_CHECKED);
    }
    if (g_lock_val_lbl) {
        int32_t sec = sys_admin_get_auto_lock_sec();
        char buf[32];
        if (sec <= 0) snprintf(buf, sizeof(buf), "关闭");
        else          snprintf(buf, sizeof(buf), "%d 秒", sec);
        lv_label_set_text(g_lock_val_lbl, buf);
    }
    if (g_view_val_lbl) {
        lv_label_set_text(g_view_val_lbl, launcher_get_honeycomb_mode() ? "蜂窝云" : "环形列表");
    }
    if (g_vol_lbl) {
        char buf[32];
        snprintf(buf, sizeof(buf), "扬声器音量：%d%%", sys_admin_get_volume());
        lv_label_set_text(g_vol_lbl, buf);
    }
}

static void on_wifi_switch(lv_event_t *e) {
    lv_obj_t *sw = lv_event_get_target(e);
    bool on = lv_obj_has_state(sw, LV_STATE_CHECKED);
    sys_admin_set_wifi_enabled(on);
    sys_audio_play_tone_host(on ? 780 : 420, 50);
    refresh_labels();
}

static void on_view_style_click(lv_event_t *e) {
    (void)e;
    launcher_set_honeycomb_mode(!launcher_get_honeycomb_mode());
    sys_audio_play_tone_host(700, 45);
    refresh_labels();
}

static void on_autolock_click(lv_event_t *e) {
    (void)e;
    int32_t cur = sys_admin_get_auto_lock_sec();
    int32_t next = (cur == 0) ? 15 : (cur == 15 ? 30 : (cur == 30 ? 60 : 0));
    sys_admin_set_auto_lock_sec(next);
    sys_audio_play_tone_host(620, 45);
    refresh_labels();
}

static void on_vol_dec(lv_event_t *e) {
    (void)e;
    int32_t v = sys_admin_get_volume() - 10;
    if (v < 0) v = 0;
    sys_admin_set_volume(v);
    sys_audio_play_tone_host(523, 55);
    refresh_labels();
}

static void on_vol_inc(lv_event_t *e) {
    (void)e;
    int32_t v = sys_admin_get_volume() + 10;
    if (v > 100) v = 100;
    sys_admin_set_volume(v);
    sys_audio_play_tone_host(880, 55);
    refresh_labels();
}

static void on_close_click(lv_event_t *e) {
    (void)e;
    sys_app_close_active();
}

static void on_lock_now_click(lv_event_t *e) {
    (void)e;
    sys_app_close_active();
    launcher_lock(true);
}

static lv_obj_t *make_card(lv_obj_t *parent, int32_t w, int32_t h) {
    lv_obj_t *c = lv_obj_create(parent);
    lv_obj_remove_style_all(c);
    lv_obj_set_size(c, w, h);
    lv_obj_set_style_radius(c, 20, 0);
    lv_obj_set_style_bg_color(c, lv_color_hex(0x0F172A), 0);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(c, 1, 0);
    lv_obj_set_style_border_color(c, lv_color_hex(0x1E2E4A), 0);
    lv_obj_set_style_pad_hor(c, 14, 0);
    lv_obj_remove_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    return c;
}

void sys_app_settings_open(void) {
    if (g_settings_scr) {
        refresh_labels();
        lv_screen_load(g_settings_scr);
        return;
    }

    g_settings_scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(g_settings_scr, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(g_settings_scr, LV_OPA_COVER, 0);
    lv_obj_remove_flag(g_settings_scr, LV_OBJ_FLAG_SCROLLABLE);

    /* Top Back pill */
    lv_obj_t *bp = lv_button_create(g_settings_scr);
    lv_obj_set_size(bp, 84, 28);
    lv_obj_align(bp, LV_ALIGN_TOP_MID, 0, 10);
    lv_obj_set_style_radius(bp, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(bp, lv_color_hex(0x0F172A), 0);
    lv_obj_set_style_border_width(bp, 1, 0);
    lv_obj_set_style_border_color(bp, lv_color_hex(0x334155), 0);
    lv_obj_set_style_shadow_width(bp, 0, 0);
    lv_obj_add_event_cb(bp, on_close_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t *bpl = lv_label_create(bp);
    lv_label_set_text(bpl, LV_SYMBOL_LEFT " 返回");
    lv_obj_set_style_text_color(bpl, lv_color_hex(0xE2E8F0), 0);
    lv_obj_center(bpl);

    lv_obj_t *title = lv_label_create(g_settings_scr);
    lv_label_set_text(title, LV_SYMBOL_SETTINGS "  系统设置");
    lv_obj_set_style_text_color(title, lv_color_hex(0x38BDF8), 0);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 50);

    /* Wi-Fi Switch Card */
    lv_obj_t *c_wifi = make_card(g_settings_scr, 304, 50);
    lv_obj_align(c_wifi, LV_ALIGN_TOP_MID, 0, 82);
    g_wifi_lbl = lv_label_create(c_wifi);
    lv_obj_align(g_wifi_lbl, LV_ALIGN_LEFT_MID, 0, 0);

    g_wifi_sw = lv_switch_create(c_wifi);
    lv_obj_set_size(g_wifi_sw, 48, 26);
    lv_obj_align(g_wifi_sw, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_set_style_bg_color(g_wifi_sw, lv_color_hex(0x334155), LV_PART_MAIN);
    lv_obj_set_style_bg_color(g_wifi_sw, lv_color_hex(0x10B981), LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_add_event_cb(g_wifi_sw, on_wifi_switch, LV_EVENT_VALUE_CHANGED, NULL);

    /* Desktop Style Card */
    lv_obj_t *view_btn = lv_button_create(g_settings_scr);
    lv_obj_set_size(view_btn, 326, 50);
    lv_obj_align(view_btn, LV_ALIGN_TOP_MID, 0, 142);
    lv_obj_set_style_radius(view_btn, 20, 0);
    lv_obj_set_style_bg_color(view_btn, lv_color_hex(0x0F172A), 0);
    lv_obj_set_style_bg_color(view_btn, lv_color_hex(0x1E293B), LV_STATE_PRESSED);
    lv_obj_set_style_border_width(view_btn, 1, 0);
    lv_obj_set_style_border_color(view_btn, lv_color_hex(0x1E2E4A), 0);
    lv_obj_set_style_shadow_width(view_btn, 0, 0);
    lv_obj_set_style_pad_hor(view_btn, 14, 0);
    lv_obj_add_event_cb(view_btn, on_view_style_click, LV_EVENT_CLICKED, NULL);

    lv_obj_t *vt = lv_label_create(view_btn);
    lv_label_set_text(vt, "桌面样式");
    lv_obj_set_style_text_color(vt, lv_color_hex(0xF1F5F9), 0);
    lv_obj_align(vt, LV_ALIGN_LEFT_MID, 0, 0);

    g_view_val_lbl = lv_label_create(view_btn);
    lv_obj_set_style_text_color(g_view_val_lbl, lv_color_hex(0x38BDF8), 0);
    lv_obj_align(g_view_val_lbl, LV_ALIGN_RIGHT_MID, 0, 0);

    /* Auto-Lock Card */
    lv_obj_t *lock_btn = lv_button_create(g_settings_scr);
    lv_obj_set_size(lock_btn, 330, 50);
    lv_obj_align(lock_btn, LV_ALIGN_TOP_MID, 0, 202);
    lv_obj_set_style_radius(lock_btn, 20, 0);
    lv_obj_set_style_bg_color(lock_btn, lv_color_hex(0x0F172A), 0);
    lv_obj_set_style_bg_color(lock_btn, lv_color_hex(0x1E293B), LV_STATE_PRESSED);
    lv_obj_set_style_border_width(lock_btn, 1, 0);
    lv_obj_set_style_border_color(lock_btn, lv_color_hex(0x1E2E4A), 0);
    lv_obj_set_style_shadow_width(lock_btn, 0, 0);
    lv_obj_set_style_pad_hor(lock_btn, 14, 0);
    lv_obj_add_event_cb(lock_btn, on_autolock_click, LV_EVENT_CLICKED, NULL);

    lv_obj_t *lt = lv_label_create(lock_btn);
    lv_label_set_text(lt, "自动锁屏时间");
    lv_obj_set_style_text_color(lt, lv_color_hex(0xF1F5F9), 0);
    lv_obj_align(lt, LV_ALIGN_LEFT_MID, 0, 0);

    g_lock_val_lbl = lv_label_create(lock_btn);
    lv_obj_set_style_text_color(g_lock_val_lbl, lv_color_hex(0x38BDF8), 0);
    lv_obj_align(g_lock_val_lbl, LV_ALIGN_RIGHT_MID, 0, 0);

    /* Volume Card */
    lv_obj_t *c_vol = make_card(g_settings_scr, 316, 54);
    lv_obj_align(c_vol, LV_ALIGN_TOP_MID, 0, 262);
    lv_obj_set_flex_flow(c_vol, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(c_vol, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *vdec = lv_button_create(c_vol);
    lv_obj_set_size(vdec, 42, 36);
    lv_obj_set_style_radius(vdec, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(vdec, lv_color_hex(0x334155), 0);
    lv_obj_set_style_shadow_width(vdec, 0, 0);
    lv_obj_add_event_cb(vdec, on_vol_dec, LV_EVENT_CLICKED, NULL);
    lv_obj_t *vl1 = lv_label_create(vdec);
    lv_label_set_text(vl1, "-");
    lv_obj_center(vl1);

    g_vol_lbl = lv_label_create(c_vol);
    lv_obj_set_style_text_color(g_vol_lbl, lv_color_hex(0xF8FAFC), 0);

    lv_obj_t *vinc = lv_button_create(c_vol);
    lv_obj_set_size(vinc, 42, 36);
    lv_obj_set_style_radius(vinc, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(vinc, lv_color_hex(0x2563EB), 0);
    lv_obj_set_style_shadow_width(vinc, 0, 0);
    lv_obj_add_event_cb(vinc, on_vol_inc, LV_EVENT_CLICKED, NULL);
    lv_obj_t *vl2 = lv_label_create(vinc);
    lv_label_set_text(vl2, "+");
    lv_obj_center(vl2);

    /* Bottom action pills (circular-safe width) */
    lv_obj_t *lnow = lv_button_create(g_settings_scr);
    lv_obj_set_size(lnow, 114, 38);
    lv_obj_align(lnow, LV_ALIGN_BOTTOM_MID, -62, -46);
    lv_obj_set_style_radius(lnow, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(lnow, lv_color_hex(0x7C3AED), 0);
    lv_obj_set_style_shadow_width(lnow, 0, 0);
    lv_obj_add_event_cb(lnow, on_lock_now_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t *ll = lv_label_create(lnow);
    lv_label_set_text(ll, "立即锁屏");
    lv_obj_center(ll);

    lv_obj_t *back = lv_button_create(g_settings_scr);
    lv_obj_set_size(back, 114, 38);
    lv_obj_align(back, LV_ALIGN_BOTTOM_MID, 62, -46);
    lv_obj_set_style_radius(back, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(back, lv_color_hex(0x334155), 0);
    lv_obj_set_style_shadow_width(back, 0, 0);
    lv_obj_add_event_cb(back, on_close_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t *bl = lv_label_create(back);
    lv_label_set_text(bl, "完成");
    lv_obj_center(bl);

    refresh_labels();
    lv_screen_load(g_settings_scr);
}

bool sys_app_is_active(void) {
    return (g_settings_scr && lv_screen_active() == g_settings_scr) ||
           sys_app_store_is_open();
}

void sys_app_close_active(void) {
    if (g_settings_scr && lv_screen_active() == g_settings_scr) {
        launcher_show(NULL);
        lv_obj_delete(g_settings_scr);
        g_settings_scr = NULL;
        g_wifi_lbl = NULL;
        g_wifi_sw = NULL;
        g_lock_val_lbl = NULL;
        g_view_val_lbl = NULL;
        g_vol_lbl = NULL;
    } else if (sys_app_store_is_open()) {
        sys_app_store_close();
    }
}
