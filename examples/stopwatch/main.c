#include "tapp_sdk.h"

#define CB_START 1
#define CB_LAP   2
#define CB_RESET 3

static int32_t g_running = 0;
static int32_t g_base_ms = 0;
static int32_t g_elapsed = 0;
static int32_t g_laps[3] = { 0, 0, 0 };
static int32_t g_lap_cnt = 0;

static int32_t g_arc = -1;
static int32_t g_time_lbl = -1;
static int32_t g_lap_lbl[3] = { -1, -1, -1 };
static int32_t g_start_btn = -1;

static void fmt_ms(char *out, int32_t ms) {
    int32_t mins = (ms / 60000) % 100;
    int32_t secs = (ms / 1000) % 60;
    int32_t cs   = (ms / 10) % 100;
    out[0] = (char)('0' + mins / 10);
    out[1] = (char)('0' + mins % 10);
    out[2] = ':';
    out[3] = (char)('0' + secs / 10);
    out[4] = (char)('0' + secs % 10);
    out[5] = '.';
    out[6] = (char)('0' + cs / 10);
    out[7] = (char)('0' + cs % 10);
    out[8] = '\0';
}

static void append_str(char *dst, int *p, const char *s) {
    while (*s) dst[(*p)++] = *s++;
    dst[*p] = '\0';
}

static void refresh_ui(void) {
    char tbuf[12];
    fmt_ms(tbuf, g_elapsed);
    if (g_time_lbl > 0) sys_ui_set_text(g_time_lbl, tbuf);
    if (g_arc > 0) sys_ui_set_value(g_arc, (g_elapsed / 100) % 600);
}

static void refresh_laps(void) {
    for (int i = 0; i < 3; i++) {
        if (g_lap_lbl[i] <= 0) continue;
        if (i < g_lap_cnt) {
            char line[32], tbuf[12];
            int p = 0;
            append_str(line, &p, "计次 ");
            line[p++] = (char)('1' + i);
            append_str(line, &p, "   ");
            fmt_ms(tbuf, g_laps[i]);
            append_str(line, &p, tbuf);
            sys_ui_set_text(g_lap_lbl[i], line);
        } else {
            sys_ui_set_text(g_lap_lbl[i], "");
        }
    }
}

TAPP_EXPORT void app_on_launch(void) {}
TAPP_EXPORT void app_on_destroy(void) {}

TAPP_EXPORT void page_on_load(int32_t page_id, int32_t param) {
    (void)page_id; (void)param;

    /* Full 360-deg chronograph bezel sweep ring */
    g_arc = sys_ui_create_arc(0, 0, 430, 0, 600);
    sys_ui_set_align(g_arc, TAPP_ALIGN_CENTER, 0, 0);
    sys_ui_set_arc_style(g_arc, 6, 0x111C2E, 270, 360);
    sys_ui_set_color(g_arc, 0x38BDF8);

    int32_t title = sys_ui_create_label(0, 0, "专业秒表");
    sys_ui_set_align(title, TAPP_ALIGN_TOP_MID, 0, 56);
    sys_ui_set_color(title, 0x94A3B8);

    g_time_lbl = sys_ui_create_label(0, 0, "00:00.00");
    sys_ui_set_font_size(g_time_lbl, 48);
    sys_ui_set_align(g_time_lbl, TAPP_ALIGN_TOP_MID, 0, 98);
    sys_ui_set_color(g_time_lbl, 0xF8FAFC);

    for (int i = 0; i < 3; i++) {
        g_lap_lbl[i] = sys_ui_create_label(0, 0, "");
        sys_ui_set_align(g_lap_lbl[i], TAPP_ALIGN_TOP_MID, 0, 174 + i * 24);
        sys_ui_set_color(g_lap_lbl[i], 0x34D399);
    }

    /* Circular-safe curved button layout */
    g_start_btn = sys_ui_create_button(0, 0, 118, 44, "开始");
    sys_ui_set_align(g_start_btn, TAPP_ALIGN_TOP_MID, -64, 268);
    sys_ui_set_radius(g_start_btn, TAPP_RADIUS_CIRCLE);
    sys_ui_set_color(g_start_btn, 0x059669);
    sys_ui_on_click(g_start_btn, CB_START);

    int32_t lap = sys_ui_create_button(0, 0, 118, 44, "计次");
    sys_ui_set_align(lap, TAPP_ALIGN_TOP_MID, 64, 268);
    sys_ui_set_radius(lap, TAPP_RADIUS_CIRCLE);
    sys_ui_set_color(lap, 0x2563EB);
    sys_ui_on_click(lap, CB_LAP);

    int32_t rst = sys_ui_create_button(0, 0, 124, 38, "复位");
    sys_ui_set_align(rst, TAPP_ALIGN_TOP_MID, 0, 328);
    sys_ui_set_radius(rst, TAPP_RADIUS_CIRCLE);
    sys_ui_set_color(rst, 0x334155);
    sys_ui_on_click(rst, CB_RESET);

    refresh_ui();
}

TAPP_EXPORT void on_ui_event(int32_t cb_id, int32_t event_type) {
    (void)event_type;
    if (cb_id == CB_START) {
        if (!g_running) {
            g_running = 1;
            g_base_ms = sys_sys_get_time_ms() - g_elapsed;
            sys_ui_set_text(g_start_btn, "暂停");
            sys_ui_set_color(g_start_btn, 0xD97706);
            sys_audio_play_tone(784, 40);
        } else {
            g_running = 0;
            sys_ui_set_text(g_start_btn, "开始");
            sys_ui_set_color(g_start_btn, 0x059669);
            sys_audio_play_tone(523, 40);
        }
    } else if (cb_id == CB_LAP) {
        if (g_elapsed > 0) {
            if (g_lap_cnt < 3) {
                g_laps[g_lap_cnt++] = g_elapsed;
            } else {
                g_laps[0] = g_laps[1];
                g_laps[1] = g_laps[2];
                g_laps[2] = g_elapsed;
            }
            refresh_laps();
            sys_audio_play_tone(988, 30);
        }
    } else if (cb_id == CB_RESET) {
        g_running = 0;
        g_elapsed = 0;
        g_lap_cnt = 0;
        sys_ui_set_text(g_start_btn, "开始");
        sys_ui_set_color(g_start_btn, 0x059669);
        refresh_ui();
        refresh_laps();
        sys_audio_play_tone(392, 40);
    }
}

TAPP_EXPORT void on_tick(uint32_t dt_ms) {
    (void)dt_ms;
    if (!g_running) return;
    g_elapsed = sys_sys_get_time_ms() - g_base_ms;
    refresh_ui();
}
