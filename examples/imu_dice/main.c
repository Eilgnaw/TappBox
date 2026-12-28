#include "tapp_sdk.h"

#define CB_ROLL 1

static uint32_t g_rng = 0xD1CE2026u;
static int32_t  g_d1 = 6, g_d2 = 6;
static int32_t  g_roll_ticks = 0;
static int32_t  g_shake_cd = 0;
static int32_t  g_prev_ax = 0, g_prev_ay = 0, g_prev_az = 0;
static int32_t  g_has_prev = 0;

static int32_t g_sum_lbl = -1;
static int32_t g_pip1[7];
static int32_t g_pip2[7];

static uint32_t rand_u32(void) {
    uint32_t x = g_rng;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    g_rng = x;
    return x;
}

static void append_str(char *dst, int *p, const char *s) {
    while (*s) dst[(*p)++] = *s++;
    dst[*p] = '\0';
}

static void append_int(char *dst, int *p, int32_t v) {
    char tmp[16]; int n = 0;
    if (v == 0) { dst[(*p)++] = '0'; dst[*p] = '\0'; return; }
    while (v > 0) { tmp[n++] = (char)('0' + (v % 10)); v /= 10; }
    for (int i = n - 1; i >= 0; i--) dst[(*p)++] = tmp[i];
    dst[*p] = '\0';
}

static const int32_t g_px[7] = { 18, 76, 18, 47, 76, 18, 76 };
static const int32_t g_py[7] = { 18, 18, 47, 47, 47, 76, 76 };
static const uint8_t g_mask[7] = { 0x00, 0x08, 0x41, 0x49, 0x63, 0x6B, 0x77 };

static void draw_die(int32_t *pips, int32_t bx, int32_t by, int32_t val) {
    uint8_t m = g_mask[(val >= 1 && val <= 6) ? val : 1];
    for (int i = 0; i < 7; i++) {
        if (pips[i] <= 0) continue;
        if (m & (1u << i)) {
            sys_ui_set_pos(pips[i], bx + g_px[i], by + g_py[i], 0);
            sys_ui_set_color(pips[i], (val == 1 || val == 4) ? 0xDC2626 : 0x0F172A);
        } else {
            sys_ui_set_pos(pips[i], -30, -30, 0);
        }
    }
}

static void refresh_dice(void) {
    draw_die(g_pip1, 106, 158, g_d1);
    draw_die(g_pip2, 248, 158, g_d2);
    if (g_sum_lbl > 0) {
        char buf[48]; int p = 0;
        append_str(buf, &p, "总点数：");
        append_int(buf, &p, g_d1 + g_d2);
        if (g_d1 == g_d2 && g_roll_ticks == 0) append_str(buf, &p, " · 豹子！");
        sys_ui_set_text(g_sum_lbl, buf);
    }
}

static void start_roll(void) {
    if (g_roll_ticks > 0) return;
    g_roll_ticks = 14;
    sys_audio_play_tone(520, 45);
}

TAPP_EXPORT void app_on_launch(void) {
    g_rng = (uint32_t)sys_sys_get_time_ms() ^ 0xD1CE2026u;
    if (g_rng == 0) g_rng = 1;
}

TAPP_EXPORT void app_on_destroy(void) {}

TAPP_EXPORT void page_on_load(int32_t page_id, int32_t param) {
    (void)page_id; (void)param;

    int32_t title = sys_ui_create_label(0, 0, "摇一摇骰子");
    sys_ui_set_align(title, TAPP_ALIGN_TOP_MID, 0, 48);
    sys_ui_set_color(title, 0x38BDF8);

    int32_t pill = sys_ui_create_rect(0, 0, 196, 34, 0x0F172A);
    sys_ui_set_align(pill, TAPP_ALIGN_TOP_MID, 0, 82);
    sys_ui_set_radius(pill, TAPP_RADIUS_CIRCLE);
    sys_ui_set_border(pill, 1, 0x1E2E4A, 255);

    g_sum_lbl = sys_ui_create_label(0, 0, "总点数：12");
    sys_ui_set_align(g_sum_lbl, TAPP_ALIGN_TOP_MID, 0, 90);
    sys_ui_set_color(g_sum_lbl, 0xFACC15);

    /* Two rounded ivory/amber dice */
    int32_t d1 = sys_ui_create_rect(106, 158, 112, 112, 0xF8FAFC);
    sys_ui_set_radius(d1, 22);
    sys_ui_set_border(d1, 2, 0xCBD5E1, 255);

    int32_t d2 = sys_ui_create_rect(248, 158, 112, 112, 0xFEF3C7);
    sys_ui_set_radius(d2, 22);
    sys_ui_set_border(d2, 2, 0xFDE68A, 255);

    /* True circular pips */
    for (int i = 0; i < 7; i++) {
        g_pip1[i] = sys_ui_create_rect(-30, -30, 18, 18, 0x0F172A);
        sys_ui_set_radius(g_pip1[i], TAPP_RADIUS_CIRCLE);
        g_pip2[i] = sys_ui_create_rect(-30, -30, 18, 18, 0x0F172A);
        sys_ui_set_radius(g_pip2[i], TAPP_RADIUS_CIRCLE);
    }

    int32_t btn = sys_ui_create_button(0, 0, 156, 44, "掷骰子");
    sys_ui_set_align(btn, TAPP_ALIGN_TOP_MID, 0, 312);
    sys_ui_set_radius(btn, TAPP_RADIUS_CIRCLE);
    sys_ui_set_color(btn, 0x2563EB);
    sys_ui_on_click(btn, CB_ROLL);

    int32_t tip = sys_ui_create_label(0, 0, "摇晃手表或点击掷骰");
    sys_ui_set_align(tip, TAPP_ALIGN_BOTTOM_MID, 0, -56);
    sys_ui_set_color(tip, 0x64748B);

    refresh_dice();
}

TAPP_EXPORT void on_ui_event(int32_t cb_id, int32_t event_type) {
    (void)event_type;
    if (cb_id == CB_ROLL) start_roll();
}

TAPP_EXPORT void on_tick(uint32_t dt_ms) {
    (void)dt_ms;
    if (g_shake_cd > 0) g_shake_cd--;

    if (g_roll_ticks > 0) {
        g_roll_ticks--;
        g_d1 = (int32_t)(rand_u32() % 6u) + 1;
        g_d2 = (int32_t)(rand_u32() % 6u) + 1;
        refresh_dice();
        if (g_roll_ticks == 0) sys_audio_play_tone(g_d1 == g_d2 ? 1046 : 784, 110);
        else if ((g_roll_ticks & 1) == 0) sys_audio_play_tone(380 + g_roll_ticks * 20, 25);
        return;
    }

    int32_t raw[6];
    if (sys_imu_read(raw, sizeof(raw)) == 0) {
        int32_t dax = raw[0] - g_prev_ax; if (dax < 0) dax = -dax;
        int32_t day = raw[1] - g_prev_ay; if (day < 0) day = -day;
        int32_t daz = raw[2] - g_prev_az; if (daz < 0) daz = -daz;
        int32_t gmag = (raw[3] < 0 ? -raw[3] : raw[3]) +
                       (raw[4] < 0 ? -raw[4] : raw[4]) +
                       (raw[5] < 0 ? -raw[5] : raw[5]);
        g_prev_ax = raw[0]; g_prev_ay = raw[1]; g_prev_az = raw[2];
        if (!g_has_prev) {
            g_has_prev = 1;
        } else if (g_shake_cd == 0 && (dax + day + daz > 650 || gmag > 1600)) {
            g_shake_cd = 18;
            start_roll();
        }
    }
}
