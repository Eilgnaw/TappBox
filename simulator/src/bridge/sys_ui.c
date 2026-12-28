#include "bridge.h"
#include "wasm_container.h"
#include "tapp_font.h"

#include <stdio.h>
#include <string.h>

#define MAX_UI_HANDLES 128

typedef enum {
    UI_KIND_NONE = 0,
    UI_KIND_RECT,
    UI_KIND_LABEL,
    UI_KIND_BUTTON,
    UI_KIND_ARC,
    UI_KIND_IMAGE
} ui_kind_t;

typedef struct {
    bool      used;
    ui_kind_t kind;
    int32_t   page_id;
    lv_obj_t *obj;
    lv_obj_t *sub_label; /* for buttons */
    int32_t   click_cb_id;
} ui_handle_t;

static ui_handle_t g_handles[MAX_UI_HANDLES];

void sys_ui_init(void) {
    memset(g_handles, 0, sizeof(g_handles));
}

void sys_ui_cleanup_all(void) {
    memset(g_handles, 0, sizeof(g_handles));
}

void sys_ui_cleanup_page(int32_t page_id) {
    for (int i = 1; i < MAX_UI_HANDLES; i++) {
        if (g_handles[i].used && g_handles[i].page_id == page_id) {
            memset(&g_handles[i], 0, sizeof(g_handles[i]));
        }
    }
}

static int32_t alloc_handle(ui_kind_t kind, lv_obj_t *obj, lv_obj_t *sub_label) {
    for (int i = 1; i < MAX_UI_HANDLES; i++) {
        if (!g_handles[i].used) {
            g_handles[i].used = true;
            g_handles[i].kind = kind;
            g_handles[i].page_id = sys_router_get_current_page_id();
            g_handles[i].obj = obj;
            g_handles[i].sub_label = sub_label;
            g_handles[i].click_cb_id = -1;
            return i;
        }
    }
    return -1;
}

static ui_handle_t *get_handle(int32_t id) {
    if (id <= 0 || id >= MAX_UI_HANDLES || !g_handles[id].used) {
        return NULL;
    }
    return &g_handles[id];
}

static lv_obj_t *get_parent_obj(void) {
    lv_obj_t *parent = sys_router_get_current_container();
    if (!parent) parent = wasm_container_get_app_screen();
    return parent;
}

static void on_click_lv_cb(lv_event_t *e) {
    int32_t id = (int32_t)(intptr_t)lv_event_get_user_data(e);
    ui_handle_t *h = get_handle(id);
    if (h && h->click_cb_id >= 0) {
        wasm_container_dispatch_ui_event(h->click_cb_id, 1);
    }
}

/* Native: create_rect(x, y, w, h, color) -> id */
static int32_t native_create_rect(wasm_exec_env_t env, int32_t x, int32_t y,
                                  int32_t w, int32_t h, int32_t color_hex) {
    (void)env;
    lv_obj_t *parent = get_parent_obj();
    if (!parent) return -1;

    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, w, h);
    lv_obj_set_style_bg_color(obj, lv_color_hex((uint32_t)color_hex), 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(obj, 12, 0);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE);

    return alloc_handle(UI_KIND_RECT, obj, NULL);
}

/* Native: create_label(x, y, text) -> id */
static int32_t native_create_label(wasm_exec_env_t env, int32_t x, int32_t y, const char *text) {
    (void)env;
    lv_obj_t *parent = get_parent_obj();
    if (!parent) return -1;

    lv_obj_t *lbl = lv_label_create(parent);
    lv_obj_set_pos(lbl, x, y);
    lv_label_set_text(lbl, text ? text : "");
    lv_obj_set_style_text_color(lbl, lv_color_hex(0xFFFFFF), 0);

    return alloc_handle(UI_KIND_LABEL, lbl, NULL);
}

/* Native: create_button(x, y, w, h, text) -> id */
static int32_t native_create_button(wasm_exec_env_t env, int32_t x, int32_t y,
                                    int32_t w, int32_t h, const char *text) {
    (void)env;
    lv_obj_t *parent = get_parent_obj();
    if (!parent) return -1;

    lv_obj_t *btn = lv_button_create(parent);
    lv_obj_set_pos(btn, x, y);
    lv_obj_set_size(btn, w, h);
    lv_obj_set_style_radius(btn, 18, 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(0x2563EB), 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
    lv_obj_set_style_shadow_width(btn, 0, 0);
    lv_obj_set_style_pad_all(btn, 0, 0);

    lv_obj_t *lbl = lv_label_create(btn);
    lv_label_set_text(lbl, text ? text : "");
    lv_obj_set_style_text_color(lbl, lv_color_hex(0xFFFFFF), 0);
    lv_obj_center(lbl);

    return alloc_handle(UI_KIND_BUTTON, btn, lbl);
}

/* Native: create_arc(x, y, size, min, max) -> id */
static int32_t native_create_arc(wasm_exec_env_t env, int32_t x, int32_t y,
                                 int32_t size, int32_t min_val, int32_t max_val) {
    (void)env;
    lv_obj_t *parent = get_parent_obj();
    if (!parent) return -1;

    lv_obj_t *arc = lv_arc_create(parent);
    lv_obj_set_pos(arc, x, y);
    lv_obj_set_size(arc, size, size);
    lv_arc_set_range(arc, min_val, max_val);
    lv_arc_set_value(arc, min_val);
    lv_arc_set_rotation(arc, 135);
    lv_arc_set_bg_angles(arc, 0, 270);
    lv_obj_remove_style(arc, NULL, LV_PART_KNOB);
    lv_obj_remove_flag(arc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_arc_width(arc, 12, LV_PART_MAIN);
    lv_obj_set_style_arc_width(arc, 12, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(arc, lv_color_hex(0x1E293B), LV_PART_MAIN);
    lv_obj_set_style_arc_color(arc, lv_color_hex(0x38BDF8), LV_PART_INDICATOR);

    return alloc_handle(UI_KIND_ARC, arc, NULL);
}

/* Native: create_image(x, y, rel_path) -> id */
static int32_t native_create_image(wasm_exec_env_t env, int32_t x, int32_t y, const char *rel_path) {
    (void)env;
    lv_obj_t *parent = get_parent_obj();
    if (!parent) return -1;

    char full[640];
    if (!sys_res_resolve_path(rel_path, true, full, sizeof(full))) return -1;

    char lv_src[656];
    snprintf(lv_src, sizeof(lv_src), "S:%s", full);

    lv_obj_t *img = lv_image_create(parent);
    lv_obj_set_pos(img, x, y);
    lv_image_set_src(img, lv_src);

    return alloc_handle(UI_KIND_IMAGE, img, NULL);
}

/* Native: set_image(id, rel_path) */
static void native_set_image(wasm_exec_env_t env, int32_t id, const char *rel_path) {
    (void)env;
    ui_handle_t *h = get_handle(id);
    if (!h || h->kind != UI_KIND_IMAGE || !h->obj) return;

    char full[640];
    if (!sys_res_resolve_path(rel_path, true, full, sizeof(full))) return;

    char lv_src[656];
    snprintf(lv_src, sizeof(lv_src), "S:%s", full);
    lv_image_set_src(h->obj, lv_src);
}

/* Native: set_text(id, text) */
static void native_set_text(wasm_exec_env_t env, int32_t id, const char *text) {
    (void)env;
    ui_handle_t *h = get_handle(id);
    if (!h) return;
    if (h->kind == UI_KIND_LABEL && h->obj) {
        lv_label_set_text(h->obj, text ? text : "");
    } else if (h->kind == UI_KIND_BUTTON && h->sub_label) {
        lv_label_set_text(h->sub_label, text ? text : "");
    }
}

/* Native: set_pos(id, x, y, anim_ms) */
static void native_set_pos(wasm_exec_env_t env, int32_t id, int32_t x, int32_t y, int32_t anim_ms) {
    (void)env;
    ui_handle_t *h = get_handle(id);
    if (!h || !h->obj) return;

    if (anim_ms <= 0) {
        lv_obj_set_pos(h->obj, x, y);
    } else {
        lv_anim_t ax;
        lv_anim_init(&ax);
        lv_anim_set_var(&ax, h->obj);
        lv_anim_set_values(&ax, lv_obj_get_x(h->obj), x);
        lv_anim_set_duration(&ax, (uint32_t)anim_ms);
        lv_anim_set_exec_cb(&ax, (lv_anim_exec_xcb_t)lv_obj_set_x);
        lv_anim_set_path_cb(&ax, lv_anim_path_ease_out);
        lv_anim_start(&ax);

        lv_anim_t ay;
        lv_anim_init(&ay);
        lv_anim_set_var(&ay, h->obj);
        lv_anim_set_values(&ay, lv_obj_get_y(h->obj), y);
        lv_anim_set_duration(&ay, (uint32_t)anim_ms);
        lv_anim_set_exec_cb(&ay, (lv_anim_exec_xcb_t)lv_obj_set_y);
        lv_anim_set_path_cb(&ay, lv_anim_path_ease_out);
        lv_anim_start(&ay);
    }
}

/* Native: set_size(id, w, h) */
static void native_set_size(wasm_exec_env_t env, int32_t id, int32_t w, int32_t h) {
    (void)env;
    ui_handle_t *uh = get_handle(id);
    if (!uh || !uh->obj) return;
    lv_obj_set_size(uh->obj, w, h);
}

/* Native: set_color(id, color_hex) */
static void native_set_color(wasm_exec_env_t env, int32_t id, int32_t color_hex) {
    (void)env;
    ui_handle_t *h = get_handle(id);
    if (!h || !h->obj) return;
    lv_color_t c = lv_color_hex((uint32_t)color_hex);
    if (h->kind == UI_KIND_LABEL) {
        lv_obj_set_style_text_color(h->obj, c, 0);
    } else if (h->kind == UI_KIND_ARC) {
        lv_obj_set_style_arc_color(h->obj, c, LV_PART_INDICATOR);
    } else {
        lv_obj_set_style_bg_color(h->obj, c, 0);
    }
}

/* Native: set_value(id, value) */
static void native_set_value(wasm_exec_env_t env, int32_t id, int32_t value) {
    (void)env;
    ui_handle_t *h = get_handle(id);
    if (!h || !h->obj) return;
    if (h->kind == UI_KIND_ARC) {
        lv_arc_set_value(h->obj, value);
    }
}

/* Native: on_click(id, cb_id) */
static void native_on_click(wasm_exec_env_t env, int32_t id, int32_t cb_id) {
    (void)env;
    ui_handle_t *h = get_handle(id);
    if (!h || !h->obj) return;
    bool already_bound = (h->click_cb_id >= 0);
    h->click_cb_id = cb_id;
    lv_obj_add_flag(h->obj, LV_OBJ_FLAG_CLICKABLE);
    if (!already_bound) {
        lv_obj_add_event_cb(h->obj, on_click_lv_cb, LV_EVENT_CLICKED, (void *)(intptr_t)id);
    }
}

/* Native: set_align(id, align, x_ofs, y_ofs) */
static void native_set_align(wasm_exec_env_t env, int32_t id, int32_t align, int32_t x_ofs, int32_t y_ofs) {
    (void)env;
    ui_handle_t *h = get_handle(id);
    if (!h || !h->obj) return;
    lv_align_t la = LV_ALIGN_CENTER;
    lv_text_align_t ta = LV_TEXT_ALIGN_CENTER;
    if (align == 1)      { la = LV_ALIGN_TOP_MID;    ta = LV_TEXT_ALIGN_CENTER; }
    else if (align == 2) { la = LV_ALIGN_BOTTOM_MID; ta = LV_TEXT_ALIGN_CENTER; }
    else if (align == 3) { la = LV_ALIGN_LEFT_MID;   ta = LV_TEXT_ALIGN_LEFT; }
    else if (align == 4) { la = LV_ALIGN_RIGHT_MID;  ta = LV_TEXT_ALIGN_RIGHT; }
    lv_obj_align(h->obj, la, x_ofs, y_ofs);
    if (h->kind == UI_KIND_LABEL) {
        lv_obj_set_style_text_align(h->obj, ta, 0);
    }
}

/* Native: set_radius(id, radius) */
static void native_set_radius(wasm_exec_env_t env, int32_t id, int32_t radius) {
    (void)env;
    ui_handle_t *h = get_handle(id);
    if (!h || !h->obj) return;
    lv_obj_set_style_radius(h->obj, (radius < 0 || radius >= 999) ? LV_RADIUS_CIRCLE : radius, 0);
}

/* Native: set_border(id, width, color_hex, opa) */
static void native_set_border(wasm_exec_env_t env, int32_t id, int32_t w, int32_t col, int32_t opa) {
    (void)env;
    ui_handle_t *h = get_handle(id);
    if (!h || !h->obj) return;
    if (opa < 0) opa = 0;
    if (opa > 255) opa = 255;
    lv_obj_set_style_border_width(h->obj, w, 0);
    lv_obj_set_style_border_color(h->obj, lv_color_hex((uint32_t)col), 0);
    lv_obj_set_style_border_opa(h->obj, (lv_opa_t)opa, 0);
}

/* Native: set_font_size(id, px) */
static void native_set_font_size(wasm_exec_env_t env, int32_t id, int32_t px) {
    (void)env;
    ui_handle_t *h = get_handle(id);
    if (!h) return;
    lv_obj_t *target = (h->kind == UI_KIND_BUTTON) ? h->sub_label : h->obj;
    if (!target) return;
    const lv_font_t *f = tapp_font_cjk();
    if (px >= 40)      f = &lv_font_montserrat_48;
    else if (px >= 26) f = &lv_font_montserrat_28;
    else if (px >= 22) f = &lv_font_montserrat_24;
    else if (px >= 19) f = &lv_font_montserrat_20;
    lv_obj_set_style_text_font(target, f, 0);
}

/* Native: set_arc_style(id, width, bg_color, start_deg, sweep_deg) */
static void native_set_arc_style(wasm_exec_env_t env, int32_t id, int32_t w, int32_t bg_col,
                                 int32_t start_deg, int32_t sweep_deg) {
    (void)env;
    ui_handle_t *h = get_handle(id);
    if (!h || !h->obj || h->kind != UI_KIND_ARC) return;
    if (w > 0) {
        lv_obj_set_style_arc_width(h->obj, w, LV_PART_MAIN);
        lv_obj_set_style_arc_width(h->obj, w, LV_PART_INDICATOR);
    }
    lv_obj_set_style_arc_color(h->obj, lv_color_hex((uint32_t)bg_col), LV_PART_MAIN);
    bool rev = (sweep_deg < 0);
    int32_t sw = rev ? -sweep_deg : sweep_deg;
    if (sw > 360) sw = 360;
    if (sw < 10) sw = 10;
    lv_arc_set_mode(h->obj, rev ? LV_ARC_MODE_REVERSE : LV_ARC_MODE_NORMAL);
    lv_arc_set_rotation(h->obj, (uint16_t)((start_deg % 360 + 360) % 360));
    lv_arc_set_bg_angles(h->obj, 0, (uint16_t)sw);
}

/* Native: set_text_width(id, width, center_align) */
static void native_set_text_width(wasm_exec_env_t env, int32_t id, int32_t w, int32_t center_align) {
    (void)env;
    ui_handle_t *h = get_handle(id);
    if (!h || !h->obj || h->kind != UI_KIND_LABEL) return;
    lv_obj_set_width(h->obj, w);
    lv_label_set_long_mode(h->obj, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(h->obj, center_align ? LV_TEXT_ALIGN_CENTER : LV_TEXT_ALIGN_LEFT, 0);
}

static NativeSymbol g_sys_ui_natives[] = {
    { "create_rect",    (void *)native_create_rect,    "(iiiii)i", NULL },
    { "create_label",   (void *)native_create_label,   "(ii$)i",   NULL },
    { "create_button",  (void *)native_create_button,  "(iiii$)i", NULL },
    { "create_arc",     (void *)native_create_arc,     "(iiiii)i", NULL },
    { "create_image",   (void *)native_create_image,   "(ii$)i",   NULL },
    { "set_image",      (void *)native_set_image,      "(i$)",     NULL },
    { "set_text",       (void *)native_set_text,       "(i$)",     NULL },
    { "set_pos",        (void *)native_set_pos,        "(iiii)",   NULL },
    { "set_size",       (void *)native_set_size,       "(iii)",    NULL },
    { "set_color",      (void *)native_set_color,      "(ii)",     NULL },
    { "set_value",      (void *)native_set_value,      "(ii)",     NULL },
    { "on_click",       (void *)native_on_click,       "(ii)",     NULL },
    { "set_align",      (void *)native_set_align,      "(iiii)",   NULL },
    { "set_radius",     (void *)native_set_radius,     "(ii)",     NULL },
    { "set_border",     (void *)native_set_border,     "(iiii)",   NULL },
    { "set_font_size",  (void *)native_set_font_size,  "(ii)",     NULL },
    { "set_arc_style",  (void *)native_set_arc_style,  "(iiiii)",  NULL },
    { "set_text_width", (void *)native_set_text_width, "(iii)",    NULL },
};

NativeSymbol *sys_ui_get_natives(uint32_t *count) {
    *count = (uint32_t)(sizeof(g_sys_ui_natives) / sizeof(g_sys_ui_natives[0]));
    return g_sys_ui_natives;
}
