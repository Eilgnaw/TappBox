#include "tapp_sdk.h"

#define CB_KNOCK 1
#define CB_AUTO  2
#define CB_RESET 3

static int32_t g_merit = 0;
static int32_t g_auto = 0;
static int32_t g_auto_cnt = 0;
static int32_t g_shake_cd = 0;
static int32_t g_bounce = 0;
static int32_t g_prev_ax = 0, g_prev_ay = 0, g_prev_az = 0;
static int32_t g_has_prev = 0;

static int32_t g_merit_lbl = -1;
static int32_t g_float_lbl = -1;
static int32_t g_fish_btn  = -1;
static int32_t g_auto_btn  = -1;
static int32_t g_ring_arc  = -1;

static void append_str(char *dst, int *p, const char *s) {
    while (*s) dst[(*p)++] = *s++;
    dst[*p] = '\0';
}

static void append_int(char *dst, int *p, int32_t v) {
    char tmp[16]; int n = 0;
    if (v == 0) { dst[(*p)++] = '0'; dst[*p] = '\0'; return; }
    if (v < 0) { dst[(*p)++] = '-'; v = -v; }
    while (v > 0) { tmp[n++] = (char)('0' + (v % 10)); v /= 10; }
    for (int i = n - 1; i >= 0; i--) dst[(*p)++] = tmp[i];
    dst[*p] = '\0';
}

static int32_t parse_int(const char *s) {
    int32_t v = 0;
    while (*s >= '0' && *s <= '9') { v = v * 10 + (*s - '0'); s++; }
    return v;
}

static void refresh_merit(void) {
    char buf[48]; int p = 0;
    append_str(buf, &p, "累计功德：");
    append_int(buf, &p, g_merit);
    if (g_merit_lbl > 0) sys_ui_set_text(g_merit_lbl, buf);
    if (g_ring_arc > 0)  sys_ui_set_value(g_ring_arc, g_merit % 108);
}

static void do_knock(void) {
    g_merit++;
    g_bounce = 6;
    sys_audio_play_tone(620 + (g_merit % 3) * 35, 55);

    char num[16]; int p = 0;
    append_int(num, &p, g_merit);
    sys_sys_storage_set("merit", num);

    refresh_merit();
    if (g_fish_btn > 0) {
        sys_ui_set_color(g_fish_btn, 0xB45309);
        sys_ui_set_border(g_fish_btn, 3, 0xFDE68A, 255);
        sys_ui_set_pos(g_fish_btn, 155, 162, 0);
        sys_ui_set_pos(g_fish_btn, 155, 152, 130);
    }
    if (g_float_lbl > 0) {
        sys_ui_set_text(g_float_lbl, "功德 +1");
        sys_ui_set_pos(g_float_lbl, 200, 128, 0);
        sys_ui_set_pos(g_float_lbl, 200, 96, 300);
    }
}

TAPP_EXPORT void app_on_launch(void) {
    char saved[16];
    if (sys_sys_storage_get("merit", saved, sizeof(saved)) > 0) {
        g_merit = parse_int(saved);
    }
}

TAPP_EXPORT void app_on_destroy(void) {}

TAPP_EXPORT void page_on_load(int32_t page_id, int32_t param) {
    (void)page_id; (void)param;

    /* Full 360-deg 108-bead outer Zen progress arc */
    g_ring_arc = sys_ui_create_arc(0, 0, 424, 0, 108);
    sys_ui_set_align(g_ring_arc, TAPP_ALIGN_CENTER, 0, 0);
    sys_ui_set_arc_style(g_ring_arc, 6, 0x1C1917, 270, 360);
    sys_ui_set_color(g_ring_arc, 0xF59E0B);

    int32_t title = sys_ui_create_label(0, 0, "功德木鱼");
    sys_ui_set_align(title, TAPP_ALIGN_TOP_MID, 0, 48);
    sys_ui_set_color(title, 0xFBBF24);

    g_merit_lbl = sys_ui_create_label(0, 0, "累计功德：0");
    sys_ui_set_align(g_merit_lbl, TAPP_ALIGN_TOP_MID, 0, 74);
    sys_ui_set_color(g_merit_lbl, 0xF8FAFC);

    g_float_lbl = sys_ui_create_label(200, 112, "");
    sys_ui_set_color(g_float_lbl, 0xFDE68A);

    /* True circular wooden fish pad */
    g_fish_btn = sys_ui_create_button(155, 152, 156, 156, "轻敲木鱼");
    sys_ui_set_radius(g_fish_btn, TAPP_RADIUS_CIRCLE);
    sys_ui_set_color(g_fish_btn, 0x78350F);
    sys_ui_set_border(g_fish_btn, 2, 0xF59E0B, 220);
    sys_ui_on_click(g_fish_btn, CB_KNOCK);

    /* Circular-safe bottom controls */
    g_auto_btn = sys_ui_create_button(0, 0, 112, 38, "自动：关");
    sys_ui_set_align(g_auto_btn, TAPP_ALIGN_TOP_MID, -56, 338);
    sys_ui_set_radius(g_auto_btn, TAPP_RADIUS_CIRCLE);
    sys_ui_set_color(g_auto_btn, 0x1E293B);
    sys_ui_set_border(g_auto_btn, 1, 0x334155, 255);
    sys_ui_on_click(g_auto_btn, CB_AUTO);

    int32_t rst = sys_ui_create_button(0, 0, 88, 38, "清零");
    sys_ui_set_align(rst, TAPP_ALIGN_TOP_MID, 54, 338);
    sys_ui_set_radius(rst, TAPP_RADIUS_CIRCLE);
    sys_ui_set_color(rst, 0x7F1D1D);
    sys_ui_on_click(rst, CB_RESET);

    int32_t tip = sys_ui_create_label(0, 0, "点击木鱼或摇晃手表敲击");
    sys_ui_set_align(tip, TAPP_ALIGN_BOTTOM_MID, 0, -48);
    sys_ui_set_color(tip, 0x64748B);

    refresh_merit();
}

TAPP_EXPORT void on_ui_event(int32_t cb_id, int32_t event_type) {
    (void)event_type;
    if (cb_id == CB_KNOCK) {
        do_knock();
    } else if (cb_id == CB_AUTO) {
        g_auto = !g_auto;
        g_auto_cnt = 0;
        if (g_auto_btn > 0) {
            sys_ui_set_text(g_auto_btn, g_auto ? "自动：开" : "自动：关");
            sys_ui_set_color(g_auto_btn, g_auto ? 0x059669 : 0x1E293B);
        }
    } else if (cb_id == CB_RESET) {
        g_merit = 0;
        sys_sys_storage_set("merit", "0");
        refresh_merit();
    }
}

TAPP_EXPORT void on_tick(uint32_t dt_ms) {
    (void)dt_ms;
    if (g_bounce > 0) {
        g_bounce--;
        if (g_bounce == 0 && g_fish_btn > 0) {
            sys_ui_set_color(g_fish_btn, 0x78350F);
            sys_ui_set_border(g_fish_btn, 2, 0xF59E0B, 220);
        }
    }
    if (g_shake_cd > 0) g_shake_cd--;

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
            g_shake_cd = 10;
            do_knock();
        }
    }
    if (g_auto) {
        g_auto_cnt++;
        if (g_auto_cnt >= 22) { g_auto_cnt = 0; do_knock(); }
    }
}
