#include "tapp_sdk.h"

#define PAGE_HOME    0
#define PAGE_DETAILS 1

#define CB_INC       1
#define CB_DEC       2
#define CB_DETAILS   3
#define CB_TRAP      4
#define CB_PULSE     5
#define CB_BACK      6
#define CB_ANIMATE   7
#define CB_EXIT      8

static int32_t g_count = 30;
static int32_t g_arc_id = -1;
static int32_t g_val_lbl = -1;
static int32_t g_dot_id = -1;
static int32_t g_pulse_on = 0;

static int32_t g_anim_box = -1;
static int32_t g_anim_right = 0;

static void int_to_str(int32_t v, char *buf) {
    char tmp[16]; int n = 0;
    if (v == 0) { buf[0] = '0'; buf[1] = '\0'; return; }
    if (v < 0) { *buf++ = '-'; v = -v; }
    while (v > 0) { tmp[n++] = (char)('0' + (v % 10)); v /= 10; }
    for (int i = n - 1; i >= 0; i--) *buf++ = tmp[i];
    *buf = '\0';
}

static int32_t str_to_int(const char *s) {
    int32_t sign = 1, val = 0;
    if (*s == '-') { sign = -1; s++; }
    while (*s >= '0' && *s <= '9') { val = val * 10 + (*s - '0'); s++; }
    return val * sign;
}

static void append_str(char *dst, int *p, const char *s) {
    while (*s) dst[(*p)++] = *s++;
    dst[*p] = '\0';
}

static void save_and_refresh_home(void) {
    if (g_count < 0) g_count = 0;
    if (g_count > 100) g_count = 100;

    char num[16];
    int_to_str(g_count, num);
    sys_sys_storage_set("count", num);

    if (g_arc_id > 0) sys_ui_set_value(g_arc_id, g_count);
    if (g_val_lbl > 0) sys_ui_set_text(g_val_lbl, num);
}

TAPP_EXPORT void app_on_launch(void) {
    char saved[16];
    if (sys_sys_storage_get("count", saved, sizeof(saved)) > 0) g_count = str_to_int(saved);
}

TAPP_EXPORT void app_on_destroy(void) {}

TAPP_EXPORT void page_on_load(int32_t page_id, int32_t param) {
    if (page_id == PAGE_HOME) {
        int32_t title = sys_ui_create_label(0, 0, "界面与路由演示");
        sys_ui_set_align(title, TAPP_ALIGN_TOP_MID, 0, 48);
        sys_ui_set_color(title, 0x38BDF8);

        g_dot_id = sys_ui_create_rect(0, 0, 12, 12, 0x34D399);
        sys_ui_set_align(g_dot_id, TAPP_ALIGN_TOP_MID, 0, 74);
        sys_ui_set_radius(g_dot_id, TAPP_RADIUS_CIRCLE);
        sys_timer_set_interval(CB_PULSE, 700);

        g_arc_id = sys_ui_create_arc(0, 0, 178, 0, 100);
        sys_ui_set_align(g_arc_id, TAPP_ALIGN_TOP_MID, 0, 96);
        sys_ui_set_arc_style(g_arc_id, 12, 0x162236, 135, 270);

        g_val_lbl = sys_ui_create_label(0, 0, "30");
        sys_ui_set_font_size(g_val_lbl, 28);
        sys_ui_set_align(g_val_lbl, TAPP_ALIGN_TOP_MID, 0, 162);
        sys_ui_set_color(g_val_lbl, 0xF8FAFC);

        int32_t sub = sys_ui_create_label(0, 0, "持久化数值");
        sys_ui_set_align(sub, TAPP_ALIGN_TOP_MID, 0, 200);
        sys_ui_set_color(sub, 0x64748B);
        save_and_refresh_home();

        int32_t dec_btn = sys_ui_create_button(0, 0, 114, 42, "减少 10");
        sys_ui_set_align(dec_btn, TAPP_ALIGN_TOP_MID, -62, 286);
        sys_ui_set_radius(dec_btn, TAPP_RADIUS_CIRCLE);
        sys_ui_set_color(dec_btn, 0x334155);
        sys_ui_on_click(dec_btn, CB_DEC);

        int32_t inc_btn = sys_ui_create_button(0, 0, 114, 42, "增加 10");
        sys_ui_set_align(inc_btn, TAPP_ALIGN_TOP_MID, 62, 286);
        sys_ui_set_radius(inc_btn, TAPP_RADIUS_CIRCLE);
        sys_ui_set_color(inc_btn, 0x2563EB);
        sys_ui_on_click(inc_btn, CB_INC);

        int32_t det_btn = sys_ui_create_button(0, 0, 114, 40, "详情页 →");
        sys_ui_set_align(det_btn, TAPP_ALIGN_TOP_MID, -62, 342);
        sys_ui_set_radius(det_btn, TAPP_RADIUS_CIRCLE);
        sys_ui_set_color(det_btn, 0x7C3AED);
        sys_ui_on_click(det_btn, CB_DETAILS);

        int32_t trap_btn = sys_ui_create_button(0, 0, 114, 40, "异常恢复");
        sys_ui_set_align(trap_btn, TAPP_ALIGN_TOP_MID, 62, 342);
        sys_ui_set_radius(trap_btn, TAPP_RADIUS_CIRCLE);
        sys_ui_set_color(trap_btn, 0xDC2626);
        sys_ui_on_click(trap_btn, CB_TRAP);
    } else if (page_id == PAGE_DETAILS) {
        int32_t title = sys_ui_create_label(0, 0, "路由详情页");
        sys_ui_set_align(title, TAPP_ALIGN_TOP_MID, 0, 56);
        sys_ui_set_color(title, 0xA855F7);

        char msg[48], num[16];
        int p = 0;
        append_str(msg, &p, "传入参数：");
        int_to_str(param, num);
        append_str(msg, &p, num);
        int32_t info = sys_ui_create_label(0, 0, msg);
        sys_ui_set_align(info, TAPP_ALIGN_TOP_MID, 0, 96);
        sys_ui_set_color(info, 0xE2E8F0);

        int32_t track = sys_ui_create_rect(0, 0, 260, 62, 0x0F172A);
        sys_ui_set_align(track, TAPP_ALIGN_TOP_MID, 0, 146);
        sys_ui_set_radius(track, 20);
        sys_ui_set_border(track, 1, 0x1E2E4A, 255);

        g_anim_box = sys_ui_create_rect(114, 155, 76, 44, 0x38BDF8);
        sys_ui_set_radius(g_anim_box, 16);
        g_anim_right = 0;

        int32_t anim_btn = sys_ui_create_button(0, 0, 168, 42, "触发位移动画");
        sys_ui_set_align(anim_btn, TAPP_ALIGN_TOP_MID, 0, 238);
        sys_ui_set_radius(anim_btn, TAPP_RADIUS_CIRCLE);
        sys_ui_set_color(anim_btn, 0x0EA5E9);
        sys_ui_on_click(anim_btn, CB_ANIMATE);

        int32_t back_btn = sys_ui_create_button(0, 0, 112, 42, "← 返回");
        sys_ui_set_align(back_btn, TAPP_ALIGN_TOP_MID, -62, 304);
        sys_ui_set_radius(back_btn, TAPP_RADIUS_CIRCLE);
        sys_ui_set_color(back_btn, 0x475569);
        sys_ui_on_click(back_btn, CB_BACK);

        int32_t exit_btn = sys_ui_create_button(0, 0, 112, 42, "退出应用");
        sys_ui_set_align(exit_btn, TAPP_ALIGN_TOP_MID, 62, 304);
        sys_ui_set_radius(exit_btn, TAPP_RADIUS_CIRCLE);
        sys_ui_set_color(exit_btn, 0xB91C1C);
        sys_ui_on_click(exit_btn, CB_EXIT);
    }
}

TAPP_EXPORT void on_ui_event(int32_t cb_id, int32_t event_type) {
    (void)event_type;
    switch (cb_id) {
        case CB_INC:     g_count += 10; save_and_refresh_home(); break;
        case CB_DEC:     g_count -= 10; save_and_refresh_home(); break;
        case CB_DETAILS: sys_router_push(PAGE_DETAILS, g_count); break;
        case CB_TRAP:    __builtin_trap(); break;
        case CB_PULSE:
            g_pulse_on = !g_pulse_on;
            if (g_dot_id > 0) sys_ui_set_color(g_dot_id, g_pulse_on ? 0x34D399 : 0x064E3B);
            break;
        case CB_ANIMATE:
            g_anim_right = !g_anim_right;
            sys_ui_set_pos(g_anim_box, g_anim_right ? 276 : 114, 155, 300);
            break;
        case CB_BACK: sys_router_pop(); break;
        case CB_EXIT: sys_sys_exit(); break;
        default: break;
    }
}
