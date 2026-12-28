#include "tapp_sdk.h"

#define CX 233
#define CY 226

static int32_t g_ball = -1;
static int32_t g_acc_lbl = -1;
static int32_t g_gyr_lbl = -1;
static int32_t g_tilt_lbl = -1;
static int32_t g_status_lbl = -1;

static float   g_bx = 233.0f;
static float   g_by = 226.0f;
static float   g_vx = 0.0f;
static float   g_vy = 0.0f;
static int32_t g_shake_cd = 0;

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

TAPP_EXPORT void app_on_launch(void) {}
TAPP_EXPORT void app_on_destroy(void) {}

TAPP_EXPORT void page_on_load(int32_t page_id, int32_t param) {
    (void)page_id; (void)param;

    int32_t title = sys_ui_create_label(0, 0, "六轴水平仪");
    sys_ui_set_align(title, TAPP_ALIGN_TOP_MID, 0, 46);
    sys_ui_set_color(title, 0x38BDF8);

    g_status_lbl = sys_ui_create_label(0, 0, sys_imu_is_ready() ? "陀螺仪在线 · 水平校准" : "未检测到六轴传感器");
    sys_ui_set_align(g_status_lbl, TAPP_ALIGN_TOP_MID, 0, 72);
    sys_ui_set_color(g_status_lbl, sys_imu_is_ready() ? 0x34D399 : 0xF87171);

    /* Full 360-deg concentric spirit-level target rings */
    int32_t outer = sys_ui_create_arc(CX - 122, CY - 122, 244, 0, 100);
    sys_ui_set_arc_style(outer, 3, 0x1E2E4A, 270, 360);
    sys_ui_set_color(outer, 0x1E2E4A);
    sys_ui_set_value(outer, 100);

    int32_t mid = sys_ui_create_arc(CX - 78, CY - 78, 156, 0, 100);
    sys_ui_set_arc_style(mid, 2, 0x162236, 270, 360);
    sys_ui_set_color(mid, 0x162236);
    sys_ui_set_value(mid, 100);

    int32_t inner = sys_ui_create_arc(CX - 34, CY - 34, 68, 0, 100);
    sys_ui_set_arc_style(inner, 2, 0x334155, 270, 360);
    sys_ui_set_color(inner, 0x334155);
    sys_ui_set_value(inner, 100);

    /* Crosshair center lines */
    sys_ui_create_rect(CX - 12, CY - 1, 24, 2, 0x475569);
    sys_ui_create_rect(CX - 1, CY - 12, 2, 24, 0x475569);

    /* True circular glowing spirit bubble */
    g_ball = sys_ui_create_rect(CX - 18, CY - 18, 36, 36, 0x34D399);
    sys_ui_set_radius(g_ball, TAPP_RADIUS_CIRCLE);
    sys_ui_set_border(g_ball, 2, 0xFFFFFF, 160);

    g_tilt_lbl = sys_ui_create_label(0, 0, "横滚 0° · 俯仰 0° · 26℃");
    sys_ui_set_align(g_tilt_lbl, TAPP_ALIGN_BOTTOM_MID, 0, -78);
    sys_ui_set_color(g_tilt_lbl, 0xF8FAFC);

    g_acc_lbl = sys_ui_create_label(0, 0, "加速度：0, 0, 1000");
    sys_ui_set_align(g_acc_lbl, TAPP_ALIGN_BOTTOM_MID, 0, -54);
    sys_ui_set_color(g_acc_lbl, 0x94A3B8);

    g_gyr_lbl = sys_ui_create_label(0, 0, "角速度：0, 0, 0");
    sys_ui_set_align(g_gyr_lbl, TAPP_ALIGN_BOTTOM_MID, 0, -32);
    sys_ui_set_color(g_gyr_lbl, 0x64748B);
}

TAPP_EXPORT void on_tick(uint32_t dt_ms) {
    (void)dt_ms;
    if (g_shake_cd > 0) g_shake_cd--;

    int32_t raw[6] = { 0, 0, 1000, 0, 0, 0 };
    int32_t tilt[2] = { 0, 0 };
    if (sys_imu_read(raw, sizeof(raw)) != 0) return;
    sys_imu_get_tilt(tilt, sizeof(tilt));

    float ax = (float)raw[0] / 1000.0f;
    float ay = (float)raw[1] / 1000.0f;
    g_vx = (g_vx + ay * 4.2f) * 0.88f;
    g_vy = (g_vy - ax * 4.2f) * 0.88f;
    g_bx += g_vx;
    g_by += g_vy;

    float dx = g_bx - (float)CX;
    float dy = g_by - (float)CY;
    float r2 = dx * dx + dy * dy;
    const float max_r = 102.0f;
    if (r2 > max_r * max_r) {
        float x = max_r;
        for (int i = 0; i < 4; i++) x = 0.5f * (x + r2 / x);
        if (x > 1.0f) {
            g_bx = (float)CX + dx * (max_r / x);
            g_by = (float)CY + dy * (max_r / x);
            g_vx *= -0.35f;
            g_vy *= -0.35f;
        }
    }

    if (g_ball > 0) {
        sys_ui_set_pos(g_ball, (int32_t)g_bx - 18, (int32_t)g_by - 18, 0);
        int32_t centered = (r2 < 24.0f * 24.0f);
        sys_ui_set_color(g_ball, centered ? 0x34D399 : 0x38BDF8);
    }

    int32_t mag = (raw[0] < 0 ? -raw[0] : raw[0]) +
                  (raw[1] < 0 ? -raw[1] : raw[1]) +
                  (raw[2] < 0 ? -raw[2] : raw[2]);
    if (mag > 2200 && g_shake_cd == 0) {
        g_shake_cd = 20;
        sys_audio_play_tone(880, 90);
        if (g_ball > 0) sys_ui_set_color(g_ball, 0xFBBF24);
    }

    char buf[72];
    int p = 0;
    append_str(buf, &p, "横滚 ");
    append_int(buf, &p, tilt[0] / 10);
    append_str(buf, &p, "° · 俯仰 ");
    append_int(buf, &p, tilt[1] / 10);
    append_str(buf, &p, "° · ");
    append_int(buf, &p, sys_imu_get_temp() / 10);
    append_str(buf, &p, "℃");
    if (g_tilt_lbl > 0) sys_ui_set_text(g_tilt_lbl, buf);

    p = 0;
    append_str(buf, &p, "加速度：");
    append_int(buf, &p, raw[0]); append_str(buf, &p, ", ");
    append_int(buf, &p, raw[1]); append_str(buf, &p, ", ");
    append_int(buf, &p, raw[2]);
    if (g_acc_lbl > 0) sys_ui_set_text(g_acc_lbl, buf);

    p = 0;
    append_str(buf, &p, "角速度：");
    append_int(buf, &p, raw[3] / 10); append_str(buf, &p, ", ");
    append_int(buf, &p, raw[4] / 10); append_str(buf, &p, ", ");
    append_int(buf, &p, raw[5] / 10);
    if (g_gyr_lbl > 0) sys_ui_set_text(g_gyr_lbl, buf);
}
