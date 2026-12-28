#include "tapp_sdk.h"

#define CB_TOGGLE 1
#define SCREEN_SZ 466
#define CX        233
#define CY        233
#define NUM_PTS   48

static const int16_t k_sin32[32] = {
       0,   50,   98,  142,  181,  213,  237,  251,
     256,  251,  237,  213,  181,  142,   98,   50,
       0,  -50,  -98, -142, -181, -213, -237, -251,
    -256, -251, -237, -213, -181, -142,  -98,  -50
};

static int32_t g_running = 1;
static int32_t g_phase = 0;      /* 0=吸气(4s), 1=屏息(3s), 2=呼气(5s) */
static int32_t g_phase_ms = 0;
static int32_t g_cycles = 0;
static int32_t g_spin = 0;
static int32_t g_last_sec = -1;

static int32_t g_phase_lbl = -1;
static int32_t g_sec_lbl   = -1;
static int32_t g_cnt_lbl   = -1;
static int32_t g_btn       = -1;
static tapp_particle_t g_pts[NUM_PTS];

static void append_str(char *dst, int *p, const char *s) {
    while (*s) dst[(*p)++] = *s++;
    dst[*p] = '\0';
}

static void append_int(char *dst, int *p, int32_t v) {
    char tmp[16]; int n = 0;
    if (v <= 0) { dst[(*p)++] = '0'; dst[*p] = '\0'; return; }
    while (v > 0) { tmp[n++] = (char)('0' + (v % 10)); v /= 10; }
    for (int i = n - 1; i >= 0; i--) dst[(*p)++] = tmp[i];
    dst[*p] = '\0';
}

static void update_labels(void) {
    if (g_phase_lbl > 0) {
        if (!g_running) {
            sys_ui_set_text(g_phase_lbl, "已暂停");
            sys_ui_set_color(g_phase_lbl, 0x94A3B8);
        } else if (g_phase == 0) {
            sys_ui_set_text(g_phase_lbl, "缓缓吸气");
            sys_ui_set_color(g_phase_lbl, 0x67E8F9);
        } else if (g_phase == 1) {
            sys_ui_set_text(g_phase_lbl, "保持屏息");
            sys_ui_set_color(g_phase_lbl, 0xA5B4FC);
        } else {
            sys_ui_set_text(g_phase_lbl, "慢慢呼气");
            sys_ui_set_color(g_phase_lbl, 0x6EE7B7);
        }
    }
    if (g_cnt_lbl > 0) {
        char buf[36]; int p = 0;
        append_str(buf, &p, "已完成 ");
        append_int(buf, &p, g_cycles);
        append_str(buf, &p, " 轮呼吸");
        sys_ui_set_text(g_cnt_lbl, buf);
    }
}

static void render_frame(void) {
    sys_gfx_canvas_fade(206);

    int32_t prog = 0;
    uint16_t c_outer = tapp_rgb565(34, 211, 238);
    uint16_t c_inner = tapp_rgb565(165, 243, 252);
    if (g_phase == 0) {
        prog = (g_phase_ms * 1000) / 4000;
        if (prog > 1000) prog = 1000;
    } else if (g_phase == 1) {
        prog = 1000;
        c_outer = tapp_rgb565(129, 140, 248);
        c_inner = tapp_rgb565(224, 231, 255);
    } else {
        prog = 1000 - (g_phase_ms * 1000) / 5000;
        if (prog < 0) prog = 0;
        c_outer = tapp_rgb565(52, 211, 153);
        c_inner = tapp_rgb565(209, 250, 229);
    }

    int32_t r1 = 44 + (prog * 112) / 1000;
    int32_t r2 = 28 + (prog * 68) / 1000;
    g_spin = (g_spin + 1) & 31;

    for (int i = 0; i < 32; i++) {
        int a = (i + g_spin) & 31;
        int32_t cs = k_sin32[(a + 8) & 31];
        int32_t sn = k_sin32[a];
        g_pts[i].x = (int16_t)(CX + (r1 * cs) / 256);
        g_pts[i].y = (int16_t)(CY + (r1 * sn) / 256);
        g_pts[i].color = c_outer;
        g_pts[i].size = 3;
        g_pts[i].alpha = 240;
    }
    for (int i = 0; i < 16; i++) {
        int a = (i * 2 - g_spin) & 31;
        int32_t cs = k_sin32[(a + 8) & 31];
        int32_t sn = k_sin32[a];
        g_pts[32 + i].x = (int16_t)(CX + (r2 * cs) / 256);
        g_pts[32 + i].y = (int16_t)(CY + (r2 * sn) / 256);
        g_pts[32 + i].color = c_inner;
        g_pts[32 + i].size = 2;
        g_pts[32 + i].alpha = 220;
    }

    sys_gfx_render_particles(g_pts, (int32_t)sizeof(g_pts));
}

TAPP_EXPORT void app_on_launch(void) {}
TAPP_EXPORT void app_on_destroy(void) {}

TAPP_EXPORT void page_on_load(int32_t page_id, int32_t param) {
    (void)page_id; (void)param;
    sys_gfx_canvas_init(SCREEN_SZ, SCREEN_SZ);

    int32_t title = sys_ui_create_label(0, 0, "禅意呼吸");
    sys_ui_set_align(title, TAPP_ALIGN_TOP_MID, 0, 48);
    sys_ui_set_color(title, 0x67E8F9);

    g_phase_lbl = sys_ui_create_label(0, 0, "缓缓吸气");
    sys_ui_set_align(g_phase_lbl, TAPP_ALIGN_TOP_MID, 0, 74);
    sys_ui_set_color(g_phase_lbl, 0xF8FAFC);

    g_sec_lbl = sys_ui_create_label(0, 0, "4");
    sys_ui_set_font_size(g_sec_lbl, 28);
    sys_ui_set_align(g_sec_lbl, TAPP_ALIGN_CENTER, 0, 0);
    sys_ui_set_color(g_sec_lbl, 0x38BDF8);

    g_cnt_lbl = sys_ui_create_label(0, 0, "已完成 0 轮呼吸");
    sys_ui_set_align(g_cnt_lbl, TAPP_ALIGN_BOTTOM_MID, 0, -86);
    sys_ui_set_color(g_cnt_lbl, 0x94A3B8);

    g_btn = sys_ui_create_button(0, 0, 124, 38, "暂停");
    sys_ui_set_align(g_btn, TAPP_ALIGN_BOTTOM_MID, 0, -36);
    sys_ui_set_radius(g_btn, TAPP_RADIUS_CIRCLE);
    sys_ui_set_color(g_btn, 0x1E293B);
    sys_ui_set_border(g_btn, 1, 0x334155, 255);
    sys_ui_on_click(g_btn, CB_TOGGLE);

    update_labels();
    render_frame();
}

TAPP_EXPORT void on_ui_event(int32_t cb_id, int32_t event_type) {
    (void)event_type;
    if (cb_id == CB_TOGGLE) {
        g_running = !g_running;
        if (g_btn > 0) sys_ui_set_text(g_btn, g_running ? "暂停" : "继续");
        update_labels();
    }
}

TAPP_EXPORT void on_tick(uint32_t dt_ms) {
    if (!g_running) return;
    g_phase_ms += (int32_t)dt_ms;
    int32_t dur = (g_phase == 0) ? 4000 : (g_phase == 1) ? 3000 : 5000;
    if (g_phase_ms >= dur) {
        g_phase_ms = 0;
        g_phase = (g_phase + 1) % 3;
        if (g_phase == 0) { g_cycles++; sys_audio_play_tone(528, 70); }
        else if (g_phase == 1) sys_audio_play_tone(660, 50);
        else sys_audio_play_tone(440, 70);
        update_labels();
    }
    int32_t rem = (dur - g_phase_ms + 999) / 1000;
    if (rem < 1) rem = 1;
    if (rem != g_last_sec && g_sec_lbl > 0) {
        g_last_sec = rem;
        char sb[8]; int p = 0;
        append_int(sb, &p, rem);
        sys_ui_set_text(g_sec_lbl, sb);
    }
    render_frame();
}
