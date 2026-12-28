#include "tapp_sdk.h"

#define CB_BTN_TALK   1
#define CB_BTN_BREAK  2
#define CB_BTN_TTS    3
#define CB_AI_EVENT   10
#define CB_TTS_EVENT  11

static int32_t g_lbl_status = -1;
static int32_t g_lbl_orb    = -1;
static int32_t g_lbl_user   = -1;
static int32_t g_lbl_ai     = -1;
static int32_t g_arc_outer  = -1;
static int32_t g_orb_core   = -1;
static int32_t g_btn_talk   = -1;

static int32_t g_state      = TAPP_AI_STATE_IDLE;
static int32_t g_phase      = 0;
static int32_t g_listening  = 0;
static int32_t g_touch_down = 0;

static char g_user_buf[256];
static char g_ai_buf[512];
static char g_disp_buf[180];

static void format_prefixed(const char *prefix, const char *src, char *out, int32_t out_sz) {
    int32_t o = 0;
    while (*prefix && o < out_sz - 1) out[o++] = *prefix++;
    if (!src || !src[0]) { out[o] = '\0'; return; }
    const unsigned char *p = (const unsigned char *)src;
    while (*p && o < out_sz - 4) {
        if (*p == '\r') { p++; continue; }
        out[o++] = (char)*p++;
    }
    out[o] = '\0';
}

static void update_status_ui(int32_t st) {
    g_state = st;
    if (st == TAPP_AI_STATE_LISTENING) {
        g_listening = 1;
        sys_ui_set_text(g_lbl_status, "正在聆听 · 点圆环结束");
        sys_ui_set_color(g_lbl_status, 0x34D399);
        sys_ui_set_color(g_arc_outer, 0x34D399);
        sys_ui_set_border(g_orb_core, 2, 0x34D399, 180);
        sys_ui_set_text(g_lbl_orb, "聆听中");
        sys_ui_set_color(g_lbl_orb, 0x34D399);
        sys_ui_set_text(g_btn_talk, "结束说话");
        sys_ui_set_color(g_btn_talk, 0xDC2626);
    } else if (st == TAPP_AI_STATE_THINKING) {
        g_listening = 0;
        sys_ui_set_text(g_lbl_status, "思考中 · 点击随时打断");
        sys_ui_set_color(g_lbl_status, 0xFBBF24);
        sys_ui_set_color(g_arc_outer, 0xFBBF24);
        sys_ui_set_border(g_orb_core, 2, 0xFBBF24, 180);
        sys_ui_set_text(g_lbl_orb, "思考中");
        sys_ui_set_color(g_lbl_orb, 0xFBBF24);
        sys_ui_set_text(g_btn_talk, "打断说话");
        sys_ui_set_color(g_btn_talk, 0xD97706);
    } else if (st == TAPP_AI_STATE_SPEAKING) {
        g_listening = 0;
        sys_ui_set_text(g_lbl_status, "语音播报中 · 点击可打断");
        sys_ui_set_color(g_lbl_status, 0x38BDF8);
        sys_ui_set_color(g_arc_outer, 0x38BDF8);
        sys_ui_set_border(g_orb_core, 2, 0x38BDF8, 180);
        sys_ui_set_text(g_lbl_orb, "播报中");
        sys_ui_set_color(g_lbl_orb, 0x38BDF8);
        sys_ui_set_text(g_btn_talk, "打断说话");
        sys_ui_set_color(g_btn_talk, 0xD97706);
    } else if (st == TAPP_AI_STATE_NO_PID) {
        g_listening = 0;
        sys_ui_set_text(g_lbl_status, "未配置涂鸦产品 PID");
        sys_ui_set_color(g_lbl_status, 0xF97316);
        sys_ui_set_text(g_lbl_orb, "未配置");
    } else if (st == TAPP_AI_STATE_OFFLINE) {
        g_listening = 0;
        sys_ui_set_text(g_lbl_status, "未连接无线网络");
        sys_ui_set_color(g_lbl_status, 0xEF4444);
        sys_ui_set_text(g_lbl_orb, "离线");
    } else if (st == TAPP_AI_STATE_UNBOUND) {
        g_listening = 0;
        sys_ui_set_text(g_lbl_status, "等待涂鸦云端绑定...");
        sys_ui_set_color(g_lbl_status, 0xFBBF24);
        sys_ui_set_text(g_lbl_orb, "待绑定");
    } else if (st == TAPP_AI_STATE_ERROR) {
        g_listening = 0;
        sys_ui_set_text(g_lbl_status, "对话连接异常");
        sys_ui_set_color(g_lbl_status, 0xEF4444);
        sys_ui_set_text(g_lbl_orb, "异常");
    } else {
        g_listening = 0;
        sys_ui_set_text(g_lbl_status, "就绪 · 说“你好涂鸦”唤醒");
        sys_ui_set_color(g_lbl_status, 0x94A3B8);
        sys_ui_set_color(g_arc_outer, 0x38BDF8);
        sys_ui_set_border(g_orb_core, 1, 0x1E3A5F, 220);
        sys_ui_set_text(g_lbl_orb, "点此说话");
        sys_ui_set_color(g_lbl_orb, 0xE2E8F0);
        sys_ui_set_text(g_btn_talk, "开始说话");
        sys_ui_set_color(g_btn_talk, 0x2563EB);
    }
}

TAPP_EXPORT void app_on_launch(void) {}
TAPP_EXPORT void app_on_destroy(void) {
    sys_ai_interrupt();
    sys_ai_kws_enable(0);
    sys_audio_mic_stop();
}

TAPP_EXPORT void page_on_load(int32_t page_id, int32_t param) {
    (void)page_id; (void)param;

    g_lbl_status = sys_ui_create_label(0, 0, "就绪 · 说“你好涂鸦”唤醒");
    sys_ui_set_align(g_lbl_status, TAPP_ALIGN_TOP_MID, 0, 48);
    sys_ui_set_color(g_lbl_status, 0x94A3B8);

    /* Center glowing 360-deg voice orb */
    g_arc_outer = sys_ui_create_arc(0, 0, 114, 0, 100);
    sys_ui_set_align(g_arc_outer, TAPP_ALIGN_TOP_MID, 0, 76);
    sys_ui_set_arc_style(g_arc_outer, 7, 0x111C2E, 270, 360);
    sys_ui_set_value(g_arc_outer, 18);

    g_orb_core = sys_ui_create_rect(0, 0, 88, 88, 0x0B1528);
    sys_ui_set_align(g_orb_core, TAPP_ALIGN_TOP_MID, 0, 89);
    sys_ui_set_radius(g_orb_core, TAPP_RADIUS_CIRCLE);
    sys_ui_set_border(g_orb_core, 1, 0x1E3A5F, 220);

    g_lbl_orb = sys_ui_create_label(0, 0, "点此说话");
    sys_ui_set_align(g_lbl_orb, TAPP_ALIGN_TOP_MID, 0, 124);
    sys_ui_set_color(g_lbl_orb, 0xE2E8F0);

    /* Glass dialogue cards centered safely at equator */
    int32_t ubox = sys_ui_create_rect(0, 0, 324, 58, 0x0F172A);
    sys_ui_set_align(ubox, TAPP_ALIGN_TOP_MID, 0, 200);
    sys_ui_set_radius(ubox, 18);
    sys_ui_set_border(ubox, 1, 0x1E2E4A, 255);

    g_lbl_user = sys_ui_create_label(84, 210, "我：点击上方圆环或呼唤“你好涂鸦”");
    sys_ui_set_text_width(g_lbl_user, 298, 0);
    sys_ui_set_color(g_lbl_user, 0xE2E8F0);

    int32_t abox = sys_ui_create_rect(0, 0, 324, 82, 0x0B1A30);
    sys_ui_set_align(abox, TAPP_ALIGN_TOP_MID, 0, 266);
    sys_ui_set_radius(abox, 18);
    sys_ui_set_border(abox, 1, 0x1E3A5F, 255);

    g_lbl_ai = sys_ui_create_label(84, 276, "助手：等待开始对话...");
    sys_ui_set_text_width(g_lbl_ai, 298, 0);
    sys_ui_set_color(g_lbl_ai, 0x7DD3FC);

    /* Circular-safe bottom action pills (3 pills, total width 256px inside R<=212) */
    g_btn_talk = sys_ui_create_button(0, 0, 102, 40, "开始说话");
    sys_ui_set_align(g_btn_talk, TAPP_ALIGN_TOP_MID, -78, 364);
    sys_ui_set_radius(g_btn_talk, TAPP_RADIUS_CIRCLE);
    sys_ui_set_color(g_btn_talk, 0x2563EB);
    sys_ui_on_click(g_btn_talk, CB_BTN_TALK);

    int32_t btn_brk = sys_ui_create_button(0, 0, 72, 40, "打断");
    sys_ui_set_align(btn_brk, TAPP_ALIGN_TOP_MID, 16, 364);
    sys_ui_set_radius(btn_brk, TAPP_RADIUS_CIRCLE);
    sys_ui_set_color(btn_brk, 0xD97706);
    sys_ui_on_click(btn_brk, CB_BTN_BREAK);

    int32_t btn_tts = sys_ui_create_button(0, 0, 72, 40, "朗读");
    sys_ui_set_align(btn_tts, TAPP_ALIGN_TOP_MID, 94, 364);
    sys_ui_set_radius(btn_tts, TAPP_RADIUS_CIRCLE);
    sys_ui_set_color(btn_tts, 0x0D9488);
    sys_ui_on_click(btn_tts, CB_BTN_TTS);

    sys_audio_mic_start();
    sys_ai_init(CB_AI_EVENT);
    sys_ai_kws_enable(1);
    update_status_ui(sys_ai_get_state());
}

static void toggle_talk_or_barge_in(void) {
    if (!g_listening) {
        int32_t rc = sys_ai_listen_start(0);
        if (rc == 0) {
            g_listening = 1;
            update_status_ui(TAPP_AI_STATE_LISTENING);
            sys_ui_set_text(g_lbl_user, "我：正在听你说...");
            sys_ui_set_text(g_lbl_ai, "助手：...");
        } else {
            char err[128];
            if (sys_ai_read_text(TAPP_AI_TEXT_ERROR, err, sizeof(err)) > 0) {
                format_prefixed("提示：", err, g_disp_buf, sizeof(g_disp_buf));
                sys_ui_set_text(g_lbl_ai, g_disp_buf);
            }
        }
    } else {
        g_listening = 0;
        sys_ai_listen_stop();
        update_status_ui(TAPP_AI_STATE_THINKING);
    }
}

TAPP_EXPORT void on_ui_event(int32_t cb_id, int32_t event_type) {
    (void)event_type;
    if (cb_id == CB_BTN_TALK) {
        toggle_talk_or_barge_in();
    } else if (cb_id == CB_BTN_BREAK) {
        g_listening = 0;
        sys_ai_interrupt();
        sys_tts_stop();
        update_status_ui(TAPP_AI_STATE_IDLE);
    } else if (cb_id == CB_BTN_TTS) {
        sys_tts_speak("你好，我是涂鸦语音助手。", CB_TTS_EVENT);
    }
}

TAPP_EXPORT void on_touch(int32_t x, int32_t y, int32_t pressed) {
    (void)x;
    if (pressed && !g_touch_down) {
        if (y >= 76 && y <= 194) toggle_talk_or_barge_in();
    }
    g_touch_down = pressed;
}

TAPP_EXPORT void on_ai_event(int32_t cb_id, int32_t evt_type, int32_t arg, int32_t text_len) {
    (void)cb_id; (void)text_len;
    if (evt_type == TAPP_AI_EVT_STATE) {
        update_status_ui(arg);
    } else if (evt_type == TAPP_AI_EVT_ASR) {
        if (arg == 0 && sys_ai_read_text(TAPP_AI_TEXT_ASR, g_user_buf, sizeof(g_user_buf)) > 0) {
            format_prefixed("我：", g_user_buf, g_disp_buf, sizeof(g_disp_buf));
            sys_ui_set_text(g_lbl_user, g_disp_buf);
        } else {
            sys_ui_set_text(g_lbl_user, "我：（未识别到语音）");
        }
    } else if (evt_type == TAPP_AI_EVT_REPLY_START ||
               evt_type == TAPP_AI_EVT_REPLY_DELTA ||
               evt_type == TAPP_AI_EVT_REPLY_END) {
        if (sys_ai_read_text(TAPP_AI_TEXT_REPLY, g_ai_buf, sizeof(g_ai_buf)) > 0) {
            format_prefixed("助手：", g_ai_buf, g_disp_buf, sizeof(g_disp_buf));
            sys_ui_set_text(g_lbl_ai, g_disp_buf);
        }
    } else if (evt_type == TAPP_AI_EVT_WAKEUP) {
        g_listening = 1;
        update_status_ui(TAPP_AI_STATE_LISTENING);
        sys_ui_set_text(g_lbl_user, "已唤醒：你好涂鸦");
        sys_ui_set_text(g_lbl_ai, "助手：...");
    } else if (evt_type == TAPP_AI_EVT_ERROR) {
        char err[128];
        if (sys_ai_read_text(TAPP_AI_TEXT_ERROR, err, sizeof(err)) > 0) {
            format_prefixed("异常：", err, g_disp_buf, sizeof(g_disp_buf));
            sys_ui_set_text(g_lbl_ai, g_disp_buf);
        }
    }
}

TAPP_EXPORT void on_tts_event(int32_t cb_id, int32_t evt_type, int32_t arg) {
    (void)cb_id; (void)arg;
    if (evt_type == TAPP_TTS_START) update_status_ui(TAPP_AI_STATE_SPEAKING);
    else if (evt_type == TAPP_TTS_STOP) update_status_ui(sys_ai_get_state());
}

TAPP_EXPORT void on_tick(uint32_t dt_ms) {
    (void)dt_ms;
    g_phase = (g_phase + 5) % 100;
    if (g_state == TAPP_AI_STATE_LISTENING) {
        int32_t lvl = sys_audio_mic_get_level();
        int32_t v = 18 + (lvl * 82) / 100;
        if (v > 100) v = 100;
        sys_ui_set_value(g_arc_outer, v);
    } else if (g_state == TAPP_AI_STATE_THINKING || g_state == TAPP_AI_STATE_SPEAKING) {
        int32_t wave = g_phase < 50 ? g_phase * 2 : (100 - g_phase) * 2;
        sys_ui_set_value(g_arc_outer, 20 + (wave * 70) / 100);
    } else {
        sys_ui_set_value(g_arc_outer, 16);
    }
}
