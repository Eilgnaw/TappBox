#include "tapp_sdk.h"

#define NUM_DOTS 72

static tapp_particle_t g_pts[NUM_DOTS];
static float           g_phase = 0.0f;
static float           g_smooth_lvl = 8.0f;
static int32_t         g_lvl_lbl = -1;

static const int16_t g_sin36[36] = {
       0,  174,  342,  500,  643,  766,  866,  940,  985,
    1000,  985,  940,  866,  766,  643,  500,  342,  174,
       0, -174, -342, -500, -643, -766, -866, -940, -985,
   -1000, -985, -940, -866, -766, -643, -500, -342, -174
};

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

TAPP_EXPORT void app_on_launch(void) {
    sys_gfx_canvas_init(TAPP_SCREEN_W, TAPP_SCREEN_H);
    sys_audio_mic_start();
}

TAPP_EXPORT void app_on_destroy(void) {
    sys_audio_mic_stop();
}

TAPP_EXPORT void page_on_load(int32_t page_id, int32_t param) {
    (void)page_id; (void)param;
    int32_t t = sys_ui_create_label(0, 0, "声波雷达");
    sys_ui_set_align(t, TAPP_ALIGN_TOP_MID, 0, 48);
    sys_ui_set_color(t, 0x38BDF8);

    int32_t pill = sys_ui_create_rect(0, 0, 146, 32, 0x0F172A);
    sys_ui_set_align(pill, TAPP_ALIGN_BOTTOM_MID, 0, -52);
    sys_ui_set_radius(pill, TAPP_RADIUS_CIRCLE);
    sys_ui_set_border(pill, 1, 0x1E2E4A, 255);

    g_lvl_lbl = sys_ui_create_label(0, 0, "音量：0%");
    sys_ui_set_align(g_lvl_lbl, TAPP_ALIGN_BOTTOM_MID, 0, -60);
    sys_ui_set_color(g_lvl_lbl, 0x34D399);

    int32_t tip = sys_ui_create_label(0, 0, "说话或拍手感受声纹脉冲");
    sys_ui_set_align(tip, TAPP_ALIGN_BOTTOM_MID, 0, -24);
    sys_ui_set_color(tip, 0x64748B);
}

TAPP_EXPORT void on_tick(uint32_t dt_ms) {
    (void)dt_ms;
    int32_t lvl = sys_audio_mic_get_level();
    g_smooth_lvl = g_smooth_lvl * 0.72f + (float)lvl * 0.28f;
    g_phase += 0.35f + g_smooth_lvl * 0.015f;
    int32_t rot = ((int32_t)g_phase) % 36;

    float r1 = 55.0f + g_smooth_lvl * 1.45f;
    float r2 = 95.0f + g_smooth_lvl * 1.15f;
    if (r1 > 195.0f) r1 = 195.0f;
    if (r2 > 218.0f) r2 = 218.0f;

    uint16_t c1 = (g_smooth_lvl > 55.0f) ? tapp_rgb565(244, 114, 182)
                : (g_smooth_lvl > 25.0f) ? tapp_rgb565(56, 189, 248)
                                         : tapp_rgb565(52, 211, 153);
    uint16_t c2 = tapp_rgb565(168, 85, 247);

    for (int i = 0; i < 36; i++) {
        int idx = (i + rot) % 36;
        int cidx = (idx + 9) % 36;
        float wobble = ((i & 1) ? 1.0f : -1.0f) * (g_smooth_lvl * 0.25f);
        g_pts[i].x = (int16_t)(233 + ((int32_t)(r1 + wobble) * g_sin36[cidx]) / 1000);
        g_pts[i].y = (int16_t)(233 + ((int32_t)(r1 + wobble) * g_sin36[idx]) / 1000);
        g_pts[i].color = c1;
        g_pts[i].size = (g_smooth_lvl > 35.0f) ? 4 : 3;
        g_pts[i].alpha = 240;

        int idx2 = (36 - i + rot) % 36;
        int cidx2 = (idx2 + 9) % 36;
        g_pts[36 + i].x = (int16_t)(233 + ((int32_t)r2 * g_sin36[cidx2]) / 1000);
        g_pts[36 + i].y = (int16_t)(233 + ((int32_t)r2 * g_sin36[idx2]) / 1000);
        g_pts[36 + i].color = c2;
        g_pts[36 + i].size = 2;
        g_pts[36 + i].alpha = 200;
    }

    sys_gfx_canvas_fade(196);
    sys_gfx_render_particles(g_pts, (int32_t)sizeof(g_pts));

    if (g_lvl_lbl > 0) {
        char buf[32]; int p = 0;
        append_str(buf, &p, "音量：");
        append_int(buf, &p, lvl);
        append_str(buf, &p, "%");
        sys_ui_set_text(g_lvl_lbl, buf);
    }
}
