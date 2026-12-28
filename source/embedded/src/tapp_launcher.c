#include "tapp_embedded.h"
#include "tapp_font.h"
#include "tal_api.h"
#include "tal_kv.h"
#if defined(ENABLE_WIFI) && (ENABLE_WIFI == 1)
#include "netmgr.h"
#endif

#include <stdio.h>
#include <string.h>

#define WATCH_SIZE       466
#define WATCH_CENTER     233
#define ICON_MAX_DIA     86
#define ICON_MIN_DIA     42
#define HEX_SPACING      96.0f
#define UNLOCK_THRESHOLD (-72)
#define ZOOM_OPEN_MS     130
#define ZOOM_CLOSE_MS    150
#define MAX_SLOTS        37

typedef enum {
    SLOT_APP = 0,
    SLOT_SETTINGS,
    SLOT_STORE,
    SLOT_FILES,
    SLOT_GALLERY,
    SLOT_LOCK
} slot_kind_t;

typedef struct {
    slot_kind_t kind;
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
} app_slot_t;

static app_slot_t g_slots[MAX_SLOTS];
static int        g_slot_count = 0;

/* Core screens & layers */
static lv_obj_t   *g_scr = NULL;
static lv_obj_t   *g_home = NULL;
static lv_obj_t   *g_list_view = NULL;
static lv_obj_t   *g_cloud = NULL;
static lv_obj_t   *g_focus_pill = NULL;
static lv_obj_t   *g_focus_lbl = NULL;
static lv_obj_t   *g_lock = NULL;
static lv_obj_t   *g_lock_clock_page = NULL;
static lv_obj_t   *g_lock_pet_page = NULL;
static lv_obj_t   *g_lock_dots = NULL;
static lv_obj_t   *g_lock_dot0 = NULL;
static lv_obj_t   *g_lock_dot1 = NULL;
static lv_obj_t   *g_pet_switch_btn = NULL;
static lv_timer_t *g_pet_switch_hide_tmr = NULL;
static lv_timer_t *g_ai_restore_tmr = NULL;
static lv_obj_t   *g_banner_box = NULL;
static lv_obj_t   *g_banner_lbl = NULL;
static lv_obj_t   *g_boot_ovl = NULL;
static lv_obj_t   *g_shut_ovl = NULL;

/* Status & Lock-screen watch face widgets */
static lv_obj_t   *g_hdr_time = NULL;
static lv_obj_t   *g_hdr_wifi = NULL;
static lv_obj_t   *g_hdr_bat_ic = NULL;
static lv_obj_t   *g_hdr_bat_pct = NULL;
static lv_obj_t   *g_sec_arc = NULL;
static lv_obj_t   *g_lock_wifi_ic = NULL;
static lv_obj_t   *g_lock_ai_dot = NULL;
static lv_obj_t   *g_lock_bat_ic = NULL;
static lv_obj_t   *g_lock_bat_pct = NULL;
static lv_obj_t   *g_time_lbl = NULL;
static lv_obj_t   *g_sec_lbl = NULL;
static lv_obj_t   *g_date_lbl = NULL;
static lv_obj_t   *g_comp_wifi_lbl = NULL;
static lv_obj_t   *g_comp_apps_lbl = NULL;
static lv_obj_t   *g_comp_ai_lbl = NULL;
static lv_timer_t *g_clk_tmr = NULL;

static const char *g_cn_wdays[7] = {
    "星期日", "星期一", "星期二", "星期三", "星期四", "星期五", "星期六"
};

/* View mode: false = 环形曲率列表 (default), true = 蜂窝灵动云 */
static bool g_honeycomb_mode = false;
static int  g_focused_row_idx = -1;

/* iOS-style zoom transition overlay */
static lv_obj_t *g_zoom = NULL;
static int       g_active_slot = -1;
static bool      g_zoom_busy = false;

/* 2D Honeycomb Pan state */
static float   g_pan_x = 0.0f;
static float   g_pan_y = 0.0f;
static float   g_max_pan = 120.0f;
static bool    g_panning = false;
static bool    g_pan_moved = false;
static int32_t g_pan_px0 = 0, g_pan_py0 = 0;
static float   g_pan_x0 = 0.0f, g_pan_y0 = 0.0f;

static bool     g_locked = true;
static bool     g_drag = false;
static uint8_t  g_drag_axis = 0; /* 0=none, 1=ver(unlock), 2=hor(switch standby) */
static int32_t  g_drag_x0 = 0;
static int32_t  g_drag_y0 = 0;
static int32_t  g_drag_last_dx = 0;
static uint8_t  g_standby_mode = TAPP_STANDBY_CLOCK;
static uint8_t  g_active_standby_page = TAPP_STANDBY_CLOCK;
static uint32_t g_auto_lock_sec = 0;

void     tapp_launcher_set_auto_lock_sec(uint32_t sec) { g_auto_lock_sec = sec; }
uint32_t tapp_launcher_get_auto_lock_sec(void) { return g_auto_lock_sec; }

/* Axial hex spiral coordinates (q, r) for concentric rings */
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
        app_slot_t *s = &g_slots[i];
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

        if (!(g_zoom_busy && i == g_active_slot)) {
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

/* MCU-optimized circular curved list: skips off-screen rows, avoids layer opa
 * compositing, quantizes width to 4px steps, and only updates changed borders. */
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
            w = (w + 2) & ~3; /* quantize to 4px to reduce re-layout churn */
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
    if (!g_list_view || !g_cloud) return;
    if (g_honeycomb_mode) {
        lv_obj_add_flag(g_list_view, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(g_cloud, LV_OBJ_FLAG_HIDDEN);
        if (g_focus_pill) lv_obj_remove_flag(g_focus_pill, LV_OBJ_FLAG_HIDDEN);
        update_honeycomb_layout();
    } else {
        lv_obj_add_flag(g_cloud, LV_OBJ_FLAG_HIDDEN);
        if (g_focus_pill) lv_obj_add_flag(g_focus_pill, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(g_list_view, LV_OBJ_FLAG_HIDDEN);
        g_focused_row_idx = -1;
        lv_obj_update_layout(g_list_view);
        update_list_curvature();
    }
}

void tapp_launcher_set_honeycomb_mode(bool enable) {
    g_honeycomb_mode = enable;
    uint8_t mv = g_honeycomb_mode ? 1 : 0;
    tal_kv_set("tb_sys_view", &mv, 1);
    apply_view_mode();
}

bool tapp_launcher_get_honeycomb_mode(void) {
    return g_honeycomb_mode;
}

static void on_lock_hidden(lv_anim_t *a) {
    lv_obj_t *o = (lv_obj_t *)a->var;
    if (o) {
        lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_y(o, 0);
        lv_obj_set_style_opa(o, LV_OPA_COVER, 0);
    }
}

static void anim_lock(int32_t from, int32_t to, uint32_t ms, lv_anim_completed_cb_t cb) {
    lv_anim_delete(g_lock, NULL);
    lv_anim_t a;
    lv_anim_init(&a); lv_anim_set_var(&a, g_lock);
    lv_anim_set_values(&a, from, to);
    lv_anim_set_duration(&a, ms);
    lv_anim_set_exec_cb(&a, (lv_anim_exec_xcb_t)lv_obj_set_y);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    if (cb) lv_anim_set_completed_cb(&a, cb);
    lv_anim_start(&a);
}

static void hide_pet_switch_btn(void) {
    if (g_pet_switch_hide_tmr) {
        lv_timer_delete(g_pet_switch_hide_tmr);
        g_pet_switch_hide_tmr = NULL;
    }
    if (g_pet_switch_btn) {
        lv_obj_add_flag(g_pet_switch_btn, LV_OBJ_FLAG_HIDDEN);
    }
}

static void pet_switch_hide_cb(lv_timer_t *t) {
    (void)t;
    hide_pet_switch_btn();
}

static void reveal_pet_switch_btn(void) {
    if (!g_pet_switch_btn) return;
    lv_obj_remove_flag(g_pet_switch_btn, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(g_pet_switch_btn);
    if (g_pet_switch_hide_tmr) {
        lv_timer_reset(g_pet_switch_hide_tmr);
    } else {
        g_pet_switch_hide_tmr = lv_timer_create(pet_switch_hide_cb, 3500, NULL);
    }
}

static void on_pet_switch_btn_click(lv_event_t *e) {
    (void)e;
    hide_pet_switch_btn();
    tapp_launcher_set_standby_mode(TAPP_STANDBY_CLOCK);
}

static void update_standby_dots(void) {
    bool is_pet = (g_active_standby_page == TAPP_STANDBY_PET);
    if (g_lock_dots) {
        if (is_pet) lv_obj_add_flag(g_lock_dots, LV_OBJ_FLAG_HIDDEN);
        else        lv_obj_remove_flag(g_lock_dots, LV_OBJ_FLAG_HIDDEN);
    }
    if (!is_pet) {
        hide_pet_switch_btn();
    }
    if (g_lock_dot0) {
        bool a0 = !is_pet;
        lv_obj_set_style_bg_color(g_lock_dot0, lv_color_hex(a0 ? 0x38BDF8 : 0x334155), 0);
        lv_obj_set_size(g_lock_dot0, a0 ? 14 : 6, 6);
    }
    if (g_lock_dot1) {
        bool a1 = is_pet;
        lv_obj_set_style_bg_color(g_lock_dot1, lv_color_hex(a1 ? 0x38BDF8 : 0x334155), 0);
        lv_obj_set_size(g_lock_dot1, a1 ? 14 : 6, 6);
    }
}

static void anim_page_x(lv_obj_t *obj, int32_t to_x, uint32_t ms) {
    if (!obj) return;
    lv_anim_delete(obj, (lv_anim_exec_xcb_t)lv_obj_set_x);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, obj);
    lv_anim_set_values(&a, lv_obj_get_x(obj), to_x);
    lv_anim_set_duration(&a, ms);
    lv_anim_set_exec_cb(&a, (lv_anim_exec_xcb_t)lv_obj_set_x);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_start(&a);
}

static void show_standby_page(uint8_t page, bool animate) {
    g_active_standby_page = (page == TAPP_STANDBY_PET) ? TAPP_STANDBY_PET : TAPP_STANDBY_CLOCK;
    int32_t clk_x = (g_active_standby_page == TAPP_STANDBY_CLOCK) ? 0 : -WATCH_SIZE;
    int32_t pet_x = (g_active_standby_page == TAPP_STANDBY_CLOCK) ? WATCH_SIZE : 0;
    if (animate) {
        anim_page_x(g_lock_clock_page, clk_x, 220);
        anim_page_x(g_lock_pet_page, pet_x, 220);
    } else {
        if (g_lock_clock_page) {
            lv_anim_delete(g_lock_clock_page, (lv_anim_exec_xcb_t)lv_obj_set_x);
            lv_obj_set_x(g_lock_clock_page, clk_x);
        }
        if (g_lock_pet_page) {
            lv_anim_delete(g_lock_pet_page, (lv_anim_exec_xcb_t)lv_obj_set_x);
            lv_obj_set_x(g_lock_pet_page, pet_x);
        }
    }
    update_standby_dots();
    tapp_pet_set_visible(tapp_launcher_is_pet_visible());
}

void tapp_launcher_set_standby_mode(uint8_t mode) {
    g_standby_mode = (mode == TAPP_STANDBY_PET) ? TAPP_STANDBY_PET : TAPP_STANDBY_CLOCK;
    tal_kv_set("tb_sys_standby", &g_standby_mode, 1);
    if (g_ai_restore_tmr) {
        lv_timer_delete(g_ai_restore_tmr);
        g_ai_restore_tmr = NULL;
    }
    show_standby_page(g_standby_mode, g_locked);
}

uint8_t tapp_launcher_get_standby_mode(void) {
    return g_standby_mode;
}

bool tapp_launcher_is_pet_visible(void) {
    return g_locked && g_scr && (lv_screen_active() == g_scr) &&
           (g_active_standby_page == TAPP_STANDBY_PET);
}

static void ai_restore_standby_cb(lv_timer_t *t) {
    (void)t;
    if (g_ai_restore_tmr) {
        lv_timer_delete(g_ai_restore_tmr);
        g_ai_restore_tmr = NULL;
    }
    if (g_locked && !tapp_ai_is_busy() && g_active_standby_page != g_standby_mode) {
        show_standby_page(g_standby_mode, true);
    }
}

void tapp_launcher_on_ai_conv_active(bool active) {
    if (!g_scr) return;
    if (g_ai_restore_tmr) {
        lv_timer_delete(g_ai_restore_tmr);
        g_ai_restore_tmr = NULL;
    }
    if (active) {
        if (g_locked && lv_screen_active() == g_scr && g_active_standby_page != TAPP_STANDBY_PET) {
            show_standby_page(TAPP_STANDBY_PET, true);
        }
    } else {
        if (g_locked && g_active_standby_page != g_standby_mode) {
            g_ai_restore_tmr = lv_timer_create(ai_restore_standby_cb, 3000, NULL);
        }
    }
}

void tapp_launcher_lock(bool anim) {
    g_locked = true; g_drag = false; g_drag_axis = 0;
    lv_anim_delete(g_lock, NULL);
    lv_obj_remove_flag(g_lock, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(g_lock);
    lv_obj_set_style_opa(g_lock, LV_OPA_COVER, 0);
    if (anim) { lv_obj_set_y(g_lock, -WATCH_SIZE); anim_lock(-WATCH_SIZE, 0, 240, NULL); }
    else      { lv_obj_set_y(g_lock, 0); }
    show_standby_page(g_standby_mode, false);
}

void tapp_launcher_unlock(bool anim) {
    g_locked = false; g_drag = false; g_drag_axis = 0;
    hide_pet_switch_btn();
    tapp_pet_set_visible(false);
    if (anim) anim_lock(lv_obj_get_y(g_lock), -WATCH_SIZE, 220, on_lock_hidden);
    else {
        lv_anim_delete(g_lock, NULL);
        lv_obj_add_flag(g_lock, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_y(g_lock, 0);
        lv_obj_set_style_opa(g_lock, LV_OPA_COVER, 0);
    }
    if (!g_honeycomb_mode) {
        lv_obj_update_layout(g_list_view);
        update_list_curvature();
    }
}

bool tapp_launcher_is_locked(void) { return g_locked; }

/* ---- Slot Launch & Zoom Transition ---- */
static void launch_slot_now(int slot_idx) {
    if (slot_idx < 0 || slot_idx >= g_slot_count) return;
    app_slot_t *s = &g_slots[slot_idx];
    if (s->kind == SLOT_LOCK) {
        tapp_launcher_lock(true);
    } else if (s->kind == SLOT_SETTINGS) {
        tapp_sys_settings_open();
    } else if (s->kind == SLOT_STORE) {
        tapp_sys_store_open();
    } else if (s->kind == SLOT_FILES) {
        tapp_sys_files_open();
    } else if (s->kind == SLOT_GALLERY) {
        tapp_sys_gallery_open(NULL);
    } else if (s->kind == SLOT_APP) {
        const tapp_builtin_app_t *app = tapp_store_get_app(s->app_idx);
        if (app) {
            char err[128] = {0};
            if (!tapp_runtime_launch(app, err, sizeof(err))) {
                if (s->btn) lv_obj_remove_flag(s->btn, LV_OBJ_FLAG_HIDDEN);
                g_active_slot = -1;
                tapp_launcher_show(err);
            }
        }
    }
}

static void zoom_set_progress(void *var, int32_t p) {
    (void)var;
    if (!g_zoom || g_active_slot < 0 || g_active_slot >= g_slot_count) return;
    int32_t dia  = g_slots[g_active_slot].cur_dia > 0 ? g_slots[g_active_slot].cur_dia : ICON_MAX_DIA;
    int32_t half = dia / 2;
    int32_t sx   = g_slots[g_active_slot].cur_cx - half;
    int32_t sy   = g_slots[g_active_slot].cur_cy - half;
    int32_t x    = sx + ((0 - sx) * p) / 1000;
    int32_t y    = sy + ((0 - sy) * p) / 1000;
    int32_t sz   = dia + ((WATCH_SIZE - dia) * p) / 1000;
    lv_obj_set_pos(g_zoom, x, y);
    lv_obj_set_size(g_zoom, sz, sz);
}

static void on_zoom_open_done(lv_anim_t *a) {
    (void)a;
    g_zoom_busy = false;
    if (g_zoom) lv_obj_add_flag(g_zoom, LV_OBJ_FLAG_HIDDEN);
    launch_slot_now(g_active_slot);
}

static void on_zoom_close_done(lv_anim_t *a) {
    (void)a;
    g_zoom_busy = false;
    if (g_zoom) lv_obj_add_flag(g_zoom, LV_OBJ_FLAG_HIDDEN);
    if (g_active_slot >= 0 && g_active_slot < g_slot_count && g_slots[g_active_slot].btn) {
        lv_obj_remove_flag(g_slots[g_active_slot].btn, LV_OBJ_FLAG_HIDDEN);
    }
    g_active_slot = -1;
}

static void start_zoom_open(int slot_idx) {
    if (g_zoom_busy || slot_idx < 0 || slot_idx >= g_slot_count) return;
    g_active_slot = slot_idx;
    g_zoom_busy = true;
    app_slot_t *s = &g_slots[slot_idx];

    if (s->btn) lv_obj_add_flag(s->btn, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_style_bg_color(g_zoom, lv_color_hex(s->color), 0);
    lv_obj_remove_flag(g_zoom, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(g_zoom);
    zoom_set_progress(g_zoom, 0);

    lv_anim_delete(g_zoom, NULL);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, g_zoom);
    lv_anim_set_values(&a, 0, 1000);
    lv_anim_set_duration(&a, ZOOM_OPEN_MS);
    lv_anim_set_exec_cb(&a, zoom_set_progress);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_set_completed_cb(&a, on_zoom_open_done);
    lv_anim_start(&a);
}

static void start_zoom_close(void) {
    if (g_active_slot < 0 || g_active_slot >= g_slot_count || !g_zoom) return;
    g_zoom_busy = true;
    app_slot_t *s = &g_slots[g_active_slot];

    if (s->btn) lv_obj_add_flag(s->btn, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_style_bg_color(g_zoom, lv_color_hex(s->color), 0);
    lv_obj_remove_flag(g_zoom, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(g_zoom);
    zoom_set_progress(g_zoom, 1000);

    lv_anim_delete(g_zoom, NULL);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, g_zoom);
    lv_anim_set_values(&a, 1000, 0);
    lv_anim_set_duration(&a, ZOOM_CLOSE_MS);
    lv_anim_set_exec_cb(&a, zoom_set_progress);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_set_completed_cb(&a, on_zoom_close_done);
    lv_anim_start(&a);
}

static void on_cloud_pan_cb(lv_event_t *e) {
    lv_event_code_t c = lv_event_get_code(e);
    lv_indev_t *in = lv_indev_active();
    if (!in) return;
    lv_point_t pt;
    lv_indev_get_point(in, &pt);

    if (c == LV_EVENT_PRESSED) {
        g_panning = true;
        g_pan_moved = false;
        g_pan_px0 = pt.x;
        g_pan_py0 = pt.y;
        g_pan_x0 = g_pan_x;
        g_pan_y0 = g_pan_y;
    } else if (c == LV_EVENT_PRESSING && g_panning) {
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
    } else if (c == LV_EVENT_RELEASED) {
        g_panning = false;
    }
}

static void lock_touch_cb(lv_event_t *e) {
    lv_event_code_t c = lv_event_get_code(e);
    lv_indev_t *in = lv_indev_active();
    if (!in) return;
    lv_point_t pt;
    lv_indev_get_point(in, &pt);
    if (c == LV_EVENT_PRESSED) {
        lv_anim_delete(g_lock, NULL);
        if (g_lock_clock_page) lv_anim_delete(g_lock_clock_page, (lv_anim_exec_xcb_t)lv_obj_set_x);
        if (g_lock_pet_page) lv_anim_delete(g_lock_pet_page, (lv_anim_exec_xcb_t)lv_obj_set_x);
        g_drag = true;
        g_drag_axis = 0;
        g_drag_x0 = pt.x;
        g_drag_y0 = pt.y;
        g_drag_last_dx = 0;
    } else if (c == LV_EVENT_PRESSING && g_drag) {
        int32_t dx = pt.x - g_drag_x0;
        int32_t dy = pt.y - g_drag_y0;
        if (g_drag_axis == 0) {
            int32_t adx = dx < 0 ? -dx : dx;
            int32_t ady = dy < 0 ? -dy : dy;
            if (adx > 14 || ady > 14) {
                if (adx > ady) {
                    g_drag_axis = 2;
                    tapp_pet_set_visible(true);
                } else {
                    g_drag_axis = 1;
                }
            }
        }
        if (g_drag_axis == 1) {
            if (dy > 0) dy = 0;
            lv_obj_set_y(g_lock, dy);
            int32_t opa = 255 + (dy * 150) / WATCH_SIZE;
            if (opa < 90) opa = 90;
            if (opa > 255) opa = 255;
            lv_obj_set_style_opa(g_lock, (lv_opa_t)opa, 0);
        } else if (g_drag_axis == 2) {
            int32_t base_clk = (g_active_standby_page == TAPP_STANDBY_CLOCK) ? 0 : -WATCH_SIZE;
            if (g_active_standby_page == TAPP_STANDBY_CLOCK && dx > 48) dx = 48;
            if (g_active_standby_page == TAPP_STANDBY_PET && dx < -48) dx = -48;
            g_drag_last_dx = dx;
            if (g_lock_clock_page) lv_obj_set_x(g_lock_clock_page, base_clk + dx);
            if (g_lock_pet_page)   lv_obj_set_x(g_lock_pet_page, base_clk + WATCH_SIZE + dx);
        }
    } else if (c == LV_EVENT_RELEASED && g_drag) {
        uint8_t axis = g_drag_axis;
        g_drag = false;
        g_drag_axis = 0;
        if (axis == 1) {
            int32_t dy = lv_obj_get_y(g_lock);
            if (dy <= UNLOCK_THRESHOLD) {
                tapp_launcher_unlock(true);
            } else {
                lv_obj_set_style_opa(g_lock, LV_OPA_COVER, 0);
                anim_lock(dy, 0, 180, NULL);
            }
        } else if (axis == 2) {
            if (g_active_standby_page == TAPP_STANDBY_CLOCK && g_drag_last_dx <= -72) {
                g_standby_mode = TAPP_STANDBY_PET;
                tal_kv_set("tb_sys_standby", &g_standby_mode, 1);
                show_standby_page(TAPP_STANDBY_PET, true);
            } else if (g_active_standby_page == TAPP_STANDBY_PET && g_drag_last_dx >= 72) {
                g_standby_mode = TAPP_STANDBY_CLOCK;
                tal_kv_set("tb_sys_standby", &g_standby_mode, 1);
                show_standby_page(TAPP_STANDBY_CLOCK, true);
            } else {
                show_standby_page(g_active_standby_page, true);
            }
        } else {
            if (g_active_standby_page == TAPP_STANDBY_PET) {
                tapp_pet_on_tap(pt.x, pt.y);
                reveal_pet_switch_btn();
            }
        }
    }
}

static void update_battery_widgets(void) {
    tapp_power_info_t pi;
    tapp_power_get_info(&pi);

    const char *ic_sym = LV_SYMBOL_BATTERY_FULL;
    if (pi.chg_state == TAPP_CHG_CHARGING) {
        ic_sym = LV_SYMBOL_CHARGE;
    } else if (pi.percent >= 85) {
        ic_sym = LV_SYMBOL_BATTERY_FULL;
    } else if (pi.percent >= 60) {
        ic_sym = LV_SYMBOL_BATTERY_3;
    } else if (pi.percent >= 35) {
        ic_sym = LV_SYMBOL_BATTERY_2;
    } else if (pi.percent >= 15) {
        ic_sym = LV_SYMBOL_BATTERY_1;
    } else {
        ic_sym = LV_SYMBOL_BATTERY_EMPTY;
    }

    uint32_t hex = 0x34D399;
    if (pi.chg_state == TAPP_CHG_CHARGING || pi.chg_state == TAPP_CHG_FULL) {
        hex = 0x34D399;
    } else if (pi.percent <= 15) {
        hex = 0xF87171;
    } else if (pi.percent <= 35) {
        hex = 0xFBBF24;
    } else {
        hex = 0xE2E8F0;
    }
    lv_color_t col = lv_color_hex(hex);

    char pbuf[12];
    if (pi.valid) {
        snprintf(pbuf, sizeof(pbuf), "%u%%", (unsigned)pi.percent);
    } else {
        snprintf(pbuf, sizeof(pbuf), "--%%");
    }

    if (g_hdr_bat_ic) {
        lv_label_set_text(g_hdr_bat_ic, ic_sym);
        lv_obj_set_style_text_color(g_hdr_bat_ic, col, 0);
    }
    if (g_hdr_bat_pct) {
        lv_label_set_text(g_hdr_bat_pct, pbuf);
        lv_obj_set_style_text_color(g_hdr_bat_pct, col, 0);
    }
    if (g_lock_bat_ic) {
        lv_label_set_text(g_lock_bat_ic, ic_sym);
        lv_obj_set_style_text_color(g_lock_bat_ic, col, 0);
    }
    if (g_lock_bat_pct) {
        lv_label_set_text(g_lock_bat_pct, pbuf);
        lv_obj_set_style_text_color(g_lock_bat_pct, col, 0);
    }
}

static void clock_cb(lv_timer_t *t) {
    (void)t;
    tapp_power_tick_lv();
    if (tapp_power_is_screen_off()) {
        return;
    }
    update_battery_widgets();

    bool wifi_up = false;
#if defined(ENABLE_WIFI) && (ENABLE_WIFI == 1)
    netmgr_status_e wst = NETMGR_LINK_DOWN;
    netmgr_conn_get(NETCONN_WIFI, NETCONN_CMD_STATUS, &wst);
    wifi_up = (wst == NETMGR_LINK_UP || wst == NETMGR_LINK_UP_SWITH);
    if (!tapp_time_is_synced() && wifi_up) {
        static uint32_t ntp_retry_cnt = 0;
        if ((ntp_retry_cnt++ % 5u) == 0u) {
            tapp_time_try_sync_async();
        }
    }
#endif
    lv_color_t wcol = lv_color_hex(wifi_up ? 0x38BDF8 : 0x475569);
    if (g_hdr_wifi) lv_obj_set_style_text_color(g_hdr_wifi, wcol, 0);
    if (g_lock_wifi_ic) lv_obj_set_style_text_color(g_lock_wifi_ic, wcol, 0);
    if (g_comp_wifi_lbl) {
        lv_label_set_text(g_comp_wifi_lbl, wifi_up ? "已联网" : "未联网");
        lv_obj_set_style_text_color(g_comp_wifi_lbl,
            lv_color_hex(wifi_up ? 0x38BDF8 : 0x64748B), 0);
    }

    int32_t rm = tapp_ai_get_ready_mask();
    bool ai_ok = ((rm & (1 << 3)) != 0);
    if (g_lock_ai_dot) {
        lv_obj_set_style_bg_color(g_lock_ai_dot, lv_color_hex(ai_ok ? 0x34D399 : 0x475569), 0);
    }
    if (g_comp_ai_lbl) {
        lv_label_set_text(g_comp_ai_lbl, ai_ok ? "语音就绪" : "语音待命");
        lv_obj_set_style_text_color(g_comp_ai_lbl,
            lv_color_hex(ai_ok ? 0x34D399 : 0x94A3B8), 0);
    }

    uint32_t hr = 12, min = 0, sec = 0;
    tapp_time_get_hms(&hr, &min, &sec);
    tapp_pet_update_status(wifi_up, ai_ok, hr, min);
    char buf[16];
    snprintf(buf, sizeof(buf), "%02u:%02u", (unsigned)hr, (unsigned)min);
    if (g_time_lbl) lv_label_set_text(g_time_lbl, buf);
    if (g_hdr_time) lv_label_set_text(g_hdr_time, buf);
    snprintf(buf, sizeof(buf), ":%02u", (unsigned)sec);
    if (g_sec_lbl) lv_label_set_text(g_sec_lbl, buf);
    if (g_sec_arc) lv_arc_set_value(g_sec_arc, (int32_t)sec);

    if (g_date_lbl) {
        int yr = 0, mo = 1, dy = 1, wd = 0;
        if (tapp_time_get_date(&yr, &mo, &dy, &wd)) {
            char dbuf[48];
            if (wd < 0 || wd > 6) wd = 0;
            if (mo < 1 || mo > 12) mo = 1;
            snprintf(dbuf, sizeof(dbuf), "%d月%d日  %s", mo, dy, g_cn_wdays[wd]);
            lv_label_set_text(g_date_lbl, dbuf);
        }
    }

    if (g_auto_lock_sec > 0 && !g_locked && !tapp_runtime_is_running() && lv_screen_active() == g_scr) {
        if (lv_display_get_inactive_time(NULL) >= g_auto_lock_sec * 1000u) {
            tapp_launcher_lock(true);
        }
    }
}

static void on_app_exit(const char *msg) {
    tapp_launcher_unlock(false);
    tapp_launcher_show(msg);
}

static void on_top_pill_click(lv_event_t *e) {
    (void)e;
    tapp_launcher_lock(true);
}

static void on_banner_click(lv_event_t *e) {
    (void)e;
    if (g_banner_box) lv_obj_add_flag(g_banner_box, LV_OBJ_FLAG_HIDDEN);
}

static void on_bubble_click(lv_event_t *e) {
    if (g_pan_moved) return;
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    if (idx < 0 || idx >= g_slot_count) return;
    if (g_slots[idx].kind == SLOT_LOCK) {
        tapp_launcher_lock(true);
        return;
    }
    start_zoom_open(idx);
}

static void on_list_row_click(lv_event_t *e) {
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    if (idx < 0 || idx >= g_slot_count) return;
    g_active_slot = -1;
    launch_slot_now(idx);
}

static void add_slot(slot_kind_t kind, int app_idx, const char *label,
                     const char *desc, const char *sym, uint32_t color) {
    if (g_slot_count >= MAX_SLOTS) return;
    int idx = g_slot_count++;
    app_slot_t *s = &g_slots[idx];
    memset(s, 0, sizeof(*s));
    s->kind = kind;
    s->app_idx = app_idx;
    s->label = label;
    s->desc = desc ? desc : "小程序";
    s->sym = sym;
    s->color = color;
    hex_spiral_coord(idx, &s->hx, &s->hy);

    /* 1. Honeycomb Bubble */
    lv_obj_t *b = lv_button_create(g_cloud);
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
    lv_obj_add_event_cb(b, on_bubble_click, LV_EVENT_CLICKED, (void *)(intptr_t)idx);

    lv_obj_t *ic = lv_label_create(b);
    lv_label_set_text(ic, sym);
    lv_obj_set_style_text_font(ic, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(ic, lv_color_hex(0xFFFFFF), 0);
    lv_obj_center(ic);

    s->cur_tier = 0xFF;
    s->btn  = b;
    s->icon = ic;

    /* 2. Curved List Row */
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
    lv_obj_add_event_cb(row, on_list_row_click, LV_EVENT_CLICKED, (void *)(intptr_t)idx);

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
    lv_label_set_text(bic, sym);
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

static void get_app_style(const tapp_builtin_app_t *a, const char **out_lbl,
                          const char **out_desc, const char **out_sym, uint32_t *out_col) {
    static const struct {
        const char *id;
        const char *lbl;
        const char *desc;
        const char *sym;
        uint32_t    col;
    } k_styles[] = {
        { "com.demo.voicechat",   "语音助手",   "你好涂鸦 · AI 对话",  LV_SYMBOL_AUDIO,   0x2563EB },
        { "com.demo.game2048",    "2048",       "经典滑动数字益智",    LV_SYMBOL_SHUFFLE, 0x7C3AED },
        { "com.demo.cricket",     "电子斗蛐蛐", "局域网联机 · 单人对战", LV_SYMBOL_PLAY,   0xEA580C },
        { "com.demo.aquarium",    "趣味水族箱", "吹气冒泡 · 投喂互动", LV_SYMBOL_TINT,    0x0D9488 },
        { "com.demo.particles",   "星云粒子",   "400 粒子星轨互动",    LV_SYMBOL_CHARGE,  0x0284C7 },
        { "com.demo.woodenfish",  "功德木鱼",   "轻点或摇腕积功德",    LV_SYMBOL_BELL,    0xB45309 },
        { "com.demo.imudice",     "摇一摇骰子", "六轴体感双骰子",      LV_SYMBOL_REFRESH, 0xE11D48 },
        { "com.demo.imulevel",    "六轴水平仪", "实时倾角水准泡",      LV_SYMBOL_GPS,     0x0891B2 },
        { "com.demo.soundradar",  "声波雷达",   "麦克风实时声纹环",    LV_SYMBOL_VOLUME_MAX, 0x10B981 },
        { "com.store.breathe",    "禅意呼吸",   "4-3-5 正念呼吸引导",  LV_SYMBOL_LOOP,    0x06B6D4 },
        { "com.store.reaction",   "反应力测试", "毫秒级极速反应",      LV_SYMBOL_EYE_OPEN, 0xF59E0B },
        { "com.store.stopwatch",  "专业秒表",   "表圈高精度计次",      LV_SYMBOL_BELL,    0x6366F1 },
        { "com.demo.uidemo",      "界面路由",   "页面转场与数据存储",  LV_SYMBOL_LIST,    0xD97706 },
        { "com.demo.nettoolbox",  "网络工具箱", "HTTP · TCP · MQTT",   LV_SYMBOL_WIFI,    0x4F46E5 },
    };
    static const uint32_t k_sd_cols[6] = {
        0x2563EB, 0x9333EA, 0x059669, 0xEA580C, 0xDB2777, 0x0891B2
    };
    if (a && a->id) {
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
    *out_lbl  = (a && a->name && a->name[0]) ? a->name : "小程序";
    *out_desc = (a && a->sd_dir) ? "存储卡小程序" : "内置小程序";
    *out_sym  = (a && a->sd_dir) ? LV_SYMBOL_SD_CARD : LV_SYMBOL_FILE;
    uint32_t h = 0;
    if (a && a->id) { for (const char *p = a->id; *p; p++) h = h * 31u + (uint8_t)*p; }
    *out_col = k_sd_cols[h % 6u];
}

void tapp_launcher_refresh_cloud(void) {
    if (!g_cloud || !g_list_view) return;
    lv_obj_clean(g_cloud);
    lv_obj_clean(g_list_view);
    g_slot_count = 0;
    g_active_slot = -1;

    add_slot(SLOT_STORE,    -1, "应用商店", "发现与安装小程序", LV_SYMBOL_DOWNLOAD,  0x059669);
    add_slot(SLOT_SETTINGS, -1, "系统设置", "网络 · 音量 · 亮度", LV_SYMBOL_SETTINGS, 0x475569);
    add_slot(SLOT_FILES,    -1, "文件管理", "浏览存储卡文件",   LV_SYMBOL_DIRECTORY, 0xD97706);
    add_slot(SLOT_GALLERY,  -1, "本地相册", "浏览 PNG 图片",    LV_SYMBOL_IMAGE,     0xDB2777);

    int total = tapp_store_get_app_count();
    for (int i = 0; i < total && g_slot_count < MAX_SLOTS - 1; i++) {
        const tapp_builtin_app_t *a = tapp_store_get_app(i);
        if (!a) continue;
        const char *lbl = NULL, *desc = NULL, *sym = NULL;
        uint32_t col = 0x2563EB;
        get_app_style(a, &lbl, &desc, &sym, &col);
        add_slot(SLOT_APP, i, lbl, desc, sym, col);
    }

    add_slot(SLOT_LOCK, -1, "立即锁屏", "返回表盘待机", LV_SYMBOL_POWER, 0x334155);

    if (g_comp_apps_lbl) {
        char cbuf[24];
        snprintf(cbuf, sizeof(cbuf), "%d 应用", total);
        lv_label_set_text(g_comp_apps_lbl, cbuf);
    }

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

static lv_obj_t *make_lock_complication(lv_obj_t *parent, const char *sym,
                                        const char *init_txt, uint32_t ic_col,
                                        lv_obj_t **out_lbl) {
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
    lv_obj_set_style_text_color(ic, lv_color_hex(ic_col), 0);

    lv_obj_t *vl = lv_label_create(pill);
    lv_label_set_text(vl, init_txt);
    lv_obj_set_style_text_color(vl, lv_color_hex(0xCBD5E1), 0);

    if (out_lbl) *out_lbl = vl;
    return pill;
}

static void build_lock_watchface(void) {
    g_lock = lv_obj_create(g_scr);
    lv_obj_remove_style_all(g_lock);
    lv_obj_set_size(g_lock, WATCH_SIZE, WATCH_SIZE);
    lv_obj_set_style_radius(g_lock, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(g_lock, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(g_lock, LV_OPA_COVER, 0);
    lv_obj_set_style_clip_corner(g_lock, true, 0);
    lv_obj_remove_flag(g_lock, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(g_lock, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(g_lock, lock_touch_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(g_lock, lock_touch_cb, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(g_lock, lock_touch_cb, LV_EVENT_RELEASED, NULL);

    /* Page 0: Digital Clock Watchface */
    g_lock_clock_page = lv_obj_create(g_lock);
    lv_obj_remove_style_all(g_lock_clock_page);
    lv_obj_set_size(g_lock_clock_page, WATCH_SIZE, WATCH_SIZE);
    lv_obj_set_pos(g_lock_clock_page, 0, 0);
    lv_obj_set_style_radius(g_lock_clock_page, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(g_lock_clock_page, lv_color_hex(0x091121), 0);
    lv_obj_set_style_bg_grad_color(g_lock_clock_page, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_grad_dir(g_lock_clock_page, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_bg_opa(g_lock_clock_page, LV_OPA_COVER, 0);
    lv_obj_remove_flag(g_lock_clock_page, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(g_lock_clock_page, LV_OBJ_FLAG_SCROLLABLE);

    /* Outer 60-second glowing sweep arc */
    g_sec_arc = lv_arc_create(g_lock_clock_page);
    lv_obj_set_size(g_sec_arc, 454, 454);
    lv_obj_center(g_sec_arc);
    lv_arc_set_range(g_sec_arc, 0, 59);
    lv_arc_set_rotation(g_sec_arc, 270);
    lv_arc_set_bg_angles(g_sec_arc, 0, 360);
    lv_obj_remove_style(g_sec_arc, NULL, LV_PART_KNOB);
    lv_obj_remove_flag(g_sec_arc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_arc_width(g_sec_arc, 4, LV_PART_MAIN);
    lv_obj_set_style_arc_width(g_sec_arc, 4, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(g_sec_arc, lv_color_hex(0x111C2E), LV_PART_MAIN);
    lv_obj_set_style_arc_color(g_sec_arc, lv_color_hex(0x38BDF8), LV_PART_INDICATOR);

    /* 12 subtle radial hour tick markers around inner bezel (R = 216) */
    static const int16_t k_dx[12] = {    0,  108,  187,  216,  187,  108,    0, -108, -187, -216, -187, -108 };
    static const int16_t k_dy[12] = { -216, -187, -108,    0,  108,  187,  216,  187,  108,    0, -108, -187 };
    for (int i = 0; i < 12; i++) {
        bool major = ((i % 3) == 0);
        int32_t sz = major ? 6 : 4;
        lv_obj_t *tk = lv_obj_create(g_lock_clock_page);
        lv_obj_remove_style_all(tk);
        lv_obj_set_size(tk, sz, sz);
        lv_obj_set_pos(tk, WATCH_CENTER + k_dx[i] - sz / 2, WATCH_CENTER + k_dy[i] - sz / 2);
        lv_obj_set_style_radius(tk, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(tk, lv_color_hex(major ? 0x38BDF8 : 0x334155), 0);
        lv_obj_set_style_bg_opa(tk, major ? LV_OPA_80 : LV_OPA_60, 0);
        lv_obj_remove_flag(tk, LV_OBJ_FLAG_CLICKABLE);
    }

    /* Top minimalist status row */
    lv_obj_t *st = lv_obj_create(g_lock_clock_page);
    lv_obj_remove_style_all(st);
    lv_obj_set_size(st, 210, 24);
    lv_obj_align(st, LV_ALIGN_TOP_MID, 0, 42);
    lv_obj_set_flex_flow(st, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(st, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(st, 8, 0);
    lv_obj_remove_flag(st, LV_OBJ_FLAG_CLICKABLE);

    g_lock_wifi_ic = lv_label_create(st);
    lv_label_set_text(g_lock_wifi_ic, LV_SYMBOL_WIFI);
    lv_obj_set_style_text_font(g_lock_wifi_ic, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(g_lock_wifi_ic, lv_color_hex(0x475569), 0);

    g_lock_ai_dot = lv_obj_create(st);
    lv_obj_remove_style_all(g_lock_ai_dot);
    lv_obj_set_size(g_lock_ai_dot, 8, 8);
    lv_obj_set_style_radius(g_lock_ai_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(g_lock_ai_dot, lv_color_hex(0x475569), 0);
    lv_obj_set_style_bg_opa(g_lock_ai_dot, LV_OPA_COVER, 0);
    lv_obj_remove_flag(g_lock_ai_dot, LV_OBJ_FLAG_CLICKABLE);

    g_lock_bat_ic = lv_label_create(st);
    lv_label_set_text(g_lock_bat_ic, LV_SYMBOL_BATTERY_FULL);
    lv_obj_set_style_text_font(g_lock_bat_ic, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(g_lock_bat_ic, lv_color_hex(0x34D399), 0);

    g_lock_bat_pct = lv_label_create(st);
    lv_label_set_text(g_lock_bat_pct, "--%");
    lv_obj_set_style_text_font(g_lock_bat_pct, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_lock_bat_pct, lv_color_hex(0xE2E8F0), 0);

    /* Chinese brand eyebrow */
    lv_obj_t *br = lv_label_create(g_lock_clock_page);
    lv_label_set_text(br, "灵犀表盒");
    lv_obj_set_style_text_color(br, lv_color_hex(0x38BDF8), 0);
    lv_obj_align(br, LV_ALIGN_TOP_MID, 0, 78);

    /* Centered Hero Clock */
    lv_obj_t *clk_row = lv_obj_create(g_lock_clock_page);
    lv_obj_remove_style_all(clk_row);
    lv_obj_set_size(clk_row, 260, 62);
    lv_obj_align(clk_row, LV_ALIGN_TOP_MID, 6, 114);
    lv_obj_set_flex_flow(clk_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(clk_row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(clk_row, 6, 0);
    lv_obj_remove_flag(clk_row, LV_OBJ_FLAG_CLICKABLE);

    g_time_lbl = lv_label_create(clk_row);
    lv_label_set_text(g_time_lbl, "12:00");
    lv_obj_set_style_text_font(g_time_lbl, &lv_font_montserrat_48, 0);
    lv_obj_set_style_text_color(g_time_lbl, lv_color_hex(0xF8FAFC), 0);

    g_sec_lbl = lv_label_create(clk_row);
    lv_label_set_text(g_sec_lbl, ":00");
    lv_obj_set_style_text_font(g_sec_lbl, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(g_sec_lbl, lv_color_hex(0x38BDF8), 0);
    lv_obj_set_style_pad_bottom(g_sec_lbl, 6, 0);

    /* Pure Chinese Date */
    g_date_lbl = lv_label_create(g_lock_clock_page);
    lv_label_set_text(g_date_lbl, "连接网络同步时间");
    lv_obj_set_style_text_color(g_date_lbl, lv_color_hex(0x94A3B8), 0);
    lv_obj_align(g_date_lbl, LV_ALIGN_TOP_MID, 0, 186);

    /* 3 Watch Complication Pills */
    lv_obj_t *comp = lv_obj_create(g_lock_clock_page);
    lv_obj_remove_style_all(comp);
    lv_obj_set_size(comp, 312, 60);
    lv_obj_align(comp, LV_ALIGN_TOP_MID, 0, 238);
    lv_obj_set_flex_flow(comp, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(comp, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(comp, 10, 0);
    lv_obj_remove_flag(comp, LV_OBJ_FLAG_CLICKABLE);

    make_lock_complication(comp, LV_SYMBOL_WIFI,  "未联网",   0x38BDF8, &g_comp_wifi_lbl);
    make_lock_complication(comp, LV_SYMBOL_LIST,  "14 应用",  0xA855F7, &g_comp_apps_lbl);
    make_lock_complication(comp, LV_SYMBOL_AUDIO, "语音待命", 0x34D399, &g_comp_ai_lbl);

    /* Gently bobbing swipe-up cue */
    lv_obj_t *up_ic = lv_label_create(g_lock_clock_page);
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

    lv_obj_t *up_txt = lv_label_create(g_lock_clock_page);
    lv_label_set_text(up_txt, "上滑解锁");
    lv_obj_set_style_text_color(up_txt, lv_color_hex(0xCBD5E1), 0);
    lv_obj_align(up_txt, LV_ALIGN_BOTTOM_MID, 0, -48);

    /* Page 1: Circular Emoji Pet Standby Face */
    g_lock_pet_page = tapp_pet_create(g_lock);
    lv_obj_set_pos(g_lock_pet_page, WATCH_SIZE, 0);

    /* Bottom 2-dot page indicator (shown on Clock page; hidden in pure Pet mode) */
    g_lock_dots = lv_obj_create(g_lock);
    lv_obj_remove_style_all(g_lock_dots);
    lv_obj_set_size(g_lock_dots, 44, 12);
    lv_obj_align(g_lock_dots, LV_ALIGN_BOTTOM_MID, 0, -20);
    lv_obj_set_flex_flow(g_lock_dots, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(g_lock_dots, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(g_lock_dots, 6, 0);
    lv_obj_remove_flag(g_lock_dots, LV_OBJ_FLAG_CLICKABLE);

    g_lock_dot0 = lv_obj_create(g_lock_dots);
    lv_obj_remove_style_all(g_lock_dot0);
    lv_obj_set_size(g_lock_dot0, 14, 6);
    lv_obj_set_style_radius(g_lock_dot0, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(g_lock_dot0, lv_color_hex(0x38BDF8), 0);
    lv_obj_set_style_bg_opa(g_lock_dot0, LV_OPA_COVER, 0);
    lv_obj_remove_flag(g_lock_dot0, LV_OBJ_FLAG_CLICKABLE);

    g_lock_dot1 = lv_obj_create(g_lock_dots);
    lv_obj_remove_style_all(g_lock_dot1);
    lv_obj_set_size(g_lock_dot1, 6, 6);
    lv_obj_set_style_radius(g_lock_dot1, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(g_lock_dot1, lv_color_hex(0x334155), 0);
    lv_obj_set_style_bg_opa(g_lock_dot1, LV_OPA_COVER, 0);
    lv_obj_remove_flag(g_lock_dot1, LV_OBJ_FLAG_CLICKABLE);

    /* Tap-to-reveal bottom pill button in Pet mode (auto-hides after 3.5s) */
    g_pet_switch_btn = lv_button_create(g_lock);
    lv_obj_set_size(g_pet_switch_btn, 118, 32);
    lv_obj_align(g_pet_switch_btn, LV_ALIGN_BOTTOM_MID, 0, -18);
    lv_obj_set_style_radius(g_pet_switch_btn, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(g_pet_switch_btn, lv_color_hex(0x0F172A), 0);
    lv_obj_set_style_bg_color(g_pet_switch_btn, lv_color_hex(0x1E293B), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(g_pet_switch_btn, LV_OPA_90, 0);
    lv_obj_set_style_border_width(g_pet_switch_btn, 1, 0);
    lv_obj_set_style_border_color(g_pet_switch_btn, lv_color_hex(0x334155), 0);
    lv_obj_set_style_shadow_width(g_pet_switch_btn, 0, 0);
    lv_obj_add_event_cb(g_pet_switch_btn, on_pet_switch_btn_click, LV_EVENT_CLICKED, NULL);
    lv_obj_add_flag(g_pet_switch_btn, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *sbl = lv_label_create(g_pet_switch_btn);
    lv_label_set_text(sbl, LV_SYMBOL_LEFT " 切换表盘");
    lv_obj_set_style_text_color(sbl, lv_color_hex(0xCBD5E1), 0);
    lv_obj_center(sbl);
}

/* ---- Circular AMOLED Boot Animation (~1.85s) & Shutdown Overlay ---- */
static void boot_arc_exec_cb(void *var, int32_t v) {
    lv_arc_set_end_angle((lv_obj_t *)var, (lv_value_precise_t)v);
}

static void boot_arc_rot_cb(void *var, int32_t v) {
    lv_arc_set_rotation((lv_obj_t *)var, (uint16_t)(v % 360));
}

static void boot_opa_exec_cb(void *var, int32_t v) {
    lv_obj_set_style_opa((lv_obj_t *)var, (lv_opa_t)v, 0);
}

static void boot_text_opa_cb(void *var, int32_t v) {
    lv_obj_set_style_text_opa((lv_obj_t *)var, (lv_opa_t)v, 0);
}

static void boot_y_exec_cb(void *var, int32_t v) {
    lv_obj_set_y((lv_obj_t *)var, v);
}

static void boot_done_cb(lv_anim_t *a) {
    (void)a;
    if (g_boot_ovl) {
        lv_obj_t *old = g_boot_ovl;
        g_boot_ovl = NULL;
        lv_obj_delete_async(old);
    }
}

static void start_boot_animation(void) {
    if (!g_scr || g_boot_ovl) return;

    g_boot_ovl = lv_obj_create(g_scr);
    lv_obj_remove_style_all(g_boot_ovl);
    lv_obj_set_size(g_boot_ovl, WATCH_SIZE, WATCH_SIZE);
    lv_obj_set_pos(g_boot_ovl, 0, 0);
    lv_obj_set_style_radius(g_boot_ovl, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(g_boot_ovl, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(g_boot_ovl, LV_OPA_COVER, 0);
    lv_obj_set_style_opa(g_boot_ovl, LV_OPA_COVER, 0);
    lv_obj_add_flag(g_boot_ovl, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(g_boot_ovl, LV_OBJ_FLAG_SCROLLABLE);

    /* Outer glowing cyan energy ring */
    lv_obj_t *ring1 = lv_arc_create(g_boot_ovl);
    lv_obj_set_size(ring1, 444, 444);
    lv_obj_center(ring1);
    lv_arc_set_bg_angles(ring1, 0, 360);
    lv_arc_set_rotation(ring1, 270);
    lv_arc_set_angles(ring1, 0, 0);
    lv_obj_remove_style(ring1, NULL, LV_PART_KNOB);
    lv_obj_remove_flag(ring1, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_arc_opa(ring1, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_arc_width(ring1, 5, LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(ring1, true, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(ring1, lv_color_hex(0x38BDF8), LV_PART_INDICATOR);

    /* Inner violet accent arc */
    lv_obj_t *ring2 = lv_arc_create(g_boot_ovl);
    lv_obj_set_size(ring2, 412, 412);
    lv_obj_center(ring2);
    lv_arc_set_bg_angles(ring2, 0, 360);
    lv_arc_set_rotation(ring2, 90);
    lv_arc_set_angles(ring2, 0, 110);
    lv_obj_remove_style(ring2, NULL, LV_PART_KNOB);
    lv_obj_remove_flag(ring2, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_arc_opa(ring2, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_arc_width(ring2, 3, LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(ring2, true, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(ring2, lv_color_hex(0x818CF8), LV_PART_INDICATOR);

    /* Center glowing emblem (mini dual-eye badge) */
    lv_obj_t *badge = lv_obj_create(g_boot_ovl);
    lv_obj_remove_style_all(badge);
    lv_obj_set_size(badge, 116, 116);
    lv_obj_set_pos(badge, (WATCH_SIZE - 116) / 2, 122);
    lv_obj_set_style_radius(badge, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(badge, lv_color_hex(0x0B1528), 0);
    lv_obj_set_style_bg_opa(badge, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(badge, 2, 0);
    lv_obj_set_style_border_color(badge, lv_color_hex(0x38BDF8), 0);
    lv_obj_set_style_opa(badge, LV_OPA_TRANSP, 0);
    lv_obj_remove_flag(badge, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *el = lv_obj_create(badge);
    lv_obj_remove_style_all(el);
    lv_obj_set_size(el, 22, 32);
    lv_obj_set_pos(el, 26, 40);
    lv_obj_set_style_radius(el, 11, 0);
    lv_obj_set_style_bg_color(el, lv_color_hex(0x38BDF8), 0);
    lv_obj_set_style_bg_opa(el, LV_OPA_COVER, 0);
    lv_obj_remove_flag(el, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *er = lv_obj_create(badge);
    lv_obj_remove_style_all(er);
    lv_obj_set_size(er, 22, 32);
    lv_obj_set_pos(er, 64, 40);
    lv_obj_set_style_radius(er, 11, 0);
    lv_obj_set_style_bg_color(er, lv_color_hex(0x38BDF8), 0);
    lv_obj_set_style_bg_opa(er, LV_OPA_COVER, 0);
    lv_obj_remove_flag(er, LV_OBJ_FLAG_CLICKABLE);

    /* Brand Title */
    lv_obj_t *title = lv_label_create(g_boot_ovl);
    lv_label_set_text(title, "TappBox");
    lv_obj_set_style_text_font(title, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(0xF8FAFC), 0);
    lv_obj_set_style_text_opa(title, LV_OPA_TRANSP, 0);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 276);

    /* Chinese Subtitle */
    lv_obj_t *sub = lv_label_create(g_boot_ovl);
    lv_label_set_text(sub, "灵犀表盒 · 正在唤醒");
    lv_obj_set_style_text_color(sub, lv_color_hex(0x38BDF8), 0);
    lv_obj_set_style_text_opa(sub, LV_OPA_TRANSP, 0);
    lv_obj_align(sub, LV_ALIGN_TOP_MID, 0, 314);

    /* Anim 1: Outer ring sweep 0 -> 360 deg */
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, ring1);
    lv_anim_set_values(&a, 0, 360);
    lv_anim_set_duration(&a, 820);
    lv_anim_set_exec_cb(&a, boot_arc_exec_cb);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_start(&a);

    /* Anim 2: Inner accent arc gentle spin */
    lv_anim_init(&a);
    lv_anim_set_var(&a, ring2);
    lv_anim_set_values(&a, 90, 450);
    lv_anim_set_duration(&a, 1400);
    lv_anim_set_exec_cb(&a, boot_arc_rot_cb);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_in_out);
    lv_anim_start(&a);

    /* Anim 3: Badge fade in + gentle rise */
    lv_anim_init(&a);
    lv_anim_set_var(&a, badge);
    lv_anim_set_values(&a, 0, 255);
    lv_anim_set_delay(&a, 120);
    lv_anim_set_duration(&a, 480);
    lv_anim_set_exec_cb(&a, boot_opa_exec_cb);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_start(&a);

    lv_anim_init(&a);
    lv_anim_set_var(&a, badge);
    lv_anim_set_values(&a, 146, 118);
    lv_anim_set_delay(&a, 120);
    lv_anim_set_duration(&a, 520);
    lv_anim_set_exec_cb(&a, boot_y_exec_cb);
    lv_anim_set_path_cb(&a, lv_anim_path_overshoot);
    lv_anim_start(&a);

    /* Anim 4: Title fade in + glide up */
    lv_anim_init(&a);
    lv_anim_set_var(&a, title);
    lv_anim_set_values(&a, 0, 255);
    lv_anim_set_delay(&a, 380);
    lv_anim_set_duration(&a, 420);
    lv_anim_set_exec_cb(&a, boot_text_opa_cb);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_start(&a);

    lv_anim_init(&a);
    lv_anim_set_var(&a, title);
    lv_anim_set_values(&a, 276, 256);
    lv_anim_set_delay(&a, 380);
    lv_anim_set_duration(&a, 420);
    lv_anim_set_exec_cb(&a, boot_y_exec_cb);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_start(&a);

    /* Anim 5: Subtitle fade in */
    lv_anim_init(&a);
    lv_anim_set_var(&a, sub);
    lv_anim_set_values(&a, 0, 255);
    lv_anim_set_delay(&a, 580);
    lv_anim_set_duration(&a, 400);
    lv_anim_set_exec_cb(&a, boot_text_opa_cb);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_start(&a);

    /* Anim 6: Whole overlay fade out & delete */
    lv_anim_init(&a);
    lv_anim_set_var(&a, g_boot_ovl);
    lv_anim_set_values(&a, 255, 0);
    lv_anim_set_delay(&a, 1420);
    lv_anim_set_duration(&a, 420);
    lv_anim_set_exec_cb(&a, boot_opa_exec_cb);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_in_out);
    lv_anim_set_completed_cb(&a, boot_done_cb);
    lv_anim_start(&a);

    /* Subtle startup chime (non-blocking) */
    if (tapp_audio_is_ready()) {
        tapp_audio_play_tone(880, 90);
    }
}

void tapp_launcher_show_shutdown_ui(bool show) {
    if (!show) {
        if (g_shut_ovl) {
            lv_obj_t *old = g_shut_ovl;
            g_shut_ovl = NULL;
            lv_obj_delete_async(old);
        }
        return;
    }
    if (g_shut_ovl) return;
    lv_obj_t *parent = lv_screen_active();
    if (!parent) parent = g_scr;
    if (!parent) return;

    g_shut_ovl = lv_obj_create(parent);
    lv_obj_remove_style_all(g_shut_ovl);
    lv_obj_set_size(g_shut_ovl, WATCH_SIZE, WATCH_SIZE);
    lv_obj_set_pos(g_shut_ovl, 0, 0);
    lv_obj_set_style_radius(g_shut_ovl, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(g_shut_ovl, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(g_shut_ovl, LV_OPA_90, 0);
    lv_obj_add_flag(g_shut_ovl, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *ic = lv_label_create(g_shut_ovl);
    lv_label_set_text(ic, LV_SYMBOL_POWER);
    lv_obj_set_style_text_font(ic, &lv_font_montserrat_48, 0);
    lv_obj_set_style_text_color(ic, lv_color_hex(0xF87171), 0);
    lv_obj_align(ic, LV_ALIGN_CENTER, 0, -28);

    lv_obj_t *lbl = lv_label_create(g_shut_ovl);
    lv_label_set_text(lbl, "继续按住即将关机...");
    lv_obj_set_style_text_color(lbl, lv_color_hex(0xE2E8F0), 0);
    lv_obj_align(lbl, LV_ALIGN_CENTER, 0, 36);
}

void tapp_launcher_init(void) {
    uint8_t *val = NULL; size_t vlen = 0;
    if (tal_kv_get("tb_sys_vol", &val, &vlen) == OPRT_OK && val && vlen >= 1) {
        tapp_audio_set_volume(val[0]);
        tal_kv_free(val);
    }
    val = NULL; vlen = 0;
    if (tal_kv_get("tb_sys_autolock", &val, &vlen) == OPRT_OK && val && vlen == sizeof(uint32_t)) {
        memcpy(&g_auto_lock_sec, val, sizeof(uint32_t));
        tal_kv_free(val);
    }
    val = NULL; vlen = 0;
    if (tal_kv_get("tb_sys_view", &val, &vlen) == OPRT_OK && val && vlen >= 1) {
        g_honeycomb_mode = (val[0] != 0);
        tal_kv_free(val);
    }
    val = NULL; vlen = 0;
    if (tal_kv_get("tb_sys_standby", &val, &vlen) == OPRT_OK && val && vlen >= 1) {
        g_standby_mode = (val[0] == TAPP_STANDBY_PET) ? TAPP_STANDBY_PET : TAPP_STANDBY_CLOCK;
        tal_kv_free(val);
    }

    tapp_runtime_set_exit_cb(on_app_exit);

    g_scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(g_scr, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(g_scr, LV_OPA_COVER, 0);
    lv_obj_remove_flag(g_scr, LV_OBJ_FLAG_SCROLLABLE);

    /* Home Desktop Layer */
    g_home = lv_obj_create(g_scr);
    lv_obj_remove_style_all(g_home);
    lv_obj_set_size(g_home, WATCH_SIZE, WATCH_SIZE);
    lv_obj_set_style_bg_color(g_home, lv_color_hex(0x050914), 0);
    lv_obj_set_style_bg_grad_color(g_home, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_grad_dir(g_home, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_bg_opa(g_home, LV_OPA_COVER, 0);
    lv_obj_remove_flag(g_home, LV_OBJ_FLAG_SCROLLABLE);

    /* View 1: Curved Circular Scroll List (default) */
    g_list_view = lv_obj_create(g_home);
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

    /* View 2: 2D Pannable Circular Honeycomb Cloud */
    g_cloud = lv_obj_create(g_home);
    lv_obj_remove_style_all(g_cloud);
    lv_obj_set_size(g_cloud, WATCH_SIZE, WATCH_SIZE);
    lv_obj_set_pos(g_cloud, 0, 0);
    lv_obj_remove_flag(g_cloud, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(g_cloud, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(g_cloud, on_cloud_pan_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(g_cloud, on_cloud_pan_cb, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(g_cloud, on_cloud_pan_cb, LV_EVENT_RELEASED, NULL);

    /* Top floating status capsule (tap to lock) */
    lv_obj_t *top_pill = lv_button_create(g_home);
    lv_obj_set_size(top_pill, 188, 30);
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
    lv_obj_set_style_pad_column(top_pill, 6, 0);
    lv_obj_add_event_cb(top_pill, on_top_pill_click, LV_EVENT_CLICKED, NULL);

    g_hdr_wifi = lv_label_create(top_pill);
    lv_label_set_text(g_hdr_wifi, LV_SYMBOL_WIFI);
    lv_obj_set_style_text_font(g_hdr_wifi, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_hdr_wifi, lv_color_hex(0x475569), 0);

    g_hdr_time = lv_label_create(top_pill);
    lv_label_set_text(g_hdr_time, "12:00");
    lv_obj_set_style_text_font(g_hdr_time, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(g_hdr_time, lv_color_hex(0xF8FAFC), 0);

    g_hdr_bat_ic = lv_label_create(top_pill);
    lv_label_set_text(g_hdr_bat_ic, LV_SYMBOL_BATTERY_FULL);
    lv_obj_set_style_text_font(g_hdr_bat_ic, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_hdr_bat_ic, lv_color_hex(0x34D399), 0);

    g_hdr_bat_pct = lv_label_create(top_pill);
    lv_label_set_text(g_hdr_bat_pct, "--%");
    lv_obj_set_style_text_font(g_hdr_bat_pct, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_hdr_bat_pct, lv_color_hex(0xE2E8F0), 0);

    /* Honeycomb center focus label pill */
    g_focus_pill = lv_obj_create(g_home);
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

    /* Floating toast banner (shown only on error/trap) */
    g_banner_box = lv_button_create(g_home);
    lv_obj_set_size(g_banner_box, 280, LV_SIZE_CONTENT);
    lv_obj_align(g_banner_box, LV_ALIGN_TOP_MID, 0, 52);
    lv_obj_set_style_radius(g_banner_box, 16, 0);
    lv_obj_set_style_bg_color(g_banner_box, lv_color_hex(0x450A0A), 0);
    lv_obj_set_style_bg_opa(g_banner_box, LV_OPA_90, 0);
    lv_obj_set_style_border_width(g_banner_box, 1, 0);
    lv_obj_set_style_border_color(g_banner_box, lv_color_hex(0xEF4444), 0);
    lv_obj_set_style_shadow_width(g_banner_box, 0, 0);
    lv_obj_set_style_pad_hor(g_banner_box, 12, 0);
    lv_obj_set_style_pad_ver(g_banner_box, 6, 0);
    lv_obj_add_event_cb(g_banner_box, on_banner_click, LV_EVENT_CLICKED, NULL);
    lv_obj_add_flag(g_banner_box, LV_OBJ_FLAG_HIDDEN);

    g_banner_lbl = lv_label_create(g_banner_box);
    lv_label_set_text(g_banner_lbl, "");
    lv_obj_set_style_text_color(g_banner_lbl, lv_color_hex(0xFCA5A5), 0);
    lv_obj_set_style_text_align(g_banner_lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(g_banner_lbl, 256);
    lv_label_set_long_mode(g_banner_lbl, LV_LABEL_LONG_WRAP);
    lv_obj_center(g_banner_lbl);

    /* iOS Zoom Transition Overlay */
    g_zoom = lv_obj_create(g_scr);
    lv_obj_remove_style_all(g_zoom);
    lv_obj_set_style_radius(g_zoom, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(g_zoom, LV_OPA_COVER, 0);
    lv_obj_remove_flag(g_zoom, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(g_zoom, LV_OBJ_FLAG_HIDDEN);

    build_lock_watchface();
    tapp_launcher_refresh_cloud();

    clock_cb(NULL);
    g_clk_tmr = lv_timer_create(clock_cb, 1000, NULL);
    lv_screen_load(g_scr);
    tapp_launcher_lock(false);
    start_boot_animation();
}

void tapp_launcher_show(const char *msg) {
    if (!g_scr) return;
    if (msg && msg[0]) {
        lv_label_set_text(g_banner_lbl, msg);
        lv_obj_remove_flag(g_banner_box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(g_banner_box);
    } else if (g_banner_box) {
        lv_obj_add_flag(g_banner_box, LV_OBJ_FLAG_HIDDEN);
    }
    bool switching = (lv_screen_active() != g_scr);
    lv_screen_load(g_scr);
    tapp_pet_set_visible(tapp_launcher_is_pet_visible());
    if (switching && !g_locked && g_honeycomb_mode && g_active_slot >= 0) {
        start_zoom_close();
    } else if (g_active_slot >= 0 && g_active_slot < g_slot_count && g_slots[g_active_slot].btn) {
        lv_obj_remove_flag(g_slots[g_active_slot].btn, LV_OBJ_FLAG_HIDDEN);
        g_active_slot = -1;
    }
    if (!g_honeycomb_mode && g_list_view) {
        lv_obj_update_layout(g_list_view);
        update_list_curvature();
    }
}

void tapp_launcher_on_home_key(bool long_press) {
    if (!g_scr) return;
    if (tapp_power_is_screen_off()) {
        tapp_power_wake();
        return;
    }
    if (long_press) {
        if (tapp_runtime_is_running()) tapp_runtime_request_exit(NULL);
        if (tapp_sys_settings_is_open()) tapp_sys_settings_close();
        if (tapp_sys_store_is_open()) tapp_sys_store_close();
        if (tapp_sys_files_is_open()) tapp_sys_files_close();
        if (tapp_sys_gallery_is_open()) tapp_sys_gallery_close();
        tapp_launcher_show(NULL);
        tapp_launcher_lock(true);
        return;
    }
    if (tapp_runtime_is_running()) {
        tapp_runtime_request_exit(NULL);
    } else if (tapp_sys_gallery_is_open()) {
        tapp_sys_gallery_close();
    } else if (tapp_sys_files_is_open()) {
        tapp_sys_files_close();
    } else if (tapp_sys_settings_is_open()) {
        tapp_sys_settings_close();
    } else if (tapp_sys_store_is_open()) {
        tapp_sys_store_close();
    } else if (g_locked) {
        tapp_launcher_unlock(true);
    } else if (g_honeycomb_mode && (g_pan_x > 6.0f || g_pan_x < -6.0f || g_pan_y > 6.0f || g_pan_y < -6.0f)) {
        g_pan_x = 0.0f;
        g_pan_y = 0.0f;
        update_honeycomb_layout();
    } else {
        tapp_launcher_lock(true);
    }
}

void tapp_launcher_go_home(void) {
    if (!g_scr) return;
    if (tapp_runtime_is_running()) tapp_runtime_request_exit(NULL);
    if (tapp_sys_gallery_is_open()) tapp_sys_gallery_close();
    if (tapp_sys_files_is_open()) tapp_sys_files_close();
    if (tapp_sys_settings_is_open()) tapp_sys_settings_close();
    if (tapp_sys_store_is_open()) tapp_sys_store_close();
    if (g_locked) tapp_launcher_unlock(false);
    tapp_launcher_show(NULL);
}

bool tapp_launcher_launch_app_by_id(const char *app_id, char *err_buf, size_t err_sz) {
    if (!app_id || !app_id[0]) {
        if (err_buf && err_sz) snprintf(err_buf, err_sz, "应用 ID 为空");
        return false;
    }

    if (strcasecmp(app_id, "settings") == 0 || strstr(app_id, "设置") != NULL) {
        tapp_launcher_go_home();
        tapp_sys_settings_open();
        return true;
    }
    if (strcasecmp(app_id, "store") == 0 || strstr(app_id, "商店") != NULL) {
        tapp_launcher_go_home();
        tapp_sys_store_open();
        return true;
    }
    if (strcasecmp(app_id, "files") == 0 || strstr(app_id, "文件") != NULL) {
        tapp_launcher_go_home();
        tapp_sys_files_open();
        return true;
    }
    if (strcasecmp(app_id, "gallery") == 0 || strstr(app_id, "相册") != NULL || strstr(app_id, "图库") != NULL) {
        tapp_launcher_go_home();
        tapp_sys_gallery_open(NULL);
        return true;
    }

    int count = tapp_store_get_app_count();
    const tapp_builtin_app_t *found = NULL;
    for (int i = 0; i < count; i++) {
        const tapp_builtin_app_t *a = tapp_store_get_app(i);
        if (!a) continue;
        const char *cn_lbl = NULL, *cn_desc = NULL, *cn_sym = NULL;
        uint32_t cn_col = 0;
        get_app_style(a, &cn_lbl, &cn_desc, &cn_sym, &cn_col);
        if ((a->id && strcasecmp(a->id, app_id) == 0) ||
            (a->name && strstr(a->name, app_id) != NULL) ||
            (cn_lbl && strstr(cn_lbl, app_id) != NULL)) {
            found = a;
            break;
        }
    }
    if (!found) {
        if (err_buf && err_sz) snprintf(err_buf, err_sz, "未找到应用: %s", app_id);
        return false;
    }
    if (tapp_runtime_is_running()) tapp_runtime_request_exit(NULL);
    if (tapp_sys_gallery_is_open()) tapp_sys_gallery_close();
    if (tapp_sys_files_is_open()) tapp_sys_files_close();
    if (tapp_sys_settings_is_open()) tapp_sys_settings_close();
    if (tapp_sys_store_is_open()) tapp_sys_store_close();
    if (g_locked) tapp_launcher_unlock(false);
    g_active_slot = -1;
    return tapp_runtime_launch(found, err_buf, err_sz);
}
