#include "tapp_embedded.h"
#include "tapp_font.h"
#include "tal_api.h"
#include "tkl_fs.h"
#include "tal_memory.h"

#include <stdio.h>
#include <string.h>

#define WATCH_SIZE   466
#define MAX_DIR_ROWS 32

typedef struct {
    char name[64];
    bool is_dir;
    int  size;
} file_row_t;

static lv_obj_t  *g_scr = NULL;
static lv_obj_t  *g_wrap = NULL;
static lv_obj_t  *g_list = NULL;
static lv_obj_t  *g_path_lbl = NULL;
static lv_obj_t  *g_status_lbl = NULL;
static char       g_cur_dir[192] = "/sdcard";
static file_row_t g_rows[MAX_DIR_ROWS];
static int        g_row_cnt = 0;

static void refresh_file_list(void);

static void apply_files_curve(void)
{
    if (!g_wrap || !g_list) return;
    lv_area_t ca;
    lv_obj_get_coords(g_wrap, &ca);
    int32_t mid_y = (ca.y1 + ca.y2) / 2;
    uint32_t cnt = lv_obj_get_child_count(g_list);
    for (uint32_t i = 0; i < cnt; i++) {
        lv_obj_t *ch = lv_obj_get_child(g_list, i);
        if (!ch || lv_obj_check_type(ch, &lv_label_class)) continue;
        lv_area_t ra;
        lv_obj_get_coords(ch, &ra);
        if (ra.y2 < -24 || ra.y1 > WATCH_SIZE + 24) continue;
        int32_t dist = ((ra.y1 + ra.y2) / 2) - mid_y;
        if (dist < 0) dist = -dist;
        int32_t w = 324;
        if (dist > 72) {
            int32_t over = dist - 72;
            if (over > 148) over = 148;
            w = 324 - (over * 64) / 148;
            w = (w + 2) & ~3;
        }
        if (lv_obj_get_width(ch) != w) lv_obj_set_width(ch, w);
    }
}

static void on_files_scroll(lv_event_t *e) { (void)e; apply_files_curve(); }

bool tapp_sys_files_is_open(void) { return g_scr != NULL; }

void tapp_sys_files_close(void)
{
    if (!g_scr) return;
    tapp_audio_stop();
    lv_obj_t *old = g_scr;
    g_scr = NULL;
    g_wrap = g_list = g_path_lbl = g_status_lbl = NULL;
    tapp_launcher_show(NULL);
    if (old) lv_obj_delete_async(old);
}

static bool has_ext(const char *name, const char *ext)
{
    size_t nl = strlen(name), el = strlen(ext);
    if (nl < el) return false;
    const char *p = name + nl - el;
    for (size_t i = 0; i < el; i++) {
        char a = p[i], b = ext[i];
        if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
        if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
        if (a != b) return false;
    }
    return true;
}

static void on_back_click(lv_event_t *e) { (void)e; tapp_sys_files_close(); }

static void on_up_dir_click(lv_event_t *e)
{
    (void)e;
    if (strcmp(g_cur_dir, "/sdcard") == 0) return;
    char *sl = strrchr(g_cur_dir, '/');
    if (sl && sl != g_cur_dir) *sl = '\0';
    if (strlen(g_cur_dir) < 7) snprintf(g_cur_dir, sizeof(g_cur_dir), "/sdcard");
    refresh_file_list();
}

static void on_remount_click(lv_event_t *e)
{
    (void)e;
    tapp_sdcard_remount();
    tapp_launcher_refresh_cloud();
    refresh_file_list();
}

static void on_row_click(lv_event_t *e)
{
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    if (idx < 0 || idx >= g_row_cnt) return;
    file_row_t *r = &g_rows[idx];

    char full[256];
    snprintf(full, sizeof(full), "%s/%s", g_cur_dir, r->name);

    if (r->is_dir) {
        snprintf(g_cur_dir, sizeof(g_cur_dir), "%s", full);
        refresh_file_list();
        return;
    }

    if (has_ext(r->name, ".png")) {
        tapp_sys_gallery_open(full);
    } else if (has_ext(r->name, ".wav")) {
        uint32_t sz = 0;
        uint8_t *buf = tapp_sdcard_read_file(full, &sz);
        if (buf) {
            tapp_audio_play_wav_mem(buf, sz);
            tal_psram_free(buf);
            if (g_status_lbl) {
                char msg[96];
                snprintf(msg, sizeof(msg), "正在播放：%.24s", r->name);
                lv_label_set_text(g_status_lbl, msg);
                lv_obj_set_style_text_color(g_status_lbl, lv_color_hex(0x34D399), 0);
            }
        }
    } else if (has_ext(r->name, ".tapp")) {
        char id[64] = {0}, err[96] = {0};
        if (tapp_sdcard_install_tapp_file(full, id, sizeof(id), err, sizeof(err))) {
            tapp_launcher_refresh_cloud();
            if (g_status_lbl) {
                char msg[96];
                snprintf(msg, sizeof(msg), "安装成功：%s", id);
                lv_label_set_text(g_status_lbl, msg);
                lv_obj_set_style_text_color(g_status_lbl, lv_color_hex(0x34D399), 0);
            }
        } else if (g_status_lbl) {
            lv_label_set_text(g_status_lbl, err[0] ? err : "安装失败");
            lv_obj_set_style_text_color(g_status_lbl, lv_color_hex(0xF87171), 0);
        }
    } else {
        if (g_status_lbl) {
            char msg[96];
            snprintf(msg, sizeof(msg), "%.22s（%d 字节）", r->name, r->size);
            lv_label_set_text(g_status_lbl, msg);
            lv_obj_set_style_text_color(g_status_lbl, lv_color_hex(0x94A3B8), 0);
        }
    }
}

static void refresh_file_list(void)
{
    if (!g_list) return;
    lv_obj_clean(g_list);
    g_row_cnt = 0;

    if (g_path_lbl) lv_label_set_text(g_path_lbl, g_cur_dir);

    if (!tapp_sdcard_is_mounted() && !tapp_sdcard_init()) {
        lv_obj_t *msg = lv_label_create(g_list);
        lv_label_set_text(msg, "未检测到存储卡\n请插入 TF 卡后点击刷新");
        lv_obj_set_style_text_align(msg, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_color(msg, lv_color_hex(0x94A3B8), 0);
        return;
    }

    if (strcmp(g_cur_dir, "/sdcard") != 0) {
        lv_obj_t *up = lv_button_create(g_list);
        lv_obj_set_size(up, 324, 46);
        lv_obj_set_style_radius(up, 18, 0);
        lv_obj_set_style_bg_color(up, lv_color_hex(0x1E293B), 0);
        lv_obj_set_style_shadow_width(up, 0, 0);
        lv_obj_add_event_cb(up, on_up_dir_click, LV_EVENT_CLICKED, NULL);
        lv_obj_t *ul = lv_label_create(up);
        lv_label_set_text(ul, LV_SYMBOL_UP "  返回上级目录");
        lv_obj_set_style_text_color(ul, lv_color_hex(0xE2E8F0), 0);
        lv_obj_align(ul, LV_ALIGN_LEFT_MID, 10, 0);
    }

    TUYA_DIR dir = NULL;
    if (tkl_dir_open(g_cur_dir, &dir) != OPRT_OK || !dir) {
        lv_obj_t *err = lv_label_create(g_list);
        lv_label_set_text(err, "无法打开当前目录");
        lv_obj_set_style_text_color(err, lv_color_hex(0xF87171), 0);
        return;
    }

    TUYA_FILEINFO info = NULL;
    while (tkl_dir_read(dir, &info) == OPRT_OK && info && g_row_cnt < MAX_DIR_ROWS) {
        BOOL_T is_dir = FALSE;
        const char *name = NULL;
        tkl_dir_is_directory(info, &is_dir);
        tkl_dir_name(info, &name);
        if (!name || name[0] == '.') continue;

        file_row_t *r = &g_rows[g_row_cnt];
        snprintf(r->name, sizeof(r->name), "%s", name);
        r->is_dir = (is_dir == TRUE);
        if (!r->is_dir) {
            char full[256];
            snprintf(full, sizeof(full), "%s/%s", g_cur_dir, name);
            r->size = tkl_fgetsize(full);
            if (r->size < 0) r->size = 0;
        } else {
            r->size = 0;
        }

        lv_obj_t *btn = lv_button_create(g_list);
        lv_obj_set_size(btn, 324, 52);
        lv_obj_set_style_radius(btn, 18, 0);
        lv_obj_set_style_bg_color(btn, lv_color_hex(0x0F172A), 0);
        lv_obj_set_style_bg_color(btn, lv_color_hex(0x1E293B), LV_STATE_PRESSED);
        lv_obj_set_style_border_width(btn, 1, 0);
        lv_obj_set_style_border_color(btn, lv_color_hex(0x1E2E4A), 0);
        lv_obj_set_style_shadow_width(btn, 0, 0);
        lv_obj_add_event_cb(btn, on_row_click, LV_EVENT_CLICKED, (void *)(intptr_t)g_row_cnt);

        const char *ic = r->is_dir ? LV_SYMBOL_DIRECTORY :
                         has_ext(r->name, ".png")  ? LV_SYMBOL_IMAGE :
                         has_ext(r->name, ".wav")  ? LV_SYMBOL_AUDIO :
                         has_ext(r->name, ".tapp") ? LV_SYMBOL_DOWNLOAD : LV_SYMBOL_FILE;
        uint32_t col = r->is_dir ? 0xFBBF24 :
                       has_ext(r->name, ".png")  ? 0xF472B6 :
                       has_ext(r->name, ".wav")  ? 0x34D399 :
                       has_ext(r->name, ".tapp") ? 0x38BDF8 : 0xF1F5F9;

        lv_obj_t *nl = lv_label_create(btn);
        char line[96];
        if (r->is_dir) snprintf(line, sizeof(line), "%s  %.20s/", ic, r->name);
        else snprintf(line, sizeof(line), "%s  %.16s (%dKB)", ic, r->name, (r->size + 1023) / 1024);
        lv_label_set_text(nl, line);
        lv_obj_set_style_text_color(nl, lv_color_hex(col), 0);
        lv_obj_align(nl, LV_ALIGN_LEFT_MID, 8, 0);

        g_row_cnt++;
    }
    tkl_dir_close(dir);

    if (g_row_cnt == 0) {
        lv_obj_t *empty = lv_label_create(g_list);
        lv_label_set_text(empty, "（空文件夹）");
        lv_obj_set_style_text_color(empty, lv_color_hex(0x64748B), 0);
    }
    if (g_wrap) {
        lv_obj_update_layout(g_wrap);
        apply_files_curve();
    }
}

void tapp_sys_files_open(void)
{
    if (g_scr) tapp_sys_files_close();
    snprintf(g_cur_dir, sizeof(g_cur_dir), "/sdcard");

    g_scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(g_scr, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(g_scr, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(g_scr, 0, 0);
    lv_obj_remove_flag(g_scr, LV_OBJ_FLAG_SCROLLABLE);

    g_wrap = lv_obj_create(g_scr);
    lv_obj_remove_style_all(g_wrap);
    lv_obj_set_size(g_wrap, WATCH_SIZE, WATCH_SIZE);
    lv_obj_set_flex_flow(g_wrap, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(g_wrap, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_top(g_wrap, 52, 0);
    lv_obj_set_style_pad_bottom(g_wrap, 80, 0);
    lv_obj_set_style_pad_row(g_wrap, 8, 0);
    lv_obj_set_scroll_dir(g_wrap, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(g_wrap, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_event_cb(g_wrap, on_files_scroll, LV_EVENT_SCROLL, NULL);

    lv_obj_t *title = lv_label_create(g_wrap);
    lv_label_set_text(title, LV_SYMBOL_DIRECTORY "  文件管理");
    lv_obj_set_style_text_color(title, lv_color_hex(0xFBBF24), 0);

    g_path_lbl = lv_label_create(g_wrap);
    lv_label_set_text(g_path_lbl, g_cur_dir);
    lv_obj_set_style_text_color(g_path_lbl, lv_color_hex(0x38BDF8), 0);

    g_status_lbl = lv_label_create(g_wrap);
    lv_label_set_text(g_status_lbl, "点击图片 / 音频 / 安装包打开");
    lv_obj_set_style_text_color(g_status_lbl, lv_color_hex(0x64748B), 0);

    lv_obj_t *rbtn = lv_button_create(g_wrap);
    lv_obj_set_size(rbtn, 136, 34);
    lv_obj_set_style_radius(rbtn, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(rbtn, lv_color_hex(0x1E293B), 0);
    lv_obj_set_style_border_width(rbtn, 1, 0);
    lv_obj_set_style_border_color(rbtn, lv_color_hex(0x334155), 0);
    lv_obj_set_style_shadow_width(rbtn, 0, 0);
    lv_obj_add_event_cb(rbtn, on_remount_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t *rl = lv_label_create(rbtn);
    lv_label_set_text(rl, LV_SYMBOL_REFRESH " 刷新存储卡");
    lv_obj_center(rl);

    g_list = lv_obj_create(g_wrap);
    lv_obj_remove_style_all(g_list);
    lv_obj_set_size(g_list, 336, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(g_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(g_list, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(g_list, 8, 0);
    lv_obj_remove_flag(g_list, LV_OBJ_FLAG_SCROLLABLE);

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

    refresh_file_list();
    lv_screen_load(g_scr);
}
