#include "tapp_sdk.h"

#define CB_PAD 1

/* States: 0=Idle, 1=Waiting(Red), 2=Go(Green), 3=Result */
static int32_t  g_state = 0;
static int32_t  g_wait_ms = 0;
static int32_t  g_go_time = 0;
static int32_t  g_best_ms = 0;
static uint32_t g_rng = 0x51A7F00Du;

static int32_t g_pad_btn  = -1;
static int32_t g_res_lbl  = -1;
static int32_t g_best_lbl = -1;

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
    if (v <= 0) { dst[(*p)++] = '0'; dst[*p] = '\0'; return; }
    while (v > 0) { tmp[n++] = (char)('0' + (v % 10)); v /= 10; }
    for (int i = n - 1; i >= 0; i--) dst[(*p)++] = tmp[i];
    dst[*p] = '\0';
}

static int32_t parse_int(const char *s) {
    int32_t v = 0;
    while (*s >= '0' && *s <= '9') { v = v * 10 + (*s - '0'); s++; }
    return v;
}

static void refresh_best(void) {
    if (g_best_lbl <= 0) return;
    char buf[40]; int p = 0;
    append_str(buf, &p, "最佳纪录：");
    if (g_best_ms > 0) {
        append_int(buf, &p, g_best_ms);
        append_str(buf, &p, " 毫秒");
    } else {
        append_str(buf, &p, "-- 毫秒");
    }
    sys_ui_set_text(g_best_lbl, buf);
}

TAPP_EXPORT void app_on_launch(void) {
    g_rng = (uint32_t)sys_sys_get_time_ms() ^ 0x51A7F00Du;
    if (g_rng == 0) g_rng = 1;
    char saved[16];
    if (sys_sys_storage_get("best", saved, sizeof(saved)) > 0) g_best_ms = parse_int(saved);
}

TAPP_EXPORT void app_on_destroy(void) {}

TAPP_EXPORT void page_on_load(int32_t page_id, int32_t param) {
    (void)page_id; (void)param;

    int32_t title = sys_ui_create_label(0, 0, "反应力测试");
    sys_ui_set_align(title, TAPP_ALIGN_TOP_MID, 0, 48);
    sys_ui_set_color(title, 0x38BDF8);

    g_best_lbl = sys_ui_create_label(0, 0, "最佳纪录：-- 毫秒");
    sys_ui_set_align(g_best_lbl, TAPP_ALIGN_TOP_MID, 0, 76);
    sys_ui_set_color(g_best_lbl, 0xFACC15);

    /* Giant centered circular target pad */
    g_pad_btn = sys_ui_create_button(0, 0, 206, 206, "点击开始");
    sys_ui_set_align(g_pad_btn, TAPP_ALIGN_CENTER, 0, 6);
    sys_ui_set_radius(g_pad_btn, TAPP_RADIUS_CIRCLE);
    sys_ui_set_color(g_pad_btn, 0x2563EB);
    sys_ui_set_border(g_pad_btn, 3, 0x60A5FA, 200);
    sys_ui_on_click(g_pad_btn, CB_PAD);

    g_res_lbl = sys_ui_create_label(0, 0, "变绿瞬间立刻点击圆盘");
    sys_ui_set_align(g_res_lbl, TAPP_ALIGN_BOTTOM_MID, 0, -54);
    sys_ui_set_color(g_res_lbl, 0x94A3B8);

    refresh_best();
}

TAPP_EXPORT void on_ui_event(int32_t cb_id, int32_t event_type) {
    (void)event_type;
    if (cb_id != CB_PAD) return;

    if (g_state == 0 || g_state == 3) {
        g_state = 1;
        g_wait_ms = 1400 + (int32_t)(rand_u32() % 2600u);
        sys_ui_set_color(g_pad_btn, 0x991B1B);
        sys_ui_set_border(g_pad_btn, 3, 0xF87171, 200);
        sys_ui_set_text(g_pad_btn, "等待变绿...");
        sys_ui_set_text(g_res_lbl, "保持专注，切勿抢跑");
        sys_ui_set_color(g_res_lbl, 0xFCA5A5);
        sys_audio_play_tone(330, 35);
    } else if (g_state == 1) {
        g_state = 3;
        sys_ui_set_color(g_pad_btn, 0xD97706);
        sys_ui_set_border(g_pad_btn, 3, 0xFDE68A, 200);
        sys_ui_set_text(g_pad_btn, "太早啦！");
        sys_ui_set_text(g_res_lbl, "点击圆盘重新测试");
        sys_ui_set_color(g_res_lbl, 0xFBBF24);
        sys_audio_play_tone(200, 140);
    } else if (g_state == 2) {
        int32_t dt = sys_sys_get_time_ms() - g_go_time;
        if (dt < 1) dt = 1;
        g_state = 3;
        sys_ui_set_color(g_pad_btn, 0x0284C7);
        sys_ui_set_border(g_pad_btn, 3, 0x38BDF8, 220);
        char b1[32]; int p = 0;
        append_int(b1, &p, dt);
        append_str(b1, &p, " 毫秒");
        sys_ui_set_text(g_pad_btn, b1);

        if (g_best_ms == 0 || dt < g_best_ms) {
            g_best_ms = dt;
            char sv[16]; int sp = 0;
            append_int(sv, &sp, dt);
            sys_sys_storage_set("best", sv);
            refresh_best();
            sys_ui_set_text(g_res_lbl, "刷新纪录！点击再来一次");
            sys_ui_set_color(g_res_lbl, 0x34D399);
            sys_audio_play_tone(1046, 120);
        } else {
            sys_ui_set_text(g_res_lbl, "表现不错！点击再试一次");
            sys_ui_set_color(g_res_lbl, 0x94A3B8);
            sys_audio_play_tone(784, 80);
        }
    }
}

TAPP_EXPORT void on_tick(uint32_t dt_ms) {
    if (g_state == 1) {
        g_wait_ms -= (int32_t)dt_ms;
        if (g_wait_ms <= 0) {
            g_state = 2;
            g_go_time = sys_sys_get_time_ms();
            sys_ui_set_color(g_pad_btn, 0x10B981);
            sys_ui_set_border(g_pad_btn, 3, 0x6EE7B7, 255);
            sys_ui_set_text(g_pad_btn, "立刻点击！");
            sys_ui_set_text(g_res_lbl, "就是现在！");
            sys_ui_set_color(g_res_lbl, 0x34D399);
            sys_audio_play_tone(880, 45);
        }
    }
}
