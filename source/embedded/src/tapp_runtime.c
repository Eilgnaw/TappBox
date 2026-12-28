#include "tapp_embedded.h"
#include "tapp_font.h"
#include "wasm_export.h"
#include "tal_api.h"
#include "tal_memory.h"
#include "tal_kv.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SCREEN_W       466
#define SCREEN_H       466
#define MAX_UI_HANDLES 96
#define MAX_TIMERS     24
#define MAX_PAGES      8
#define MAX_IMG_CACHE  24
#define PAGE_ANIM_MS   240

extern unsigned lodepng_decode32(unsigned char **out, unsigned *w, unsigned *h,
                                 const unsigned char *in, size_t insize);

typedef struct {
    bool           used;
    const uint8_t *src_ptr;
    lv_draw_buf_t *draw_buf; /* non-NULL for ARGB8888 decoded via lv_lodepng */
    void          *rgb565_buf; /* non-NULL for opaque RGB565 converted buffer */
    lv_image_dsc_t dsc;
} img_cache_slot_t;

typedef struct __attribute__((packed)) {
    int16_t  x, y;
    uint16_t color;
    uint8_t  size;
    uint8_t  alpha;
} tapp_particle_t;

typedef enum {
    UI_NONE = 0, UI_RECT, UI_LABEL, UI_BUTTON, UI_ARC, UI_IMAGE
} ui_kind_t;

typedef struct {
    bool           used;
    ui_kind_t      kind;
    int32_t        page_id;
    lv_obj_t      *obj;
    lv_obj_t      *sub_lbl;
    int32_t        click_cb;
    lv_image_dsc_t img_dsc;
} ui_handle_t;

typedef struct {
    bool        used;
    bool        one_shot;
    int32_t     page_id;
    int32_t     cb_id;
    lv_timer_t *timer;
} timer_slot_t;

typedef struct {
    int32_t   page_id;
    lv_obj_t *cont;
} page_frame_t;

static struct {
    bool initialized;
    bool running;
    bool trapped;
    bool exit_pending;
    char trap_msg[160];

    const tapp_builtin_app_t *app;
    uint8_t           *wasm_copy;
    wasm_module_t      module;
    wasm_module_inst_t inst;
    wasm_exec_env_t    env;

    wasm_function_inst_t fn_launch, fn_destroy;
    wasm_function_inst_t fn_p_load, fn_p_show, fn_p_hide, fn_p_unload;
    wasm_function_inst_t fn_ui_evt, fn_tick, fn_touch;
    wasm_function_inst_t fn_net_evt, fn_tcp_evt, fn_lan_evt, fn_http_req;
    wasm_function_inst_t fn_asr_evt, fn_tts_evt, fn_ai_evt, fn_ai_tool;

    lv_obj_t   *app_scr;
    lv_obj_t   *back_pill;
    lv_obj_t   *canvas;
    uint16_t   *canvas_buf;
    int32_t     canvas_w, canvas_h;
    bool        canvas_dirty;

    lv_timer_t *tick_timer;
    lv_timer_t *touch_timer;
    uint32_t    last_tick_ms;

    int32_t     tx, ty, tpressed;
    bool        last_pressed;
    int32_t     last_tx, last_ty;
    bool        edge_tracking;
    bool        edge_triggered;
    int32_t     edge_x0, edge_y0;

    ui_handle_t      ui[MAX_UI_HANDLES];
    timer_slot_t     timers[MAX_TIMERS];
    page_frame_t     pages[MAX_PAGES];
    img_cache_slot_t img_cache[MAX_IMG_CACHE];
    int              sp;

    tapp_exit_cb_t exit_cb;
} g = {0};

static void force_destroy(void);

static void async_exit_cb(void *ud) {
    (void)ud;
    if (!g.running) return;
    char msg[160];
    snprintf(msg, sizeof(msg), "%s", g.trap_msg);
    force_destroy();
    if (g.exit_cb) g.exit_cb(msg[0] ? msg : NULL);
}

static bool call_wasm(wasm_function_inst_t fn, uint32_t argc, uint32_t *argv) {
    if (!g.running || g.trapped || !fn || !g.env) return false;
    if (!wasm_runtime_call_wasm(g.env, fn, argc, argv)) {
        const char *exc = wasm_runtime_get_exception(g.inst);
        snprintf(g.trap_msg, sizeof(g.trap_msg), "Trap: %s", exc ? exc : "unknown");
        PR_ERR("[TappBox] %s", g.trap_msg);
        g.trapped = true;
        if (!g.exit_pending) {
            g.exit_pending = true;
            lv_async_call(async_exit_cb, NULL);
        }
        return false;
    }
    return true;
}

/* ---- Router helpers ---- */
static void anim_hide_cb(lv_anim_t *a) {
    lv_obj_t *o = (lv_obj_t *)a->var;
    if (o) { lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN); lv_obj_set_x(o, 0); }
}

static void anim_del_cb(lv_anim_t *a) {
    lv_obj_t *o = (lv_obj_t *)a->var;
    if (o) lv_obj_delete(o);
}

static void slide_x(lv_obj_t *o, int32_t from, int32_t to, lv_anim_completed_cb_t cb) {
    if (!o) return;
    lv_anim_delete(o, NULL);
    lv_obj_set_x(o, from);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, o);
    lv_anim_set_values(&a, from, to);
    lv_anim_set_duration(&a, PAGE_ANIM_MS);
    lv_anim_set_exec_cb(&a, (lv_anim_exec_xcb_t)lv_obj_set_x);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    if (cb) lv_anim_set_completed_cb(&a, cb);
    lv_anim_start(&a);
}

static void cleanup_page_res(int32_t pid) {
    for (int i = 1; i < MAX_TIMERS; i++) {
        if (g.timers[i].used && g.timers[i].page_id == pid) {
            if (g.timers[i].timer) lv_timer_delete(g.timers[i].timer);
            memset(&g.timers[i], 0, sizeof(g.timers[i]));
        }
    }
    for (int i = 1; i < MAX_UI_HANDLES; i++) {
        if (g.ui[i].used && g.ui[i].page_id == pid) {
            memset(&g.ui[i], 0, sizeof(g.ui[i]));
        }
    }
}

static void router_push(int32_t pid, int32_t param) {
    if (g.sp >= MAX_PAGES) return;
    bool anim = (g.sp > 0);
    lv_obj_t *prev = NULL;
    if (g.sp > 0) {
        uint32_t a[1] = { (uint32_t)g.pages[g.sp - 1].page_id };
        call_wasm(g.fn_p_hide, 1, a);
        prev = g.pages[g.sp - 1].cont;
    }
    lv_obj_t *c = lv_obj_create(g.app_scr);
    lv_obj_remove_style_all(c);
    lv_obj_set_size(c, SCREEN_W, SCREEN_H);
    lv_obj_set_pos(c, 0, 0);
    if (anim && g.canvas == NULL) {
        lv_obj_set_style_bg_color(c, lv_color_hex(0x000000), 0);
        lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    } else {
        lv_obj_set_style_bg_opa(c, LV_OPA_TRANSP, 0);
    }
    lv_obj_remove_flag(c, LV_OBJ_FLAG_SCROLLABLE);

    g.pages[g.sp].page_id = pid;
    g.pages[g.sp].cont = c;
    g.sp++;

    uint32_t al[2] = { (uint32_t)pid, (uint32_t)param };
    call_wasm(g.fn_p_load, 2, al);
    call_wasm(g.fn_p_show, 1, al);

    if (anim) {
        if (prev) slide_x(prev, lv_obj_get_x(prev), -140, anim_hide_cb);
        lv_obj_move_foreground(c);
        slide_x(c, SCREEN_W, 0, NULL);
    }
    if (g.back_pill) lv_obj_move_foreground(g.back_pill);
}

static void router_pop(void) {
    if (g.sp <= 0) { tapp_runtime_request_exit(NULL); return; }
    page_frame_t top = g.pages[g.sp - 1];
    g.sp--;

    uint32_t a[1] = { (uint32_t)top.page_id };
    call_wasm(g.fn_p_hide, 1, a);
    call_wasm(g.fn_p_unload, 1, a);
    cleanup_page_res(top.page_id);

    if (g.sp == 0) {
        if (top.cont) { lv_anim_delete(top.cont, NULL); lv_obj_delete(top.cont); }
        tapp_runtime_request_exit(NULL);
        return;
    }
    page_frame_t *prev = &g.pages[g.sp - 1];
    if (prev->cont) {
        lv_anim_delete(prev->cont, NULL);
        lv_obj_remove_flag(prev->cont, LV_OBJ_FLAG_HIDDEN);
        slide_x(prev->cont, -140, 0, NULL);
    }
    uint32_t ap[1] = { (uint32_t)prev->page_id };
    call_wasm(g.fn_p_show, 1, ap);

    if (top.cont) {
        lv_obj_move_foreground(top.cont);
        lv_obj_remove_flag(top.cont, LV_OBJ_FLAG_CLICKABLE);
        slide_x(top.cont, lv_obj_get_x(top.cont), SCREEN_W, anim_del_cb);
    }
    if (g.back_pill) lv_obj_move_foreground(g.back_pill);
}

/* ---- sys_ui natives ---- */
static lv_obj_t *cur_parent(void) {
    return (g.sp > 0 && g.pages[g.sp - 1].cont) ? g.pages[g.sp - 1].cont : g.app_scr;
}

static int32_t alloc_ui(ui_kind_t k, lv_obj_t *o, lv_obj_t *sub) {
    for (int i = 1; i < MAX_UI_HANDLES; i++) {
        if (!g.ui[i].used) {
            g.ui[i].used = true;
            g.ui[i].kind = k;
            g.ui[i].page_id = (g.sp > 0) ? g.pages[g.sp - 1].page_id : -1;
            g.ui[i].obj = o;
            g.ui[i].sub_lbl = sub;
            g.ui[i].click_cb = -1;
            return i;
        }
    }
    return -1;
}

static void ui_click_lv_cb(lv_event_t *e) {
    int32_t id = (int32_t)(intptr_t)lv_event_get_user_data(e);
    if (id > 0 && id < MAX_UI_HANDLES && g.ui[id].used && g.ui[id].click_cb >= 0) {
        uint32_t a[2] = { (uint32_t)g.ui[id].click_cb, 1u };
        call_wasm(g.fn_ui_evt, 2, a);
    }
}

static int32_t n_ui_rect(wasm_exec_env_t e, int32_t x, int32_t y, int32_t w, int32_t h, int32_t col) {
    (void)e;
    lv_obj_t *o = lv_obj_create(cur_parent());
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y); lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_color(o, lv_color_hex((uint32_t)col), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(o, 12, 0);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return alloc_ui(UI_RECT, o, NULL);
}

static int32_t n_ui_label(wasm_exec_env_t e, int32_t x, int32_t y, const char *txt) {
    (void)e;
    lv_obj_t *o = lv_label_create(cur_parent());
    lv_obj_set_pos(o, x, y);
    lv_label_set_text(o, txt ? txt : "");
    lv_obj_set_style_text_color(o, lv_color_hex(0xFFFFFF), 0);
    return alloc_ui(UI_LABEL, o, NULL);
}

static int32_t n_ui_button(wasm_exec_env_t e, int32_t x, int32_t y, int32_t w, int32_t h, const char *txt) {
    (void)e;
    lv_obj_t *b = lv_button_create(cur_parent());
    lv_obj_set_pos(b, x, y); lv_obj_set_size(b, w, h);
    lv_obj_set_style_radius(b, 18, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x2563EB), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_pad_all(b, 0, 0);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, txt ? txt : "");
    lv_obj_set_style_text_color(l, lv_color_hex(0xFFFFFF), 0);
    lv_obj_center(l);
    return alloc_ui(UI_BUTTON, b, l);
}

static int32_t n_ui_arc(wasm_exec_env_t e, int32_t x, int32_t y, int32_t sz, int32_t mn, int32_t mx) {
    (void)e;
    lv_obj_t *a = lv_arc_create(cur_parent());
    lv_obj_set_pos(a, x, y); lv_obj_set_size(a, sz, sz);
    lv_arc_set_range(a, mn, mx); lv_arc_set_value(a, mn);
    lv_arc_set_rotation(a, 135); lv_arc_set_bg_angles(a, 0, 270);
    lv_obj_remove_style(a, NULL, LV_PART_KNOB);
    lv_obj_remove_flag(a, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_arc_width(a, 12, LV_PART_MAIN);
    lv_obj_set_style_arc_width(a, 12, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(a, lv_color_hex(0x1E293B), LV_PART_MAIN);
    lv_obj_set_style_arc_color(a, lv_color_hex(0x38BDF8), LV_PART_INDICATOR);
    return alloc_ui(UI_ARC, a, NULL);
}

static const tapp_embedded_asset_t *find_asset(const char *rel_path) {
    if (!g.app || !g.app->assets || !rel_path) return NULL;
    const char *p = rel_path;
    if (strncmp(p, "assets/", 7) == 0) p += 7;
    else if (p[0] == '/') p += 1;
    for (uint32_t i = 0; i < g.app->asset_count; i++) {
        if (strcmp(g.app->assets[i].rel_path, p) == 0) {
            return &g.app->assets[i];
        }
    }
    return NULL;
}

static uint8_t *load_sd_asset(const char *rel_path, uint32_t *out_sz) {
    if (!g.app || !g.app->sd_dir || !rel_path) return NULL;
    const char *p = rel_path;
    if (strncmp(p, "assets/", 7) == 0) p += 7;
    else if (p[0] == '/') p += 1;
    char full[192];
    snprintf(full, sizeof(full), "%s/assets/%s", g.app->sd_dir, p);
    return tapp_sdcard_read_file(full, out_sz);
}

static void img_cache_clear(void) {
    for (int i = 0; i < MAX_IMG_CACHE; i++) {
        if (g.img_cache[i].used) {
            if (g.img_cache[i].draw_buf) lv_draw_buf_destroy(g.img_cache[i].draw_buf);
            if (g.img_cache[i].rgb565_buf) tal_psram_free(g.img_cache[i].rgb565_buf);
        }
        memset(&g.img_cache[i], 0, sizeof(g.img_cache[i]));
    }
}

/* Decode PNG once into PSRAM (RGB565 if opaque, ARGB8888 if alpha) so LVGL never
 * re-decodes compressed PNGs on every frame when LV_CACHE_DEF_SIZE == 0.
 * NOTE: LVGL v9's lodepng_decode32() returns an lv_draw_buf_t* in *out! */
static const void *get_decoded_png(const tapp_embedded_asset_t *a) {
    if (!a || !a->data || a->size < 8) return NULL;
    for (int i = 0; i < MAX_IMG_CACHE; i++) {
        if (g.img_cache[i].used && g.img_cache[i].src_ptr == a->data) {
            return g.img_cache[i].draw_buf ? (const void *)g.img_cache[i].draw_buf
                                           : (const void *)&g.img_cache[i].dsc;
        }
    }
    int slot = -1;
    for (int i = 0; i < MAX_IMG_CACHE; i++) {
        if (!g.img_cache[i].used) { slot = i; break; }
    }
    if (slot < 0) return NULL;

    lv_draw_buf_t *decoded = NULL;
    unsigned w = 0, h = 0;
    if (lodepng_decode32((unsigned char **)&decoded, &w, &h, a->data, a->size) != 0 ||
        !decoded || !decoded->data || w == 0 || h == 0) {
        if (decoded) lv_draw_buf_destroy(decoded);
        return NULL;
    }

    uint8_t *rgba = decoded->data;
    uint32_t npx = (uint32_t)w * (uint32_t)h;
    bool opaque = true;
    for (uint32_t i = 0; i < npx; i++) {
        if (rgba[i * 4 + 3] != 255) { opaque = false; break; }
    }

    img_cache_slot_t *cs = &g.img_cache[slot];
    memset(cs, 0, sizeof(*cs));
    cs->used = true;
    cs->src_ptr = a->data;

    if (opaque) {
        uint16_t *rgb565 = (uint16_t *)tal_psram_malloc(npx * 2u);
        if (rgb565) {
            for (uint32_t i = 0; i < npx; i++) {
                uint8_t r  = rgba[i * 4 + 0];
                uint8_t gr = rgba[i * 4 + 1];
                uint8_t b  = rgba[i * 4 + 2];
                rgb565[i] = (uint16_t)(((uint16_t)(r & 0xF8) << 8) |
                                       ((uint16_t)(gr & 0xFC) << 3) |
                                       ((uint16_t)(b >> 3)));
            }
            lv_draw_buf_destroy(decoded);
            cs->rgb565_buf = rgb565;
            cs->dsc.header.magic  = LV_IMAGE_HEADER_MAGIC;
            cs->dsc.header.cf     = LV_COLOR_FORMAT_RGB565;
            cs->dsc.header.w      = w;
            cs->dsc.header.h      = h;
            cs->dsc.header.stride = w * 2u;
            cs->dsc.data_size     = npx * 2u;
            cs->dsc.data          = (const uint8_t *)rgb565;
            return (const void *)&cs->dsc;
        }
    }

    /* ARGB8888 in LVGL v9 little-endian is BGRA in memory; swap R <-> B in-place */
    lv_color32_t *argb = (lv_color32_t *)rgba;
    for (uint32_t i = 0; i < npx; i++) {
        uint8_t blue = argb[i].blue;
        argb[i].blue = argb[i].red;
        argb[i].red  = blue;
    }
    cs->draw_buf = decoded;
    return (const void *)cs->draw_buf;
}

static const void *get_decoded_png_path(const char *p) {
    const tapp_embedded_asset_t *a = find_asset(p);
    if (a) return get_decoded_png(a);
    uint32_t sz = 0;
    uint8_t *buf = load_sd_asset(p, &sz);
    if (!buf) return NULL;
    tapp_embedded_asset_t tmp = { p, buf, sz };
    const void *src = get_decoded_png(&tmp);
    tal_psram_free(buf);
    return src;
}

static int32_t n_ui_img(wasm_exec_env_t e, int32_t x, int32_t y, const char *p) {
    (void)e;
    lv_obj_t *img = lv_image_create(cur_parent());
    lv_obj_set_pos(img, x, y);
    lv_obj_remove_flag(img, LV_OBJ_FLAG_CLICKABLE);
    int32_t id = alloc_ui(UI_IMAGE, img, NULL);
    if (id <= 0) { lv_obj_delete(img); return -1; }
    const void *src = get_decoded_png_path(p);
    if (src) lv_image_set_src(img, src);
    return id;
}

static void n_ui_set_img(wasm_exec_env_t e, int32_t id, const char *p) {
    (void)e;
    if (id <= 0 || id >= MAX_UI_HANDLES || !g.ui[id].used || g.ui[id].kind != UI_IMAGE) return;
    const void *src = get_decoded_png_path(p);
    if (src) lv_image_set_src(g.ui[id].obj, src);
}

static void n_ui_text(wasm_exec_env_t e, int32_t id, const char *txt) {
    (void)e;
    if (id <= 0 || id >= MAX_UI_HANDLES || !g.ui[id].used) return;
    if (g.ui[id].kind == UI_LABEL) lv_label_set_text(g.ui[id].obj, txt ? txt : "");
    else if (g.ui[id].kind == UI_BUTTON && g.ui[id].sub_lbl) lv_label_set_text(g.ui[id].sub_lbl, txt ? txt : "");
}

static void n_ui_pos(wasm_exec_env_t e, int32_t id, int32_t x, int32_t y, int32_t ms) {
    (void)e;
    if (id <= 0 || id >= MAX_UI_HANDLES || !g.ui[id].used) return;
    if (ms <= 0) { lv_obj_set_pos(g.ui[id].obj, x, y); return; }
    lv_anim_t ax;
    lv_anim_init(&ax); lv_anim_set_var(&ax, g.ui[id].obj);
    lv_anim_set_values(&ax, lv_obj_get_x(g.ui[id].obj), x);
    lv_anim_set_duration(&ax, (uint32_t)ms);
    lv_anim_set_exec_cb(&ax, (lv_anim_exec_xcb_t)lv_obj_set_x);
    lv_anim_set_path_cb(&ax, lv_anim_path_ease_out);
    lv_anim_start(&ax);

    lv_anim_t ay;
    lv_anim_init(&ay); lv_anim_set_var(&ay, g.ui[id].obj);
    lv_anim_set_values(&ay, lv_obj_get_y(g.ui[id].obj), y);
    lv_anim_set_duration(&ay, (uint32_t)ms);
    lv_anim_set_exec_cb(&ay, (lv_anim_exec_xcb_t)lv_obj_set_y);
    lv_anim_set_path_cb(&ay, lv_anim_path_ease_out);
    lv_anim_start(&ay);
}

static void n_ui_size(wasm_exec_env_t e, int32_t id, int32_t w, int32_t h) {
    (void)e;
    if (id > 0 && id < MAX_UI_HANDLES && g.ui[id].used) lv_obj_set_size(g.ui[id].obj, w, h);
}

static void n_ui_color(wasm_exec_env_t e, int32_t id, int32_t col) {
    (void)e;
    if (id <= 0 || id >= MAX_UI_HANDLES || !g.ui[id].used) return;
    lv_color_t c = lv_color_hex((uint32_t)col);
    if (g.ui[id].kind == UI_LABEL) lv_obj_set_style_text_color(g.ui[id].obj, c, 0);
    else if (g.ui[id].kind == UI_ARC) lv_obj_set_style_arc_color(g.ui[id].obj, c, LV_PART_INDICATOR);
    else lv_obj_set_style_bg_color(g.ui[id].obj, c, 0);
}

static void n_ui_val(wasm_exec_env_t e, int32_t id, int32_t val) {
    (void)e;
    if (id > 0 && id < MAX_UI_HANDLES && g.ui[id].used && g.ui[id].kind == UI_ARC)
        lv_arc_set_value(g.ui[id].obj, val);
}

static void n_ui_click(wasm_exec_env_t e, int32_t id, int32_t cb) {
    (void)e;
    if (id <= 0 || id >= MAX_UI_HANDLES || !g.ui[id].used) return;
    bool bound = (g.ui[id].click_cb >= 0);
    g.ui[id].click_cb = cb;
    lv_obj_add_flag(g.ui[id].obj, LV_OBJ_FLAG_CLICKABLE);
    if (!bound) lv_obj_add_event_cb(g.ui[id].obj, ui_click_lv_cb, LV_EVENT_CLICKED, (void *)(intptr_t)id);
}

static void n_ui_align(wasm_exec_env_t e, int32_t id, int32_t align, int32_t x_ofs, int32_t y_ofs) {
    (void)e;
    if (id <= 0 || id >= MAX_UI_HANDLES || !g.ui[id].used || !g.ui[id].obj) return;
    lv_align_t la = LV_ALIGN_CENTER;
    lv_text_align_t ta = LV_TEXT_ALIGN_CENTER;
    if (align == 1)      { la = LV_ALIGN_TOP_MID;    ta = LV_TEXT_ALIGN_CENTER; }
    else if (align == 2) { la = LV_ALIGN_BOTTOM_MID; ta = LV_TEXT_ALIGN_CENTER; }
    else if (align == 3) { la = LV_ALIGN_LEFT_MID;   ta = LV_TEXT_ALIGN_LEFT; }
    else if (align == 4) { la = LV_ALIGN_RIGHT_MID;  ta = LV_TEXT_ALIGN_RIGHT; }
    lv_obj_align(g.ui[id].obj, la, x_ofs, y_ofs);
    if (g.ui[id].kind == UI_LABEL) {
        lv_obj_set_style_text_align(g.ui[id].obj, ta, 0);
    }
}

static void n_ui_radius(wasm_exec_env_t e, int32_t id, int32_t radius) {
    (void)e;
    if (id <= 0 || id >= MAX_UI_HANDLES || !g.ui[id].used || !g.ui[id].obj) return;
    lv_obj_set_style_radius(g.ui[id].obj, (radius < 0 || radius >= 999) ? LV_RADIUS_CIRCLE : radius, 0);
}

static void n_ui_border(wasm_exec_env_t e, int32_t id, int32_t w, int32_t col, int32_t opa) {
    (void)e;
    if (id <= 0 || id >= MAX_UI_HANDLES || !g.ui[id].used || !g.ui[id].obj) return;
    if (opa < 0) opa = 0;
    if (opa > 255) opa = 255;
    lv_obj_set_style_border_width(g.ui[id].obj, w, 0);
    lv_obj_set_style_border_color(g.ui[id].obj, lv_color_hex((uint32_t)col), 0);
    lv_obj_set_style_border_opa(g.ui[id].obj, (lv_opa_t)opa, 0);
}

static void n_ui_font_size(wasm_exec_env_t e, int32_t id, int32_t px) {
    (void)e;
    if (id <= 0 || id >= MAX_UI_HANDLES || !g.ui[id].used) return;
    lv_obj_t *target = (g.ui[id].kind == UI_BUTTON) ? g.ui[id].sub_lbl : g.ui[id].obj;
    if (!target) return;
    const lv_font_t *f = tapp_font_cjk();
    if (px >= 40)      f = &lv_font_montserrat_48;
    else if (px >= 26) f = &lv_font_montserrat_28;
    else if (px >= 22) f = &lv_font_montserrat_24;
    else if (px >= 19) f = &lv_font_montserrat_20;
    lv_obj_set_style_text_font(target, f, 0);
}

static void n_ui_arc_style(wasm_exec_env_t e, int32_t id, int32_t w, int32_t bg_col,
                           int32_t start_deg, int32_t sweep_deg) {
    (void)e;
    if (id <= 0 || id >= MAX_UI_HANDLES || !g.ui[id].used || g.ui[id].kind != UI_ARC) return;
    lv_obj_t *a = g.ui[id].obj;
    if (w > 0) {
        lv_obj_set_style_arc_width(a, w, LV_PART_MAIN);
        lv_obj_set_style_arc_width(a, w, LV_PART_INDICATOR);
    }
    lv_obj_set_style_arc_color(a, lv_color_hex((uint32_t)bg_col), LV_PART_MAIN);
    bool rev = (sweep_deg < 0);
    int32_t sw = rev ? -sweep_deg : sweep_deg;
    if (sw > 360) sw = 360;
    if (sw < 10) sw = 10;
    lv_arc_set_mode(a, rev ? LV_ARC_MODE_REVERSE : LV_ARC_MODE_NORMAL);
    lv_arc_set_rotation(a, (uint16_t)((start_deg % 360 + 360) % 360));
    lv_arc_set_bg_angles(a, 0, (uint16_t)sw);
}

static void n_ui_text_width(wasm_exec_env_t e, int32_t id, int32_t w, int32_t center_align) {
    (void)e;
    if (id <= 0 || id >= MAX_UI_HANDLES || !g.ui[id].used || g.ui[id].kind != UI_LABEL) return;
    lv_obj_set_width(g.ui[id].obj, w);
    lv_label_set_long_mode(g.ui[id].obj, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(g.ui[id].obj, center_align ? LV_TEXT_ALIGN_CENTER : LV_TEXT_ALIGN_LEFT, 0);
}

/* ---- sys_gfx natives (PSRAM 466x466 RGB565 canvas) ---- */
static int32_t n_gfx_init(wasm_exec_env_t e, int32_t w, int32_t h) {
    (void)e;
    if (w <= 0 || h <= 0 || w > SCREEN_W || h > SCREEN_H) return -1;
    if (g.canvas) { lv_obj_delete(g.canvas); g.canvas = NULL; }
    if (g.canvas_buf) { tal_psram_free(g.canvas_buf); g.canvas_buf = NULL; }
    size_t bytes = (size_t)w * (size_t)h * sizeof(uint16_t);
    g.canvas_buf = (uint16_t *)tal_psram_malloc(bytes);
    if (!g.canvas_buf) return -1;
    memset(g.canvas_buf, 0, bytes);
    g.canvas_w = w; g.canvas_h = h;
    g.canvas = lv_canvas_create(g.app_scr);
    lv_canvas_set_buffer(g.canvas, g.canvas_buf, w, h, LV_COLOR_FORMAT_RGB565);
    lv_obj_center(g.canvas);
    lv_obj_move_background(g.canvas);
    lv_obj_remove_flag(g.canvas, LV_OBJ_FLAG_CLICKABLE);
    return 0;
}

static void n_gfx_fade(wasm_exec_env_t e, int32_t alpha) {
    (void)e;
    if (!g.canvas || !g.canvas_buf) return;
    size_t cnt = (size_t)g.canvas_w * (size_t)g.canvas_h;
    if (alpha <= 0) {
        if (!g.canvas_dirty) return;
        memset(g.canvas_buf, 0, cnt * 2);
        g.canvas_dirty = false;
        lv_obj_invalidate(g.canvas);
        return;
    }
    if (alpha >= 255) return;
    uint32_t f = (uint32_t)alpha;
    uint16_t *p = g.canvas_buf;
    bool any = false;
    for (size_t i = 0; i < cnt; i++) {
        uint16_t px = p[i];
        if (!px) continue;
        uint32_t r = ((px >> 11) & 0x1Fu) * f >> 8;
        uint32_t gr = ((px >> 5) & 0x3Fu) * f >> 8;
        uint32_t b = (px & 0x1Fu) * f >> 8;
        uint16_t np = (uint16_t)((r << 11) | (gr << 5) | b);
        p[i] = np;
        if (np) any = true;
    }
    g.canvas_dirty = any;
    lv_obj_invalidate(g.canvas);
}

static void n_gfx_particles(wasm_exec_env_t e, void *buf, uint32_t len) {
    (void)e;
    if (!g.canvas || !g.canvas_buf || !buf) return;
    uint32_t cnt = len / (uint32_t)sizeof(tapp_particle_t);
    if (cnt == 0) return;
    g.canvas_dirty = true;
    const tapp_particle_t *pts = (const tapp_particle_t *)buf;
    for (uint32_t i = 0; i < cnt; i++) {
        int32_t cx = pts[i].x, cy = pts[i].y, rad = pts[i].size;
        if (rad < 1) rad = 1;
        if (rad > 10) rad = 10;
        uint16_t col = pts[i].color;
        int32_t r2 = rad * rad;
        int32_t y0 = cy - rad; if (y0 < 0) y0 = 0;
        int32_t y1 = cy + rad; if (y1 >= g.canvas_h) y1 = g.canvas_h - 1;
        int32_t x0 = cx - rad; if (x0 < 0) x0 = 0;
        int32_t x1 = cx + rad; if (x1 >= g.canvas_w) x1 = g.canvas_w - 1;
        for (int32_t y = y0; y <= y1; y++) {
            int32_t dy = y - cy;
            uint16_t *row = g.canvas_buf + (size_t)y * (size_t)g.canvas_w;
            for (int32_t x = x0; x <= x1; x++) {
                int32_t dx = x - cx;
                if (dx * dx + dy * dy <= r2) row[x] = col;
            }
        }
    }
    lv_obj_invalidate(g.canvas);
}

/* ---- sys_router, sys_timer, sys_sys natives ---- */
static void n_rt_push(wasm_exec_env_t e, int32_t p, int32_t pr) { (void)e; router_push(p, pr); }
static void n_rt_pop(wasm_exec_env_t e) { (void)e; router_pop(); }
static void n_rt_rep(wasm_exec_env_t e, int32_t p, int32_t pr) {
    (void)e;
    if (g.sp > 0) {
        page_frame_t t = g.pages[g.sp - 1]; g.sp--;
        cleanup_page_res(t.page_id);
        if (t.cont) lv_obj_delete(t.cont);
    }
    router_push(p, pr);
}

static void timer_cb(lv_timer_t *t) {
    int32_t id = (int32_t)(intptr_t)lv_timer_get_user_data(t);
    if (id <= 0 || id >= MAX_TIMERS || !g.timers[id].used) return;
    int32_t cb = g.timers[id].cb_id;
    if (g.timers[id].one_shot) {
        lv_timer_delete(g.timers[id].timer);
        memset(&g.timers[id], 0, sizeof(g.timers[id]));
    }
    uint32_t a[2] = { (uint32_t)cb, 2u };
    call_wasm(g.fn_ui_evt, 2, a);
}

static int32_t mk_timer(int32_t cb, int32_t ms, bool one) {
    if (ms < 10) ms = 10;
    for (int i = 1; i < MAX_TIMERS; i++) {
        if (!g.timers[i].used) {
            g.timers[i].used = true; g.timers[i].one_shot = one;
            g.timers[i].page_id = (g.sp > 0) ? g.pages[g.sp - 1].page_id : -1;
            g.timers[i].cb_id = cb;
            g.timers[i].timer = lv_timer_create(timer_cb, (uint32_t)ms, (void *)(intptr_t)i);
            return i;
        }
    }
    return -1;
}

static int32_t n_tm_to(wasm_exec_env_t e, int32_t cb, int32_t ms) { (void)e; return mk_timer(cb, ms, true); }
static int32_t n_tm_iv(wasm_exec_env_t e, int32_t cb, int32_t ms) { (void)e; return mk_timer(cb, ms, false); }
static void n_tm_clr(wasm_exec_env_t e, int32_t id) {
    (void)e;
    if (id > 0 && id < MAX_TIMERS && g.timers[id].used) {
        if (g.timers[id].timer) lv_timer_delete(g.timers[id].timer);
        memset(&g.timers[id], 0, sizeof(g.timers[id]));
    }
}

static void n_sys_exit(wasm_exec_env_t e) { (void)e; tapp_runtime_request_exit(NULL); }
static int32_t n_sys_ms(wasm_exec_env_t e) { (void)e; return (int32_t)lv_tick_get(); }
static int32_t n_sys_touch(wasm_exec_env_t e, void *xy, uint32_t len) {
    (void)e;
    if (xy && len >= 8) { ((int32_t *)xy)[0] = g.tx; ((int32_t *)xy)[1] = g.ty; }
    return g.tpressed;
}
static int32_t n_sys_sget(wasm_exec_env_t e, const char *k, void *out, uint32_t len) {
    (void)e;
    if (!g.app || !k || !out || len == 0) return -1;
    char fk[96];
    snprintf(fk, sizeof(fk), "tb_%s_%s", g.app->id, k);
    uint8_t *val = NULL; size_t vlen = 0;
    if (tal_kv_get(fk, &val, &vlen) != OPRT_OK || !val) return -1;
    if (vlen >= len) vlen = len - 1;
    memcpy(out, val, vlen);
    ((char *)out)[vlen] = '\0';
    tal_kv_free(val);
    return (int32_t)vlen;
}
static int32_t n_sys_sset(wasm_exec_env_t e, const char *k, const char *v) {
    (void)e;
    if (!g.app || !k || !v) return -1;
    char fk[96];
    snprintf(fk, sizeof(fk), "tb_%s_%s", g.app->id, k);
    return (tal_kv_set(fk, (const uint8_t *)v, strlen(v)) == OPRT_OK) ? 0 : -1;
}

/* ---- sys_audio (real T5AI speaker + mic) ---- */
static int32_t n_aud_tone(wasm_exec_env_t e, int32_t freq, int32_t ms) {
    (void)e; return tapp_audio_play_tone(freq, ms);
}
static int32_t n_aud_asset(wasm_exec_env_t e, const char *p) {
    (void)e;
    const tapp_embedded_asset_t *a = find_asset(p);
    if (a && a->data && a->size >= 44) return tapp_audio_play_wav_mem(a->data, a->size);
    uint32_t sz = 0;
    uint8_t *buf = load_sd_asset(p, &sz);
    if (!buf) return -1;
    int32_t rc = (sz >= 44) ? tapp_audio_play_wav_mem(buf, sz) : -1;
    tal_psram_free(buf);
    return rc;
}
static void    n_aud_vol(wasm_exec_env_t e, int32_t v)  { (void)e; tapp_audio_set_volume(v); }
static void    n_aud_stop(wasm_exec_env_t e)            { (void)e; tapp_audio_stop(); }
static int32_t n_mic_start(wasm_exec_env_t e)           { (void)e; return tapp_audio_mic_start(); }
static void    n_mic_stop(wasm_exec_env_t e)            { (void)e; tapp_audio_mic_stop(); }
static int32_t n_mic_lvl(wasm_exec_env_t e)             { (void)e; return tapp_audio_mic_get_level(); }
static int32_t n_mic_read(wasm_exec_env_t e, void *b, uint32_t l) {
    (void)e; return tapp_audio_mic_read((uint8_t *)b, l);
}

/* ---- sys_imu (real QMI8658 6-axis IMU) ---- */
static int32_t n_imu_ready(wasm_exec_env_t e) { (void)e; return tapp_imu_is_ready() ? 1 : 0; }
static int32_t n_imu_read(wasm_exec_env_t e, void *out, uint32_t len) {
    (void)e;
    if (!out || len < 24) return -1;
    tapp_imu_data_t d;
    if (!tapp_imu_read(&d)) return -1;
    int32_t *v = (int32_t *)out;
    v[0] = d.ax_mg; v[1] = d.ay_mg; v[2] = d.az_mg;
    v[3] = d.gx_ddps; v[4] = d.gy_ddps; v[5] = d.gz_ddps;
    return 0;
}
static int32_t n_imu_tilt(wasm_exec_env_t e, void *out, uint32_t len) {
    (void)e;
    if (!out || len < 8) return -1;
    tapp_imu_data_t d;
    if (!tapp_imu_read(&d)) return -1;
    int32_t *v = (int32_t *)out;
    v[0] = d.roll_ddeg; v[1] = d.pitch_ddeg;
    return 0;
}
static int32_t n_imu_temp(wasm_exec_env_t e) {
    (void)e;
    tapp_imu_data_t d;
    return tapp_imu_read(&d) ? d.temp_dc : 0;
}

/* ---- sys_res (embedded + SD card app assets) ---- */
static int32_t n_res_size(wasm_exec_env_t e, const char *p) {
    (void)e;
    const tapp_embedded_asset_t *a = find_asset(p);
    if (a) return (int32_t)a->size;
    uint32_t sz = 0;
    uint8_t *buf = load_sd_asset(p, &sz);
    if (!buf) return -1;
    tal_psram_free(buf);
    return (int32_t)sz;
}
static int32_t n_res_read(wasm_exec_env_t e, const char *p, int32_t off, void *b, uint32_t l) {
    (void)e;
    if (!b || off < 0) return -1;
    const tapp_embedded_asset_t *a = find_asset(p);
    if (a) {
        if ((uint32_t)off >= a->size) return -1;
        uint32_t avail = a->size - (uint32_t)off;
        if (l > avail) l = avail;
        memcpy(b, a->data + off, l);
        return (int32_t)l;
    }
    uint32_t sz = 0;
    uint8_t *buf = load_sd_asset(p, &sz);
    if (!buf) return -1;
    int32_t rc = -1;
    if ((uint32_t)off < sz) {
        uint32_t avail = sz - (uint32_t)off;
        if (l > avail) l = avail;
        memcpy(b, buf + off, l);
        rc = (int32_t)l;
    }
    tal_psram_free(buf);
    return rc;
}

/* Safe stubs for optional ASR / network / LAN imports */
static int32_t n_stub_i0(wasm_exec_env_t e) { (void)e; return -1; }
static int32_t n_stub_i1(wasm_exec_env_t e, int32_t a) { (void)e; (void)a; return -1; }
static int32_t n_stub_i2(wasm_exec_env_t e, int32_t a, int32_t b) { (void)e; (void)a; (void)b; return -1; }
static int32_t n_stub_si(wasm_exec_env_t e, const char *s, int32_t a) { (void)e; (void)s; (void)a; return -1; }
static int32_t n_stub_sssi(wasm_exec_env_t e, const char *a, const char *b, const char *c, int32_t d) { (void)e;(void)a;(void)b;(void)c;(void)d; return -1; }
static int32_t n_stub_sii(wasm_exec_env_t e, const char *s, int32_t a, int32_t b) { (void)e;(void)s;(void)a;(void)b; return -1; }
static int32_t n_stub_sis(wasm_exec_env_t e, const char *a, int32_t b, const char *c) { (void)e;(void)a;(void)b;(void)c; return -1; }
static int32_t n_stub_sisi(wasm_exec_env_t e, const char *a, int32_t b, const char *c, int32_t d) { (void)e;(void)a;(void)b;(void)c;(void)d; return -1; }
static int32_t n_stub_isi(wasm_exec_env_t e, int32_t a, const char *b, int32_t c) { (void)e;(void)a;(void)b;(void)c; return -1; }
static int32_t n_stub_isbi(wasm_exec_env_t e, int32_t a, const char *b, void *c, uint32_t d, int32_t f) { (void)e;(void)a;(void)b;(void)c;(void)d;(void)f; return -1; }
static int32_t n_stub_iisb(wasm_exec_env_t e, int32_t a, int32_t b, const char *c, void *d, uint32_t f) { (void)e;(void)a;(void)b;(void)c;(void)d;(void)f; return -1; }
static int32_t n_stub_ib(wasm_exec_env_t e, int32_t a, void *b, uint32_t l) { (void)e;(void)a;(void)b;(void)l; return -1; }
static int32_t n_stub_b1(wasm_exec_env_t e, void *b, uint32_t l) { (void)e;(void)b;(void)l; return 0; }
static void    n_stub_v0(wasm_exec_env_t e) { (void)e; }
static void    n_stub_v1(wasm_exec_env_t e, int32_t a) { (void)e; (void)a; }

static NativeSymbol g_ui_syms[] = {
    { "create_rect", (void *)n_ui_rect, "(iiiii)i", NULL },
    { "create_label", (void *)n_ui_label, "(ii$)i", NULL },
    { "create_button", (void *)n_ui_button, "(iiii$)i", NULL },
    { "create_arc", (void *)n_ui_arc, "(iiiii)i", NULL },
    { "create_image", (void *)n_ui_img, "(ii$)i", NULL },
    { "set_image", (void *)n_ui_set_img, "(i$)", NULL },
    { "set_text", (void *)n_ui_text, "(i$)", NULL },
    { "set_pos", (void *)n_ui_pos, "(iiii)", NULL },
    { "set_size", (void *)n_ui_size, "(iii)", NULL },
    { "set_color", (void *)n_ui_color, "(ii)", NULL },
    { "set_value", (void *)n_ui_val, "(ii)", NULL },
    { "on_click", (void *)n_ui_click, "(ii)", NULL },
    { "set_align", (void *)n_ui_align, "(iiii)", NULL },
    { "set_radius", (void *)n_ui_radius, "(ii)", NULL },
    { "set_border", (void *)n_ui_border, "(iiii)", NULL },
    { "set_font_size", (void *)n_ui_font_size, "(ii)", NULL },
    { "set_arc_style", (void *)n_ui_arc_style, "(iiiii)", NULL },
    { "set_text_width", (void *)n_ui_text_width, "(iii)", NULL },
};
static NativeSymbol g_gfx_syms[] = {
    { "canvas_init", (void *)n_gfx_init, "(ii)i", NULL },
    { "canvas_fade", (void *)n_gfx_fade, "(i)", NULL },
    { "render_particles", (void *)n_gfx_particles, "(*~)", NULL },
};
static NativeSymbol g_rt_syms[] = {
    { "push", (void *)n_rt_push, "(ii)", NULL },
    { "pop", (void *)n_rt_pop, "()", NULL },
    { "replace", (void *)n_rt_rep, "(ii)", NULL },
};
static NativeSymbol g_tm_syms[] = {
    { "set_timeout", (void *)n_tm_to, "(ii)i", NULL },
    { "set_interval", (void *)n_tm_iv, "(ii)i", NULL },
    { "clear", (void *)n_tm_clr, "(i)", NULL },
};
static NativeSymbol g_sys_syms[] = {
    { "exit", (void *)n_sys_exit, "()", NULL },
    { "get_time_ms", (void *)n_sys_ms, "()i", NULL },
    { "get_touch", (void *)n_sys_touch, "(*~)i", NULL },
    { "storage_get", (void *)n_sys_sget, "($*~)i", NULL },
    { "storage_set", (void *)n_sys_sset, "($$)i", NULL },
};
static NativeSymbol g_aud_syms[] = {
    { "play_tone",     (void *)n_aud_tone,  "(ii)i", NULL },
    { "play_asset",    (void *)n_aud_asset, "($)i",  NULL },
    { "set_volume",    (void *)n_aud_vol,   "(i)",   NULL },
    { "stop",          (void *)n_aud_stop,  "()",    NULL },
    { "mic_start",     (void *)n_mic_start, "()i",   NULL },
    { "mic_stop",      (void *)n_mic_stop,  "()",    NULL },
    { "mic_get_level", (void *)n_mic_lvl,   "()i",   NULL },
    { "mic_read",      (void *)n_mic_read,  "(*~)i", NULL },
};
static NativeSymbol g_imu_syms[] = {
    { "is_ready", (void *)n_imu_ready, "()i",   NULL },
    { "read",     (void *)n_imu_read,  "(*~)i", NULL },
    { "get_tilt", (void *)n_imu_tilt,  "(*~)i", NULL },
    { "get_temp", (void *)n_imu_temp,  "()i",   NULL },
};
/* ---- Real sys_asr / sys_tts / sys_ai wrappers (TuyaOpen AI) ---- */
static int32_t n_asr_start(wasm_exec_env_t e, int32_t cb) { (void)e; return tapp_asr_start(cb); }
static void    n_asr_stop(wasm_exec_env_t e) { (void)e; tapp_asr_stop(); }
static int32_t n_asr_read(wasm_exec_env_t e, void *b, uint32_t l) { (void)e; return tapp_asr_read_text((char *)b, l); }

static int32_t n_tts_speak(wasm_exec_env_t e, const char *t, int32_t cb) { (void)e; return tapp_tts_speak(t, cb); }
static void    n_tts_stop(wasm_exec_env_t e) { (void)e; tapp_tts_stop(); }
static int32_t n_tts_busy(wasm_exec_env_t e) { (void)e; return tapp_tts_is_speaking(); }

static int32_t n_ai_init(wasm_exec_env_t e, int32_t cb) { (void)e; return tapp_ai_init(cb); }
static int32_t n_ai_state(wasm_exec_env_t e) { (void)e; return tapp_ai_get_state(); }
static int32_t n_ai_ready(wasm_exec_env_t e) { (void)e; return tapp_ai_get_ready_mask(); }
static int32_t n_ai_lstart(wasm_exec_env_t e, int32_t mode) { (void)e; return tapp_ai_listen_start(mode); }
static void    n_ai_lstop(wasm_exec_env_t e) { (void)e; tapp_ai_listen_stop(); }
static int32_t n_ai_send(wasm_exec_env_t e, const char *t) { (void)e; return tapp_ai_send_text(t); }
static void    n_ai_intr(wasm_exec_env_t e) { (void)e; tapp_ai_interrupt(); }
static int32_t n_ai_read(wasm_exec_env_t e, int32_t w, void *b, uint32_t l) { (void)e; return tapp_ai_read_text(w, (char *)b, l); }
static int32_t n_ai_kws(wasm_exec_env_t e, int32_t en) { (void)e; return tapp_ai_kws_enable(en); }
static int32_t n_ai_cont(wasm_exec_env_t e, int32_t en) { (void)e; tapp_ai_set_continuous(en != 0); return 0; }
static int32_t n_ai_reg_tool(wasm_exec_env_t e, const char *n, const char *d, int32_t cb) { (void)e; return tapp_ai_register_tool(n, d, cb); }
static int32_t n_ai_read_tool(wasm_exec_env_t e, void *b, uint32_t l) { (void)e; return tapp_ai_read_tool_args((char *)b, l); }

static NativeSymbol g_asr_syms[] = {
    { "start",     (void *)n_asr_start, "(i)i",  NULL },
    { "stop",      (void *)n_asr_stop,  "()",    NULL },
    { "read_text", (void *)n_asr_read,  "(*~)i", NULL },
};
static NativeSymbol g_tts_syms[] = {
    { "speak",       (void *)n_tts_speak, "($i)i", NULL },
    { "stop",        (void *)n_tts_stop,  "()",    NULL },
    { "is_speaking", (void *)n_tts_busy,  "()i",   NULL },
};
static NativeSymbol g_ai_syms[] = {
    { "init",           (void *)n_ai_init,      "(i)i",   NULL },
    { "get_state",      (void *)n_ai_state,     "()i",    NULL },
    { "get_ready_mask", (void *)n_ai_ready,     "()i",    NULL },
    { "listen_start",   (void *)n_ai_lstart,    "(i)i",   NULL },
    { "listen_stop",    (void *)n_ai_lstop,     "()",     NULL },
    { "send_text",      (void *)n_ai_send,      "($)i",   NULL },
    { "interrupt",      (void *)n_ai_intr,      "()",     NULL },
    { "read_text",      (void *)n_ai_read,      "(i*~)i", NULL },
    { "kws_enable",     (void *)n_ai_kws,       "(i)i",   NULL },
    { "set_continuous", (void *)n_ai_cont,      "(i)i",   NULL },
    { "register_tool",  (void *)n_ai_reg_tool,  "($$i)i", NULL },
    { "read_tool_args", (void *)n_ai_read_tool, "(*~)i",  NULL },
};
static NativeSymbol g_res_syms[] = {
    { "size", (void *)n_res_size, "($)i",    NULL },
    { "read", (void *)n_res_read, "($i*~)i", NULL },
};
/* ---- Real sys_net / sys_tcp / sys_httpd wrappers ---- */
static int32_t n_net_get(wasm_exec_env_t e, const char *u, int32_t cb) { (void)e; return tapp_net_http_get(u, cb); }
static int32_t n_net_rd(wasm_exec_env_t e, int32_t id, void *b, uint32_t l) { (void)e; return tapp_net_http_read(id, (char *)b, l); }
static int32_t n_tcp_conn(wasm_exec_env_t e, const char *h, int32_t p, int32_t cb) { (void)e; return tapp_net_tcp_connect(h, p, cb); }
static int32_t n_tcp_lsn(wasm_exec_env_t e, int32_t p, int32_t cb) { (void)e; return tapp_net_tcp_listen(p, cb); }
static void    n_tcp_stpl(wasm_exec_env_t e) { (void)e; tapp_net_tcp_stop_listen(); }
static int32_t n_tcp_send(wasm_exec_env_t e, int32_t id, void *b, uint32_t l) { (void)e; return tapp_net_tcp_send(id, b, l); }
static int32_t n_tcp_recv(wasm_exec_env_t e, int32_t id, void *b, uint32_t l) { (void)e; return tapp_net_tcp_recv(id, b, l); }
static void    n_tcp_cls(wasm_exec_env_t e, int32_t id) { (void)e; tapp_net_tcp_close(id); }
static int32_t n_lan_adv_st(wasm_exec_env_t e, const char *r, int32_t p, const char *m) { (void)e; return tapp_net_lan_adv_start(r, p, m); }
static void    n_lan_adv_sp(wasm_exec_env_t e) { (void)e; tapp_net_lan_adv_stop(); }
static int32_t n_lan_sc_st(wasm_exec_env_t e, int32_t cb) { (void)e; return tapp_net_lan_scan_start(cb); }
static void    n_lan_sc_sp(wasm_exec_env_t e) { (void)e; tapp_net_lan_scan_stop(); }
static int32_t n_lan_peer(wasm_exec_env_t e, int32_t idx, void *b, uint32_t l) { (void)e; return tapp_net_lan_get_peer(idx, (char *)b, l); }
static int32_t n_httpd_st(wasm_exec_env_t e, int32_t p, int32_t cb) { (void)e; return tapp_net_httpd_start(p, cb); }
static void    n_httpd_sp(wasm_exec_env_t e) { (void)e; tapp_net_httpd_stop(); }
static int32_t n_httpd_rp(wasm_exec_env_t e, int32_t id, void *b, uint32_t l) { (void)e; return tapp_net_httpd_read_path(id, (char *)b, l); }
static int32_t n_httpd_rb(wasm_exec_env_t e, int32_t id, void *b, uint32_t l) { (void)e; return tapp_net_httpd_read_body(id, (char *)b, l); }
static int32_t n_httpd_rs(wasm_exec_env_t e, int32_t id, int32_t st, const char *ct, void *b, uint32_t l) {
    (void)e; return tapp_net_httpd_respond(id, st, ct, b, l);
}

static NativeSymbol g_net_syms[] = {
    { "http_get",  (void *)n_net_get,   "($i)i",   NULL },
    { "http_post", (void *)n_stub_sssi, "($$$i)i", NULL },
    { "http_read", (void *)n_net_rd,    "(i*~)i",  NULL },
};
static NativeSymbol g_tcp_syms[] = {
    { "connect",     (void *)n_tcp_conn, "($ii)i", NULL },
    { "listen",      (void *)n_tcp_lsn,  "(ii)i",  NULL },
    { "stop_listen", (void *)n_tcp_stpl, "()",     NULL },
    { "send",        (void *)n_tcp_send, "(i*~)i", NULL },
    { "recv",        (void *)n_tcp_recv, "(i*~)i", NULL },
    { "close",       (void *)n_tcp_cls,  "(i)",    NULL },
};
static NativeSymbol g_httpd_syms[] = {
    { "start",     (void *)n_httpd_st, "(ii)i",    NULL },
    { "stop",      (void *)n_httpd_sp, "()",       NULL },
    { "read_path", (void *)n_httpd_rp, "(i*~)i",   NULL },
    { "read_body", (void *)n_httpd_rb, "(i*~)i",   NULL },
    { "respond",   (void *)n_httpd_rs, "(ii$*~)i", NULL },
};
static NativeSymbol g_mqtt_syms[] = {
    { "connect",      (void *)n_stub_sisi, "($i$i)i",  NULL },
    { "subscribe",    (void *)n_stub_isi,  "(i$i)i",   NULL },
    { "publish",      (void *)n_stub_isbi, "(i$*~i)i", NULL },
    { "read_topic",   (void *)n_stub_ib,   "(i*~)i",   NULL },
    { "read_payload", (void *)n_stub_ib,   "(i*~)i",   NULL },
    { "close",        (void *)n_stub_v1,   "(i)",      NULL },
};
static NativeSymbol g_lan_syms[] = {
    { "advertise_start", (void *)n_lan_adv_st, "($i$)i", NULL },
    { "advertise_stop",  (void *)n_lan_adv_sp, "()",     NULL },
    { "scan_start",      (void *)n_lan_sc_st,  "(i)i",   NULL },
    { "scan_stop",       (void *)n_lan_sc_sp,  "()",     NULL },
    { "get_peer",        (void *)n_lan_peer,   "(i*~)i", NULL },
};

static void tick_cb(lv_timer_t *t) {
    (void)t;
    if (!g.running || g.trapped || !g.fn_tick) return;
    uint32_t now = lv_tick_get();
    uint32_t dt = (g.last_tick_ms > 0) ? (now - g.last_tick_ms) : (uint32_t)g.app->tick_ms;
    g.last_tick_ms = now;
    if (dt == 0) dt = 1;
    if (dt > 200) dt = 200;
    call_wasm(g.fn_tick, 1, &dt);
}

static void touch_poll_cb(lv_timer_t *t) {
    (void)t;
    if (!g.running || g.trapped) return;
    lv_indev_t *indev = lv_indev_get_next(NULL);
    while (indev) {
        if (lv_indev_get_type(indev) == LV_INDEV_TYPE_POINTER) break;
        indev = lv_indev_get_next(indev);
    }
    if (!indev) return;
    lv_point_t pt;
    lv_indev_get_point(indev, &pt);
    bool pr = (lv_indev_get_state(indev) == LV_INDEV_STATE_PRESSED);

    /* iOS-style left-edge swipe right -> pop to previous page INSIDE app only (sp > 1) */
    if (pr && !g.last_pressed) {
        g.edge_triggered = false;
        g.edge_tracking  = (pt.x <= 60 && g.sp > 1);
        g.edge_x0 = pt.x;
        g.edge_y0 = pt.y;
    } else if (pr && g.edge_tracking && !g.edge_triggered) {
        int32_t dx = pt.x - g.edge_x0;
        int32_t dy = pt.y - g.edge_y0;
        int32_t ady = dy < 0 ? -dy : dy;
        if (dx >= 80 && dx > ady + 20) {
            g.edge_triggered = true;
            g.edge_tracking  = false;
            tapp_runtime_back();
            return;
        }
    } else if (!pr) {
        g.edge_tracking = false;
        g.edge_triggered = false;
    }

    if (pr != g.last_pressed || (pr && (pt.x != g.last_tx || pt.y != g.last_ty))) {
        g.last_pressed = pr; g.last_tx = pt.x; g.last_ty = pt.y;
        g.tx = pt.x; g.ty = pt.y; g.tpressed = pr ? 1 : 0;
        if (g.fn_touch) {
            uint32_t a[3] = { (uint32_t)pt.x, (uint32_t)pt.y, (uint32_t)(pr ? 1 : 0) };
            call_wasm(g.fn_touch, 3, a);
        }
    }
}

static void on_back_pill_click(lv_event_t *e) {
    (void)e;
    tapp_runtime_back();
}

bool tapp_runtime_init(void) {
    if (g.initialized) return true;
    RuntimeInitArgs args;
    memset(&args, 0, sizeof(args));
    args.mem_alloc_type = Alloc_With_System_Allocator;
    if (!wasm_runtime_full_init(&args)) {
        PR_ERR("[TappBox] wasm_runtime_full_init failed");
        return false;
    }
    wasm_runtime_register_natives("sys_ui", g_ui_syms, sizeof(g_ui_syms)/sizeof(g_ui_syms[0]));
    wasm_runtime_register_natives("sys_gfx", g_gfx_syms, sizeof(g_gfx_syms)/sizeof(g_gfx_syms[0]));
    wasm_runtime_register_natives("sys_router", g_rt_syms, sizeof(g_rt_syms)/sizeof(g_rt_syms[0]));
    wasm_runtime_register_natives("sys_timer", g_tm_syms, sizeof(g_tm_syms)/sizeof(g_tm_syms[0]));
    wasm_runtime_register_natives("sys_sys", g_sys_syms, sizeof(g_sys_syms)/sizeof(g_sys_syms[0]));
    wasm_runtime_register_natives("sys_audio", g_aud_syms, sizeof(g_aud_syms)/sizeof(g_aud_syms[0]));
    wasm_runtime_register_natives("sys_imu", g_imu_syms, sizeof(g_imu_syms)/sizeof(g_imu_syms[0]));
    wasm_runtime_register_natives("sys_asr", g_asr_syms, sizeof(g_asr_syms)/sizeof(g_asr_syms[0]));
    wasm_runtime_register_natives("sys_tts", g_tts_syms, sizeof(g_tts_syms)/sizeof(g_tts_syms[0]));
    wasm_runtime_register_natives("sys_ai", g_ai_syms, sizeof(g_ai_syms)/sizeof(g_ai_syms[0]));
    wasm_runtime_register_natives("sys_res", g_res_syms, sizeof(g_res_syms)/sizeof(g_res_syms[0]));
    wasm_runtime_register_natives("sys_net", g_net_syms, sizeof(g_net_syms)/sizeof(g_net_syms[0]));
    wasm_runtime_register_natives("sys_tcp", g_tcp_syms, sizeof(g_tcp_syms)/sizeof(g_tcp_syms[0]));
    wasm_runtime_register_natives("sys_httpd", g_httpd_syms, sizeof(g_httpd_syms)/sizeof(g_httpd_syms[0]));
    wasm_runtime_register_natives("sys_mqtt", g_mqtt_syms, sizeof(g_mqtt_syms)/sizeof(g_mqtt_syms[0]));
    wasm_runtime_register_natives("sys_lan", g_lan_syms, sizeof(g_lan_syms)/sizeof(g_lan_syms[0]));
    g.initialized = true;
    return true;
}

void tapp_runtime_set_exit_cb(tapp_exit_cb_t cb) { g.exit_cb = cb; }
bool tapp_runtime_is_running(void) { return g.running; }
const char *tapp_runtime_get_active_app_id(void) { return (g.running && g.app && g.app->id) ? g.app->id : ""; }
const char *tapp_runtime_get_active_app_name(void) { return (g.running && g.app && g.app->name) ? g.app->name : ""; }
void tapp_runtime_back(void) { if (g.running && !g.trapped) router_pop(); }

void tapp_runtime_request_exit(const char *reason) {
    if (!g.running || g.exit_pending) return;
    if (reason && reason[0]) snprintf(g.trap_msg, sizeof(g.trap_msg), "%s", reason);
    g.exit_pending = true;
    lv_async_call(async_exit_cb, NULL);
}

void tapp_runtime_dispatch_http_req(int32_t cb_id, int32_t req_id, int32_t method, int32_t body_len) {
    uint32_t a[4] = { (uint32_t)cb_id, (uint32_t)req_id, (uint32_t)method, (uint32_t)body_len };
    call_wasm(g.fn_http_req, 4, a);
}
void tapp_runtime_dispatch_net_evt(int32_t cb_id, int32_t req_id, int32_t status, int32_t body_len) {
    uint32_t a[4] = { (uint32_t)cb_id, (uint32_t)req_id, (uint32_t)status, (uint32_t)body_len };
    call_wasm(g.fn_net_evt, 4, a);
}
void tapp_runtime_dispatch_tcp_evt(int32_t cb_id, int32_t sock_id, int32_t evt_type, int32_t arg) {
    uint32_t a[4] = { (uint32_t)cb_id, (uint32_t)sock_id, (uint32_t)evt_type, (uint32_t)arg };
    call_wasm(g.fn_tcp_evt, 4, a);
}
void tapp_runtime_dispatch_lan_evt(int32_t cb_id, int32_t peer_count) {
    uint32_t a[2] = { (uint32_t)cb_id, (uint32_t)peer_count };
    call_wasm(g.fn_lan_evt, 2, a);
}
void tapp_runtime_dispatch_asr_event(int32_t cb_id, int32_t evt_type, int32_t cmd_id, int32_t text_len) {
    uint32_t a[4] = { (uint32_t)cb_id, (uint32_t)evt_type, (uint32_t)cmd_id, (uint32_t)text_len };
    call_wasm(g.fn_asr_evt, 4, a);
}
void tapp_runtime_dispatch_tts_event(int32_t cb_id, int32_t evt_type, int32_t arg) {
    uint32_t a[3] = { (uint32_t)cb_id, (uint32_t)evt_type, (uint32_t)arg };
    call_wasm(g.fn_tts_evt, 3, a);
}
void tapp_runtime_dispatch_ai_event(int32_t cb_id, int32_t evt_type, int32_t arg, int32_t text_len) {
    uint32_t a[4] = { (uint32_t)cb_id, (uint32_t)evt_type, (uint32_t)arg, (uint32_t)text_len };
    call_wasm(g.fn_ai_evt, 4, a);
}
void tapp_runtime_dispatch_ai_tool(int32_t cb_id, int32_t args_len) {
    uint32_t a[2] = { (uint32_t)cb_id, (uint32_t)args_len };
    call_wasm(g.fn_ai_tool, 2, a);
}

static void force_destroy(void) {
    if (!g.running) return;
    tapp_ai_on_app_stop();
    tapp_net_on_app_stop();
    tapp_audio_stop();
    tapp_audio_mic_stop();
    if (g.tick_timer)  { lv_timer_delete(g.tick_timer);  g.tick_timer = NULL; }
    if (g.touch_timer) { lv_timer_delete(g.touch_timer); g.touch_timer = NULL; }
    for (int i = 1; i < MAX_TIMERS; i++) {
        if (g.timers[i].used && g.timers[i].timer) lv_timer_delete(g.timers[i].timer);
        memset(&g.timers[i], 0, sizeof(g.timers[i]));
    }
    if (!g.trapped && g.fn_destroy) call_wasm(g.fn_destroy, 0, NULL);
    for (int i = 1; i < MAX_UI_HANDLES; i++) {
        if (g.ui[i].used && g.ui[i].kind == UI_IMAGE && g.ui[i].obj) {
            lv_image_set_src(g.ui[i].obj, NULL);
        }
    }
    memset(g.ui, 0, sizeof(g.ui));
    g.sp = 0;
    if (g.canvas) { lv_obj_delete(g.canvas); g.canvas = NULL; }
    if (g.canvas_buf) { tal_psram_free(g.canvas_buf); g.canvas_buf = NULL; }
    g.canvas_dirty = false;
    lv_obj_t *old = g.app_scr;
    g.app_scr = NULL;
    g.back_pill = NULL;
    if (old && lv_screen_active() != old) { lv_obj_delete(old); old = NULL; }
    else if (old) { lv_obj_delete_async(old); old = NULL; }
    img_cache_clear();

    if (g.env)  { wasm_runtime_destroy_exec_env(g.env); g.env = NULL; }
    if (g.inst) { wasm_runtime_deinstantiate(g.inst); g.inst = NULL; }
    if (g.module) { wasm_runtime_unload(g.module); g.module = NULL; }
    if (g.wasm_copy) { tal_psram_free(g.wasm_copy); g.wasm_copy = NULL; }

    g.running = false; g.trapped = false; g.exit_pending = false;
}

bool tapp_runtime_launch(const tapp_builtin_app_t *app, char *err_buf, size_t err_sz) {
    if (!g.initialized || !app) return false;
    if (g.running) force_destroy();

    uint32_t wsize = app->wasm_size;
    if (app->wasm_data) {
        g.wasm_copy = (uint8_t *)tal_psram_malloc(wsize);
        if (!g.wasm_copy) { snprintf(err_buf, err_sz, "PSRAM OOM"); return false; }
        memcpy(g.wasm_copy, app->wasm_data, wsize);
    } else if (app->sd_dir && app->sd_dir[0]) {
        char wpath[220];
        snprintf(wpath, sizeof(wpath), "%s/app.wasm", app->sd_dir);
        g.wasm_copy = tapp_sdcard_read_file(wpath, &wsize);
        if (!g.wasm_copy || wsize == 0) {
            snprintf(err_buf, err_sz, "SD read app.wasm fail");
            return false;
        }
    } else {
        snprintf(err_buf, err_sz, "No wasm source");
        return false;
    }

    char werr[128] = {0};
    g.module = wasm_runtime_load(g.wasm_copy, wsize, werr, sizeof(werr));
    if (!g.module) {
        snprintf(err_buf, err_sz, "Load: %s", werr);
        tal_psram_free(g.wasm_copy); g.wasm_copy = NULL;
        return false;
    }
    uint32_t st = (uint32_t)app->stack_size_kb * 1024u;
    /* -nostdlib mini-programs manage static memory directly; heap_size=0 avoids
     * WAMR EMS heap 8-byte alignment failure on FreeRTOS PSRAM malloc and saves 128KB */
    uint32_t hp = 0;
    g.inst = wasm_runtime_instantiate(g.module, st, hp, werr, sizeof(werr));
    if (!g.inst) {
        snprintf(err_buf, err_sz, "Inst: %s", werr);
        wasm_runtime_unload(g.module); g.module = NULL;
        tal_psram_free(g.wasm_copy); g.wasm_copy = NULL;
        return false;
    }
    g.env = wasm_runtime_create_exec_env(g.inst, st);
    if (!g.env) {
        snprintf(err_buf, err_sz, "ExecEnv fail");
        wasm_runtime_deinstantiate(g.inst); g.inst = NULL;
        wasm_runtime_unload(g.module); g.module = NULL;
        tal_psram_free(g.wasm_copy); g.wasm_copy = NULL;
        return false;
    }

    g.fn_launch   = wasm_runtime_lookup_function(g.inst, "app_on_launch");
    g.fn_destroy  = wasm_runtime_lookup_function(g.inst, "app_on_destroy");
    g.fn_p_load   = wasm_runtime_lookup_function(g.inst, "page_on_load");
    g.fn_p_show   = wasm_runtime_lookup_function(g.inst, "page_on_show");
    g.fn_p_hide   = wasm_runtime_lookup_function(g.inst, "page_on_hide");
    g.fn_p_unload = wasm_runtime_lookup_function(g.inst, "page_on_unload");
    g.fn_ui_evt   = wasm_runtime_lookup_function(g.inst, "on_ui_event");
    g.fn_tick     = wasm_runtime_lookup_function(g.inst, "on_tick");
    g.fn_touch    = wasm_runtime_lookup_function(g.inst, "on_touch");
    g.fn_net_evt  = wasm_runtime_lookup_function(g.inst, "on_net_event");
    g.fn_tcp_evt  = wasm_runtime_lookup_function(g.inst, "on_tcp_event");
    g.fn_lan_evt  = wasm_runtime_lookup_function(g.inst, "on_lan_event");
    g.fn_http_req = wasm_runtime_lookup_function(g.inst, "on_http_req");
    g.fn_asr_evt  = wasm_runtime_lookup_function(g.inst, "on_asr_event");
    g.fn_tts_evt  = wasm_runtime_lookup_function(g.inst, "on_tts_event");
    g.fn_ai_evt   = wasm_runtime_lookup_function(g.inst, "on_ai_event");
    g.fn_ai_tool  = wasm_runtime_lookup_function(g.inst, "on_ai_tool");

    g.app = app; g.running = true; g.trapped = false; g.exit_pending = false;
    g.trap_msg[0] = '\0'; g.sp = 0; g.last_pressed = false;
    g.edge_tracking = false; g.edge_triggered = false;
    memset(g.ui, 0, sizeof(g.ui));
    memset(g.timers, 0, sizeof(g.timers));

    g.app_scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(g.app_scr, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(g.app_scr, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(g.app_scr, 0, 0);
    lv_obj_remove_flag(g.app_scr, LV_OBJ_FLAG_SCROLLABLE);

    if (g.fn_launch) call_wasm(g.fn_launch, 0, NULL);
    if (g.running && !g.trapped && !g.exit_pending && g.sp == 0) router_push(0, 0);

    lv_screen_load(g.app_scr);

    /* Floating top Back pill for touchscreen exit on watch hardware */
    g.back_pill = lv_button_create(g.app_scr);
    lv_obj_set_size(g.back_pill, 84, 28);
    lv_obj_align(g.back_pill, LV_ALIGN_TOP_MID, 0, 10);
    lv_obj_set_style_radius(g.back_pill, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(g.back_pill, lv_color_hex(0x0F172A), 0);
    lv_obj_set_style_bg_color(g.back_pill, lv_color_hex(0x1E293B), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(g.back_pill, LV_OPA_80, 0);
    lv_obj_set_style_border_width(g.back_pill, 1, 0);
    lv_obj_set_style_border_color(g.back_pill, lv_color_hex(0x334155), 0);
    lv_obj_set_style_shadow_width(g.back_pill, 0, 0);
    lv_obj_add_event_cb(g.back_pill, on_back_pill_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t *bl = lv_label_create(g.back_pill);
    lv_label_set_text(bl, LV_SYMBOL_LEFT " 返回");
    lv_obj_set_style_text_color(bl, lv_color_hex(0xE2E8F0), 0);
    lv_obj_center(bl);
    lv_obj_move_foreground(g.back_pill);

    if (g.running && !g.trapped && !g.exit_pending) {
        g.touch_timer = lv_timer_create(touch_poll_cb, 16, NULL);
        if (app->tick_ms > 0 && g.fn_tick) {
            g.last_tick_ms = lv_tick_get();
            g.tick_timer = lv_timer_create(tick_cb, (uint32_t)app->tick_ms, NULL);
        }
    }
    return true;
}
