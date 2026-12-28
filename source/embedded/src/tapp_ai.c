#include "tapp_embedded.h"
#include "tapp_ai_config.h"

#include "tal_api.h"
#include "tal_kv.h"
#include "tal_memory.h"
#include "tal_mutex.h"
#include "tal_thread.h"
#include "cJSON.h"
#include "lv_vendor.h"
#include "netmgr.h"
#if defined(ENABLE_WIFI) && (ENABLE_WIFI == 1)
#include "netconn_wifi.h"
#endif
#include "tuya_iot.h"
#include "mqtt_bind.h"
#include "tuya_ringbuf.h"
#include "tuya_ai_agent.h"
#include "tuya_ai_input.h"
#include "tuya_ai_output.h"
#include "tkl_kws.h"
#include "tkl_vad.h"
#if defined(ENABLE_AI_PLAYER) && (ENABLE_AI_PLAYER == 1)
#include "svc_ai_player.h"
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* SDK constants matching sdk/c/tapp_sdk.h */
#define AI_STATE_IDLE      0
#define AI_STATE_LISTENING 1
#define AI_STATE_THINKING  2
#define AI_STATE_SPEAKING  3
#define AI_STATE_OFFLINE   4
#define AI_STATE_UNBOUND   5
#define AI_STATE_NO_PID    6
#define AI_STATE_ERROR     7

#define AI_EVT_STATE       1
#define AI_EVT_ASR         2
#define AI_EVT_REPLY_START 3
#define AI_EVT_REPLY_DELTA 4
#define AI_EVT_REPLY_END   5
#define AI_EVT_TTS_START   6
#define AI_EVT_TTS_STOP    7
#define AI_EVT_ERROR       8
#define AI_EVT_EMOTION     9
#define AI_EVT_WAKEUP      10

#define AI_TEXT_SEL_ASR     0
#define AI_TEXT_SEL_REPLY   1
#define AI_TEXT_SEL_ERROR   2
#define AI_TEXT_SEL_EMOTION 3

#define AI_MAX_APP_TOOLS    8
#define AI_TOOL_ARGS_MAX    256

#define AI_READY_WIFI      (1 << 0)
#define AI_READY_PID       (1 << 1)
#define AI_READY_MQTT      (1 << 2)
#define AI_READY_AGENT     (1 << 3)

#define ASR_EVT_FINAL      3
#define ASR_EVT_CMD_MATCH  4

#define TTS_EVT_START      1
#define TTS_EVT_STOP       2
#define TTS_EVT_ERROR      3

#define AI_PCM_RING_BYTES  (16000 * 2 * 5) /* 5s @ 16kHz 16-bit mono in PSRAM (survives TTS stop latency) */
#define AI_PCM_SLICE_BYTES (2560)      /* 80ms @ 16kHz 16-bit mono */
#define AI_TEXT_MAX        512

#define CMD_BREAK       (1u << 0)
#define CMD_START_AUDIO (1u << 1)
#define CMD_STOP_AUDIO  (1u << 2)
#define CMD_SEND_TEXT   (1u << 3)

typedef enum {
    ASYNC_ASR = 0,
    ASYNC_TTS,
    ASYNC_AI,
} ai_async_kind_t;

typedef struct {
    ai_async_kind_t kind;
    int32_t         cb_id;
    int32_t         a1;
    int32_t         a2;
    int32_t         a3;
} ai_async_msg_t;

static struct {
    bool                 booted;
    bool                 iot_inited;
    bool                 mqtt_connected;
    bool                 agent_inited;
    bool                 agent_ready;
    bool                 player_ready;
    bool                 kws_inited;
    bool                 kws_requested; /* mini-program wants KWS when idle */
    bool                 kws_enabled;   /* actual hardware/SDK tkl_kws running state */
    bool                 vad_inited;
    bool                 vad_running;
    bool                 listening;
    bool                 continuous_cfg;    /* user setting from KV ("tb_ai_cont"), default true */
    bool                 continuous_active; /* active loop after wakeup until interrupt/exit */
    bool                 sys_assistant_cfg; /* user setting from KV ("tb_ai_sys"), default true */
    bool                 proactive_cfg;     /* user setting from KV ("tb_ai_proact"), default true */
    bool                 app_owns_ai;       /* true while a mini-program called sys_ai_init() */
    bool                 power_sleeping;    /* true while screen-off power-save suspends KWS */
    volatile bool        pending_kws_wake;  /* deferred from KWS audio callback to ai_upload_thread */
    volatile int32_t     pending_kws_word;
    uint32_t             perf_stop_ms;
    bool                 perf_got_asr;
    bool                 perf_got_nlg;
    bool                 perf_got_tts;
    volatile bool        accept_downlink; /* drops stale TTS/NLG packets after interrupt/new turn */
    volatile bool        cloud_input_open;
    volatile uint32_t    turn_gen;
    volatile uint32_t    thinking_since_ms;
    volatile uint32_t    nlg_done_ms;
    volatile uint32_t    pending_cmds;
    char                 pending_text[AI_TEXT_MAX];
    MUTEX_HANDLE         cmd_mtx;
    int32_t              listen_mode; /* 0=manual, 1=auto-VAD */
    bool                 vad_saw_speech;
    bool                 vad_used_mic_fb; /* true if mic RMS fallback started speech when tkl_vad stayed 0 */
    bool                 vad_wait_quiet;
    uint32_t             vad_start_ms;
    uint32_t             vad_speech_ms;
    uint32_t             vad_silence_ms;
    uint32_t             vad_mic_high_ms;
    uint32_t             vad_diag_ms;
    uint32_t             tts_start_ms;
    uint32_t             barge_speech_ms;
    bool                 barge_streaming; /* true while streaming full-duplex barge-in audio to cloud during TTS */
    bool                 nlg_in_stream;
    bool                 tts_playing;
    bool                 has_pid;
    uint16_t             tts_codec;

    int32_t              state;
    int32_t              ai_cb_id;
    int32_t              asr_cb_id;
    int32_t              tts_cb_id;

    char                 pid[48];
    char                 uuid[32];
    char                 authkey[48];

    MUTEX_HANDLE         mtx;
    char                 asr_text[AI_TEXT_MAX];
    char                 reply_text[AI_TEXT_MAX];
    char                 err_text[160];
    char                 emotion_text[48];
    char                 last_tool_args[AI_TOOL_ARGS_MAX];
    struct {
        bool    used;
        char    name[32];
        char    desc[96];
        int32_t cb_id;
    } app_tools[AI_MAX_APP_TOOLS];

    TUYA_RINGBUFF_T      pcm_rb;
    MUTEX_HANDLE         pcm_mtx;
    THREAD_HANDLE        upload_thrd;
    THREAD_HANDLE        iot_thrd;
    tuya_iot_client_t    iot_client;

#if defined(ENABLE_AI_PLAYER) && (ENABLE_AI_PLAYER == 1)
    AI_PLAYER_HANDLE     tts_player;
    AI_PLAYLIST_HANDLE   tts_playlist;
#endif
} g_ai = {0};

static void post_async(ai_async_kind_t kind, int32_t cb_id, int32_t a1, int32_t a2, int32_t a3);
static void sys_bar_schedule_update(int32_t st, const char *text, bool show);
static void sync_kws_policy(void);

/* ---- Async UI Bridge to Desktop Emoji Pet Face ---- */
typedef struct {
    int     kind; /* 1=state, 2=emotion, 3=text, 4=conv_active */
    int32_t ival;
    char    text[128];
} pet_notify_msg_t;

static void pet_notify_async_cb(void *ud)
{
    pet_notify_msg_t *m = (pet_notify_msg_t *)ud;
    if (!m) return;
    if (m->kind == 1) {
        tapp_pet_on_ai_state(m->ival);
    } else if (m->kind == 2) {
        tapp_pet_on_ai_emotion(m->text);
    } else if (m->kind == 3) {
        tapp_pet_on_ai_text(m->ival != 0, m->text);
    } else if (m->kind == 4) {
        tapp_launcher_on_ai_conv_active(m->ival != 0);
    }
    tal_free(m);
}

static void post_pet_notify(int kind, int32_t ival, const char *text)
{
    pet_notify_msg_t *m = (pet_notify_msg_t *)tal_malloc(sizeof(pet_notify_msg_t));
    if (!m) return;
    m->kind = kind;
    m->ival = ival;
    snprintf(m->text, sizeof(m->text), "%s", text ? text : "");
    lv_vendor_disp_lock();
    lv_async_call(pet_notify_async_cb, m);
    lv_vendor_disp_unlock();
}

static void async_dispatch_cb(void *ud)
{
    ai_async_msg_t *m = (ai_async_msg_t *)ud;
    if (!m) return;
    if (m->kind == ASYNC_ASR) {
        tapp_runtime_dispatch_asr_event(m->cb_id, m->a1, m->a2, m->a3);
    } else if (m->kind == ASYNC_TTS) {
        tapp_runtime_dispatch_tts_event(m->cb_id, m->a1, m->a2);
    } else if (m->kind == ASYNC_AI) {
        tapp_runtime_dispatch_ai_event(m->cb_id, m->a1, m->a2, m->a3);
    }
    tal_free(m);
}

static void post_async(ai_async_kind_t kind, int32_t cb_id, int32_t a1, int32_t a2, int32_t a3)
{
    if (cb_id < 0) return;
    ai_async_msg_t *m = (ai_async_msg_t *)tal_malloc(sizeof(ai_async_msg_t));
    if (!m) return;
    m->kind = kind;
    m->cb_id = cb_id;
    m->a1 = a1;
    m->a2 = a2;
    m->a3 = a3;
    lv_vendor_disp_lock();
    lv_async_call(async_dispatch_cb, m);
    lv_vendor_disp_unlock();
}

static void set_state(int32_t st)
{
    if (g_ai.state == st) return;
    g_ai.state = st;
    if (st == AI_STATE_THINKING) {
        g_ai.thinking_since_ms = (uint32_t)tal_system_get_millisecond();
        g_ai.nlg_done_ms = 0;
    } else {
        g_ai.thinking_since_ms = 0;
        g_ai.nlg_done_ms = 0;
    }
    if (g_ai.ai_cb_id >= 0) {
        post_async(ASYNC_AI, g_ai.ai_cb_id, AI_EVT_STATE, st, 0);
    } else if (!g_ai.app_owns_ai && g_ai.sys_assistant_cfg) {
        bool conv_active = (st == AI_STATE_LISTENING || st == AI_STATE_THINKING || st == AI_STATE_SPEAKING);
        post_pet_notify(4, conv_active ? 1 : 0, NULL);
        post_pet_notify(1, st, NULL);
        if (st == AI_STATE_LISTENING) {
            sys_bar_schedule_update(st, "正在聆听...", true);
        } else if (st == AI_STATE_THINKING) {
            sys_bar_schedule_update(st, "思考中...", true);
        } else if (st == AI_STATE_SPEAKING) {
            sys_bar_schedule_update(st, "播报中...", true);
        } else if (st == AI_STATE_IDLE) {
            sys_bar_schedule_update(st, NULL, false);
        }
    }
}

static void set_err_text(const char *msg, int32_t code)
{
    if (g_ai.mtx) {
        tal_mutex_lock(g_ai.mtx);
        snprintf(g_ai.err_text, sizeof(g_ai.err_text), "%s", msg ? msg : "");
        tal_mutex_unlock(g_ai.mtx);
    }
    if (g_ai.ai_cb_id >= 0) {
        post_async(ASYNC_AI, g_ai.ai_cb_id, AI_EVT_ERROR, code, msg ? (int32_t)strlen(msg) : 0);
    }
}

static bool wifi_is_up(void)
{
#if defined(ENABLE_WIFI) && (ENABLE_WIFI == 1)
    netmgr_status_e st = NETMGR_LINK_DOWN;
    netmgr_conn_get(NETCONN_WIFI, NETCONN_CMD_STATUS, &st);
    return (st == NETMGR_LINK_UP || st == NETMGR_LINK_UP_SWITH);
#else
    return false;
#endif
}

static int32_t match_builtin_cmd(const char *txt)
{
    if (!txt) return 0;
    if (strstr(txt, "喂鱼") != NULL || strstr(txt, "feed") != NULL || strstr(txt, "Feed") != NULL) return 1;
    if (strstr(txt, "重来") != NULL || strstr(txt, "new") != NULL  || strstr(txt, "New") != NULL)  return 2;
    if (strstr(txt, "退出") != NULL || strstr(txt, "exit") != NULL || strstr(txt, "Exit") != NULL) return 3;
    return 0;
}

static void load_cred_kv(const char *key, const char *fallback, char *out, size_t out_sz)
{
    uint8_t *val = NULL;
    size_t len = 0;
    if (tal_kv_get(key, &val, &len) == OPRT_OK && val && len > 0) {
        if (len >= out_sz) len = out_sz - 1;
        memcpy(out, val, len);
        out[len] = '\0';
        tal_kv_free(val);
        return;
    }
    snprintf(out, out_sz, "%s", fallback ? fallback : "");
}

static void local_silence_now(void)
{
    g_ai.accept_downlink = false;
    g_ai.turn_gen++;
    g_ai.nlg_in_stream = false;
    g_ai.tts_playing = false;
    tapp_audio_set_tts_playing_flag(false);
#if defined(ENABLE_AI_PLAYER) && (ENABLE_AI_PLAYER == 1)
    if (g_ai.player_ready) {
        tuya_ai_playlist_clear(g_ai.tts_playlist);
        tuya_ai_player_stop(g_ai.tts_player);
    }
#endif
}

static void suspend_kws_for_conv(void)
{
    if (g_ai.kws_enabled) {
        tkl_kws_disable();
        g_ai.kws_enabled = false;
        PR_NOTICE("[TappAI] KWS disabled during voice conversation");
    }
}

/* ---- Draggable Animated System Voice Orb (no text, on lv_layer_top) ---- */
#define SYS_ORB_SIZE      64
#define SYS_ORB_MAX_R     192 /* keep completely inside 466x466 circular screen (233 - 32 - 9) */

static lv_obj_t   *g_sys_bar = NULL;
static lv_obj_t   *g_sys_bar_arc = NULL;
static lv_obj_t   *g_sys_bar_dot = NULL;
static lv_timer_t *g_sys_bar_anim_tmr = NULL;
static lv_timer_t *g_sys_bar_hide_tmr = NULL;
static int32_t     g_sys_orb_state = AI_STATE_IDLE;
static uint16_t    g_sys_orb_phase = 0;
static bool        g_sys_orb_dragging = false;
static bool        g_sys_orb_moved = false;
static int32_t     g_sys_orb_px0 = 0, g_sys_orb_py0 = 0;
static int32_t     g_sys_orb_x0 = 0, g_sys_orb_y0 = 0;

typedef struct {
    int32_t st;
    bool    show;
    bool    has_text;
    char    text[96];
} sys_bar_msg_t;

static void sys_bar_clamp_pos(int32_t x, int32_t y, int32_t *ox, int32_t *oy)
{
    int32_t cx = x + SYS_ORB_SIZE / 2 - 233;
    int32_t cy = y + SYS_ORB_SIZE / 2 - 233;
    int32_t d2 = cx * cx + cy * cy;
    int32_t mr2 = SYS_ORB_MAX_R * SYS_ORB_MAX_R;
    if (d2 > mr2) {
        int32_t d = SYS_ORB_MAX_R;
        if (d2 > 0) {
            /* fast integer sqrt approximation */
            int32_t r = d2 / SYS_ORB_MAX_R;
            r = (r + d2 / (r > 0 ? r : 1)) / 2;
            r = (r + d2 / (r > 0 ? r : 1)) / 2;
            d = (r > 0) ? r : SYS_ORB_MAX_R;
        }
        cx = (cx * SYS_ORB_MAX_R) / d;
        cy = (cy * SYS_ORB_MAX_R) / d;
    }
    *ox = 233 + cx - SYS_ORB_SIZE / 2;
    *oy = 233 + cy - SYS_ORB_SIZE / 2;
}

static void sys_bar_anim_cb(lv_timer_t *t)
{
    (void)t;
    if (!g_sys_bar || lv_obj_has_flag(g_sys_bar, LV_OBJ_FLAG_HIDDEN)) return;
    g_sys_orb_phase = (uint16_t)((g_sys_orb_phase + 14u) % 360u);
    if (g_sys_bar_arc) {
        lv_arc_set_rotation(g_sys_bar_arc, g_sys_orb_phase);
    }
    if (g_sys_bar_dot) {
        int32_t wave = (g_sys_orb_phase < 180) ? g_sys_orb_phase : (360 - g_sys_orb_phase);
        int32_t sz = (g_sys_orb_state == AI_STATE_SPEAKING) ? (14 + wave / 18) :
                     (g_sys_orb_state == AI_STATE_LISTENING) ? (12 + wave / 22) :
                     (10 + wave / 30);
        lv_obj_set_size(g_sys_bar_dot, sz, sz);
        lv_obj_align(g_sys_bar_dot, LV_ALIGN_CENTER, 0, 0);
    }
}

static void sys_bar_hide_cb(lv_timer_t *t)
{
    (void)t;
    if (g_sys_bar_hide_tmr) {
        lv_timer_delete(g_sys_bar_hide_tmr);
        g_sys_bar_hide_tmr = NULL;
    }
    if (g_sys_bar) {
        lv_obj_add_flag(g_sys_bar, LV_OBJ_FLAG_HIDDEN);
    }
}

static void on_sys_bar_touch(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    lv_indev_t *indev = lv_indev_active();
    if (!indev || !g_sys_bar) return;
    lv_point_t pt;
    lv_indev_get_point(indev, &pt);

    if (code == LV_EVENT_PRESSED) {
        g_sys_orb_dragging = true;
        g_sys_orb_moved = false;
        g_sys_orb_px0 = pt.x;
        g_sys_orb_py0 = pt.y;
        g_sys_orb_x0 = lv_obj_get_x(g_sys_bar);
        g_sys_orb_y0 = lv_obj_get_y(g_sys_bar);
    } else if (code == LV_EVENT_PRESSING && g_sys_orb_dragging) {
        int32_t dx = pt.x - g_sys_orb_px0;
        int32_t dy = pt.y - g_sys_orb_py0;
        if (dx > 8 || dx < -8 || dy > 8 || dy < -8) {
            g_sys_orb_moved = true;
        }
        if (g_sys_orb_moved) {
            int32_t nx = 0, ny = 0;
            sys_bar_clamp_pos(g_sys_orb_x0 + dx, g_sys_orb_y0 + dy, &nx, &ny);
            lv_obj_set_pos(g_sys_bar, nx, ny);
        }
    } else if (code == LV_EVENT_RELEASED) {
        bool was_tap = g_sys_orb_dragging && !g_sys_orb_moved;
        g_sys_orb_dragging = false;
        g_sys_orb_moved = false;
        if (was_tap) {
            if (g_ai.listening || g_ai.state == AI_STATE_THINKING ||
                g_ai.state == AI_STATE_SPEAKING || g_ai.tts_playing) {
                tapp_ai_interrupt();
            }
        }
    }
}

static void sys_bar_ensure(void)
{
    if (g_sys_bar) return;
    lv_obj_t *top = lv_layer_top();
    if (!top) return;

    g_sys_bar = lv_obj_create(top);
    lv_obj_remove_style_all(g_sys_bar);
    lv_obj_set_size(g_sys_bar, SYS_ORB_SIZE, SYS_ORB_SIZE);
    lv_obj_set_pos(g_sys_bar, 233 - SYS_ORB_SIZE / 2, 384 - SYS_ORB_SIZE / 2);
    lv_obj_set_style_radius(g_sys_bar, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(g_sys_bar, lv_color_hex(0x0B1220), 0);
    lv_obj_set_style_bg_opa(g_sys_bar, LV_OPA_90, 0);
    lv_obj_set_style_border_width(g_sys_bar, 2, 0);
    lv_obj_set_style_border_color(g_sys_bar, lv_color_hex(0x1E293B), 0);
    lv_obj_set_style_shadow_width(g_sys_bar, 14, 0);
    lv_obj_set_style_shadow_color(g_sys_bar, lv_color_hex(0x000000), 0);
    lv_obj_remove_flag(g_sys_bar, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(g_sys_bar, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(g_sys_bar, on_sys_bar_touch, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(g_sys_bar, on_sys_bar_touch, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(g_sys_bar, on_sys_bar_touch, LV_EVENT_RELEASED, NULL);

    g_sys_bar_arc = lv_arc_create(g_sys_bar);
    lv_obj_set_size(g_sys_bar_arc, SYS_ORB_SIZE - 8, SYS_ORB_SIZE - 8);
    lv_obj_center(g_sys_bar_arc);
    lv_arc_set_range(g_sys_bar_arc, 0, 100);
    lv_arc_set_value(g_sys_bar_arc, 36);
    lv_arc_set_bg_angles(g_sys_bar_arc, 0, 360);
    lv_obj_remove_style(g_sys_bar_arc, NULL, LV_PART_KNOB);
    lv_obj_remove_flag(g_sys_bar_arc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_arc_width(g_sys_bar_arc, 4, LV_PART_MAIN);
    lv_obj_set_style_arc_width(g_sys_bar_arc, 4, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(g_sys_bar_arc, lv_color_hex(0x1E293B), LV_PART_MAIN);
    lv_obj_set_style_arc_color(g_sys_bar_arc, lv_color_hex(0x34D399), LV_PART_INDICATOR);

    g_sys_bar_dot = lv_obj_create(g_sys_bar);
    lv_obj_remove_style_all(g_sys_bar_dot);
    lv_obj_set_size(g_sys_bar_dot, 16, 16);
    lv_obj_set_style_radius(g_sys_bar_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(g_sys_bar_dot, lv_color_hex(0x34D399), 0);
    lv_obj_set_style_bg_opa(g_sys_bar_dot, LV_OPA_COVER, 0);
    lv_obj_align(g_sys_bar_dot, LV_ALIGN_CENTER, 0, 0);
    lv_obj_remove_flag(g_sys_bar_dot, LV_OBJ_FLAG_CLICKABLE);

    g_sys_bar_anim_tmr = lv_timer_create(sys_bar_anim_cb, 45, NULL);
    lv_obj_add_flag(g_sys_bar, LV_OBJ_FLAG_HIDDEN);
}

static void sys_bar_async_cb(void *ud)
{
    sys_bar_msg_t *m = (sys_bar_msg_t *)ud;
    if (!m) return;

    if (g_ai.app_owns_ai || tapp_launcher_is_pet_visible()) {
        if (g_sys_bar) lv_obj_add_flag(g_sys_bar, LV_OBJ_FLAG_HIDDEN);
        tal_free(m);
        return;
    }

    sys_bar_ensure();
    if (!g_sys_bar) {
        tal_free(m);
        return;
    }

    if (g_sys_bar_hide_tmr) {
        lv_timer_delete(g_sys_bar_hide_tmr);
        g_sys_bar_hide_tmr = NULL;
    }

    if (!m->show || (g_ai.state == AI_STATE_IDLE && !g_ai.listening && !g_ai.tts_playing)) {
        g_sys_orb_state = AI_STATE_IDLE;
        g_sys_bar_hide_tmr = lv_timer_create(sys_bar_hide_cb, 1200, NULL);
        tal_free(m);
        return;
    }

    g_sys_orb_state = m->st;
    uint32_t col = 0x38BDF8;
    int32_t arc_len = 40;
    if (m->st == AI_STATE_LISTENING) {
        col = 0x34D399;
        arc_len = 36;
    } else if (m->st == AI_STATE_THINKING) {
        col = 0xFBBF24;
        arc_len = 24;
    } else if (m->st == AI_STATE_SPEAKING) {
        col = 0x38BDF8;
        arc_len = 62;
    }
    if (g_sys_bar_arc) {
        lv_arc_set_value(g_sys_bar_arc, arc_len);
        lv_obj_set_style_arc_color(g_sys_bar_arc, lv_color_hex(col), LV_PART_INDICATOR);
    }
    if (g_sys_bar_dot) {
        lv_obj_set_style_bg_color(g_sys_bar_dot, lv_color_hex(col), 0);
    }
    lv_obj_remove_flag(g_sys_bar, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(g_sys_bar);
    tal_free(m);
}

static void sys_bar_schedule_update(int32_t st, const char *text, bool show)
{
    sys_bar_msg_t *m = (sys_bar_msg_t *)tal_malloc(sizeof(sys_bar_msg_t));
    if (!m) return;
    m->st = st;
    m->show = show;
    m->has_text = (text != NULL && text[0] != '\0');
    if (m->has_text) {
        snprintf(m->text, sizeof(m->text), "%s", text);
    } else {
        m->text[0] = '\0';
    }
    lv_vendor_disp_lock();
    lv_async_call(sys_bar_async_cb, m);
    lv_vendor_disp_unlock();
}

/* ---- System-level MCP Tools (list_apps / launch_app / go_home / open_settings / volume / brightness) ---- */
typedef struct {
    int     action; /* 1=launch, 2=home, 3=settings, 4=volume, 5=brightness, 6=app_tool */
    int     ival;
    char    str[AI_TOOL_ARGS_MAX];
} mcp_ui_act_t;

static void mcp_ui_async_cb(void *ud)
{
    mcp_ui_act_t *a = (mcp_ui_act_t *)ud;
    if (!a) return;
    if (a->action == 1) {
        char err[96] = {0};
        if (!tapp_launcher_launch_app_by_id(a->str, err, sizeof(err))) {
            PR_WARN("[TappAI][MCP] launch_app(%s) failed: %s", a->str, err);
        }
    } else if (a->action == 2) {
        tapp_launcher_go_home();
    } else if (a->action == 3) {
        tapp_launcher_go_home();
        tapp_sys_settings_open();
    } else if (a->action == 4) {
        tapp_audio_set_volume(a->ival);
        uint8_t v = tapp_audio_get_volume();
        tal_kv_set("tb_sys_vol", &v, 1);
    } else if (a->action == 5) {
        tapp_display_set_brightness((uint8_t)a->ival);
        uint8_t b = tapp_display_get_brightness();
        tal_kv_set("tb_sys_bright", &b, 1);
    } else if (a->action == 6) {
        if (g_ai.mtx) {
            tal_mutex_lock(g_ai.mtx);
            snprintf(g_ai.last_tool_args, sizeof(g_ai.last_tool_args), "%s", a->str);
            tal_mutex_unlock(g_ai.mtx);
        }
        tapp_runtime_dispatch_ai_tool(a->ival, (int32_t)strlen(a->str));
    } else if (a->action == 7) {
        tapp_launcher_go_home();
        tapp_launcher_set_standby_mode((uint8_t)a->ival);
        tapp_launcher_lock(true);
    } else if (a->action == 8) {
        tapp_launcher_go_home();
        tapp_launcher_lock(true);
    }
    tal_free(a);
}

static void post_mcp_ui_act(int action, int ival, const char *str)
{
    mcp_ui_act_t *a = (mcp_ui_act_t *)tal_malloc(sizeof(mcp_ui_act_t));
    if (!a) return;
    a->action = action;
    a->ival = ival;
    snprintf(a->str, sizeof(a->str), "%s", str ? str : "");
    lv_vendor_disp_lock();
    lv_async_call(mcp_ui_async_cb, a);
    lv_vendor_disp_unlock();
}

static void mcp_send_json(char *sid, char *eid, ty_cJSON *resp)
{
    char *s = ty_cJSON_PrintUnformatted(resp);
    if (s) {
        tuya_ai_agent_mcp_response(sid, eid, s);
        tal_free(s);
    }
    ty_cJSON_Delete(resp);
}

static void mcp_add_tool(ty_cJSON *arr, const char *name, const char *desc, ty_cJSON *props, const char *req_name)
{
    ty_cJSON *t = ty_cJSON_CreateObject();
    ty_cJSON_AddStringToObject(t, "name", name);
    ty_cJSON_AddStringToObject(t, "description", desc);
    ty_cJSON *schema = ty_cJSON_CreateObject();
    ty_cJSON_AddStringToObject(schema, "type", "object");
    ty_cJSON_AddItemToObject(schema, "properties", props ? props : ty_cJSON_CreateObject());
    if (req_name) {
        ty_cJSON *req = ty_cJSON_CreateArray();
        ty_cJSON_AddItemToArray(req, ty_cJSON_CreateString(req_name));
        ty_cJSON_AddItemToObject(schema, "required", req);
    }
    ty_cJSON_AddItemToObject(t, "inputSchema", schema);
    ty_cJSON_AddItemToArray(arr, t);
}

static void mcp_reply_text(char *sid, char *eid, ty_cJSON *id_node, const char *text, bool is_err)
{
    ty_cJSON *resp = ty_cJSON_CreateObject();
    ty_cJSON_AddStringToObject(resp, "jsonrpc", "2.0");
    if (id_node) ty_cJSON_AddItemToObject(resp, "id", ty_cJSON_Duplicate(id_node, 1));
    ty_cJSON *res = ty_cJSON_CreateObject();
    ty_cJSON *content = ty_cJSON_CreateArray();
    ty_cJSON *item = ty_cJSON_CreateObject();
    ty_cJSON_AddStringToObject(item, "type", "text");
    ty_cJSON_AddStringToObject(item, "text", text ? text : "ok");
    ty_cJSON_AddItemToArray(content, item);
    ty_cJSON_AddItemToObject(res, "content", content);
    ty_cJSON_AddBoolToObject(res, "isError", is_err);
    ty_cJSON_AddItemToObject(resp, "result", res);
    mcp_send_json(sid, eid, resp);
}

static OPERATE_RET ai_mcp_cb(CHAR_T *sid, CHAR_T *eid, CONST ty_cJSON *json, VOID *user_data)
{
    (void)user_data;
    if (!json) return OPRT_INVALID_PARM;

    ty_cJSON *method_n = ty_cJSON_GetObjectItem((ty_cJSON *)json, "method");
    ty_cJSON *id_n = ty_cJSON_GetObjectItem((ty_cJSON *)json, "id");
    const char *method = (method_n && ty_cJSON_IsString(method_n)) ? method_n->valuestring : "";
    PR_NOTICE("[TappAI][MCP] method=%s", method);

    if (strcmp(method, "initialize") == 0) {
        ty_cJSON *resp = ty_cJSON_CreateObject();
        ty_cJSON_AddStringToObject(resp, "jsonrpc", "2.0");
        if (id_n) ty_cJSON_AddItemToObject(resp, "id", ty_cJSON_Duplicate(id_n, 1));
        ty_cJSON *res = ty_cJSON_CreateObject();
        ty_cJSON_AddStringToObject(res, "protocolVersion", "2024-11-05");
        ty_cJSON *caps = ty_cJSON_CreateObject();
        ty_cJSON_AddItemToObject(caps, "tools", ty_cJSON_CreateObject());
        ty_cJSON_AddItemToObject(res, "capabilities", caps);
        ty_cJSON *info = ty_cJSON_CreateObject();
        ty_cJSON_AddStringToObject(info, "name", "TappBox");
        ty_cJSON_AddStringToObject(info, "version", "1.0.0");
        ty_cJSON_AddItemToObject(res, "serverInfo", info);
        ty_cJSON_AddItemToObject(resp, "result", res);
        mcp_send_json(sid, eid, resp);
        return OPRT_OK;
    }

    if (strcmp(method, "notifications/initialized") == 0) {
        return OPRT_OK;
    }

    if (strcmp(method, "tools/list") == 0) {
        ty_cJSON *resp = ty_cJSON_CreateObject();
        ty_cJSON_AddStringToObject(resp, "jsonrpc", "2.0");
        if (id_n) ty_cJSON_AddItemToObject(resp, "id", ty_cJSON_Duplicate(id_n, 1));
        ty_cJSON *res = ty_cJSON_CreateObject();
        ty_cJSON *tools = ty_cJSON_CreateArray();

        mcp_add_tool(tools, "list_apps", "List installed TappBox mini-programs (id and name).", NULL, NULL);
        mcp_add_tool(tools, "get_status", "Get current live device status: whether a mini-program is running or closed, active app_id/name, screen, volume, brightness.", NULL, NULL);
        mcp_add_tool(tools, "get_app_tools", "List tools registered by the currently running mini-program (returns empty when closed).", NULL, NULL);
        {
            ty_cJSON *p = ty_cJSON_CreateObject();
            ty_cJSON *n = ty_cJSON_CreateObject();
            ty_cJSON_AddStringToObject(n, "type", "string");
            ty_cJSON_AddStringToObject(n, "description", "Tool name returned by get_app_tools");
            ty_cJSON_AddItemToObject(p, "name", n);
            ty_cJSON *a = ty_cJSON_CreateObject();
            ty_cJSON_AddStringToObject(a, "type", "string");
            ty_cJSON_AddStringToObject(a, "description", "Optional JSON arguments string");
            ty_cJSON_AddItemToObject(p, "args", a);
            mcp_add_tool(tools, "call_app_tool", "Invoke a tool registered by the currently running mini-program.", p, "name");
        }
        mcp_add_tool(tools, "exit_app", "Close the currently running mini-program if any.", NULL, NULL);

        {
            ty_cJSON *p = ty_cJSON_CreateObject();
            ty_cJSON *a = ty_cJSON_CreateObject();
            ty_cJSON_AddStringToObject(a, "type", "string");
            ty_cJSON_AddStringToObject(a, "description", "Mini-program id or name");
            ty_cJSON_AddItemToObject(p, "app_id", a);
            mcp_add_tool(tools, "launch_app", "Open/launch a TappBox mini-program by id or name.", p, "app_id");
        }
        mcp_add_tool(tools, "go_home", "Close current app and return to the app list home screen (应用列表).", NULL, NULL);
        mcp_add_tool(tools, "go_standby", "Close current app and return to the standby/lock screen (clock watchface or emoji pet). Call when user asks to go back to standby, watchface, lock screen, or pet screen (返回待机/回到表盘/锁屏/回到宠物界面).", NULL, NULL);
        mcp_add_tool(tools, "exit_wakeup", "End continuous voice conversation and exit wakeup state back to silent idle (waiting for wake word). Call when user says 退下/拜拜/再见/退出唤醒/结束对话/不用了/休息吧/闭嘴.", NULL, NULL);
        mcp_add_tool(tools, "open_settings", "Open TappBox system settings.", NULL, NULL);
        {
            ty_cJSON *p = ty_cJSON_CreateObject();
            ty_cJSON *v = ty_cJSON_CreateObject();
            ty_cJSON_AddStringToObject(v, "type", "integer");
            ty_cJSON_AddStringToObject(v, "description", "Speaker volume 0..100");
            ty_cJSON_AddItemToObject(p, "volume", v);
            mcp_add_tool(tools, "set_volume", "Set device speaker volume (0-100).", p, "volume");
        }
        {
            ty_cJSON *p = ty_cJSON_CreateObject();
            ty_cJSON *b = ty_cJSON_CreateObject();
            ty_cJSON_AddStringToObject(b, "type", "integer");
            ty_cJSON_AddStringToObject(b, "description", "Screen brightness 10..100");
            ty_cJSON_AddItemToObject(p, "brightness", b);
            mcp_add_tool(tools, "set_brightness", "Set screen brightness percentage (10-100).", p, "brightness");
        }
        {
            ty_cJSON *p = ty_cJSON_CreateObject();
            ty_cJSON *m = ty_cJSON_CreateObject();
            ty_cJSON_AddStringToObject(m, "type", "string");
            ty_cJSON_AddStringToObject(m, "description", "Standby mode: 'clock' (watchface) or 'pet' (emoji desktop pet)");
            ty_cJSON_AddItemToObject(p, "mode", m);
            mcp_add_tool(tools, "set_standby_mode", "Switch standby screen between clock watchface and emoji pet face.", p, "mode");
        }

        /* Also expose tools registered by the active mini-program */
        for (int i = 0; i < AI_MAX_APP_TOOLS; i++) {
            if (g_ai.app_tools[i].used && g_ai.app_tools[i].name[0]) {
                mcp_add_tool(tools, g_ai.app_tools[i].name, g_ai.app_tools[i].desc, NULL, NULL);
            }
        }

        ty_cJSON_AddItemToObject(res, "tools", tools);
        ty_cJSON_AddItemToObject(resp, "result", res);
        mcp_send_json(sid, eid, resp);
        return OPRT_OK;
    }

    if (strcmp(method, "tools/call") == 0) {
        ty_cJSON *params = ty_cJSON_GetObjectItem((ty_cJSON *)json, "params");
        ty_cJSON *tname_n = params ? ty_cJSON_GetObjectItem(params, "name") : NULL;
        ty_cJSON *args = params ? ty_cJSON_GetObjectItem(params, "arguments") : NULL;
        const char *tname = (tname_n && ty_cJSON_IsString(tname_n)) ? tname_n->valuestring : "";
        PR_NOTICE("[TappAI][MCP] call tool=%s", tname);

        if (strcmp(tname, "list_apps") == 0) {
            char buf[768];
            int off = 0;
            off += snprintf(buf + off, sizeof(buf) - (size_t)off,
                            "[{\"id\":\"settings\",\"name\":\"设置\"},"
                            "{\"id\":\"store\",\"name\":\"应用商店\"},"
                            "{\"id\":\"files\",\"name\":\"文件\"},"
                            "{\"id\":\"gallery\",\"name\":\"相册\"}");
            int cnt = tapp_store_get_app_count();
            for (int i = 0; i < cnt && off < (int)sizeof(buf) - 64; i++) {
                const tapp_builtin_app_t *a = tapp_store_get_app(i);
                if (!a) continue;
                off += snprintf(buf + off, sizeof(buf) - (size_t)off,
                                ",{\"id\":\"%s\",\"name\":\"%s\"}",
                                a->id ? a->id : "", a->name ? a->name : "");
            }
            snprintf(buf + off, sizeof(buf) - (size_t)off, "]");
            mcp_reply_text(sid, eid, id_n, buf, false);
            return OPRT_OK;
        }
        if (strcmp(tname, "get_status") == 0) {
            bool running = tapp_runtime_is_running();
            const char *scr = "home";
            if (running) scr = "app";
            else if (tapp_sys_settings_is_open()) scr = "settings";
            else if (tapp_sys_store_is_open()) scr = "store";
            else if (tapp_sys_files_is_open()) scr = "files";
            else if (tapp_sys_gallery_is_open()) scr = "gallery";
            else if (tapp_launcher_is_locked()) scr = "locked";
            char buf[256];
            snprintf(buf, sizeof(buf),
                     "{\"running\":%s,\"screen\":\"%s\",\"app_id\":\"%s\",\"app_name\":\"%s\",\"volume\":%u,\"brightness\":%u}",
                     running ? "true" : "false", scr,
                     running ? tapp_runtime_get_active_app_id() : "",
                     running ? tapp_runtime_get_active_app_name() : "",
                     (unsigned)tapp_audio_get_volume(),
                     (unsigned)tapp_display_get_brightness());
            mcp_reply_text(sid, eid, id_n, buf, false);
            return OPRT_OK;
        }
        if (strcmp(tname, "get_app_tools") == 0) {
            bool running = tapp_runtime_is_running();
            char buf[512];
            int off = 0;
            off += snprintf(buf + off, sizeof(buf) - (size_t)off,
                            "{\"running\":%s,\"app_id\":\"%s\",\"tools\":[",
                            running ? "true" : "false",
                            running ? tapp_runtime_get_active_app_id() : "");
            int added = 0;
            for (int i = 0; i < AI_MAX_APP_TOOLS && off < (int)sizeof(buf) - 96; i++) {
                if (!g_ai.app_tools[i].used || !g_ai.app_tools[i].name[0]) continue;
                if (added > 0) off += snprintf(buf + off, sizeof(buf) - (size_t)off, ",");
                off += snprintf(buf + off, sizeof(buf) - (size_t)off,
                                "{\"name\":\"%s\",\"desc\":\"%s\"}",
                                g_ai.app_tools[i].name, g_ai.app_tools[i].desc);
                added++;
            }
            snprintf(buf + off, sizeof(buf) - (size_t)off, "]}");
            mcp_reply_text(sid, eid, id_n, buf, false);
            return OPRT_OK;
        }
        if (strcmp(tname, "call_app_tool") == 0) {
            if (!tapp_runtime_is_running()) {
                mcp_reply_text(sid, eid, id_n, "{\"ok\":false,\"error\":\"no mini-program is currently running\"}", true);
                return OPRT_OK;
            }
            ty_cJSON *nn = args ? ty_cJSON_GetObjectItem(args, "name") : NULL;
            ty_cJSON *an = args ? ty_cJSON_GetObjectItem(args, "args") : NULL;
            const char *target = (nn && ty_cJSON_IsString(nn)) ? nn->valuestring : "";
            const char *arg_s = (an && ty_cJSON_IsString(an)) ? an->valuestring : "{}";
            if (!target[0]) {
                mcp_reply_text(sid, eid, id_n, "{\"ok\":false,\"error\":\"missing tool name\"}", true);
                return OPRT_OK;
            }
            for (int i = 0; i < AI_MAX_APP_TOOLS; i++) {
                if (g_ai.app_tools[i].used && strcmp(target, g_ai.app_tools[i].name) == 0) {
                    post_mcp_ui_act(6, g_ai.app_tools[i].cb_id, arg_s);
                    mcp_reply_text(sid, eid, id_n, "{\"ok\":true}", false);
                    return OPRT_OK;
                }
            }
            mcp_reply_text(sid, eid, id_n, "{\"ok\":false,\"error\":\"tool not found in active mini-program\"}", true);
            return OPRT_OK;
        }
        if (strcmp(tname, "exit_app") == 0) {
            if (!tapp_runtime_is_running()) {
                mcp_reply_text(sid, eid, id_n, "no mini-program is running", false);
                return OPRT_OK;
            }
            post_mcp_ui_act(2, 0, "");
            mcp_reply_text(sid, eid, id_n, "closed mini-program", false);
            return OPRT_OK;
        }
        if (strcmp(tname, "launch_app") == 0) {
            ty_cJSON *aid = args ? ty_cJSON_GetObjectItem(args, "app_id") : NULL;
            const char *app_id = (aid && ty_cJSON_IsString(aid)) ? aid->valuestring : "";
            if (!app_id[0]) {
                mcp_reply_text(sid, eid, id_n, "missing app_id", true);
                return OPRT_OK;
            }
            post_mcp_ui_act(1, 0, app_id);
            char msg[96];
            snprintf(msg, sizeof(msg), "launching %s", app_id);
            mcp_reply_text(sid, eid, id_n, msg, false);
            return OPRT_OK;
        }
        if (strcmp(tname, "go_home") == 0) {
            post_mcp_ui_act(2, 0, "");
            mcp_reply_text(sid, eid, id_n, "returned to app list home screen", false);
            return OPRT_OK;
        }
        if (strcmp(tname, "go_standby") == 0) {
            post_mcp_ui_act(8, 0, "");
            mcp_reply_text(sid, eid, id_n, "returned to standby screen", false);
            return OPRT_OK;
        }
        if (strcmp(tname, "exit_wakeup") == 0) {
            g_ai.continuous_active = false;
            PR_NOTICE("[TappAI][MCP] exit_wakeup -> continuous_active=false (will return to idle after reply)");
            mcp_reply_text(sid, eid, id_n, "exiting wakeup mode after brief goodbye", false);
            return OPRT_OK;
        }
        if (strcmp(tname, "open_settings") == 0) {
            post_mcp_ui_act(3, 0, "");
            mcp_reply_text(sid, eid, id_n, "opened settings", false);
            return OPRT_OK;
        }
        if (strcmp(tname, "set_volume") == 0) {
            ty_cJSON *vn = args ? ty_cJSON_GetObjectItem(args, "volume") : NULL;
            int vol = (vn && ty_cJSON_IsNumber(vn)) ? vn->valueint : 50;
            if (vol < 0) vol = 0;
            if (vol > 100) vol = 100;
            post_mcp_ui_act(4, vol, "");
            char msg[48];
            snprintf(msg, sizeof(msg), "volume set to %d%%", vol);
            mcp_reply_text(sid, eid, id_n, msg, false);
            return OPRT_OK;
        }
        if (strcmp(tname, "set_brightness") == 0) {
            ty_cJSON *bn = args ? ty_cJSON_GetObjectItem(args, "brightness") : NULL;
            int br = (bn && ty_cJSON_IsNumber(bn)) ? bn->valueint : 80;
            if (br < 10) br = 10;
            if (br > 100) br = 100;
            post_mcp_ui_act(5, br, "");
            char msg[48];
            snprintf(msg, sizeof(msg), "brightness set to %d%%", br);
            mcp_reply_text(sid, eid, id_n, msg, false);
            return OPRT_OK;
        }
        if (strcmp(tname, "set_standby_mode") == 0) {
            ty_cJSON *mn = args ? ty_cJSON_GetObjectItem(args, "mode") : NULL;
            const char *ms = (mn && ty_cJSON_IsString(mn)) ? mn->valuestring : "pet";
            int mode = (strstr(ms, "clock") != NULL || strstr(ms, "表盘") != NULL || strstr(ms, "时钟") != NULL)
                       ? TAPP_STANDBY_CLOCK : TAPP_STANDBY_PET;
            post_mcp_ui_act(7, mode, "");
            mcp_reply_text(sid, eid, id_n,
                           mode == TAPP_STANDBY_PET ? "switched to emoji pet standby" : "switched to clock watchface",
                           false);
            return OPRT_OK;
        }
        for (int i = 0; i < AI_MAX_APP_TOOLS; i++) {
            if (g_ai.app_tools[i].used && strcmp(tname, g_ai.app_tools[i].name) == 0) {
                char *arg_str = args ? ty_cJSON_PrintUnformatted(args) : NULL;
                post_mcp_ui_act(6, g_ai.app_tools[i].cb_id, arg_str ? arg_str : "{}");
                if (arg_str) tal_free(arg_str);
                mcp_reply_text(sid, eid, id_n, "ok", false);
                return OPRT_OK;
            }
        }
        mcp_reply_text(sid, eid, id_n, "unknown tool", true);
        return OPRT_OK;
    }

    return OPRT_NOT_SUPPORTED;
}

static int32_t listen_start_internal_ex(int32_t mode, bool allow_break, bool wait_quiet, bool keep_preroll);
static int32_t listen_start_internal(int32_t mode, bool allow_break, bool wait_quiet);

/* ---- Local KWS ("你好涂鸦") ----
 * Runs inside the T5AI KWS audio callback thread (small stack & holds KWS lock).
 * NEVER call tkl_kws_disable(), tuya_ai_player_stop(), or lv_vendor_disp_lock() here!
 * Defer all heavy work safely to ai_upload_thread (16KB PSRAM stack). */
static void kws_wakeup_cb(TKL_KWS_WAKEUP_WORD_E word)
{
    g_ai.pending_kws_word = (int32_t)word;
    g_ai.pending_kws_wake = true;
}

static void ensure_vad_running(void)
{
    if (!g_ai.vad_inited) {
        TKL_VAD_CONFIG_T vc;
        memset(&vc, 0, sizeof(vc));
        vc.sample_rate = 16000;
        vc.channel_num = 1;
        vc.speech_min_ms = 200;
        vc.noise_min_ms = 1000;
        vc.frame_duration_ms = 10;
        vc.scale = 1.0f;
        if (tkl_vad_init(&vc) == OPRT_OK) {
            g_ai.vad_inited = true;
            tkl_vad_set_threshold(TKL_AUDIO_VAD_MID);
            PR_NOTICE("[TappAI] tkl_vad ready (AEC + RNN-VAD MID + KWS feed active)");
        } else {
            PR_WARN("[TappAI] tkl_vad_init failed");
        }
    }
    if (g_ai.vad_inited && !g_ai.vad_running) {
        if (tkl_vad_start() == OPRT_OK) {
            g_ai.vad_running = true;
            PR_NOTICE("[TappAI] tkl_vad started (feeds 你好涂鸦 KWS)");
        }
    }
}

static void maybe_stop_vad(void)
{
    /* Never call tkl_vad_stop() on T5AI: once stopped, subsequent tkl_vad_start()
     * returns OPRT_OK but stops feeding AEC/VAD/KWS callbacks permanently.
     * Toggle KWS via tkl_kws_enable() / tkl_kws_disable() instead. */
}

static void ensure_kws_init(void)
{
    if (!g_ai.kws_inited) {
        if (tkl_kws_init() == OPRT_OK) {
            tkl_kws_reg_wakeup_cb(kws_wakeup_cb);
            tkl_kws_disable(); /* Stay disabled until sync_kws_policy() confirms agent_ready */
            g_ai.kws_enabled = false;
            g_ai.kws_inited = true;
            PR_NOTICE("[TappAI] KWS ready (你好涂鸦, waiting for session)");
        } else {
            PR_WARN("[TappAI] tkl_kws_init failed");
        }
    }
    /* Ensure AEC+VAD feeds tkl_kws_feed_with_vad() */
    ensure_vad_running();
}

static void sync_kws_policy(void)
{
    bool want = !g_ai.power_sleeping &&
                (g_ai.app_owns_ai ? g_ai.kws_requested : (g_ai.sys_assistant_cfg && g_ai.agent_ready));
    if (want) {
        if (!g_ai.listening && !g_ai.tts_playing && !g_ai.continuous_active) {
            ensure_kws_init();
            if (!g_ai.kws_inited) return;
            ensure_vad_running();
            if (!g_ai.kws_enabled && tkl_kws_enable() == OPRT_OK) {
                g_ai.kws_enabled = true;
                PR_NOTICE("[TappAI] KWS enabled (%s)", g_ai.app_owns_ai ? "APP" : "SYSTEM");
            }
        }
    } else if (g_ai.kws_enabled) {
        tkl_kws_disable();
        g_ai.kws_enabled = false;
        maybe_stop_vad();
    }
}

static void resume_kws_if_idle(void)
{
    bool want = !g_ai.power_sleeping &&
                (g_ai.app_owns_ai ? g_ai.kws_requested : (g_ai.sys_assistant_cfg && g_ai.agent_ready));
    if (!want || g_ai.listening || g_ai.tts_playing || g_ai.continuous_active) {
        return;
    }
    ensure_kws_init();
    if (!g_ai.kws_inited) return;
    ensure_vad_running();
    if (!g_ai.kws_enabled && tkl_kws_enable() == OPRT_OK) {
        g_ai.kws_enabled = true;
        PR_NOTICE("[TappAI] KWS resumed (%s)", g_ai.app_owns_ai ? "APP" : "SYSTEM");
    }
}

void tapp_ai_set_power_sleep(bool sleep)
{
    if (g_ai.power_sleeping == sleep) return;
    g_ai.power_sleeping = sleep;
    if (sleep) {
        if (g_ai.kws_enabled) {
            tkl_kws_disable();
            g_ai.kws_enabled = false;
            PR_NOTICE("[TappAI] KWS paused for screen-off power saving");
        }
    } else {
        resume_kws_if_idle();
    }
}

/* ---- PCM tap from tapp_audio.c (non-blocking) ---- */
static void ai_pcm_tap(const uint8_t *data, uint32_t len)
{
    if ((!g_ai.listening && !g_ai.tts_playing && !g_ai.barge_streaming) ||
        !g_ai.pcm_rb || !g_ai.pcm_mtx || !data || len == 0) return;
    tal_mutex_lock(g_ai.pcm_mtx);
    uint32_t used = tuya_ring_buff_used_size_get(g_ai.pcm_rb);
    if (g_ai.tts_playing && !g_ai.listening && !g_ai.barge_streaming) {
        /* Keep rolling 800ms (25600 B) pre-roll while waiting for VAD during TTS */
        const uint32_t max_barge_preroll = 25600u;
        if (used + len > max_barge_preroll) {
            uint32_t drop = (used + len) - max_barge_preroll;
            if (drop > used) drop = used;
            if (drop > 0) tuya_ring_buff_discard(g_ai.pcm_rb, drop);
        }
    } else if (used + len >= AI_PCM_RING_BYTES) {
        tuya_ring_buff_discard(g_ai.pcm_rb, len);
    }
    tuya_ring_buff_write(g_ai.pcm_rb, data, len);
    tal_mutex_unlock(g_ai.pcm_mtx);
}

/* ---- Low-latency PCM uploader + coalesced latest-wins cloud command worker ---- */
static void flush_pcm_tail(uint8_t *slice)
{
    if (!g_ai.pcm_rb || !g_ai.pcm_mtx || !g_ai.agent_ready) return;
    while (1) {
        uint32_t n = 0;
        tal_mutex_lock(g_ai.pcm_mtx);
        uint32_t avail = tuya_ring_buff_used_size_get(g_ai.pcm_rb);
        if (avail > 0) {
            uint32_t req = (avail > AI_PCM_SLICE_BYTES) ? AI_PCM_SLICE_BYTES : avail;
            n = tuya_ring_buff_read(g_ai.pcm_rb, slice, req);
        }
        tal_mutex_unlock(g_ai.pcm_mtx);
        if (n == 0) break;
        uint64_t ts = tal_system_get_millisecond();
        tuya_ai_audio_input(ts, ts, slice, n, n);
    }
}

static void ai_upload_thread(void *arg)
{
    (void)arg;
    uint8_t *slice = (uint8_t *)tal_psram_malloc(AI_PCM_SLICE_BYTES);
    if (!slice) {
        PR_ERR("[TappAI] slice OOM");
        return;
    }
    g_ai.cloud_input_open = false;

    while (1) {
        /* 0. Handle deferred KWS wakeup safely on ai_upload_thread (never inside KWS audio callback) */
        if (g_ai.pending_kws_wake) {
            int32_t word = g_ai.pending_kws_word;
            g_ai.pending_kws_wake = false;
            PR_NOTICE("[TappAI] KWS wakeup word=%d (handled on ai_upload_thread, ready=%d)",
                      (int)word, g_ai.agent_ready ? 1 : 0);
            tapp_power_wake();
            if (g_ai.agent_ready) {
                suspend_kws_for_conv();
                listen_start_internal(1, true, true);
                if (g_ai.ai_cb_id >= 0) {
                    post_async(ASYNC_AI, g_ai.ai_cb_id, AI_EVT_WAKEUP, word, 0);
                } else if (!g_ai.app_owns_ai && g_ai.sys_assistant_cfg) {
                    sys_bar_schedule_update(AI_STATE_LISTENING, "你好涂鸦 · 请说话", true);
                }
            }
        }

        /* 1. Process coalesced commands (latest-wins, NEVER blocks LVGL UI thread) */
        uint32_t cmds = 0;
        char text_copy[AI_TEXT_MAX];
        text_copy[0] = '\0';
        if (g_ai.cmd_mtx) {
            tal_mutex_lock(g_ai.cmd_mtx);
            cmds = g_ai.pending_cmds;
            g_ai.pending_cmds = 0;
            if (cmds & CMD_SEND_TEXT) {
                snprintf(text_copy, sizeof(text_copy), "%s", g_ai.pending_text);
                g_ai.pending_text[0] = '\0';
            }
            tal_mutex_unlock(g_ai.cmd_mtx);
        }

        if (cmds & CMD_BREAK) {
            if (g_ai.agent_ready) {
                if (g_ai.cloud_input_open) {
                    tuya_ai_input_stop();
                    g_ai.cloud_input_open = false;
                }
                tuya_ai_agent_event(AI_EVENT_CHAT_BREAK, 0);
            } else {
                g_ai.cloud_input_open = false;
            }
        }
        if (cmds & CMD_START_AUDIO) {
            if (g_ai.agent_ready) {
                tuya_ai_input_start(true);
                g_ai.cloud_input_open = true;
            }
        }
        if ((cmds & CMD_SEND_TEXT) && text_copy[0] != '\0') {
            if (g_ai.agent_ready) {
                if (g_ai.cloud_input_open) {
                    tuya_ai_input_stop();
                    g_ai.cloud_input_open = false;
                }
                g_ai.accept_downlink = true;
                tuya_ai_input_start(true);
                uint32_t len = (uint32_t)strlen(text_copy);
                tuya_ai_text_input((uint8_t *)text_copy, len, len);
                tuya_ai_input_stop();
            }
        }
        if (cmds & CMD_STOP_AUDIO) {
            if (g_ai.cloud_input_open) {
                uint32_t gen_before = g_ai.turn_gen;
                flush_pcm_tail(slice);
                uint32_t t0 = (uint32_t)tal_system_get_millisecond();
                tuya_ai_input_stop();
                uint32_t dt = (uint32_t)tal_system_get_millisecond() - t0;
                g_ai.cloud_input_open = false;
                /* Only re-enable downlink if no newer barge-in/tool turn superseded us during stop */
                if (g_ai.turn_gen == gen_before) {
                    g_ai.accept_downlink = true;
                }
                PR_NOTICE("[TappAI][PERF] input_stop done in %u ms", (unsigned)dt);
            } else if (!g_ai.listening && g_ai.agent_ready && !g_ai.tts_playing) {
                /* Nothing was uploaded (e.g. user stopped before speaking): never hang in THINKING */
                if (g_ai.continuous_active) {
                    listen_start_internal(1, false, false);
                } else {
                    set_state(AI_STATE_IDLE);
                    resume_kws_if_idle();
                }
            }
        }

        /* 1.5 Thinking Watchdog: never stay stuck in THINKING if cloud drops reply or sends text without TTS */
        if (g_ai.state == AI_STATE_THINKING && !g_ai.listening && !g_ai.tts_playing && g_ai.agent_ready) {
            uint32_t now_wd = (uint32_t)tal_system_get_millisecond();
            bool nlg_no_tts = (g_ai.nlg_done_ms != 0 && (now_wd - g_ai.nlg_done_ms) >= 1800u);
            bool hard_timeout = (g_ai.thinking_since_ms != 0 && (now_wd - g_ai.thinking_since_ms) >= 12000u);
            if (nlg_no_tts || hard_timeout) {
                PR_WARN("[TappAI] Thinking watchdog recover (nlg_no_tts=%d timeout=%d)",
                        nlg_no_tts ? 1 : 0, hard_timeout ? 1 : 0);
                g_ai.thinking_since_ms = 0;
                g_ai.nlg_done_ms = 0;
                if (g_ai.continuous_active) {
                    listen_start_internal(1, false, false);
                } else {
                    set_state(AI_STATE_IDLE);
                    resume_kws_if_idle();
                }
            }
        }

        /* 1.6 Instant Voice Barge-In during TTS:
         * On T5AI, running software Opus encoding simultaneously with MP3 TTS decoding starves both
         * (causing TTS stutter & 1 pkt/1.5s upload lag). So as soon as AEC+VAD detects user speech:
         *   1) Stop local MP3 player immediately (0ms silence + frees 100% CPU for Opus upload),
         *   2) Send CHAT_BREAK + tuya_ai_input_start(TRUE) while KEEPING the 500ms pre-roll in pcm_rb,
         *   3) Stream the pre-rolled interrupting words + live speech at full speed, then input_stop on VAD NONE. */
        if (!g_ai.listening && g_ai.agent_ready && g_ai.vad_inited &&
            (g_ai.tts_playing || g_ai.barge_streaming)) {
            uint32_t now_bi = (uint32_t)tal_system_get_millisecond();
            TKL_VAD_STATUS_T bi_vs = tkl_vad_get_status();
            if (!g_ai.barge_streaming) {
                if (g_ai.tts_playing && g_ai.tts_start_ms != 0 && (now_bi - g_ai.tts_start_ms) >= 350u &&
                    bi_vs == TKL_VAD_STATUS_SPEECH) {
                    PR_NOTICE("[TappAI][BARGE] VAD speech during TTS -> stop TTS & upload 500ms pre-roll");
                    g_ai.barge_streaming = true;
                    g_ai.barge_speech_ms = now_bi;
                    /* 1. Stop local MP3 playback immediately so CPU is 100% free for Opus */
                    local_silence_now();
                    tapp_audio_set_ai_mic_active(true);
                    set_state(AI_STATE_LISTENING);
                    /* 2. Cancel old cloud turn and start new audio stream (KEEPING 500ms pre-roll in pcm_rb!) */
                    if (g_ai.cloud_input_open) {
                        tuya_ai_input_stop();
                        g_ai.cloud_input_open = false;
                    }
                    tuya_ai_agent_event(AI_EVENT_CHAT_BREAK, 0);
                    tuya_ai_input_start(TRUE);
                    g_ai.cloud_input_open = true;
                }
            } else {
                /* Already streaming barge-in speech at full speed: stop when VAD returns NONE (or 15s max) */
                uint32_t dur = now_bi - g_ai.barge_speech_ms;
                if (bi_vs == TKL_VAD_STATUS_NONE || dur >= 15000u) {
                    PR_NOTICE("[TappAI][BARGE] Barge-in speech ended (dur=%u ms) -> input_stop",
                              (unsigned)dur);
                    g_ai.barge_streaming = false;
                    g_ai.barge_speech_ms = 0;
                    g_ai.perf_stop_ms = now_bi;
                    g_ai.perf_got_asr = false;
                    g_ai.perf_got_nlg = false;
                    g_ai.perf_got_tts = false;
                    if (g_ai.cloud_input_open) {
                        flush_pcm_tail(slice);
                        tuya_ai_input_stop();
                        g_ai.cloud_input_open = false;
                    }
                    g_ai.accept_downlink = true;
                    if (!g_ai.tts_playing && !g_ai.listening) {
                        tapp_audio_set_ai_mic_active(false);
                        set_state(AI_STATE_THINKING);
                    }
                }
            }
        } else {
            g_ai.barge_speech_ms = 0;
        }

        /* 2. In auto-VAD mode, use tkl_vad + mic-energy fallback so post-TTS VAD drift never goes deaf */
        if (g_ai.listening && g_ai.listen_mode == 1 && g_ai.vad_inited) {
            uint32_t now = (uint32_t)tal_system_get_millisecond();
            uint32_t elapsed = now - g_ai.vad_start_ms;
            TKL_VAD_STATUS_T vs = tkl_vad_get_status();
            int32_t mic_lvl = tapp_audio_mic_get_level();

            if (g_ai.vad_wait_quiet) {
                /* Wait for continuous quiet after KWS wakeup or tool command + beep
                 * so trailing audio does not trigger a bogus empty turn. */
                if (vs == TKL_VAD_STATUS_NONE) {
                    if (g_ai.vad_silence_ms == 0) {
                        g_ai.vad_silence_ms = now;
                    } else if ((now - g_ai.vad_silence_ms) >= 180u) {
                        g_ai.vad_wait_quiet = false;
                        g_ai.vad_silence_ms = 0;
                    }
                } else {
                    g_ai.vad_silence_ms = 0;
                }
                if (elapsed >= 750u) {
                    g_ai.vad_wait_quiet = false;
                    g_ai.vad_silence_ms = 0;
                }
            } else if (!g_ai.vad_saw_speech) {
                bool start_now = false;
                bool via_mic = false;
                if (vs == TKL_VAD_STATUS_SPEECH) {
                    start_now = true;
                } else if (mic_lvl >= 14) {
                    if (g_ai.vad_mic_high_ms == 0) g_ai.vad_mic_high_ms = now;
                    else if ((now - g_ai.vad_mic_high_ms) >= 120u) {
                        start_now = true;
                        via_mic = true;
                    }
                } else {
                    g_ai.vad_mic_high_ms = 0;
                }

                if (start_now) {
                    g_ai.vad_saw_speech = true;
                    g_ai.vad_used_mic_fb = via_mic;
                    g_ai.vad_speech_ms = now;
                    g_ai.vad_silence_ms = 0;
                    g_ai.vad_mic_high_ms = 0;
                    if (g_ai.agent_ready && !g_ai.cloud_input_open) {
                        tuya_ai_input_start(true);
                        g_ai.cloud_input_open = true;
                        PR_NOTICE("[TappAI] Auto-VAD speech start (%s, mic=%d) -> input_start",
                                  via_mic ? "mic-fb" : "tkl_vad", (int)mic_lvl);
                    }
                } else if (!g_ai.continuous_active && elapsed >= 6000u) {
                    PR_NOTICE("[TappAI] Auto-VAD no speech timeout");
                    tapp_ai_listen_stop();
                } else if (g_ai.vad_diag_ms == 0 ? (elapsed >= 4000u) : ((now - g_ai.vad_diag_ms) >= 5000u)) {
                    g_ai.vad_diag_ms = now;
                    PR_NOTICE("[TappAI][VAD] waiting (vad=%d mic=%d open=%d)",
                              (int)vs, (int)mic_lvl, g_ai.cloud_input_open ? 1 : 0);
                }
            } else {
                /* Speech is active: wait for end of speech */
                if (!g_ai.vad_used_mic_fb) {
                    if (vs == TKL_VAD_STATUS_SPEECH) {
                        g_ai.vad_silence_ms = 0;
                    } else {
                        /* tkl_vad already waits noise_min_ms=1000ms before returning NONE */
                        PR_NOTICE("[TappAI] Auto-VAD end of speech (dur=%u ms)",
                                  (unsigned)(now - g_ai.vad_speech_ms));
                        tapp_ai_listen_stop();
                    }
                } else {
                    /* Mic-energy fallback path: wait for 950ms quiet (mic < 8 and vad == NONE) */
                    if (vs == TKL_VAD_STATUS_SPEECH || mic_lvl >= 8) {
                        g_ai.vad_silence_ms = 0;
                    } else if (g_ai.vad_silence_ms == 0) {
                        g_ai.vad_silence_ms = now;
                    } else if ((now - g_ai.vad_silence_ms) >= 950u) {
                        PR_NOTICE("[TappAI] Auto-VAD end of speech (mic-fb, dur=%u ms)",
                                  (unsigned)(now - g_ai.vad_speech_ms));
                        tapp_ai_listen_stop();
                    }
                }
            }
        }

        /* 3. Drain available PCM slices whenever cloud input is open (normal listening OR full-duplex barge-in) */
        if ((!g_ai.listening && !g_ai.barge_streaming) || !g_ai.agent_ready || !g_ai.cloud_input_open) {
            /* Keep ~500ms pre-roll in pcm_rb while waiting for speech */
            if (g_ai.listening && g_ai.listen_mode == 1 && g_ai.pcm_rb && g_ai.pcm_mtx) {
                const uint32_t max_preroll = 16000; /* 500ms @ 16kHz 16-bit mono */
                tal_mutex_lock(g_ai.pcm_mtx);
                uint32_t used = tuya_ring_buff_used_size_get(g_ai.pcm_rb);
                if (used > max_preroll) {
                    tuya_ring_buff_discard(g_ai.pcm_rb, used - max_preroll);
                }
                tal_mutex_unlock(g_ai.pcm_mtx);
            }
            tal_system_sleep(5);
            continue;
        }
        bool sent = false;
        while ((g_ai.listening || g_ai.barge_streaming) && g_ai.agent_ready && g_ai.cloud_input_open && g_ai.pcm_rb && g_ai.pcm_mtx) {
            uint32_t n = 0;
            tal_mutex_lock(g_ai.pcm_mtx);
            uint32_t avail = tuya_ring_buff_used_size_get(g_ai.pcm_rb);
            if (avail >= AI_PCM_SLICE_BYTES) {
                n = tuya_ring_buff_read(g_ai.pcm_rb, slice, AI_PCM_SLICE_BYTES);
            }
            tal_mutex_unlock(g_ai.pcm_mtx);
            if (n == 0) break;
            uint64_t ts = tal_system_get_millisecond();
            tuya_ai_audio_input(ts, ts, slice, n, n);
            sent = true;
        }

        if (!sent) {
            tal_system_sleep(5);
        }
    }
}

/* ---- svc_ai_player callbacks ---- */
#if defined(ENABLE_AI_PLAYER) && (ENABLE_AI_PLAYER == 1)
static int player_state_evt_cb(void *data)
{
    if (!data) return OPRT_OK;
    AI_PLAYER_EVT_T *ev = (AI_PLAYER_EVT_T *)data;
    if (ev->handle != g_ai.tts_player) return OPRT_OK;

    if (ev->state == AI_PLAYER_PLAYING) {
        if (!g_ai.accept_downlink) {
            tuya_ai_player_stop(g_ai.tts_player);
            return OPRT_OK;
        }
        g_ai.tts_playing = true;
        g_ai.tts_start_ms = (uint32_t)tal_system_get_millisecond();
        g_ai.barge_speech_ms = 0;
        if (g_ai.pcm_rb && g_ai.pcm_mtx) {
            tal_mutex_lock(g_ai.pcm_mtx);
            tuya_ring_buff_reset(g_ai.pcm_rb);
            tal_mutex_unlock(g_ai.pcm_mtx);
        }
        tapp_audio_set_ai_mic_active(true); /* Keep AEC mic tap active for 500ms barge-in pre-roll */
        tapp_audio_set_tts_playing_flag(true);
        /* Keep KWS disabled during TTS to avoid "wukong kws feed overflow 640" & CPU starvation;
         * full-duplex VAD barge-in handles ANY speech interruption (including "你好涂鸦") directly! */
        suspend_kws_for_conv();
        PR_NOTICE("[TappAI] TTS playing (cont=%d vad=%d kws=%d)",
                  g_ai.continuous_active ? 1 : 0,
                  g_ai.vad_inited ? (int)tkl_vad_get_status() : -1,
                  g_ai.kws_enabled ? 1 : 0);
        set_state(AI_STATE_SPEAKING);
        if (g_ai.ai_cb_id >= 0) post_async(ASYNC_AI, g_ai.ai_cb_id, AI_EVT_TTS_START, 0, 0);
        if (g_ai.tts_cb_id >= 0) post_async(ASYNC_TTS, g_ai.tts_cb_id, TTS_EVT_START, 0, 0);
    } else if (ev->state == AI_PLAYER_STOPPED) {
        g_ai.tts_playing = false;
        g_ai.tts_start_ms = 0;
        if (!g_ai.listening && !g_ai.barge_streaming) {
            g_ai.barge_speech_ms = 0;
            tapp_audio_set_ai_mic_active(false);
        }
        tapp_audio_set_tts_playing_flag(false);
        if (g_ai.ai_cb_id >= 0) post_async(ASYNC_AI, g_ai.ai_cb_id, AI_EVT_TTS_STOP, 0, 0);
        if (g_ai.tts_cb_id >= 0) post_async(ASYNC_TTS, g_ai.tts_cb_id, TTS_EVT_STOP, 0, 0);
        if (g_ai.barge_streaming) {
            /* Full-duplex barge-in is actively streaming user speech to cloud: do NOT reset or restart listening */
            set_state(AI_STATE_LISTENING);
        } else if (g_ai.continuous_active && g_ai.agent_ready && !g_ai.listening) {
            PR_NOTICE("[TappAI] Continuous wake: resume listening after TTS (no break)");
            listen_start_internal(1, false, false);
        } else if (!g_ai.listening && g_ai.agent_ready) {
            set_state(AI_STATE_IDLE);
            resume_kws_if_idle();
        }
    }
    return OPRT_OK;
}
#endif

/* ---- tuya_ai_agent output callbacks ---- */
static OPERATE_RET ai_out_event_cb(AI_EVENT_TYPE type, AI_PACKET_PT ptype, AI_EVENT_ID eid)
{
    (void)eid;
    PR_DEBUG("[TappAI] evt type=%d ptype=%d", (int)type, (int)ptype);
#if defined(ENABLE_AI_PLAYER) && (ENABLE_AI_PLAYER == 1)
    if (g_ai.player_ready) {
        if (type == AI_EVENT_START && ptype == AI_PT_AUDIO) {
            if (!g_ai.accept_downlink) return OPRT_OK;
            if (!g_ai.perf_got_tts && g_ai.perf_stop_ms > 0) {
                g_ai.perf_got_tts = true;
                PR_NOTICE("[TappAI][PERF] TTS start +%u ms after stop",
                          (unsigned)((uint32_t)tal_system_get_millisecond() - g_ai.perf_stop_ms));
            }
            tuya_ai_playlist_clear(g_ai.tts_playlist);
            tuya_ai_player_start(g_ai.tts_player, AI_PLAYER_SRC_MEM, NULL, g_ai.tts_codec);
            tuya_ai_player_set_volume(NULL, tapp_audio_get_volume());
        } else if (type == AI_EVENT_END && ptype == AI_PT_AUDIO) {
            if (!g_ai.accept_downlink) return OPRT_OK;
            tuya_ai_player_feed(g_ai.tts_player, NULL, 0);
        } else if (type == AI_EVENT_CHAT_EXIT) {
            PR_NOTICE("[TappAI] Cloud AI_EVENT_CHAT_EXIT -> exiting continuous wakeup");
            g_ai.continuous_active = false;
        } else if (type == AI_EVENT_CHAT_BREAK) {
            /* Cloud sends CHAT_BREAK to cancel the PREVIOUS turn before streaming the NEW turn's
             * ASR/NLG/TTS. Only stop currently playing audio — NEVER clear g_ai.accept_downlink! */
            if (g_ai.tts_playing) {
                g_ai.tts_playing = false;
                tapp_audio_set_tts_playing_flag(false);
                tuya_ai_playlist_clear(g_ai.tts_playlist);
                tuya_ai_player_stop(g_ai.tts_player);
            }
        }
    }
#endif
    return OPRT_OK;
}

static OPERATE_RET ai_out_media_attr_cb(AI_BIZ_ATTR_INFO_T *attr)
{
    if (!attr) return OPRT_OK;
    if (attr->type == AI_PT_AUDIO && (attr->flag & AI_HAS_ATTR)) {
#if defined(ENABLE_AI_PLAYER) && (ENABLE_AI_PLAYER == 1)
        switch (attr->value.audio.base.codec_type) {
        case AUDIO_CODEC_OPUS:
            g_ai.tts_codec = AI_AUDIO_CODEC_OPUS;
            break;
        case AUDIO_CODEC_MP3:
        default:
            g_ai.tts_codec = AI_AUDIO_CODEC_MP3;
            break;
        }
#endif
    }
    return OPRT_OK;
}

static OPERATE_RET ai_out_media_data_cb(AI_PACKET_PT type, char *data, uint32_t len, uint32_t total_len)
{
    (void)total_len;
    if (type != AI_PT_AUDIO || !data || len == 0) return OPRT_OK;
    if (!g_ai.accept_downlink) return OPRT_OK; /* drop stale queued packets immediately */
#if defined(ENABLE_AI_PLAYER) && (ENABLE_AI_PLAYER == 1)
    if (g_ai.player_ready) {
        return tuya_ai_player_feed(g_ai.tts_player, (uint8_t *)data, len);
    }
#endif
    return OPRT_OK;
}

static bool desc_matches_asr(const char *name, const char *desc, const char *txt)
{
    if (!txt || !txt[0]) return false;
    /* Direct match against tool name or description */
    if (name && name[0] && strstr(txt, name) != NULL) return true;
    if (desc && desc[0] && strstr(desc, txt) != NULL && strlen(txt) >= 4) return true;

    /* Generic directional & lifecycle phrase matching keyed on tool name suffix */
    if (name) {
        if (strstr(name, "up") != NULL &&
            (strstr(txt, "上滑") || strstr(txt, "向上") || strstr(txt, "往上") || strstr(txt, "上面"))) return true;
        if (strstr(name, "down") != NULL &&
            (strstr(txt, "下滑") || strstr(txt, "向下") || strstr(txt, "往下") || strstr(txt, "下面"))) return true;
        if (strstr(name, "left") != NULL &&
            (strstr(txt, "左滑") || strstr(txt, "向左") || strstr(txt, "往左") || strstr(txt, "左边"))) return true;
        if (strstr(name, "right") != NULL &&
            (strstr(txt, "右滑") || strstr(txt, "向右") || strstr(txt, "往右") || strstr(txt, "右边"))) return true;
        if ((strstr(name, "new") != NULL || strstr(name, "reset") != NULL || strstr(name, "restart") != NULL) &&
            (strstr(txt, "新开") || strstr(txt, "重来") || strstr(txt, "重新开始") || strstr(txt, "再来一局"))) return true;
        if ((strstr(name, "exit") != NULL || strstr(name, "quit") != NULL || strstr(name, "close") != NULL) &&
            (strstr(txt, "退出") || strstr(txt, "关闭"))) return true;
    }
    return false;
}

static char     g_last_tool_txt[64];
static uint32_t g_last_tool_ms = 0;

static bool try_dispatch_app_tool_from_asr(const char *txt)
{
    if (!txt || !txt[0]) return false;
    uint32_t now = (uint32_t)tal_system_get_millisecond();
    for (int i = 0; i < AI_MAX_APP_TOOLS; i++) {
        if (!g_ai.app_tools[i].used) continue;
        if (desc_matches_asr(g_ai.app_tools[i].name, g_ai.app_tools[i].desc, txt)) {
            /* Cloud ASR may repeat the same sentence (partial + final): swallow duplicates within 450ms */
            if (g_last_tool_ms != 0 && (now - g_last_tool_ms) < 450u &&
                strncmp(g_last_tool_txt, txt, sizeof(g_last_tool_txt) - 1) == 0) {
                PR_NOTICE("[TappAI][TOOL] duplicate ASR '%s' ignored", txt);
                return true;
            }
            g_last_tool_ms = now;
            snprintf(g_last_tool_txt, sizeof(g_last_tool_txt), "%s", txt);
            PR_NOTICE("[TappAI][TOOL] ASR '%s' -> %s (cb=%d)",
                      txt, g_ai.app_tools[i].name, (int)g_ai.app_tools[i].cb_id);
            post_mcp_ui_act(6, g_ai.app_tools[i].cb_id, "{}");
            return true;
        }
    }
    return false;
}

static OPERATE_RET ai_out_text_cb(AI_TEXT_TYPE_E type, ty_cJSON *root, BOOL_T eof)
{
    if (!root) return OPRT_OK;
    /* Never drop live ASR arriving while the current utterance is uploading to cloud */
    if (!g_ai.accept_downlink && !(type == AI_TEXT_ASR && g_ai.cloud_input_open)) return OPRT_OK;

    if (type == AI_TEXT_ASR) {
        const char *txt = ty_cJSON_IsString(root) ? root->valuestring : "";
        if (!txt) txt = "";
        int32_t tlen = 0;
        if (g_ai.mtx) {
            tal_mutex_lock(g_ai.mtx);
            snprintf(g_ai.asr_text, sizeof(g_ai.asr_text), "%s", txt);
            tlen = (int32_t)strlen(g_ai.asr_text);
            tal_mutex_unlock(g_ai.mtx);
        }
        g_ai.nlg_in_stream = false;
        if (!g_ai.perf_got_asr && g_ai.perf_stop_ms > 0) {
            g_ai.perf_got_asr = true;
            PR_NOTICE("[TappAI][PERF] ASR recv +%u ms after stop: %s",
                      (unsigned)((uint32_t)tal_system_get_millisecond() - g_ai.perf_stop_ms), txt);
        }
        if (g_ai.ai_cb_id >= 0) {
            post_async(ASYNC_AI, g_ai.ai_cb_id, AI_EVT_ASR, tlen == 0 ? 1 : 0, tlen);
            if (tlen > 0) set_state(AI_STATE_THINKING);
        }
        /* Fast local dispatch for active mini-program registered tools (works even without cloud MCP) */
        if (tlen > 0 && try_dispatch_app_tool_from_asr(txt)) {
            local_silence_now();
            if (g_ai.continuous_active && g_ai.agent_ready) {
                /* Wait for quiet after spoken command + game beep before opening next turn */
                listen_start_internal(1, true, true);
            } else if (g_ai.agent_ready) {
                set_state(AI_STATE_IDLE);
                resume_kws_if_idle();
            }
            return OPRT_OK;
        }
        if (!g_ai.app_owns_ai && g_ai.sys_assistant_cfg && tlen > 0) {
            sys_bar_schedule_update(AI_STATE_THINKING, txt, true);
            post_pet_notify(3, 1, txt);
        }
        if (tlen == 0 && !g_ai.listening && !g_ai.tts_playing && g_ai.agent_ready) {
            if (g_ai.continuous_active) {
                PR_NOTICE("[TappAI] Continuous wake: empty ASR, resume listening (no break)");
                listen_start_internal(1, false, false);
            } else {
                set_state(AI_STATE_IDLE);
                resume_kws_if_idle();
            }
        }
        if (g_ai.asr_cb_id >= 0 && tlen > 0) {
            int32_t cmd = match_builtin_cmd(txt);
            post_async(ASYNC_ASR, g_ai.asr_cb_id, cmd > 0 ? ASR_EVT_CMD_MATCH : ASR_EVT_FINAL, cmd, tlen);
        }
    } else if (type == AI_TEXT_NLG) {
        ty_cJSON *cnode = ty_cJSON_GetObjectItem(root, "content");
        const char *content = (cnode && ty_cJSON_IsString(cnode) && cnode->valuestring) ? cnode->valuestring : "";
        size_t clen = strlen(content);
        int32_t total = 0;

        if (g_ai.mtx) {
            tal_mutex_lock(g_ai.mtx);
            if (!g_ai.nlg_in_stream) {
                snprintf(g_ai.reply_text, sizeof(g_ai.reply_text), "%s", content);
            } else if (clen > 0) {
                size_t cur = strlen(g_ai.reply_text);
                size_t rem = (cur < sizeof(g_ai.reply_text) - 1) ? (sizeof(g_ai.reply_text) - 1 - cur) : 0;
                if (rem > 0) {
                    if (clen > rem) clen = rem;
                    memcpy(g_ai.reply_text + cur, content, clen);
                    g_ai.reply_text[cur + clen] = '\0';
                }
            }
            total = (int32_t)strlen(g_ai.reply_text);
            tal_mutex_unlock(g_ai.mtx);
        }

        if (!g_ai.app_owns_ai && g_ai.sys_assistant_cfg && content[0] != '\0') {
            sys_bar_schedule_update(AI_STATE_SPEAKING, NULL, true);
            if (!g_ai.nlg_in_stream || eof) {
                char snap[128];
                snap[0] = '\0';
                if (g_ai.mtx) {
                    tal_mutex_lock(g_ai.mtx);
                    snprintf(snap, sizeof(snap), "%s", g_ai.reply_text);
                    tal_mutex_unlock(g_ai.mtx);
                }
                if (snap[0] != '\0') post_pet_notify(3, 0, snap);
            }
        }
        if (content[0] != '\0' && g_ai.state == AI_STATE_THINKING) {
            g_ai.thinking_since_ms = (uint32_t)tal_system_get_millisecond();
        }
        if (eof && g_ai.state == AI_STATE_THINKING && !g_ai.tts_playing) {
            g_ai.nlg_done_ms = (uint32_t)tal_system_get_millisecond();
        }
        if (!g_ai.nlg_in_stream) {
            if (content[0] != '\0') {
                if (!g_ai.perf_got_nlg && g_ai.perf_stop_ms > 0) {
                    g_ai.perf_got_nlg = true;
                    PR_NOTICE("[TappAI][PERF] NLG 1st token +%u ms after stop",
                              (unsigned)((uint32_t)tal_system_get_millisecond() - g_ai.perf_stop_ms));
                }
                post_async(ASYNC_AI, g_ai.ai_cb_id, AI_EVT_REPLY_START, 0, total);
                if (eof) {
                    post_async(ASYNC_AI, g_ai.ai_cb_id, AI_EVT_REPLY_END, 0, total);
                } else {
                    g_ai.nlg_in_stream = true;
                }
            } else if (eof) {
                post_async(ASYNC_AI, g_ai.ai_cb_id, AI_EVT_REPLY_END, 0, total);
            }
        } else if (eof) {
            post_async(ASYNC_AI, g_ai.ai_cb_id, AI_EVT_REPLY_END, 0, total);
            g_ai.nlg_in_stream = false;
        } else {
            post_async(ASYNC_AI, g_ai.ai_cb_id, AI_EVT_REPLY_DELTA, 0, total);
        }
    } else if (type == AI_TEXT_SKILL) {
        /* Forward emotion/expression skills to mini-programs via AI_EVT_EMOTION */
        ty_cJSON *emo = ty_cJSON_GetObjectItem(root, "emo");
        if (!emo) emo = ty_cJSON_GetObjectItem(root, "emotion");
        if (!emo) {
            ty_cJSON *data = ty_cJSON_GetObjectItem(root, "data");
            if (data && ty_cJSON_IsObject(data)) {
                emo = ty_cJSON_GetObjectItem(data, "emo");
                if (!emo) emo = ty_cJSON_GetObjectItem(data, "emotion");
            }
        }
        if (emo && ty_cJSON_IsString(emo) && emo->valuestring && emo->valuestring[0]) {
            int32_t elen = 0;
            if (g_ai.mtx) {
                tal_mutex_lock(g_ai.mtx);
                snprintf(g_ai.emotion_text, sizeof(g_ai.emotion_text), "%s", emo->valuestring);
                elen = (int32_t)strlen(g_ai.emotion_text);
                tal_mutex_unlock(g_ai.mtx);
            }
            if (g_ai.ai_cb_id >= 0) {
                post_async(ASYNC_AI, g_ai.ai_cb_id, AI_EVT_EMOTION, 0, elen);
            } else if (!g_ai.app_owns_ai && elen > 0) {
                post_pet_notify(2, 0, emo->valuestring);
            }
        }
    }
    return OPRT_OK;
}

static OPERATE_RET ai_out_alert_cb(AI_ALERT_TYPE_E type)
{
    PR_NOTICE("[TappAI] cloud alert=%d", (int)type);
    if (type == AT_PLEASE_AGAIN) {
        if (g_ai.ai_cb_id >= 0) {
            post_async(ASYNC_AI, g_ai.ai_cb_id, AI_EVT_ASR, 1, 0);
        }
        if (!g_ai.listening && !g_ai.tts_playing && g_ai.agent_ready) {
            if (g_ai.continuous_active) {
                PR_NOTICE("[TappAI] AT_PLEASE_AGAIN -> resume listening");
                listen_start_internal(1, false, false);
            } else {
                set_state(AI_STATE_IDLE);
                resume_kws_if_idle();
            }
        }
    }
    return OPRT_OK;
}

static int session_init_cb(void *data)
{
    (void)data;
    OPERATE_RET rt = tuya_ai_agent_crt_session("", 0, 0, NULL, 0);
    if (rt == OPRT_OK) {
        g_ai.agent_ready = true;
        g_ai.cloud_input_open = false;
        g_ai.listening = false;
        g_ai.continuous_active = false;
        g_ai.tts_playing = false;
        tapp_audio_set_ai_mic_active(false);
        tapp_audio_set_tts_playing_flag(false);
        set_state(AI_STATE_IDLE);
        sync_kws_policy();
        PR_NOTICE("[TappAI] Tuya AI session ready (reconnected & KWS synced)");
    } else {
        PR_ERR("[TappAI] crt_session failed: %d", rt);
    }
    return 0;
}

static void init_agent_once(void)
{
    if (g_ai.agent_inited) return;

#if defined(ENABLE_AI_PLAYER) && (ENABLE_AI_PLAYER == 1)
    if (!g_ai.player_ready) {
        AI_PLAYER_CFG_T pcfg = {.sample = 16000, .datebits = 16, .channel = 1};
        if (tuya_ai_player_service_init(&pcfg) == OPRT_OK &&
            tuya_ai_player_create(AI_PLAYER_MODE_FOREGROUND, &g_ai.tts_player) == OPRT_OK) {
            AI_PLAYLIST_CFG_T lcfg = {.auto_play = true, .capacity = 2};
            tuya_ai_playlist_create(g_ai.tts_player, &lcfg, &g_ai.tts_playlist);
            tal_event_subscribe(EVENT_AI_PLAYER_STATE, "tapp_ai_pl", player_state_evt_cb, SUBSCRIBE_TYPE_NORMAL);
            g_ai.tts_codec = AI_AUDIO_CODEC_MP3;
            g_ai.player_ready = true;
            PR_NOTICE("[TappAI] svc_ai_player ready");
        }
    }
#endif

    AI_AGENT_CFG_T cfg;
    memset(&cfg, 0, sizeof(cfg));
#if defined(ENABLE_COMP_AI_AUDIO_CODEC_OPUS) || defined(ENABLE_TUYA_CODEC_OPUS)
    cfg.attr.audio.codec_type = AUDIO_CODEC_OPUS;
#else
    cfg.attr.audio.codec_type = AUDIO_CODEC_PCM;
#endif
    cfg.attr.audio.sample_rate = 16000;
    cfg.attr.audio.channels = 1;
    cfg.attr.audio.bit_depth = 16;
    cfg.codec_enable = TRUE;
    cfg.output.event_cb = ai_out_event_cb;
    cfg.output.media_attr_cb = ai_out_media_attr_cb;
    cfg.output.media_data_cb = ai_out_media_data_cb;
    cfg.output.text_cb = ai_out_text_cb;
    cfg.output.alert_cb = ai_out_alert_cb;

    if (tuya_ai_agent_init(&cfg) == OPRT_OK) {
        g_ai.agent_inited = true;
        tuya_ai_agent_mcp_set_cb(ai_mcp_cb, NULL);
        tal_event_subscribe(EVENT_AI_CLIENT_RUN, "tapp_ai_sess", session_init_cb, SUBSCRIBE_TYPE_NORMAL);
        /* Do NOT set agent_ready or enable KWS until tuya_ai_agent_crt_session() actually succeeds
         * (usually inside session_init_cb when EVENT_AI_CLIENT_RUN fires), otherwise early KWS
         * wakeup calls tuya_ai_audio_input() on a NULL session (MemFault at 0x0000004c)! */
        if (tuya_ai_agent_crt_session("", 0, 0, NULL, 0) == OPRT_OK) {
            g_ai.agent_ready = true;
            set_state(AI_STATE_IDLE);
            sync_kws_policy();
            PR_NOTICE("[TappAI] tuya_ai_agent initialized & session ready (MCP enabled)");
        } else {
            g_ai.agent_ready = false;
            PR_NOTICE("[TappAI] tuya_ai_agent initialized (waiting for EVENT_AI_CLIENT_RUN before enabling KWS)");
        }
    } else {
        set_err_text("AI Agent 初始化失败", -1);
    }
}

/* ---- Tuya IoT Client ---- */
static void iot_event_handler(tuya_iot_client_t *client, tuya_event_msg_t *event)
{
    (void)client;
    if (!event) return;
    PR_DEBUG("[TappAI] IoT event=%d(%s)", event->id, EVENT_ID2STR(event->id));
    switch (event->id) {
    case TUYA_EVENT_BIND_START:
        PR_NOTICE("[TappAI] Bind start (waiting for Direct MQTT or BLE/AP NetCfg)");
        break;
    case TUYA_EVENT_DIRECT_MQTT_CONNECTED:
        PR_NOTICE("[TappAI] Direct MQTT connected! Scan QR URL: https://smartapp.tuya.com/s/p?p=%s&uuid=%s&v=2.0",
                  g_ai.pid, g_ai.uuid);
        set_state(AI_STATE_UNBOUND);
        break;
    case TUYA_EVENT_BIND_TOKEN_ON:
        PR_NOTICE("[TappAI] Bind token received, activating device...");
        break;
    case TUYA_EVENT_TIMESTAMP_SYNC:
        PR_NOTICE("[TappAI] Cloud timestamp synced: %d", event->value.asInteger);
        break;
    case TUYA_EVENT_MQTT_CONNECTED:
        g_ai.mqtt_connected = true;
        init_agent_once();
        break;
    case TUYA_EVENT_MQTT_DISCONNECT:
        g_ai.mqtt_connected = false;
        g_ai.agent_ready = false;
        set_state(wifi_is_up() ? AI_STATE_UNBOUND : AI_STATE_OFFLINE);
        break;
    default:
        break;
    }
}

static bool iot_network_check(void)
{
    return wifi_is_up();
}

static void iot_yield_thread(void *arg)
{
    (void)arg;
    while (1) {
        if (g_ai.iot_inited) {
            tuya_iot_yield(&g_ai.iot_client);
        } else {
            tal_system_sleep(500);
        }
    }
}

void tapp_ai_boot(void)
{
    if (g_ai.booted) return;
    g_ai.booted = true;

    tal_mutex_create_init(&g_ai.mtx);
    tal_mutex_create_init(&g_ai.pcm_mtx);
    tal_mutex_create_init(&g_ai.cmd_mtx);
    tuya_ring_buff_create(AI_PCM_RING_BYTES, OVERFLOW_PSRAM_STOP_TYPE, &g_ai.pcm_rb);
    tapp_audio_set_pcm_tap(ai_pcm_tap);

    g_ai.ai_cb_id = -1;
    g_ai.asr_cb_id = -1;
    g_ai.tts_cb_id = -1;
    g_ai.accept_downlink = true;
    g_ai.continuous_cfg = true;
    g_ai.sys_assistant_cfg = true;
    g_ai.proactive_cfg = true;
    g_ai.app_owns_ai = false;
    {
        uint8_t *cv = NULL;
        size_t cl = 0;
        if (tal_kv_get("tb_ai_cont", &cv, &cl) == OPRT_OK && cv && cl >= 1) {
            g_ai.continuous_cfg = (cv[0] != 0);
            tal_kv_free(cv);
        }
        cv = NULL; cl = 0;
        if (tal_kv_get("tb_ai_sys", &cv, &cl) == OPRT_OK && cv && cl >= 1) {
            g_ai.sys_assistant_cfg = (cv[0] != 0);
            tal_kv_free(cv);
        }
        cv = NULL; cl = 0;
        if (tal_kv_get("tb_ai_proact", &cv, &cl) == OPRT_OK && cv && cl >= 1) {
            g_ai.proactive_cfg = (cv[0] != 0);
            tal_kv_free(cv);
        }
    }
#if defined(ENABLE_AI_PLAYER) && (ENABLE_AI_PLAYER == 1)
    g_ai.tts_codec = AI_AUDIO_CODEC_MP3;
#else
    g_ai.tts_codec = 0;
#endif

    load_cred_kv("tb_tuya_pid", TAPP_TUYA_PRODUCT_ID, g_ai.pid, sizeof(g_ai.pid));
    load_cred_kv("tb_tuya_uuid", TAPP_TUYA_UUID, g_ai.uuid, sizeof(g_ai.uuid));
    load_cred_kv("tb_tuya_authkey", TAPP_TUYA_AUTHKEY, g_ai.authkey, sizeof(g_ai.authkey));
    g_ai.has_pid = (g_ai.pid[0] != '\0');

    THREAD_CFG_T up_cfg;
    memset(&up_cfg, 0, sizeof(up_cfg));
    up_cfg.stackDepth = 1024 * 16;
    up_cfg.priority   = THREAD_PRIO_2;
    up_cfg.thrdname   = "tapp_ai_up";
    up_cfg.psram_mode = 1;
    tal_thread_create_and_start(&g_ai.upload_thrd, NULL, NULL, ai_upload_thread, NULL, &up_cfg);

    ensure_kws_init();

    if (!g_ai.has_pid) {
        g_ai.state = AI_STATE_NO_PID;
        PR_WARN("[TappAI] PID 为空：请通过 KV (tb_tuya_pid) 或 tapp_ai_config.h 配置后重启以连接涂鸦 AI 云");
        return;
    }

    tuya_iot_config_t icfg = {
        .software_ver  = PROJECT_VERSION,
        .productkey    = g_ai.pid,
        .uuid          = g_ai.uuid,
        .authkey       = g_ai.authkey,
        .event_handler = iot_event_handler,
        .network_check = iot_network_check,
    };
    if (tuya_iot_init(&g_ai.iot_client, &icfg) == OPRT_OK) {
        g_ai.iot_inited = true;
        g_ai.state = wifi_is_up() ? AI_STATE_UNBOUND : AI_STATE_OFFLINE;

        /* Register Direct MQTT binding so QR-code scanning works on Wi-Fi without re-provisioning */
        tuya_iot_token_get_port_register(&g_ai.iot_client, mqtt_bind_token_get);
#if defined(ENABLE_WIFI) && (ENABLE_WIFI == 1)
        /* Also register BLE/AP NetCfg callback now that tuya_iot_client_get() is valid */
        netcfg_args_t ncfg = { .type = NETCFG_TUYA_BLE | NETCFG_TUYA_WIFI_AP };
        netmgr_conn_set(NETCONN_WIFI, NETCONN_CMD_NETCFG, &ncfg);
#endif

        tuya_iot_start(&g_ai.iot_client);

        THREAD_CFG_T iot_cfg;
        memset(&iot_cfg, 0, sizeof(iot_cfg));
        iot_cfg.stackDepth = 1024 * 6;
        iot_cfg.priority   = THREAD_PRIO_4;
        iot_cfg.thrdname   = "tapp_iot";
        iot_cfg.psram_mode = 0;
        tal_thread_create_and_start(&g_ai.iot_thrd, NULL, NULL, iot_yield_thread, NULL, &iot_cfg);
        PR_NOTICE("[TappAI] tuya_iot started (pid=%s, uuid=%s)", g_ai.pid, g_ai.uuid);
    } else {
        g_ai.state = AI_STATE_ERROR;
        PR_ERR("[TappAI] tuya_iot_init failed");
    }
}

void tapp_ai_on_app_stop(void)
{
    bool was_app_owner = g_ai.app_owns_ai;
    g_ai.kws_requested = false;
    g_ai.app_owns_ai = false;
    g_ai.ai_cb_id = -1;
    g_ai.asr_cb_id = -1;
    g_ai.tts_cb_id = -1;
    memset(g_ai.app_tools, 0, sizeof(g_ai.app_tools));

    /* Only interrupt the voice session if the exiting mini-program owned AI (e.g. voice_chat).
     * When exiting a regular mini-program (like 2048) via system voice assistant, keep the
     * ongoing system conversation alive seamlessly! */
    if (was_app_owner) {
        tapp_ai_listen_stop();
        tapp_ai_interrupt();
        sync_kws_policy();
    } else if (!g_ai.listening && !g_ai.tts_playing && !g_ai.continuous_active) {
        sync_kws_policy();
    }
}

bool tapp_ai_is_tts_playing(void) { return g_ai.tts_playing; }

int32_t tapp_ai_get_ready_mask(void)
{
    int32_t mask = 0;
    if (wifi_is_up()) mask |= AI_READY_WIFI;
    if (g_ai.has_pid) mask |= AI_READY_PID;
    if (g_ai.mqtt_connected) mask |= AI_READY_MQTT;
    if (g_ai.agent_ready) mask |= AI_READY_AGENT;
    return mask;
}

int32_t tapp_ai_get_state(void)
{
    if (!g_ai.has_pid) return AI_STATE_NO_PID;
    if (!wifi_is_up()) return AI_STATE_OFFLINE;
    if (!g_ai.agent_ready) return AI_STATE_UNBOUND;
    return g_ai.state;
}

int32_t tapp_ai_init(int32_t cb_id)
{
    g_ai.ai_cb_id = cb_id;
    g_ai.app_owns_ai = (cb_id >= 0);
    if (g_ai.app_owns_ai) {
        sys_bar_schedule_update(AI_STATE_IDLE, NULL, false);
    }
    sync_kws_policy();
    return 0;
}

static int32_t listen_start_internal_ex(int32_t mode, bool allow_break, bool wait_quiet, bool keep_preroll)
{
    if (!g_ai.has_pid) {
        set_err_text("未配置涂鸦 PID", -2);
        return -2;
    }
    if (!wifi_is_up()) {
        set_err_text("请先在设置中连接 Wi-Fi", -3);
        return -3;
    }
    if (!g_ai.agent_ready) {
        set_err_text("等待涂鸦 AI 云连接中", -4);
        return -4;
    }

    /* Pause KWS while actively conversing so it does not compete or print kws vad logs */
    suspend_kws_for_conv();

    /* Send CHAT_BREAK only on real barge-in, never when resuming normally after TTS/ASR */
    bool need_break = allow_break && (g_ai.state == AI_STATE_THINKING ||
                                      g_ai.state == AI_STATE_SPEAKING ||
                                      g_ai.tts_playing ||
                                      g_ai.listening);
    g_ai.listen_mode = mode;
    g_ai.continuous_active = (mode == 1 && g_ai.continuous_cfg);
    g_ai.listening = true; /* set BEFORE local_silence_now so AI_PLAYER_STOPPED never re-enters */
    if (allow_break || g_ai.tts_playing) {
        local_silence_now();
    } else {
        /* Normal resume after AI_PLAYER_STOPPED: do not call tuya_ai_player_stop from inside player callback */
        g_ai.accept_downlink = false;
        g_ai.turn_gen++;
        g_ai.nlg_in_stream = false;
    }

    uint32_t now_ms = (uint32_t)tal_system_get_millisecond();
    g_ai.vad_saw_speech = keep_preroll;
    g_ai.vad_used_mic_fb = keep_preroll; /* On barge-in, use 950ms quiet end-of-speech so VAD blip doesn't cut off early */
    g_ai.vad_start_ms = now_ms;
    g_ai.vad_speech_ms = keep_preroll ? now_ms : 0;
    g_ai.vad_silence_ms = 0;
    g_ai.vad_mic_high_ms = 0;
    g_ai.vad_diag_ms = 0;
    g_ai.vad_wait_quiet = (!keep_preroll && wait_quiet && mode == 1 && g_ai.vad_inited);
    g_ai.perf_stop_ms = 0;
    g_ai.perf_got_asr = false;
    g_ai.perf_got_nlg = false;
    g_ai.perf_got_tts = false;
    if (!keep_preroll && g_ai.pcm_rb && g_ai.pcm_mtx) {
        tal_mutex_lock(g_ai.pcm_mtx);
        tuya_ring_buff_reset(g_ai.pcm_rb);
        tal_mutex_unlock(g_ai.pcm_mtx);
    }

    if (mode == 1) {
        ensure_vad_running();
    }

    /* In manual mode (mode==0) or voice barge-in (keep_preroll), open cloud input immediately so pre-rolled speech uploads right away. */
    if (g_ai.cmd_mtx) {
        tal_mutex_lock(g_ai.cmd_mtx);
        g_ai.pending_cmds = (need_break ? CMD_BREAK : 0u) |
                            ((mode == 0 || keep_preroll) ? CMD_START_AUDIO : 0u);
        g_ai.pending_text[0] = '\0';
        tal_mutex_unlock(g_ai.cmd_mtx);
    }
    g_ai.listening = true;
    tapp_audio_set_ai_mic_active(true);
    set_state(AI_STATE_LISTENING);
    PR_NOTICE("[TappAI][PERF] listen_start mode=%d break=%d wait_quiet=%d preroll=%d",
              (int)mode, need_break ? 1 : 0, g_ai.vad_wait_quiet ? 1 : 0, keep_preroll ? 1 : 0);
    return 0;
}

static int32_t listen_start_internal(int32_t mode, bool allow_break, bool wait_quiet)
{
    return listen_start_internal_ex(mode, allow_break, wait_quiet, false);
}

int32_t tapp_ai_listen_start(int32_t mode)
{
    return listen_start_internal(mode, true, false);
}

void tapp_ai_listen_stop(void)
{
    if (!g_ai.listening) return;
    g_ai.listening = false;
    tapp_audio_set_ai_mic_active(false);
    g_ai.perf_stop_ms = (uint32_t)tal_system_get_millisecond();
    g_ai.perf_got_asr = false;
    g_ai.perf_got_nlg = false;
    g_ai.perf_got_tts = false;
    maybe_stop_vad();
    g_ai.accept_downlink = true;
    if (g_ai.cmd_mtx) {
        tal_mutex_lock(g_ai.cmd_mtx);
        g_ai.pending_cmds |= CMD_STOP_AUDIO;
        tal_mutex_unlock(g_ai.cmd_mtx);
    }
    if (g_ai.agent_ready) {
        set_state(AI_STATE_THINKING);
    }
}

int32_t tapp_ai_send_text(const char *text)
{
    if (!text || !text[0]) return -1;
    if (!g_ai.has_pid) {
        set_err_text("未配置涂鸦 PID", -2);
        return -2;
    }
    if (!g_ai.agent_ready) {
        set_err_text("涂鸦 AI 云未就绪", -4);
        return -4;
    }
    g_ai.listening = false;
    tapp_audio_set_ai_mic_active(false);
    suspend_kws_for_conv();
    local_silence_now();
    /* Latest-wins: overwrite any pending unsent text & break previous turn immediately */
    if (g_ai.cmd_mtx) {
        tal_mutex_lock(g_ai.cmd_mtx);
        snprintf(g_ai.pending_text, sizeof(g_ai.pending_text), "%s", text);
        g_ai.pending_cmds = CMD_BREAK | CMD_SEND_TEXT;
        tal_mutex_unlock(g_ai.cmd_mtx);
    }
    set_state(AI_STATE_THINKING);
    return 0;
}

void tapp_ai_interrupt(void)
{
    g_ai.listening = false;
    g_ai.barge_streaming = false;
    g_ai.continuous_active = false;
    g_ai.tts_start_ms = 0;
    g_ai.barge_speech_ms = 0;
    tapp_audio_set_ai_mic_active(false);
    local_silence_now();
    resume_kws_if_idle();
    maybe_stop_vad();
    if (g_ai.cmd_mtx) {
        tal_mutex_lock(g_ai.cmd_mtx);
        g_ai.pending_cmds = CMD_BREAK;
        g_ai.pending_text[0] = '\0';
        tal_mutex_unlock(g_ai.cmd_mtx);
    }
    if (g_ai.agent_ready) {
        set_state(AI_STATE_IDLE);
    }
    if (!g_ai.app_owns_ai) {
        sys_bar_schedule_update(AI_STATE_IDLE, NULL, false);
    }
}

int32_t tapp_ai_read_text(int32_t which, char *out, uint32_t max_len)
{
    if (!out || max_len == 0) return -1;
    int32_t n = 0;
    if (g_ai.mtx) tal_mutex_lock(g_ai.mtx);
    const char *src = "";
    if (which == AI_TEXT_SEL_ASR) src = g_ai.asr_text;
    else if (which == AI_TEXT_SEL_REPLY) src = g_ai.reply_text;
    else if (which == AI_TEXT_SEL_ERROR) src = g_ai.err_text;
    else if (which == AI_TEXT_SEL_EMOTION) src = g_ai.emotion_text;
    size_t l = strlen(src);
    if (l >= max_len) l = max_len - 1;
    memcpy(out, src, l);
    out[l] = '\0';
    n = (int32_t)l;
    if (g_ai.mtx) tal_mutex_unlock(g_ai.mtx);
    return n;
}

int32_t tapp_ai_kws_enable(int32_t enable)
{
    if (enable) {
        g_ai.kws_requested = true;
        if (g_ai.listening || g_ai.tts_playing || g_ai.continuous_active) {
            return 0; /* defer until conversation returns to idle */
        }
        ensure_kws_init();
        if (!g_ai.kws_inited) return -1;
        ensure_vad_running();
        if (!g_ai.kws_enabled) {
            if (tkl_kws_enable() == OPRT_OK) {
                g_ai.kws_enabled = true;
                PR_NOTICE("[TappAI] KWS enabled (你好涂鸦)");
                return 0;
            }
            return -1;
        }
    } else {
        g_ai.kws_requested = false;
        if (g_ai.kws_enabled) {
            tkl_kws_disable();
            g_ai.kws_enabled = false;
        }
        maybe_stop_vad();
    }
    return 0;
}

bool tapp_ai_get_continuous(void)
{
    return g_ai.continuous_cfg;
}

void tapp_ai_set_continuous(bool enable)
{
    g_ai.continuous_cfg = enable;
    if (!enable) {
        g_ai.continuous_active = false;
    }
    uint8_t v = enable ? 1u : 0u;
    tal_kv_set("tb_ai_cont", &v, 1);
    PR_NOTICE("[TappAI] Continuous wake mode: %s", enable ? "ON" : "OFF");
}

bool tapp_ai_get_sys_assistant(void)
{
    return g_ai.sys_assistant_cfg;
}

void tapp_ai_set_sys_assistant(bool enable)
{
    g_ai.sys_assistant_cfg = enable;
    uint8_t v = enable ? 1u : 0u;
    tal_kv_set("tb_ai_sys", &v, 1);
    if (!enable && !g_ai.app_owns_ai) {
        tapp_ai_interrupt();
        sys_bar_schedule_update(AI_STATE_IDLE, NULL, false);
    }
    sync_kws_policy();
    PR_NOTICE("[TappAI] System voice assistant: %s", enable ? "ON" : "OFF");
}

bool tapp_ai_get_proactive(void)
{
    return g_ai.proactive_cfg;
}

void tapp_ai_set_proactive(bool enable)
{
    g_ai.proactive_cfg = enable;
    uint8_t v = enable ? 1u : 0u;
    tal_kv_set("tb_ai_proact", &v, 1);
    PR_NOTICE("[TappAI] Proactive desktop speech: %s", enable ? "ON" : "OFF");
}

bool tapp_ai_is_busy(void)
{
    return g_ai.listening || g_ai.tts_playing || g_ai.continuous_active ||
           g_ai.state == AI_STATE_LISTENING || g_ai.state == AI_STATE_THINKING ||
           g_ai.state == AI_STATE_SPEAKING;
}

int32_t tapp_ai_proactive_speak(const char *prompt)
{
    if (!prompt || !prompt[0]) return -1;
    if (!g_ai.proactive_cfg || !g_ai.sys_assistant_cfg || g_ai.app_owns_ai) return -2;
    if (!g_ai.has_pid || !wifi_is_up() || !g_ai.agent_ready) return -3;
    if (tapp_ai_is_busy()) return -4;

    g_ai.continuous_active = false;
    g_ai.listening = false;
    tapp_audio_set_ai_mic_active(false);
    suspend_kws_for_conv();
    g_ai.accept_downlink = true;
    g_ai.turn_gen++;
    g_ai.nlg_in_stream = false;

    if (g_ai.cmd_mtx) {
        tal_mutex_lock(g_ai.cmd_mtx);
        snprintf(g_ai.pending_text, sizeof(g_ai.pending_text), "%s", prompt);
        g_ai.pending_cmds = CMD_SEND_TEXT;
        tal_mutex_unlock(g_ai.cmd_mtx);
    }
    set_state(AI_STATE_THINKING);
    return 0;
}

int32_t tapp_ai_register_tool(const char *name, const char *desc, int32_t cb_id)
{
    if (!name || !name[0]) return -1;
    for (int i = 0; i < AI_MAX_APP_TOOLS; i++) {
        if (g_ai.app_tools[i].used && strcmp(g_ai.app_tools[i].name, name) == 0) {
            snprintf(g_ai.app_tools[i].desc, sizeof(g_ai.app_tools[i].desc), "%s", desc ? desc : name);
            g_ai.app_tools[i].cb_id = cb_id;
            return 0;
        }
    }
    for (int i = 0; i < AI_MAX_APP_TOOLS; i++) {
        if (!g_ai.app_tools[i].used) {
            g_ai.app_tools[i].used = true;
            snprintf(g_ai.app_tools[i].name, sizeof(g_ai.app_tools[i].name), "%s", name);
            snprintf(g_ai.app_tools[i].desc, sizeof(g_ai.app_tools[i].desc), "%s", desc ? desc : name);
            g_ai.app_tools[i].cb_id = cb_id;
            PR_NOTICE("[TappAI][MCP] App registered tool: %s", name);
            return 0;
        }
    }
    return -2;
}

int32_t tapp_ai_read_tool_args(char *out, uint32_t max_len)
{
    if (!out || max_len == 0) return -1;
    int32_t n = 0;
    if (g_ai.mtx) tal_mutex_lock(g_ai.mtx);
    size_t l = strlen(g_ai.last_tool_args);
    if (l >= max_len) l = max_len - 1;
    memcpy(out, g_ai.last_tool_args, l);
    out[l] = '\0';
    n = (int32_t)l;
    if (g_ai.mtx) tal_mutex_unlock(g_ai.mtx);
    return n;
}

/* ---- Legacy sys_asr adapter (reuses Tuya Cloud ASR) ---- */
int32_t tapp_asr_start(int32_t cb_id)
{
    g_ai.asr_cb_id = cb_id;
    return tapp_ai_listen_start(1);
}

void tapp_asr_stop(void)
{
    g_ai.asr_cb_id = -1;
    tapp_ai_listen_stop();
}

int32_t tapp_asr_read_text(char *out, uint32_t max_len)
{
    return tapp_ai_read_text(AI_TEXT_SEL_ASR, out, max_len);
}

/* ---- sys_tts adapter (routes through Tuya AI Agent) ---- */
int32_t tapp_tts_speak(const char *text, int32_t cb_id)
{
    g_ai.tts_cb_id = cb_id;
    int32_t rc = tapp_ai_send_text(text);
    if (rc != 0 && cb_id >= 0) {
        post_async(ASYNC_TTS, cb_id, TTS_EVT_ERROR, rc, 0);
    }
    return rc;
}

void tapp_tts_stop(void)
{
    tapp_ai_interrupt();
}

int32_t tapp_tts_is_speaking(void)
{
    return g_ai.tts_playing ? 1 : 0;
}
