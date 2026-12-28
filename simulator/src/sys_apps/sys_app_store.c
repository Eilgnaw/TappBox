#include "sys_apps.h"
#include "bridge/bridge.h"
#include "launcher.h"
#include "lvgl.h"

#include <stdio.h>
#include <string.h>

static lv_obj_t *g_store_scr = NULL;
static lv_obj_t *g_list_cont = NULL;
static lv_obj_t *g_status_lbl = NULL;
static bool      g_busy = false;

static void populate_store_list(void);

static void apply_sim_store_curve(void) {
    if (!g_list_cont) return;
    lv_area_t ca;
    lv_obj_get_coords(g_list_cont, &ca);
    int32_t mid_y = (ca.y1 + ca.y2) / 2;
    uint32_t cnt = lv_obj_get_child_count(g_list_cont);
    for (uint32_t i = 0; i < cnt; i++) {
        lv_obj_t *ch = lv_obj_get_child(g_list_cont, i);
        if (!ch || lv_obj_check_type(ch, &lv_label_class)) continue;
        lv_area_t ra;
        lv_obj_get_coords(ch, &ra);
        if (ra.y2 < ca.y1 - 24 || ra.y1 > ca.y2 + 24) continue;
        int32_t dist = ((ra.y1 + ra.y2) / 2) - mid_y;
        if (dist < 0) dist = -dist;
        int32_t w = 336;
        if (dist > 72) {
            int32_t over = dist - 72;
            if (over > 120) over = 120;
            w = 336 - (over * 40) / 120;
            w = (w + 2) & ~3;
        }
        if (lv_obj_get_width(ch) != w) lv_obj_set_width(ch, w);
    }
}

static void on_store_scroll(lv_event_t *e) {
    (void)e;
    apply_sim_store_curve();
}

static void on_fetch_done(bool ok, const char *msg) {
    g_busy = false;
    if (!g_store_scr) return;
    if (g_status_lbl) {
        int cnt = sys_admin_store_count_cached();
        char cn[64];
        if (ok) snprintf(cn, sizeof(cn), "商店已就绪 · 共 %d 个应用", cnt);
        else    snprintf(cn, sizeof(cn), "%s", (msg && msg[0]) ? msg : "加载商店失败");
        lv_label_set_text(g_status_lbl, cn);
        lv_obj_set_style_text_color(g_status_lbl, lv_color_hex(ok ? 0x38BDF8 : 0xF87171), 0);
    }
    populate_store_list();
}

static void on_install_done(bool ok, const char *msg) {
    g_busy = false;
    if (ok) {
        sys_audio_play_tone_host(880, 75);
        launcher_refresh();
    } else {
        sys_audio_play_tone_host(260, 120);
    }
    if (!g_store_scr) return;
    if (g_status_lbl) {
        lv_label_set_text(g_status_lbl, ok ? "安装成功，已更新桌面" : (msg ? msg : "安装失败"));
        lv_obj_set_style_text_color(g_status_lbl, lv_color_hex(ok ? 0x34D399 : 0xF87171), 0);
    }
    populate_store_list();
}

static void on_install_clicked(lv_event_t *e) {
    if (g_busy) return;
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    g_busy = true;
    if (g_status_lbl) {
        lv_label_set_text(g_status_lbl, "正在下载并校验安装包...");
        lv_obj_set_style_text_color(g_status_lbl, lv_color_hex(0xFACC15), 0);
    }
    sys_admin_store_install_async(idx, on_install_done);
}

static void on_uninstall_clicked(lv_event_t *e) {
    if (g_busy) return;
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    char id[64], name[64], ver[32], inst[32];
    bool is_rem = false;
    if (!sys_admin_store_get(idx, id, sizeof(id), name, sizeof(name),
                             ver, sizeof(ver), inst, sizeof(inst), &is_rem)) {
        return;
    }
    if (sys_admin_uninstall_app(id)) {
        sys_audio_play_tone_host(440, 60);
        if (g_status_lbl) {
            char msg[96];
            snprintf(msg, sizeof(msg), "已卸载：%s", name);
            lv_label_set_text(g_status_lbl, msg);
            lv_obj_set_style_text_color(g_status_lbl, lv_color_hex(0xFACC15), 0);
        }
    }
    populate_store_list();
}

static void on_refresh_clicked(lv_event_t *e) {
    (void)e;
    if (g_busy) return;
    g_busy = true;
    if (g_status_lbl) {
        lv_label_set_text(g_status_lbl, "正在获取商店列表...");
        lv_obj_set_style_text_color(g_status_lbl, lv_color_hex(0xFACC15), 0);
    }
    sys_admin_store_fetch_async(on_fetch_done);
}

static void on_close_clicked(lv_event_t *e) {
    (void)e;
    sys_app_close_active();
}

static void populate_store_list(void) {
    if (!g_list_cont) return;
    lv_obj_clean(g_list_cont);

    int count = sys_admin_store_count_cached();
    if (count == 0) {
        lv_obj_t *empty = lv_label_create(g_list_cont);
        lv_label_set_text(empty, "暂无可用应用\n请启动本地商店服务");
        lv_obj_set_style_text_color(empty, lv_color_hex(0x94A3B8), 0);
        lv_obj_set_style_text_align(empty, LV_TEXT_ALIGN_CENTER, 0);
        return;
    }

    for (int i = 0; i < count; i++) {
        char id[64], name[64], ver[32], inst[32];
        bool is_remote = false;
        if (!sys_admin_store_get(i, id, sizeof(id), name, sizeof(name),
                                 ver, sizeof(ver), inst, sizeof(inst), &is_remote)) {
            continue;
        }
        bool is_installed = (strcmp(inst, "none") != 0);
        bool has_upgrade  = is_installed && (strcmp(inst, ver) != 0);

        lv_obj_t *row = lv_obj_create(g_list_cont);
        lv_obj_remove_style_all(row);
        lv_obj_set_size(row, 336, 68);
        lv_obj_set_style_radius(row, 20, 0);
        lv_obj_set_style_bg_color(row, lv_color_hex(0x0F172A), 0);
        lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(row, 1, 0);
        lv_obj_set_style_border_color(row, lv_color_hex(0x1E2E4A), 0);
        lv_obj_set_style_pad_hor(row, 12, 0);
        lv_obj_set_style_pad_ver(row, 6, 0);
        lv_obj_set_style_pad_column(row, 8, 0);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t *info = lv_obj_create(row);
        lv_obj_remove_style_all(info);
        lv_obj_set_height(info, 52);
        lv_obj_set_flex_grow(info, 1);
        lv_obj_set_style_min_width(info, 0, 0);
        lv_obj_set_flex_flow(info, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(info, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
        lv_obj_set_style_pad_row(info, 2, 0);
        lv_obj_remove_flag(info, LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t *nl = lv_label_create(info);
        lv_label_set_text(nl, name);
        lv_obj_set_style_text_color(nl, lv_color_hex(0xF8FAFC), 0);
        lv_label_set_long_mode(nl, LV_LABEL_LONG_DOT);
        lv_obj_set_width(nl, LV_PCT(100));

        char meta[64];
        const char *tag = is_remote ? "在线" : "本地";
        if (!is_installed)     snprintf(meta, sizeof(meta), "%s · v%s", tag, ver);
        else if (has_upgrade)  snprintf(meta, sizeof(meta), "%s · 升v%s", tag, ver);
        else                   snprintf(meta, sizeof(meta), "%s · v%s", tag, inst);

        lv_obj_t *ml = lv_label_create(info);
        lv_label_set_text(ml, meta);
        lv_obj_set_style_text_color(ml, lv_color_hex(
            has_upgrade ? 0xFACC15 : (is_installed ? 0x34D399 : 0x94A3B8)), 0);
        lv_label_set_long_mode(ml, LV_LABEL_LONG_DOT);
        lv_obj_set_width(ml, LV_PCT(100));

        lv_obj_t *btns = lv_obj_create(row);
        lv_obj_remove_style_all(btns);
        lv_obj_set_size(btns, is_installed ? 104 : 74, 36);
        lv_obj_set_flex_flow(btns, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(btns, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(btns, 6, 0);
        lv_obj_remove_flag(btns, LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t *ibtn = lv_button_create(btns);
        lv_obj_set_size(ibtn, is_installed ? 62 : 72, 32);
        lv_obj_set_style_radius(ibtn, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(ibtn, lv_color_hex(
            has_upgrade ? 0xD97706 : (is_installed ? 0x334155 : 0x2563EB)), 0);
        lv_obj_set_style_shadow_width(ibtn, 0, 0);
        lv_obj_add_event_cb(ibtn, on_install_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)i);

        lv_obj_t *il = lv_label_create(ibtn);
        lv_label_set_text(il, has_upgrade ? "更新" : (is_installed ? "重装" : "安装"));
        lv_obj_center(il);

        if (is_installed) {
            lv_obj_t *ubtn = lv_button_create(btns);
            lv_obj_set_size(ubtn, 36, 32);
            lv_obj_set_style_radius(ubtn, LV_RADIUS_CIRCLE, 0);
            lv_obj_set_style_bg_color(ubtn, lv_color_hex(0x991B1B), 0);
            lv_obj_set_style_shadow_width(ubtn, 0, 0);
            lv_obj_add_event_cb(ubtn, on_uninstall_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)i);

            lv_obj_t *ul = lv_label_create(ubtn);
            lv_label_set_text(ul, LV_SYMBOL_TRASH);
            lv_obj_set_style_text_font(ul, &lv_font_montserrat_12, 0);
            lv_obj_center(ul);
        }
    }

    lv_obj_update_layout(g_list_cont);
    apply_sim_store_curve();
}

void sys_app_store_open(void) {
    if (!g_store_scr) {
        g_store_scr = lv_obj_create(NULL);
        lv_obj_set_style_bg_color(g_store_scr, lv_color_hex(0x000000), 0);
        lv_obj_set_style_bg_opa(g_store_scr, LV_OPA_COVER, 0);
        lv_obj_remove_flag(g_store_scr, LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t *bp = lv_button_create(g_store_scr);
        lv_obj_set_size(bp, 84, 28);
        lv_obj_align(bp, LV_ALIGN_TOP_MID, 0, 10);
        lv_obj_set_style_radius(bp, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(bp, lv_color_hex(0x0F172A), 0);
        lv_obj_set_style_border_width(bp, 1, 0);
        lv_obj_set_style_border_color(bp, lv_color_hex(0x334155), 0);
        lv_obj_set_style_shadow_width(bp, 0, 0);
        lv_obj_add_event_cb(bp, on_close_clicked, LV_EVENT_CLICKED, NULL);
        lv_obj_t *bpl = lv_label_create(bp);
        lv_label_set_text(bpl, LV_SYMBOL_LEFT " 返回");
        lv_obj_set_style_text_color(bpl, lv_color_hex(0xE2E8F0), 0);
        lv_obj_center(bpl);

        lv_obj_t *title = lv_label_create(g_store_scr);
        lv_label_set_text(title, LV_SYMBOL_DOWNLOAD "  应用商店");
        lv_obj_set_style_text_color(title, lv_color_hex(0x34D399), 0);
        lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 44);

        g_status_lbl = lv_label_create(g_store_scr);
        lv_label_set_text(g_status_lbl, "正在获取商店列表...");
        lv_obj_set_style_text_color(g_status_lbl, lv_color_hex(0xFACC15), 0);
        lv_obj_align(g_status_lbl, LV_ALIGN_TOP_MID, 0, 68);

        g_list_cont = lv_obj_create(g_store_scr);
        lv_obj_remove_style_all(g_list_cont);
        lv_obj_set_size(g_list_cont, 356, 284);
        lv_obj_align(g_list_cont, LV_ALIGN_TOP_MID, 0, 96);
        lv_obj_set_flex_flow(g_list_cont, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(g_list_cont, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(g_list_cont, 10, 0);
        lv_obj_set_style_pad_bottom(g_list_cont, 24, 0);
        lv_obj_add_flag(g_list_cont, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_scroll_dir(g_list_cont, LV_DIR_VER);
        lv_obj_set_scrollbar_mode(g_list_cont, LV_SCROLLBAR_MODE_OFF);
        lv_obj_add_event_cb(g_list_cont, on_store_scroll, LV_EVENT_SCROLL, NULL);

        lv_obj_t *ref = lv_button_create(g_store_scr);
        lv_obj_set_size(ref, 108, 36);
        lv_obj_align(ref, LV_ALIGN_BOTTOM_MID, -58, -32);
        lv_obj_set_style_radius(ref, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(ref, lv_color_hex(0x059669), 0);
        lv_obj_set_style_shadow_width(ref, 0, 0);
        lv_obj_add_event_cb(ref, on_refresh_clicked, LV_EVENT_CLICKED, NULL);
        lv_obj_t *rl = lv_label_create(ref);
        lv_label_set_text(rl, LV_SYMBOL_REFRESH " 刷新");
        lv_obj_center(rl);

        lv_obj_t *back = lv_button_create(g_store_scr);
        lv_obj_set_size(back, 108, 36);
        lv_obj_align(back, LV_ALIGN_BOTTOM_MID, 58, -32);
        lv_obj_set_style_radius(back, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(back, lv_color_hex(0x334155), 0);
        lv_obj_set_style_shadow_width(back, 0, 0);
        lv_obj_add_event_cb(back, on_close_clicked, LV_EVENT_CLICKED, NULL);
        lv_obj_t *bl = lv_label_create(back);
        lv_label_set_text(bl, "完成");
        lv_obj_center(bl);
    }

    lv_screen_load(g_store_scr);
    g_busy = true;
    sys_admin_store_fetch_async(on_fetch_done);
}

bool sys_app_store_is_open(void) {
    return (g_store_scr && lv_screen_active() == g_store_scr);
}

void sys_app_store_close(void) {
    if (g_store_scr) {
        launcher_show(NULL);
        lv_obj_delete(g_store_scr);
        g_store_scr = NULL;
        g_list_cont = NULL;
        g_status_lbl = NULL;
        g_busy = false;
    }
}
