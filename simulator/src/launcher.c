#include "launcher.h"
#include "bridge/bridge.h"
#include "sys_apps/sys_apps.h"
#include "wasm_container.h"
#include "tapp_font.h"
#include "lvgl.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#define MAX_LAUNCHER_APPS 32
#define WATCH_SIZE        466
#define WATCH_CENTER      233
#define ICON_MAX_DIA      86
#define ICON_MIN_DIA      42
#define HEX_SPACING       96.0f
#define UNLOCK_THRESHOLD  (-72)
#define ZOOM_OPEN_MS      160
#define ZOOM_CLOSE_MS     180
#define MAX_SLOTS         37

typedef enum {
    HC_NONE = 0,
    HC_STORE,
    HC_SETTINGS,
    HC_APP,
    HC_LOCK
} hc_kind_t;

typedef struct {
    hc_kind_t   kind;
    int         app_idx;
    const char *label;
    const char *desc;
    const char *sym;
    uint32_t    color;
    float       hx;
    float       hy;
    int32_t     cur_cx;
    int32_t     cur_cy;
    int32_t     cur_dia;
    uint8_t     cur_tier;
    lv_obj_t   *btn;
    lv_obj_t   *icon;
    lv_obj_t   *list_row;
} hc_slot_t;

static hc_slot_t g_slots[MAX_SLOTS];
static int       g_slot_count = 0;

static char            g_apps_dir[512] = "./apps";
static tapp_manifest_t g_apps[MAX_LAUNCHER_APPS];
static int             g_app_count = 0;

static lv_obj_t   *g_launcher_scr = NULL;
static lv_obj_t   *g_home_layer = NULL;
static lv_obj_t   *g_list_view = NULL;
static lv_obj_t   *g_grid_cont = NULL;
static lv_obj_t   *g_focus_pill = NULL;
static lv_obj_t   *g_focus_lbl = NULL;
static lv_obj_t   *g_lock_layer = NULL;
static lv_obj_t   *g_zoom_box = NULL;
static lv_obj_t   *g_banner_box = NULL;
static lv_obj_t   *g_banner_lbl = NULL;

/* Home top status */
static lv_obj_t   *g_home_clock_lbl = NULL;
static lv_obj_t   *g_home_wifi_lbl = NULL;

/* Lock screen watch-face widgets */
static lv_obj_t   *g_sec_arc = NULL;
static lv_obj_t   *g_lock_time_lbl = NULL;
static lv_obj_t   *g_lock_sec_lbl = NULL;
static lv_obj_t   *g_lock_date_lbl = NULL;
static lv_obj_t   *g_lock_wifi_lbl = NULL;
static lv_obj_t   *g_comp_wifi_lbl = NULL;
static lv_obj_t   *g_comp_apps_lbl = NULL;
static lv_timer_t *g_clock_timer = NULL;

static const char *g_cn_wdays[7] = {
    "星期日", "星期一", "星期二", "星期三", "星期四", "星期五", "星期六"
};

/* View mode: false = 环形曲率列表 (default), true = 蜂窝云 */
static bool g_honeycomb_mode = false;
static int  g_focused_row_idx = -1;

static int  g_active_hc = -1;
static bool g_zoom_busy = false;

/* 2D Honeycomb Pan state */
static float   g_pan_x = 0.0f;
static float   g_pan_y = 0.0f;
static float   g_max_pan = 120.0f;
static bool    g_panning = false;
static bool    g_pan_moved = false;
static int32_t g_pan_px0 = 0, g_pan_py0 = 0;
static float   g_pan_x0 = 0.0f, g_pan_y0 = 0.0f;

/* Lock / swipe state */
static bool    g_locked = true;
static bool    g_dragging_lock = false;
static int32_t g_drag_start_y = 0;

static void hex_spiral_coord(int idx, float *ox, float *oy) {
    if (idx == 0) { *ox = 0.0f; *oy = 0.0f; return; }
    static const int dq[6] = { -1, -1,  0,  1,  1,  0 };
    static const int dr[6] = {  1,  0, -1, -1,  0,  1 };
    int ring = 1, rem = idx - 1;
    while (rem >= ring * 6) { rem -= ring * 6; ring++; }
    int q = ring, r = 0;
    int side = rem / ring;
    int step = rem % ring;
    for (int s = 0; s < side; s++) { q += dq[s] * ring; r += dr[s] * ring; }
    q += dq[side] * step;
    r += dr[side] * step;
    *ox = HEX_SPACING * ((float)q + (float)r * 0.5f);
    *oy = HEX_SPACING * ((float)r * 0.8660254f);
}

static void update_honeycomb_layout(void) {
    const float cx0 = (float)WATCH_CENTER;
    const float cy0 = (float)WATCH_CENTER + 4.0f;
    int nearest_idx = -1;
    float nearest_d2 = 999999.0f;

    for (int i = 0; i < g_slot_count; i++) {
        hc_slot_t *s = &g_slots[i];
        if (!s->btn) continue;
        float x = cx0 + s->hx + g_pan_x;
        float y = cy0 + s->hy + g_pan_y;
        float dx = x - cx0;
        float dy = y - (float)WATCH_CENTER;
        float d2 = dx * dx + dy * dy;

        if (d2 < nearest_d2) {
            nearest_d2 = d2;
            nearest_idx = i;
        }
        if (d2 > 240.0f * 240.0f) {
            lv_obj_add_flag(s->btn, LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        float d = 120.0f;
        if (d2 > 1.0f) {
            for (int k = 0; k < 4; k++) d = 0.5f * (d + d2 / d);
        } else {
            d = 0.0f;
        }
        int32_t dia = ICON_MAX_DIA;
        if (d > 100.0f) {
            float t = (d - 100.0f) / 120.0f;
            if (t > 1.0f) t = 1.0f;
            dia = ICON_MAX_DIA - (int32_t)(t * (float)(ICON_MAX_DIA - ICON_MIN_DIA));
        }
        if (d > 135.0f) {
            float pull = (d - 135.0f) * 0.16f;
            x -= (dx / d) * pull;
            y -= (dy / d) * pull;
        }
        s->cur_cx = (int32_t)x;
        s->cur_cy = (int32_t)y;
        s->cur_dia = dia;

        if (!(g_zoom_busy && i == g_active_hc)) {
            lv_obj_remove_flag(s->btn, LV_OBJ_FLAG_HIDDEN);
        }
        lv_obj_set_size(s->btn, dia, dia);
        lv_obj_set_pos(s->btn, s->cur_cx - dia / 2, s->cur_cy - dia / 2);

        uint8_t tier = (dia >= 76) ? 3 : (dia >= 62) ? 2 : (dia >= 52) ? 1 : 0;
        if (s->cur_tier != tier) {
            s->cur_tier = tier;
            if (s->icon) {
                const lv_font_t *f = (tier == 3) ? &lv_font_montserrat_28
                                   : (tier == 2) ? &lv_font_montserrat_24
                                   : (tier == 1) ? &lv_font_montserrat_18
                                                 : &lv_font_montserrat_14;
                lv_obj_set_style_text_font(s->icon, f, 0);
                lv_obj_center(s->icon);
            }
        }
    }

    for (int i = 0; i < g_slot_count; i++) {
        if (!g_slots[i].btn) continue;
        bool is_focus = (i == nearest_idx);
        lv_obj_set_style_border_width(g_slots[i].btn, is_focus ? 2 : 1, 0);
        lv_obj_set_style_border_opa(g_slots[i].btn, is_focus ? LV_OPA_70 : LV_OPA_20, 0);
    }
    if (g_focus_lbl && nearest_idx >= 0 && nearest_idx < g_slot_count) {
        lv_label_set_text(g_focus_lbl, g_slots[nearest_idx].label);
    }
}

static void update_list_curvature(void) {
    if (!g_list_view) return;
    lv_area_t ca;
    lv_obj_get_coords(g_list_view, &ca);
    int32_t mid_y = (ca.y1 + ca.y2) / 2;
    int new_focus = -1;
    int32_t best_dist = 9999;

    uint32_t cnt = lv_obj_get_child_count(g_list_view);
    for (uint32_t i = 0; i < cnt; i++) {
        lv_obj_t *row = lv_obj_get_child(g_list_view, i);
        if (!row) continue;
        lv_area_t ra;
        lv_obj_get_coords(row, &ra);
        if (ra.y2 < -24 || ra.y1 > WATCH_SIZE + 24) continue;

        int32_t dist = ((ra.y1 + ra.y2) / 2) - mid_y;
        if (dist < 0) dist = -dist;
        if (dist < best_dist) { best_dist = dist; new_focus = (int)i; }

        int32_t w = 336;
        if (dist > 68) {
            int32_t over = dist - 68;
            if (over > 152) over = 152;
            w = 336 - (over * 88) / 152;
            w = (w + 2) & ~3;
        }
        int32_t cur_w = lv_obj_get_width(row);
        if (cur_w != w) lv_obj_set_width(row, w);
    }

    if (new_focus != g_focused_row_idx) {
        if (g_focused_row_idx >= 0 && (uint32_t)g_focused_row_idx < cnt) {
            lv_obj_t *old_r = lv_obj_get_child(g_list_view, (uint32_t)g_focused_row_idx);
            if (old_r) lv_obj_set_style_border_color(old_r, lv_color_hex(0x1E2E4A), 0);
        }
        if (new_focus >= 0 && (uint32_t)new_focus < cnt) {
            lv_obj_t *new_r = lv_obj_get_child(g_list_view, (uint32_t)new_focus);
            if (new_r) lv_obj_set_style_border_color(new_r, lv_color_hex(0x38BDF8), 0);
        }
        g_focused_row_idx = new_focus;
    }
}

static void on_list_scroll_cb(lv_event_t *e) {
    (void)e;
    update_list_curvature();
}

static void apply_view_mode(void) {
    if (!g_list_view || !g_grid_cont) return;
    if (g_honeycomb_mode) {
        lv_obj_add_flag(g_list_view, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(g_grid_cont, LV_OBJ_FLAG_HIDDEN);
        if (g_focus_pill) lv_obj_remove_flag(g_focus_pill, LV_OBJ_FLAG_HIDDEN);
        update_honeycomb_layout();
    } else {
        lv_obj_add_flag(g_grid_cont, LV_OBJ_FLAG_HIDDEN);
        if (g_focus_pill) lv_obj_add_flag(g_focus_pill, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(g_list_view, LV_OBJ_FLAG_HIDDEN);
        g_focused_row_idx = -1;
        lv_obj_update_layout(g_list_view);
        update_list_curvature();
    }
}

void launcher_set_honeycomb_mode(bool enable) {
    g_honeycomb_mode = enable;
    apply_view_mode();
}

bool launcher_get_honeycomb_mode(void) {
    return g_honeycomb_mode;
}

static void sync_wifi_icons(void) {
    bool on = sys_admin_is_wifi_enabled();
    lv_color_t c = lv_color_hex(on ? 0x38BDF8 : 0x475569);
    if (g_home_wifi_lbl) lv_obj_set_style_text_color(g_home_wifi_lbl, c, 0);
    if (g_lock_wifi_lbl) lv_obj_set_style_text_color(g_lock_wifi_lbl, c, 0);
    if (g_comp_wifi_lbl) {
        lv_label_set_text(g_comp_wifi_lbl, on ? "已联网" : "未联网");
        lv_obj_set_style_text_color(g_comp_wifi_lbl, lv_color_hex(on ? 0x38BDF8 : 0x64748B), 0);
    }
}

static void update_clock_cb(lv_timer_t *t) {
    (void)t;
    sync_wifi_icons();
    time_t now = time(NULL);
    struct tm *lt = localtime(&now);
    if (!lt) return;

    char hm[16];
    snprintf(hm, sizeof(hm), "%02d:%02d", lt->tm_hour, lt->tm_min);
    if (g_home_clock_lbl) lv_label_set_text(g_home_clock_lbl, hm);
    if (g_lock_time_lbl)  lv_label_set_text(g_lock_time_lbl, hm);

    if (g_lock_sec_lbl) {
        char sec[8];
        snprintf(sec, sizeof(sec), ":%02d", lt->tm_sec);
        lv_label_set_text(g_lock_sec_lbl, sec);
    }
    if (g_lock_date_lbl) {
        char dt[48];
        int wd = (lt->tm_wday >= 0 && lt->tm_wday < 7) ? lt->tm_wday : 0;
        snprintf(dt, sizeof(dt), "%d月%d日  %s", lt->tm_mon + 1, lt->tm_mday, g_cn_wdays[wd]);
        lv_label_set_text(g_lock_date_lbl, dt);
    }
    if (g_sec_arc) {
        lv_arc_set_value(g_sec_arc, lt->tm_sec);
    }
}

static void on_lock_hide_done(lv_anim_t *a) {
    lv_obj_t *obj = (lv_obj_t *)a->var;
    if (obj) {
        lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_y(obj, 0);
        lv_obj_set_style_opa(obj, LV_OPA_COVER, 0);
    }
}

static void animate_lock_y(int32_t from_y, int32_t to_y, uint32_t ms,
                           lv_anim_completed_cb_t done_cb) {
    if (!g_lock_layer) return;
    lv_anim_delete(g_lock_layer, NULL);

    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, g_lock_layer);
    lv_anim_set_values(&a, from_y, to_y);
    lv_anim_set_duration(&a, ms);
    lv_anim_set_exec_cb(&a, (lv_anim_exec_xcb_t)lv_obj_set_y);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    if (done_cb) lv_anim_set_completed_cb(&a, done_cb);
    lv_anim_start(&a);
}

void launcher_lock(bool animate) {
    if (!g_lock_layer) return;
    g_locked = true;
    g_dragging_lock = false;

    lv_anim_delete(g_lock_layer, NULL);
    lv_obj_remove_flag(g_lock_layer, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(g_lock_layer);
    lv_obj_set_style_opa(g_lock_layer, LV_OPA_COVER, 0);

    if (animate) {
        lv_obj_set_y(g_lock_layer, -WATCH_SIZE);
        animate_lock_y(-WATCH_SIZE, 0, 260, NULL);
    } else {
        lv_obj_set_y(g_lock_layer, 0);
    }
}

void launcher_unlock(bool animate) {
    if (!g_lock_layer) return;
    g_locked = false;
    g_dragging_lock = false;

    if (animate) {
        int32_t cur_y = lv_obj_get_y(g_lock_layer);
        animate_lock_y(cur_y, -WATCH_SIZE, 240, on_lock_hide_done);
    } else {
        lv_anim_delete(g_lock_layer, NULL);
        lv_obj_add_flag(g_lock_layer, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_y(g_lock_layer, 0);
        lv_obj_set_style_opa(g_lock_layer, LV_OPA_COVER, 0);
    }
    if (!g_honeycomb_mode && g_list_view) {
        lv_obj_update_layout(g_list_view);
        update_list_curvature();
    }
}

bool launcher_is_locked(void) {
    return g_locked;
}

static void on_lock_gesture_event(lv_event_t *e) {
    lv_event_code_t code = lv_event_get_code(e);
    lv_indev_t *indev = lv_indev_active();
    if (!indev) return;

    lv_point_t pt;
    lv_indev_get_point(indev, &pt);

    if (code == LV_EVENT_PRESSED) {
        lv_anim_delete(g_lock_layer, NULL);
        g_dragging_lock = true;
        g_drag_start_y = pt.y;
    } else if (code == LV_EVENT_PRESSING && g_dragging_lock) {
        int32_t dy = pt.y - g_drag_start_y;
        if (dy > 0) dy = 0;
        lv_obj_set_y(g_lock_layer, dy);
        int32_t opa = 255 + (dy * 150) / WATCH_SIZE;
        if (opa < 90) opa = 90;
        if (opa > 255) opa = 255;
        lv_obj_set_style_opa(g_lock_layer, (lv_opa_t)opa, 0);
    } else if (code == LV_EVENT_RELEASED && g_dragging_lock) {
        g_dragging_lock = false;
        int32_t dy = lv_obj_get_y(g_lock_layer);
        if (dy <= UNLOCK_THRESHOLD) {
            launcher_unlock(true);
        } else {
            lv_obj_set_style_opa(g_lock_layer, LV_OPA_COVER, 0);
            animate_lock_y(dy, 0, 200, NULL);
        }
    }
}

static void on_app_exit_cb(const char *trap_or_reason) {
    launcher_unlock(false);
    launcher_show(trap_or_reason);
}

static void on_lock_btn_clicked(lv_event_t *e) {
    (void)e;
    launcher_lock(true);
}

static void on_banner_clicked(lv_event_t *e) {
    (void)e;
    if (g_banner_box) lv_obj_add_flag(g_banner_box, LV_OBJ_FLAG_HIDDEN);
}

static void launch_slot_now(int slot_idx) {
    if (slot_idx < 0 || slot_idx >= g_slot_count) return;
    hc_slot_t *s = &g_slots[slot_idx];
    if (s->kind == HC_LOCK) {
        launcher_lock(true);
    } else if (s->kind == HC_SETTINGS) {
        sys_app_settings_open();
    } else if (s->kind == HC_STORE) {
        sys_app_store_open();
    } else if (s->kind == HC_APP && s->app_idx >= 0 && s->app_idx < g_app_count) {
        char err[256] = {0};
        if (!wasm_container_launch(&g_apps[s->app_idx], err, sizeof(err))) {
            if (s->btn) lv_obj_remove_flag(s->btn, LV_OBJ_FLAG_HIDDEN);
            g_active_hc = -1;
            launcher_show(err);
        }
    }
}

static void sim_zoom_set(void *var, int32_t p) {
    (void)var;
    if (!g_zoom_box || g_active_hc < 0 || g_active_hc >= g_slot_count) return;
    int32_t dia = g_slots[g_active_hc].cur_dia > 0 ? g_slots[g_active_hc].cur_dia : ICON_MAX_DIA;
    int32_t half = dia / 2;
    int32_t sx = g_slots[g_active_hc].cur_cx - half;
    int32_t sy = g_slots[g_active_hc].cur_cy - half;
    int32_t x  = sx + ((0 - sx) * p) / 1000;
    int32_t y  = sy + ((0 - sy) * p) / 1000;
    int32_t sz = dia + ((WATCH_SIZE - dia) * p) / 1000;
    lv_obj_set_pos(g_zoom_box, x, y);
    lv_obj_set_size(g_zoom_box, sz, sz);
}

static void sim_zoom_open_done(lv_anim_t *a) {
    (void)a;
    g_zoom_busy = false;
    if (g_zoom_box) lv_obj_add_flag(g_zoom_box, LV_OBJ_FLAG_HIDDEN);
    launch_slot_now(g_active_hc);
}

static void sim_zoom_close_done(lv_anim_t *a) {
    (void)a;
    g_zoom_busy = false;
    if (g_zoom_box) lv_obj_add_flag(g_zoom_box, LV_OBJ_FLAG_HIDDEN);
    if (g_active_hc >= 0 && g_active_hc < g_slot_count && g_slots[g_active_hc].btn) {
        lv_obj_remove_flag(g_slots[g_active_hc].btn, LV_OBJ_FLAG_HIDDEN);
    }
    g_active_hc = -1;
}

static void sim_start_zoom_open(int slot_idx) {
    if (g_zoom_busy || slot_idx < 0 || slot_idx >= g_slot_count || !g_zoom_box) return;
    g_active_hc = slot_idx;
    g_zoom_busy = true;
    hc_slot_t *s = &g_slots[slot_idx];
    if (s->btn) lv_obj_add_flag(s->btn, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_style_bg_color(g_zoom_box, lv_color_hex(s->color), 0);
    lv_obj_remove_flag(g_zoom_box, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(g_zoom_box);
    sim_zoom_set(g_zoom_box, 0);

    lv_anim_delete(g_zoom_box, NULL);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, g_zoom_box);
    lv_anim_set_values(&a, 0, 1000);
    lv_anim_set_duration(&a, ZOOM_OPEN_MS);
    lv_anim_set_exec_cb(&a, sim_zoom_set);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_set_completed_cb(&a, sim_zoom_open_done);
    lv_anim_start(&a);
}

static void sim_start_zoom_close(void) {
    if (g_active_hc < 0 || g_active_hc >= g_slot_count || !g_zoom_box) return;
    g_zoom_busy = true;
    hc_slot_t *s = &g_slots[g_active_hc];
    if (s->btn) lv_obj_add_flag(s->btn, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_style_bg_color(g_zoom_box, lv_color_hex(s->color), 0);
    lv_obj_remove_flag(g_zoom_box, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(g_zoom_box);
    sim_zoom_set(g_zoom_box, 1000);

    lv_anim_delete(g_zoom_box, NULL);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, g_zoom_box);
    lv_anim_set_values(&a, 1000, 0);
    lv_anim_set_duration(&a, ZOOM_CLOSE_MS);
    lv_anim_set_exec_cb(&a, sim_zoom_set);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_set_completed_cb(&a, sim_zoom_close_done);
    lv_anim_start(&a);
}

static void on_hc_pan_event(lv_event_t *e) {
    lv_event_code_t code = lv_event_get_code(e);
    lv_indev_t *indev = lv_indev_active();
    if (!indev) return;
    lv_point_t pt;
    lv_indev_get_point(indev, &pt);

    if (code == LV_EVENT_PRESSED) {
        g_panning = true;
        g_pan_moved = false;
        g_pan_px0 = pt.x;
        g_pan_py0 = pt.y;
        g_pan_x0 = g_pan_x;
        g_pan_y0 = g_pan_y;
    } else if (code == LV_EVENT_PRESSING && g_panning) {
        int32_t dx = pt.x - g_pan_px0;
        int32_t dy = pt.y - g_pan_py0;
        if (dx > 8 || dx < -8 || dy > 8 || dy < -8) g_pan_moved = true;
        if (g_pan_moved) {
            float nx = g_pan_x0 + (float)dx;
            float ny = g_pan_y0 + (float)dy;
            if (nx > g_max_pan) nx = g_max_pan;
            if (nx < -g_max_pan) nx = -g_max_pan;
            if (ny > g_max_pan) ny = g_max_pan;
            if (ny < -g_max_pan) ny = -g_max_pan;
            g_pan_x = nx;
            g_pan_y = ny;
            update_honeycomb_layout();
        }
    } else if (code == LV_EVENT_RELEASED) {
        g_panning = false;
    }
}

static void on_hc_slot_clicked(lv_event_t *e) {
    if (g_pan_moved) return;
    int slot = (int)(intptr_t)lv_event_get_user_data(e);
    if (slot < 0 || slot >= g_slot_count) return;
    if (g_slots[slot].kind == HC_LOCK) {
        launcher_lock(true);
        return;
    }
    sim_start_zoom_open(slot);
}

static void on_list_row_clicked(lv_event_t *e) {
    int slot = (int)(intptr_t)lv_event_get_user_data(e);
    if (slot < 0 || slot >= g_slot_count) return;
    g_active_hc = -1;
    launch_slot_now(slot);
}

static void get_sim_app_style(const tapp_manifest_t *a, const char **out_lbl,
                              const char **out_desc, const char **out_sym, uint32_t *out_col) {
    static const struct {
        const char *id;
        const char *lbl;
        const char *desc;
        const char *sym;
        uint32_t    col;
    } k_styles[] = {
        { "com.demo.voicechat",   "语音助手",   "你好涂鸦 · AI 对话",  LV_SYMBOL_AUDIO,      0x2563EB },
        { "com.demo.game2048",    "2048",       "经典滑动数字益智",    LV_SYMBOL_SHUFFLE,    0x7C3AED },
        { "com.demo.cricket",     "电子斗蛐蛐", "局域网联机 · 单人对战", LV_SYMBOL_PLAY,      0xEA580C },
        { "com.demo.aquarium",    "趣味水族箱", "吹气冒泡 · 投喂互动", LV_SYMBOL_TINT,       0x0D9488 },
        { "com.demo.particles",   "星云粒子",   "400 粒子星轨互动",    LV_SYMBOL_CHARGE,     0x0284C7 },
        { "com.demo.woodenfish",  "功德木鱼",   "轻点或摇腕积功德",    LV_SYMBOL_BELL,       0xB45309 },
        { "com.demo.imudice",     "摇一摇骰子", "六轴体感双骰子",      LV_SYMBOL_REFRESH,    0xE11D48 },
        { "com.demo.imulevel",    "六轴水平仪", "实时倾角水准泡",      LV_SYMBOL_GPS,        0x0891B2 },
        { "com.demo.soundradar",  "声波雷达",   "麦克风实时声纹环",    LV_SYMBOL_VOLUME_MAX, 0x10B981 },
        { "com.store.breathe",    "禅意呼吸",   "4-3-5 正念呼吸引导",  LV_SYMBOL_LOOP,       0x06B6D4 },
        { "com.store.reaction",   "反应力测试", "毫秒级极速反应",      LV_SYMBOL_EYE_OPEN,   0xF59E0B },
        { "com.store.stopwatch",  "专业秒表",   "表圈高精度计次",      LV_SYMBOL_BELL,       0x6366F1 },
        { "com.demo.uidemo",      "界面路由",   "页面转场与数据存储",  LV_SYMBOL_LIST,       0xD97706 },
        { "com.demo.nettoolbox",  "网络工具箱", "HTTP · TCP · MQTT",   LV_SYMBOL_WIFI,       0x4F46E5 },
    };
    static const uint32_t k_cols[6] = { 0x0284C7, 0x7C3AED, 0x059669, 0xEA580C, 0xDB2777, 0x2563EB };
    if (a && a->id[0]) {
        for (size_t i = 0; i < sizeof(k_styles) / sizeof(k_styles[0]); i++) {
            if (strcmp(a->id, k_styles[i].id) == 0) {
                *out_lbl  = k_styles[i].lbl;
                *out_desc = k_styles[i].desc;
                *out_sym  = k_styles[i].sym;
                *out_col  = k_styles[i].col;
                return;
            }
        }
    }
    *out_lbl  = (a && a->name[0]) ? a->name : "小程序";
    *out_desc = "WAMR 小程序";
    *out_sym  = LV_SYMBOL_PLAY;
    uint32_t h = 0;
    if (a) { for (const char *p = a->id; *p; p++) h = h * 31u + (uint8_t)*p; }
    *out_col = k_cols[h % 6u];
}

static void add_slot(hc_kind_t kind, int app_idx, const char *label,
                     const char *desc, const char *symbol, uint32_t color) {
    if (g_slot_count >= MAX_SLOTS) return;
    int idx = g_slot_count++;
    hc_slot_t *s = &g_slots[idx];
    memset(s, 0, sizeof(*s));
    s->kind = kind;
    s->app_idx = app_idx;
    s->label = label;
    s->desc = desc ? desc : "小程序";
    s->sym = symbol;
    s->color = color;
    hex_spiral_coord(idx, &s->hx, &s->hy);

    /* 1. Honeycomb Bubble */
    lv_obj_t *b = lv_button_create(g_grid_cont);
    lv_obj_set_size(b, ICON_MAX_DIA, ICON_MAX_DIA);
    lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(b, 1, 0);
    lv_obj_set_style_border_color(b, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_opa(b, LV_OPA_20, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_pad_all(b, 0, 0);
    lv_obj_add_flag(b, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_add_event_cb(b, on_hc_slot_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)idx);

    lv_obj_t *ic = lv_label_create(b);
    lv_label_set_text(ic, symbol);
    lv_obj_set_style_text_font(ic, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(ic, lv_color_hex(0xFFFFFF), 0);
    lv_obj_center(ic);

    s->cur_tier = 0xFF;
    s->btn = b;
    s->icon = ic;

    /* 2. Curved Circular List Row */
    lv_obj_t *row = lv_button_create(g_list_view);
    lv_obj_set_size(row, 336, 62);
    lv_obj_set_style_radius(row, 22, 0);
    lv_obj_set_style_bg_color(row, lv_color_hex(0x0F172A), 0);
    lv_obj_set_style_bg_color(row, lv_color_hex(0x1E293B), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(row, 1, 0);
    lv_obj_set_style_border_color(row, lv_color_hex(0x1E2E4A), 0);
    lv_obj_set_style_shadow_width(row, 0, 0);
    lv_obj_set_style_pad_hor(row, 12, 0);
    lv_obj_set_style_pad_ver(row, 0, 0);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, 12, 0);
    lv_obj_add_event_cb(row, on_list_row_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)idx);

    lv_obj_t *badge = lv_obj_create(row);
    lv_obj_remove_style_all(badge);
    lv_obj_set_size(badge, 42, 42);
    lv_obj_set_style_radius(badge, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(badge, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(badge, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(badge, 1, 0);
    lv_obj_set_style_border_color(badge, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_opa(badge, LV_OPA_20, 0);
    lv_obj_remove_flag(badge, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *bic = lv_label_create(badge);
    lv_label_set_text(bic, symbol);
    lv_obj_set_style_text_font(bic, &lv_font_montserrat_18, 0);
    lv_obj_set_style_text_color(bic, lv_color_hex(0xFFFFFF), 0);
    lv_obj_center(bic);

    lv_obj_t *col = lv_obj_create(row);
    lv_obj_remove_style_all(col);
    lv_obj_set_height(col, 46);
    lv_obj_set_flex_grow(col, 1);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(col, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_row(col, 2, 0);
    lv_obj_remove_flag(col, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *tl = lv_label_create(col);
    lv_label_set_text(tl, label);
    lv_obj_set_style_text_color(tl, lv_color_hex(0xF8FAFC), 0);
    lv_label_set_long_mode(tl, LV_LABEL_LONG_DOT);
    lv_obj_set_width(tl, LV_PCT(100));

    lv_obj_t *dl = lv_label_create(col);
    lv_label_set_text(dl, s->desc);
    lv_obj_set_style_text_color(dl, lv_color_hex(0x64748B), 0);
    lv_label_set_long_mode(dl, LV_LABEL_LONG_DOT);
    lv_obj_set_width(dl, LV_PCT(100));

    lv_obj_t *arr = lv_label_create(row);
    lv_label_set_text(arr, LV_SYMBOL_RIGHT);
    lv_obj_set_style_text_font(arr, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(arr, lv_color_hex(0x475569), 0);

    s->list_row = row;
}

static void populate_app_grid(void) {
    if (!g_grid_cont || !g_list_view) return;
    lv_obj_clean(g_grid_cont);
    lv_obj_clean(g_list_view);
    g_slot_count = 0;
    g_active_hc = -1;
    g_pan_x = 0.0f;
    g_pan_y = 0.0f;
    sync_wifi_icons();

    add_slot(HC_STORE,    -1, "应用商店", "发现与安装小程序", LV_SYMBOL_DOWNLOAD, 0x059669);
    add_slot(HC_SETTINGS, -1, "系统设置", "网络 · 音量 · 锁屏", LV_SYMBOL_SETTINGS, 0x475569);

    g_app_count = tapp_manifest_scan_dir(g_apps_dir, g_apps, MAX_LAUNCHER_APPS);
    if (g_comp_apps_lbl) {
        char cnt[24];
        snprintf(cnt, sizeof(cnt), "%d 应用", g_app_count);
        lv_label_set_text(g_comp_apps_lbl, cnt);
    }

    for (int i = 0; i < g_app_count && g_slot_count < MAX_SLOTS - 1; i++) {
        const char *lbl = NULL, *desc = NULL, *sym = NULL;
        uint32_t col = 0x2563EB;
        get_sim_app_style(&g_apps[i], &lbl, &desc, &sym, &col);
        add_slot(HC_APP, i, lbl, desc, sym, col);
    }

    add_slot(HC_LOCK, -1, "立即锁屏", "返回表盘待机", LV_SYMBOL_POWER, 0x334155);

    float max_r = 90.0f;
    for (int i = 0; i < g_slot_count; i++) {
        float ax = g_slots[i].hx < 0 ? -g_slots[i].hx : g_slots[i].hx;
        float ay = g_slots[i].hy < 0 ? -g_slots[i].hy : g_slots[i].hy;
        if (ax > max_r) max_r = ax;
        if (ay > max_r) max_r = ay;
    }
    g_max_pan = max_r;
    apply_view_mode();
}

static lv_obj_t *create_complication_pill(lv_obj_t *parent, const char *sym,
                                          const char *text, uint32_t accent,
                                          lv_obj_t **out_val_lbl) {
    lv_obj_t *pill = lv_obj_create(parent);
    lv_obj_remove_style_all(pill);
    lv_obj_set_size(pill, 96, 56);
    lv_obj_set_style_radius(pill, 20, 0);
    lv_obj_set_style_bg_color(pill, lv_color_hex(0x0E1626), 0);
    lv_obj_set_style_bg_opa(pill, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(pill, 1, 0);
    lv_obj_set_style_border_color(pill, lv_color_hex(0x1E2E4A), 0);
    lv_obj_set_flex_flow(pill, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(pill, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(pill, 2, 0);
    lv_obj_remove_flag(pill, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *ic = lv_label_create(pill);
    lv_label_set_text(ic, sym);
    lv_obj_set_style_text_font(ic, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(ic, lv_color_hex(accent), 0);

    lv_obj_t *val = lv_label_create(pill);
    lv_label_set_text(val, text);
    lv_obj_set_style_text_color(val, lv_color_hex(0xCBD5E1), 0);

    if (out_val_lbl) *out_val_lbl = val;
    return pill;
}

static void build_home_layer(void) {
    g_home_layer = lv_obj_create(g_launcher_scr);
    lv_obj_remove_style_all(g_home_layer);
    lv_obj_set_size(g_home_layer, WATCH_SIZE, WATCH_SIZE);
    lv_obj_set_pos(g_home_layer, 0, 0);
    lv_obj_set_style_bg_color(g_home_layer, lv_color_hex(0x050914), 0);
    lv_obj_set_style_bg_grad_color(g_home_layer, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_grad_dir(g_home_layer, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_bg_opa(g_home_layer, LV_OPA_COVER, 0);
    lv_obj_remove_flag(g_home_layer, LV_OBJ_FLAG_SCROLLABLE);

    /* View 1: Curved Circular List */
    g_list_view = lv_obj_create(g_home_layer);
    lv_obj_remove_style_all(g_list_view);
    lv_obj_set_size(g_list_view, WATCH_SIZE, WATCH_SIZE);
    lv_obj_set_pos(g_list_view, 0, 0);
    lv_obj_set_flex_flow(g_list_view, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(g_list_view, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_top(g_list_view, 58, 0);
    lv_obj_set_style_pad_bottom(g_list_view, 58, 0);
    lv_obj_set_style_pad_row(g_list_view, 10, 0);
    lv_obj_set_scroll_dir(g_list_view, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(g_list_view, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_event_cb(g_list_view, on_list_scroll_cb, LV_EVENT_SCROLL, NULL);

    /* View 2: Honeycomb 2D pannable container */
    g_grid_cont = lv_obj_create(g_home_layer);
    lv_obj_remove_style_all(g_grid_cont);
    lv_obj_set_size(g_grid_cont, WATCH_SIZE, WATCH_SIZE);
    lv_obj_set_pos(g_grid_cont, 0, 0);
    lv_obj_remove_flag(g_grid_cont, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(g_grid_cont, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(g_grid_cont, on_hc_pan_event, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(g_grid_cont, on_hc_pan_event, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(g_grid_cont, on_hc_pan_event, LV_EVENT_RELEASED, NULL);

    /* Top compact status pill (tapping locks screen) */
    lv_obj_t *top_pill = lv_button_create(g_home_layer);
    lv_obj_set_size(top_pill, 158, 30);
    lv_obj_align(top_pill, LV_ALIGN_TOP_MID, 0, 14);
    lv_obj_set_style_radius(top_pill, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(top_pill, lv_color_hex(0x0F172A), 0);
    lv_obj_set_style_bg_color(top_pill, lv_color_hex(0x1E293B), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(top_pill, LV_OPA_90, 0);
    lv_obj_set_style_border_width(top_pill, 1, 0);
    lv_obj_set_style_border_color(top_pill, lv_color_hex(0x26354D), 0);
    lv_obj_set_style_shadow_width(top_pill, 0, 0);
    lv_obj_set_style_pad_hor(top_pill, 12, 0);
    lv_obj_set_style_pad_ver(top_pill, 0, 0);
    lv_obj_set_flex_flow(top_pill, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(top_pill, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(top_pill, 8, 0);
    lv_obj_add_event_cb(top_pill, on_lock_btn_clicked, LV_EVENT_CLICKED, NULL);

    g_home_wifi_lbl = lv_label_create(top_pill);
    lv_label_set_text(g_home_wifi_lbl, LV_SYMBOL_WIFI);
    lv_obj_set_style_text_font(g_home_wifi_lbl, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_home_wifi_lbl, lv_color_hex(0x38BDF8), 0);

    g_home_clock_lbl = lv_label_create(top_pill);
    lv_label_set_text(g_home_clock_lbl, "12:00");
    lv_obj_set_style_text_font(g_home_clock_lbl, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(g_home_clock_lbl, lv_color_hex(0xF8FAFC), 0);

    lv_obj_t *bat_ic = lv_label_create(top_pill);
    lv_label_set_text(bat_ic, LV_SYMBOL_BATTERY_FULL);
    lv_obj_set_style_text_font(bat_ic, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(bat_ic, lv_color_hex(0x34D399), 0);

    /* Honeycomb focus pill */
    g_focus_pill = lv_obj_create(g_home_layer);
    lv_obj_remove_style_all(g_focus_pill);
    lv_obj_set_size(g_focus_pill, LV_SIZE_CONTENT, 30);
    lv_obj_align(g_focus_pill, LV_ALIGN_BOTTOM_MID, 0, -22);
    lv_obj_set_style_radius(g_focus_pill, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(g_focus_pill, lv_color_hex(0x0F172A), 0);
    lv_obj_set_style_bg_opa(g_focus_pill, LV_OPA_90, 0);
    lv_obj_set_style_border_width(g_focus_pill, 1, 0);
    lv_obj_set_style_border_color(g_focus_pill, lv_color_hex(0x38BDF8), 0);
    lv_obj_set_style_pad_hor(g_focus_pill, 16, 0);
    lv_obj_set_style_pad_ver(g_focus_pill, 4, 0);
    lv_obj_remove_flag(g_focus_pill, LV_OBJ_FLAG_CLICKABLE);
    g_focus_lbl = lv_label_create(g_focus_pill);
    lv_label_set_text(g_focus_lbl, "应用商店");
    lv_obj_set_style_text_color(g_focus_lbl, lv_color_hex(0xF8FAFC), 0);
    lv_obj_center(g_focus_lbl);

    /* iOS Zoom Transition Overlay */
    g_zoom_box = lv_obj_create(g_launcher_scr);
    lv_obj_remove_style_all(g_zoom_box);
    lv_obj_set_style_radius(g_zoom_box, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(g_zoom_box, LV_OPA_COVER, 0);
    lv_obj_remove_flag(g_zoom_box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(g_zoom_box, LV_OBJ_FLAG_HIDDEN);

    /* Floating toast banner for Trap/error alerts */
    g_banner_box = lv_button_create(g_home_layer);
    lv_obj_set_size(g_banner_box, 280, LV_SIZE_CONTENT);
    lv_obj_align(g_banner_box, LV_ALIGN_TOP_MID, 0, 52);
    lv_obj_set_style_radius(g_banner_box, 16, 0);
    lv_obj_set_style_bg_color(g_banner_box, lv_color_hex(0x450A0A), 0);
    lv_obj_set_style_bg_opa(g_banner_box, LV_OPA_90, 0);
    lv_obj_set_style_border_width(g_banner_box, 1, 0);
    lv_obj_set_style_border_color(g_banner_box, lv_color_hex(0xEF4444), 0);
    lv_obj_set_style_shadow_width(g_banner_box, 0, 0);
    lv_obj_set_style_pad_ver(g_banner_box, 6, 0);
    lv_obj_set_style_pad_hor(g_banner_box, 12, 0);
    lv_obj_add_event_cb(g_banner_box, on_banner_clicked, LV_EVENT_CLICKED, NULL);
    lv_obj_add_flag(g_banner_box, LV_OBJ_FLAG_HIDDEN);

    g_banner_lbl = lv_label_create(g_banner_box);
    lv_label_set_text(g_banner_lbl, "");
    lv_obj_set_style_text_color(g_banner_lbl, lv_color_hex(0xFCA5A5), 0);
    lv_obj_set_style_text_align(g_banner_lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(g_banner_lbl, 256);
    lv_label_set_long_mode(g_banner_lbl, LV_LABEL_LONG_WRAP);
    lv_obj_center(g_banner_lbl);
}

static void build_lock_layer(void) {
    g_lock_layer = lv_obj_create(g_launcher_scr);
    lv_obj_remove_style_all(g_lock_layer);
    lv_obj_set_size(g_lock_layer, WATCH_SIZE, WATCH_SIZE);
    lv_obj_set_pos(g_lock_layer, 0, 0);
    lv_obj_set_style_radius(g_lock_layer, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(g_lock_layer, lv_color_hex(0x091121), 0);
    lv_obj_set_style_bg_grad_color(g_lock_layer, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_grad_dir(g_lock_layer, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_bg_opa(g_lock_layer, LV_OPA_COVER, 0);
    lv_obj_remove_flag(g_lock_layer, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(g_lock_layer, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(g_lock_layer, on_lock_gesture_event, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(g_lock_layer, on_lock_gesture_event, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(g_lock_layer, on_lock_gesture_event, LV_EVENT_RELEASED, NULL);

    /* Live 60-second perimeter sweep arc */
    g_sec_arc = lv_arc_create(g_lock_layer);
    lv_obj_set_size(g_sec_arc, 454, 454);
    lv_obj_center(g_sec_arc);
    lv_arc_set_range(g_sec_arc, 0, 59);
    lv_arc_set_value(g_sec_arc, 0);
    lv_arc_set_rotation(g_sec_arc, 270);
    lv_arc_set_bg_angles(g_sec_arc, 0, 360);
    lv_obj_remove_style(g_sec_arc, NULL, LV_PART_KNOB);
    lv_obj_remove_flag(g_sec_arc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_arc_width(g_sec_arc, 4, LV_PART_MAIN);
    lv_obj_set_style_arc_width(g_sec_arc, 4, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(g_sec_arc, lv_color_hex(0x111C2E), LV_PART_MAIN);
    lv_obj_set_style_arc_color(g_sec_arc, lv_color_hex(0x38BDF8), LV_PART_INDICATOR);

    /* 12 subtle radial hour ticks (R = 216) */
    static const int16_t k_dx[12] = {    0,  108,  187,  216,  187,  108,    0, -108, -187, -216, -187, -108 };
    static const int16_t k_dy[12] = { -216, -187, -108,    0,  108,  187,  216,  187,  108,    0, -108, -187 };
    for (int i = 0; i < 12; i++) {
        bool major = ((i % 3) == 0);
        int32_t sz = major ? 6 : 4;
        lv_obj_t *tk = lv_obj_create(g_lock_layer);
        lv_obj_remove_style_all(tk);
        lv_obj_set_size(tk, sz, sz);
        lv_obj_set_pos(tk, WATCH_CENTER + k_dx[i] - sz / 2, WATCH_CENTER + k_dy[i] - sz / 2);
        lv_obj_set_style_radius(tk, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(tk, lv_color_hex(major ? 0x38BDF8 : 0x334155), 0);
        lv_obj_set_style_bg_opa(tk, major ? LV_OPA_80 : LV_OPA_60, 0);
        lv_obj_remove_flag(tk, LV_OBJ_FLAG_CLICKABLE);
    }

    /* Top watch status bar */
    lv_obj_t *st_bar = lv_obj_create(g_lock_layer);
    lv_obj_remove_style_all(st_bar);
    lv_obj_set_size(st_bar, 160, 24);
    lv_obj_align(st_bar, LV_ALIGN_TOP_MID, 0, 42);
    lv_obj_set_flex_flow(st_bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(st_bar, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(st_bar, 12, 0);
    lv_obj_remove_flag(st_bar, LV_OBJ_FLAG_CLICKABLE);

    g_lock_wifi_lbl = lv_label_create(st_bar);
    lv_label_set_text(g_lock_wifi_lbl, LV_SYMBOL_WIFI);
    lv_obj_set_style_text_font(g_lock_wifi_lbl, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(g_lock_wifi_lbl, lv_color_hex(0x38BDF8), 0);

    lv_obj_t *s_bt = lv_label_create(st_bar);
    lv_label_set_text(s_bt, LV_SYMBOL_BLUETOOTH);
    lv_obj_set_style_text_font(s_bt, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_bt, lv_color_hex(0x818CF8), 0);

    lv_obj_t *s_bat = lv_label_create(st_bar);
    lv_label_set_text(s_bat, LV_SYMBOL_BATTERY_FULL " 98%");
    lv_obj_set_style_text_font(s_bat, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_bat, lv_color_hex(0x34D399), 0);

    /* Brand eyebrow */
    lv_obj_t *brand = lv_label_create(g_lock_layer);
    lv_label_set_text(brand, "灵犀表盒");
    lv_obj_set_style_text_color(brand, lv_color_hex(0x38BDF8), 0);
    lv_obj_align(brand, LV_ALIGN_TOP_MID, 0, 78);

    /* Oversized Hero Clock Row */
    lv_obj_t *clk_row = lv_obj_create(g_lock_layer);
    lv_obj_remove_style_all(clk_row);
    lv_obj_set_size(clk_row, 260, 62);
    lv_obj_align(clk_row, LV_ALIGN_TOP_MID, 6, 114);
    lv_obj_set_flex_flow(clk_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(clk_row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(clk_row, 6, 0);
    lv_obj_remove_flag(clk_row, LV_OBJ_FLAG_CLICKABLE);

    g_lock_time_lbl = lv_label_create(clk_row);
    lv_label_set_text(g_lock_time_lbl, "12:00");
    lv_obj_set_style_text_font(g_lock_time_lbl, &lv_font_montserrat_48, 0);
    lv_obj_set_style_text_color(g_lock_time_lbl, lv_color_hex(0xF8FAFC), 0);

    g_lock_sec_lbl = lv_label_create(clk_row);
    lv_label_set_text(g_lock_sec_lbl, ":00");
    lv_obj_set_style_text_font(g_lock_sec_lbl, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(g_lock_sec_lbl, lv_color_hex(0x38BDF8), 0);
    lv_obj_set_style_pad_bottom(g_lock_sec_lbl, 6, 0);

    /* Chinese Date label */
    g_lock_date_lbl = lv_label_create(g_lock_layer);
    lv_label_set_text(g_lock_date_lbl, "12月25日  星期五");
    lv_obj_set_style_text_color(g_lock_date_lbl, lv_color_hex(0x94A3B8), 0);
    lv_obj_align(g_lock_date_lbl, LV_ALIGN_TOP_MID, 0, 186);

    /* 3 Watch-Face Complication Pills */
    lv_obj_t *comp_row = lv_obj_create(g_lock_layer);
    lv_obj_remove_style_all(comp_row);
    lv_obj_set_size(comp_row, 312, 60);
    lv_obj_align(comp_row, LV_ALIGN_TOP_MID, 0, 238);
    lv_obj_set_flex_flow(comp_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(comp_row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(comp_row, 10, 0);
    lv_obj_remove_flag(comp_row, LV_OBJ_FLAG_CLICKABLE);

    create_complication_pill(comp_row, LV_SYMBOL_WIFI,   "已联网",   0x38BDF8, &g_comp_wifi_lbl);
    create_complication_pill(comp_row, LV_SYMBOL_LIST,   "0 应用",   0xA855F7, &g_comp_apps_lbl);
    create_complication_pill(comp_row, LV_SYMBOL_CHARGE, "引擎就绪", 0x34D399, NULL);

    /* Animated floating chevron inviting swipe up */
    lv_obj_t *up_ic = lv_label_create(g_lock_layer);
    lv_label_set_text(up_ic, LV_SYMBOL_UP);
    lv_obj_set_style_text_font(up_ic, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(up_ic, lv_color_hex(0x38BDF8), 0);
    lv_obj_align(up_ic, LV_ALIGN_TOP_MID, 0, 366);

    lv_anim_t bob;
    lv_anim_init(&bob);
    lv_anim_set_var(&bob, up_ic);
    lv_anim_set_values(&bob, 366, 356);
    lv_anim_set_duration(&bob, 900);
    lv_anim_set_playback_duration(&bob, 900);
    lv_anim_set_repeat_count(&bob, LV_ANIM_REPEAT_INFINITE);
    lv_anim_set_exec_cb(&bob, (lv_anim_exec_xcb_t)lv_obj_set_y);
    lv_anim_set_path_cb(&bob, lv_anim_path_ease_in_out);
    lv_anim_start(&bob);

    lv_obj_t *swipe_lbl = lv_label_create(g_lock_layer);
    lv_label_set_text(swipe_lbl, "上滑解锁");
    lv_obj_set_style_text_color(swipe_lbl, lv_color_hex(0xCBD5E1), 0);
    lv_obj_align(swipe_lbl, LV_ALIGN_BOTTOM_MID, 0, -48);

    lv_obj_t *home_bar = lv_obj_create(g_lock_layer);
    lv_obj_remove_style_all(home_bar);
    lv_obj_set_size(home_bar, 68, 4);
    lv_obj_align(home_bar, LV_ALIGN_BOTTOM_MID, 0, -24);
    lv_obj_set_style_radius(home_bar, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(home_bar, lv_color_hex(0x475569), 0);
    lv_obj_set_style_bg_opa(home_bar, LV_OPA_80, 0);
    lv_obj_remove_flag(home_bar, LV_OBJ_FLAG_CLICKABLE);
}

void launcher_init(const char *apps_dir) {
    if (apps_dir && apps_dir[0]) {
        snprintf(g_apps_dir, sizeof(g_apps_dir), "%s", apps_dir);
    }

    wasm_container_set_exit_callback(on_app_exit_cb);

    g_launcher_scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(g_launcher_scr, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(g_launcher_scr, LV_OPA_COVER, 0);
    lv_obj_remove_flag(g_launcher_scr, LV_OBJ_FLAG_SCROLLABLE);

    build_home_layer();
    build_lock_layer();

    populate_app_grid();
    update_clock_cb(NULL);

    if (!g_clock_timer) {
        g_clock_timer = lv_timer_create(update_clock_cb, 1000, NULL);
    }

    launcher_lock(false);
}

void launcher_show(const char *status_banner) {
    if (!g_launcher_scr) return;

    if (status_banner && status_banner[0]) {
        lv_label_set_text(g_banner_lbl, status_banner);
        lv_obj_remove_flag(g_banner_box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(g_banner_box);
    } else if (g_banner_box) {
        lv_label_set_text(g_banner_lbl, "");
        lv_obj_add_flag(g_banner_box, LV_OBJ_FLAG_HIDDEN);
    }

    bool switching = (lv_screen_active() != g_launcher_scr);
    lv_screen_load(g_launcher_scr);
    if (switching && !g_locked && g_honeycomb_mode && g_active_hc >= 0) {
        sim_start_zoom_close();
    } else if (g_active_hc >= 0 && g_active_hc < g_slot_count && g_slots[g_active_hc].btn) {
        lv_obj_remove_flag(g_slots[g_active_hc].btn, LV_OBJ_FLAG_HIDDEN);
        g_active_hc = -1;
    }
    if (!g_honeycomb_mode && g_list_view) {
        lv_obj_update_layout(g_list_view);
        update_list_curvature();
    }
}

void launcher_refresh(void) {
    populate_app_grid();
}

bool launcher_launch_by_id(const char *app_id) {
    if (!app_id) return false;
    for (int i = 0; i < g_app_count; i++) {
        if (strcmp(g_apps[i].id, app_id) == 0) {
            launcher_unlock(false);
            char err[256] = {0};
            if (!wasm_container_launch(&g_apps[i], err, sizeof(err))) {
                fprintf(stderr, "[LAUNCHER] Failed to launch %s: %s\n", app_id, err);
                launcher_show(err);
                return false;
            }
            return true;
        }
    }
    fprintf(stderr, "[LAUNCHER] App not found: %s\n", app_id);
    return false;
}
