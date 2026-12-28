#include "bridge.h"

#include <stdlib.h>
#include <string.h>

typedef struct __attribute__((packed)) {
    int16_t  x;
    int16_t  y;
    uint16_t color; /* RGB565 */
    uint8_t  size;  /* 1..16 */
    uint8_t  alpha; /* 0..255 */
} tapp_particle_t;

static lv_obj_t *g_app_screen = NULL;
static lv_obj_t *g_canvas = NULL;
static uint16_t *g_canvas_buf = NULL;
static int32_t   g_canvas_w = 0;
static int32_t   g_canvas_h = 0;

void sys_gfx_init(lv_obj_t *app_screen) {
    g_app_screen = app_screen;
    g_canvas = NULL;
    g_canvas_buf = NULL;
    g_canvas_w = 0;
    g_canvas_h = 0;
}

bool sys_gfx_has_canvas(void) {
    return g_canvas != NULL;
}

void sys_gfx_cleanup(void) {
    if (g_canvas) {
        lv_obj_delete(g_canvas);
        g_canvas = NULL;
    }
    if (g_canvas_buf) {
        free(g_canvas_buf);
        g_canvas_buf = NULL;
    }
    g_canvas_w = 0;
    g_canvas_h = 0;
    g_app_screen = NULL;
}

/* Native: canvas_init(w, h) -> 0 on success, -1 on error */
static int32_t native_canvas_init(wasm_exec_env_t env, int32_t w, int32_t h) {
    (void)env;
    if (!g_app_screen) return -1;
    if (w <= 0 || h <= 0 || w > 466 || h > 466) return -1;

    if (g_canvas) {
        lv_obj_delete(g_canvas);
        g_canvas = NULL;
    }
    if (g_canvas_buf) {
        free(g_canvas_buf);
        g_canvas_buf = NULL;
    }

    size_t pixel_count = (size_t)w * (size_t)h;
    g_canvas_buf = (uint16_t *)calloc(pixel_count, sizeof(uint16_t));
    if (!g_canvas_buf) return -1;

    g_canvas_w = w;
    g_canvas_h = h;

    g_canvas = lv_canvas_create(g_app_screen);
    lv_canvas_set_buffer(g_canvas, g_canvas_buf, w, h, LV_COLOR_FORMAT_RGB565);
    lv_obj_center(g_canvas);
    lv_obj_move_background(g_canvas);
    lv_obj_remove_flag(g_canvas, LV_OBJ_FLAG_CLICKABLE);
    return 0;
}

/* Native: canvas_fade(alpha) - fast RGB565 multiplicative decay for trails */
static void native_canvas_fade(wasm_exec_env_t env, int32_t alpha) {
    (void)env;
    if (!g_canvas || !g_canvas_buf) return;

    if (alpha <= 0) {
        memset(g_canvas_buf, 0, (size_t)g_canvas_w * (size_t)g_canvas_h * sizeof(uint16_t));
        lv_obj_invalidate(g_canvas);
        return;
    }
    if (alpha >= 255) return;

    /* Scale each RGB565 channel by (alpha / 256) */
    uint32_t factor = (uint32_t)alpha;
    size_t count = (size_t)g_canvas_w * (size_t)g_canvas_h;
    uint16_t *p = g_canvas_buf;

    for (size_t i = 0; i < count; i++) {
        uint16_t px = p[i];
        if (px == 0) continue;
        uint32_t r = ((px >> 11) & 0x1Fu) * factor >> 8;
        uint32_t g = ((px >> 5)  & 0x3Fu) * factor >> 8;
        uint32_t b = (px         & 0x1Fu) * factor >> 8;
        p[i] = (uint16_t)((r << 11) | (g << 5) | b);
    }

    lv_obj_invalidate(g_canvas);
}

static inline uint16_t blend_rgb565_add(uint16_t dst, uint16_t src, uint8_t alpha) {
    if (alpha >= 250) return src;
    uint32_t sr = ((src >> 11) & 0x1Fu) * alpha >> 8;
    uint32_t sg = ((src >> 5)  & 0x3Fu) * alpha >> 8;
    uint32_t sb = (src         & 0x1Fu) * alpha >> 8;

    uint32_t dr = (dst >> 11) & 0x1Fu;
    uint32_t dg = (dst >> 5)  & 0x3Fu;
    uint32_t db = dst         & 0x1Fu;

    uint32_t r = dr + sr; if (r > 31u) r = 31u;
    uint32_t g = dg + sg; if (g > 63u) g = 63u;
    uint32_t b = db + sb; if (b > 31u) b = 31u;

    return (uint16_t)((r << 11) | (g << 5) | b);
}

/* Native: render_particles(buf, byte_len) - batch draw particles to RGB565 canvas */
static void native_render_particles(wasm_exec_env_t env, void *buf, uint32_t byte_len) {
    (void)env;
    if (!g_canvas || !g_canvas_buf || !buf) return;

    uint32_t count = byte_len / (uint32_t)sizeof(tapp_particle_t);
    const tapp_particle_t *pts = (const tapp_particle_t *)buf;

    for (uint32_t i = 0; i < count; i++) {
        int32_t cx = pts[i].x;
        int32_t cy = pts[i].y;
        int32_t rad = pts[i].size;
        if (rad < 1) rad = 1;
        if (rad > 12) rad = 12;

        uint16_t col = pts[i].color;
        uint8_t alpha = pts[i].alpha;
        if (alpha == 0) continue;

        int32_t r2 = rad * rad;
        int32_t y0 = cy - rad; if (y0 < 0) y0 = 0;
        int32_t y1 = cy + rad; if (y1 >= g_canvas_h) y1 = g_canvas_h - 1;
        int32_t x0 = cx - rad; if (x0 < 0) x0 = 0;
        int32_t x1 = cx + rad; if (x1 >= g_canvas_w) x1 = g_canvas_w - 1;

        for (int32_t y = y0; y <= y1; y++) {
            int32_t dy = y - cy;
            uint16_t *row = g_canvas_buf + (size_t)y * (size_t)g_canvas_w;
            for (int32_t x = x0; x <= x1; x++) {
                int32_t dx = x - cx;
                if (dx * dx + dy * dy <= r2) {
                    row[x] = blend_rgb565_add(row[x], col, alpha);
                }
            }
        }
    }

    lv_obj_invalidate(g_canvas);
}

static NativeSymbol g_sys_gfx_natives[] = {
    { "canvas_init",      (void *)native_canvas_init,      "(ii)i", NULL },
    { "canvas_fade",      (void *)native_canvas_fade,      "(i)",   NULL },
    { "render_particles", (void *)native_render_particles, "(*~)",  NULL },
};

NativeSymbol *sys_gfx_get_natives(uint32_t *count) {
    *count = (uint32_t)(sizeof(g_sys_gfx_natives) / sizeof(g_sys_gfx_natives[0]));
    return g_sys_gfx_natives;
}
