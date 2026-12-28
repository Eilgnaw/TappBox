#include "tapp_embedded.h"
#include "tapp_font.h"
#include "tal_api.h"
#include "tkl_fs.h"
#include "tal_memory.h"

#include <stdio.h>
#include <string.h>

#define WATCH_SIZE  466
#define MAX_GALLERY 24

extern unsigned lodepng_decode32(unsigned char **out, unsigned *w, unsigned *h,
                                 const unsigned char *in, size_t insize);

static lv_obj_t      *g_scr = NULL;
static lv_obj_t      *g_img_obj = NULL;
static lv_obj_t      *g_info_lbl = NULL;
static lv_draw_buf_t *g_cur_buf = NULL;
static char           g_paths[MAX_GALLERY][192];
static int            g_cnt = 0;
static int            g_cur_idx = 0;

bool tapp_sys_gallery_is_open(void) { return g_scr != NULL; }

static void free_cur_img(void)
{
    if (g_img_obj) lv_image_set_src(g_img_obj, NULL);
    if (g_cur_buf) {
        lv_draw_buf_destroy(g_cur_buf);
        g_cur_buf = NULL;
    }
}

void tapp_sys_gallery_close(void)
{
    if (!g_scr) return;
    free_cur_img();
    lv_obj_t *old = g_scr;
    g_scr = NULL;
    g_img_obj = g_info_lbl = NULL;
    tapp_launcher_show(NULL);
    if (old) lv_obj_delete_async(old);
}

static bool is_png_name(const char *s)
{
    size_t l = strlen(s);
    if (l < 4) return false;
    const char *e = s + l - 4;
    return (e[0] == '.' && (e[1] == 'p' || e[1] == 'P') &&
            (e[2] == 'n' || e[2] == 'N') && (e[3] == 'g' || e[3] == 'G'));
}

static void scan_dir_pngs(const char *dir_path)
{
    TUYA_DIR d = NULL;
    if (tkl_dir_open(dir_path, &d) != OPRT_OK || !d) return;
    TUYA_FILEINFO info = NULL;
    while (tkl_dir_read(d, &info) == OPRT_OK && info && g_cnt < MAX_GALLERY) {
        BOOL_T is_dir = FALSE;
        const char *name = NULL;
        tkl_dir_is_directory(info, &is_dir);
        tkl_dir_name(info, &name);
        if (!is_dir && name && name[0] != '.' && is_png_name(name)) {
            snprintf(g_paths[g_cnt], sizeof(g_paths[g_cnt]), "%s/%s", dir_path, name);
            g_cnt++;
        }
    }
    tkl_dir_close(d);
}

static void show_current_image(void)
{
    free_cur_img();
    if (!g_info_lbl) return;
    if (g_cnt <= 0) {
        lv_label_set_text(g_info_lbl, "未找到 PNG 图片\n请放入 /sdcard/images 目录");
        lv_obj_align(g_info_lbl, LV_ALIGN_CENTER, 0, 0);
        return;
    }
    if (g_cur_idx < 0) g_cur_idx = g_cnt - 1;
    if (g_cur_idx >= g_cnt) g_cur_idx = 0;

    const char *path = g_paths[g_cur_idx];
    uint32_t sz = 0;
    uint8_t *raw = tapp_sdcard_read_file(path, &sz);
    if (!raw) {
        lv_label_set_text(g_info_lbl, "读取图片失败");
        return;
    }

    lv_draw_buf_t *decoded = NULL;
    unsigned w = 0, h = 0;
    unsigned err = lodepng_decode32((unsigned char **)&decoded, &w, &h, raw, sz);
    tal_psram_free(raw);

    if (err != 0 || !decoded || !decoded->data || w == 0 || h == 0) {
        if (decoded) lv_draw_buf_destroy(decoded);
        lv_label_set_text(g_info_lbl, "图片解码失败");
        return;
    }

    lv_color32_t *argb = (lv_color32_t *)decoded->data;
    uint32_t npx = (uint32_t)w * (uint32_t)h;
    for (uint32_t i = 0; i < npx; i++) {
        uint8_t b = argb[i].blue;
        argb[i].blue = argb[i].red;
        argb[i].red  = b;
    }
    g_cur_buf = decoded;
    lv_image_set_src(g_img_obj, g_cur_buf);
    lv_obj_center(g_img_obj);

    const char *base = strrchr(path, '/');
    char msg[96];
    snprintf(msg, sizeof(msg), "%d/%d · %.18s", g_cur_idx + 1, g_cnt, base ? base + 1 : path);
    lv_label_set_text(g_info_lbl, msg);
    lv_obj_align(g_info_lbl, LV_ALIGN_BOTTOM_MID, 0, -78);
}

static void on_back_click(lv_event_t *e) { (void)e; tapp_sys_gallery_close(); }
static void on_prev_click(lv_event_t *e) { (void)e; g_cur_idx--; show_current_image(); }
static void on_next_click(lv_event_t *e) { (void)e; g_cur_idx++; show_current_image(); }

void tapp_sys_gallery_open(const char *initial_png_path)
{
    if (g_scr) tapp_sys_gallery_close();

    g_cnt = 0;
    g_cur_idx = 0;
    if (initial_png_path && initial_png_path[0]) {
        snprintf(g_paths[g_cnt++], sizeof(g_paths[0]), "%s", initial_png_path);
    } else if (tapp_sdcard_is_mounted() || tapp_sdcard_init()) {
        scan_dir_pngs("/sdcard/images");
        scan_dir_pngs("/sdcard");
    }

    g_scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(g_scr, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(g_scr, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(g_scr, 0, 0);
    lv_obj_remove_flag(g_scr, LV_OBJ_FLAG_SCROLLABLE);

    g_img_obj = lv_image_create(g_scr);
    lv_obj_center(g_img_obj);

    /* Top Back pill */
    lv_obj_t *bp = lv_button_create(g_scr);
    lv_obj_set_size(bp, 84, 28);
    lv_obj_align(bp, LV_ALIGN_TOP_MID, 0, 10);
    lv_obj_set_style_radius(bp, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(bp, lv_color_hex(0x0F172A), 0);
    lv_obj_set_style_bg_opa(bp, LV_OPA_80, 0);
    lv_obj_set_style_border_width(bp, 1, 0);
    lv_obj_set_style_border_color(bp, lv_color_hex(0x334155), 0);
    lv_obj_set_style_shadow_width(bp, 0, 0);
    lv_obj_add_event_cb(bp, on_back_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t *bpl = lv_label_create(bp);
    lv_label_set_text(bpl, LV_SYMBOL_LEFT " 返回");
    lv_obj_set_style_text_color(bpl, lv_color_hex(0xE2E8F0), 0);
    lv_obj_center(bpl);

    /* Info label */
    g_info_lbl = lv_label_create(g_scr);
    lv_label_set_text(g_info_lbl, "");
    lv_obj_set_style_text_align(g_info_lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(g_info_lbl, lv_color_hex(0xE2E8F0), 0);
    lv_obj_align(g_info_lbl, LV_ALIGN_BOTTOM_MID, 0, -78);

    if (g_cnt > 1) {
        lv_obj_t *pv = lv_button_create(g_scr);
        lv_obj_set_size(pv, 96, 36);
        lv_obj_align(pv, LV_ALIGN_BOTTOM_MID, -56, -28);
        lv_obj_set_style_radius(pv, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(pv, lv_color_hex(0x0F172A), 0);
        lv_obj_set_style_bg_opa(pv, LV_OPA_90, 0);
        lv_obj_set_style_border_width(pv, 1, 0);
        lv_obj_set_style_border_color(pv, lv_color_hex(0x334155), 0);
        lv_obj_set_style_shadow_width(pv, 0, 0);
        lv_obj_add_event_cb(pv, on_prev_click, LV_EVENT_CLICKED, NULL);
        lv_obj_t *pl = lv_label_create(pv);
        lv_label_set_text(pl, LV_SYMBOL_LEFT " 上一张");
        lv_obj_center(pl);

        lv_obj_t *nx = lv_button_create(g_scr);
        lv_obj_set_size(nx, 96, 36);
        lv_obj_align(nx, LV_ALIGN_BOTTOM_MID, 56, -28);
        lv_obj_set_style_radius(nx, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(nx, lv_color_hex(0x0F172A), 0);
        lv_obj_set_style_bg_opa(nx, LV_OPA_90, 0);
        lv_obj_set_style_border_width(nx, 1, 0);
        lv_obj_set_style_border_color(nx, lv_color_hex(0x334155), 0);
        lv_obj_set_style_shadow_width(nx, 0, 0);
        lv_obj_add_event_cb(nx, on_next_click, LV_EVENT_CLICKED, NULL);
        lv_obj_t *nl = lv_label_create(nx);
        lv_label_set_text(nl, "下一张 " LV_SYMBOL_RIGHT);
        lv_obj_center(nl);
    }

    show_current_image();
    lv_screen_load(g_scr);
}
