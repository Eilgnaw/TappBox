/**
 * TAPP WAMR Mini-Program C SDK
 * Target: Tuya T5-E1 (466x466 Circular AMOLED) & Local Desktop Simulator
 */
#ifndef TAPP_SDK_H
#define TAPP_SDK_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TAPP_SCREEN_W 466
#define TAPP_SCREEN_H 466

#define TAPP_EXPORT __attribute__((visibility("default")))
#define TAPP_IMPORT(mod, name) __attribute__((import_module(mod), import_name(name)))

/* Event types passed to on_ui_event(cb_id, event_type) */
#define TAPP_EVENT_CLICK 1
#define TAPP_EVENT_TIMER 2

/* RGB888 -> RGB565 helper */
static inline uint16_t tapp_rgb565(uint8_t r, uint8_t g, uint8_t b) {
    return (uint16_t)(((uint16_t)(r & 0xF8) << 8) |
                      ((uint16_t)(g & 0xFC) << 3) |
                      ((uint16_t)(b >> 3)));
}

/* Particle struct for sys_gfx.render_particles (8 bytes per particle) */
typedef struct __attribute__((packed)) {
    int16_t  x;
    int16_t  y;
    uint16_t color; /* RGB565 */
    uint8_t  size;  /* radius/size in pixels (1..16) */
    uint8_t  alpha; /* 0..255 */
} tapp_particle_t;

/* Alignment constants for sys_ui_set_align */
#define TAPP_ALIGN_CENTER     0
#define TAPP_ALIGN_TOP_MID    1
#define TAPP_ALIGN_BOTTOM_MID 2
#define TAPP_ALIGN_LEFT_MID   3
#define TAPP_ALIGN_RIGHT_MID  4

/* Pass to sys_ui_set_radius for full circle / pill shape */
#define TAPP_RADIUS_CIRCLE    9999

/* ============================================================================
 * Module: sys_ui
 * ========================================================================== */
TAPP_IMPORT("sys_ui", "create_rect")
int32_t sys_ui_create_rect(int32_t x, int32_t y, int32_t w, int32_t h, int32_t color_hex);

TAPP_IMPORT("sys_ui", "create_label")
int32_t sys_ui_create_label(int32_t x, int32_t y, const char *text);

TAPP_IMPORT("sys_ui", "create_button")
int32_t sys_ui_create_button(int32_t x, int32_t y, int32_t w, int32_t h, const char *text);

TAPP_IMPORT("sys_ui", "create_arc")
int32_t sys_ui_create_arc(int32_t x, int32_t y, int32_t size, int32_t min_val, int32_t max_val);

TAPP_IMPORT("sys_ui", "create_image")
int32_t sys_ui_create_image(int32_t x, int32_t y, const char *rel_path);

TAPP_IMPORT("sys_ui", "set_image")
void sys_ui_set_image(int32_t id, const char *rel_path);

TAPP_IMPORT("sys_ui", "set_text")
void sys_ui_set_text(int32_t id, const char *text);

TAPP_IMPORT("sys_ui", "set_pos")
void sys_ui_set_pos(int32_t id, int32_t x, int32_t y, int32_t anim_ms);

TAPP_IMPORT("sys_ui", "set_size")
void sys_ui_set_size(int32_t id, int32_t w, int32_t h);

TAPP_IMPORT("sys_ui", "set_color")
void sys_ui_set_color(int32_t id, int32_t color_hex);

TAPP_IMPORT("sys_ui", "set_value")
void sys_ui_set_value(int32_t id, int32_t value);

TAPP_IMPORT("sys_ui", "on_click")
void sys_ui_on_click(int32_t id, int32_t cb_id);

TAPP_IMPORT("sys_ui", "set_align")
void sys_ui_set_align(int32_t id, int32_t align, int32_t x_ofs, int32_t y_ofs);

TAPP_IMPORT("sys_ui", "set_radius")
void sys_ui_set_radius(int32_t id, int32_t radius);

TAPP_IMPORT("sys_ui", "set_border")
void sys_ui_set_border(int32_t id, int32_t width, int32_t color_hex, int32_t opa);

TAPP_IMPORT("sys_ui", "set_font_size")
void sys_ui_set_font_size(int32_t id, int32_t px);

TAPP_IMPORT("sys_ui", "set_arc_style")
void sys_ui_set_arc_style(int32_t id, int32_t width, int32_t bg_color,
                          int32_t start_deg, int32_t sweep_deg);

TAPP_IMPORT("sys_ui", "set_text_width")
void sys_ui_set_text_width(int32_t id, int32_t width, int32_t center_align);

/* ============================================================================
 * Module: sys_gfx
 * ========================================================================== */
TAPP_IMPORT("sys_gfx", "canvas_init")
int32_t sys_gfx_canvas_init(int32_t w, int32_t h);

TAPP_IMPORT("sys_gfx", "canvas_fade")
void sys_gfx_canvas_fade(int32_t alpha);

TAPP_IMPORT("sys_gfx", "render_particles")
void sys_gfx_render_particles(const tapp_particle_t *buf, int32_t byte_len);

/* ============================================================================
 * Module: sys_router
 * ========================================================================== */
TAPP_IMPORT("sys_router", "push")
void sys_router_push(int32_t page_id, int32_t param);

TAPP_IMPORT("sys_router", "pop")
void sys_router_pop(void);

TAPP_IMPORT("sys_router", "replace")
void sys_router_replace(int32_t page_id, int32_t param);

/* ============================================================================
 * Module: sys_timer
 * ========================================================================== */
TAPP_IMPORT("sys_timer", "set_timeout")
int32_t sys_timer_set_timeout(int32_t cb_id, int32_t ms);

TAPP_IMPORT("sys_timer", "set_interval")
int32_t sys_timer_set_interval(int32_t cb_id, int32_t ms);

TAPP_IMPORT("sys_timer", "clear")
void sys_timer_clear(int32_t tid);

/* ============================================================================
 * Module: sys_sys
 * ========================================================================== */
TAPP_IMPORT("sys_sys", "exit")
void sys_sys_exit(void);

TAPP_IMPORT("sys_sys", "get_time_ms")
int32_t sys_sys_get_time_ms(void);

TAPP_IMPORT("sys_sys", "get_touch")
int32_t sys_sys_get_touch(int32_t *out_xy, int32_t byte_len);

TAPP_IMPORT("sys_sys", "storage_get")
int32_t sys_sys_storage_get(const char *key, char *out_buf, int32_t buf_len);

TAPP_IMPORT("sys_sys", "storage_set")
int32_t sys_sys_storage_set(const char *key, const char *val);

/* ============================================================================
 * Module: sys_net (Async HTTP/HTTPS Client)
 * ========================================================================== */
TAPP_IMPORT("sys_net", "http_get")
int32_t sys_net_http_get(const char *url, int32_t cb_id);

TAPP_IMPORT("sys_net", "http_post")
int32_t sys_net_http_post(const char *url, const char *content_type, const char *body, int32_t cb_id);

TAPP_IMPORT("sys_net", "http_read")
int32_t sys_net_http_read(int32_t req_id, char *out_buf, int32_t buf_len);

/* ============================================================================
 * Module: sys_tcp (Async Raw TCP Client)
 * ========================================================================== */
#define TAPP_TCP_CONNECTED 1
#define TAPP_TCP_DATA      2
#define TAPP_TCP_CLOSED    3
#define TAPP_TCP_ERROR     4
#define TAPP_TCP_ACCEPTED  5

TAPP_IMPORT("sys_tcp", "connect")
int32_t sys_tcp_connect(const char *host, int32_t port, int32_t cb_id);

TAPP_IMPORT("sys_tcp", "listen")
int32_t sys_tcp_listen(int32_t port, int32_t cb_id);

TAPP_IMPORT("sys_tcp", "stop_listen")
void sys_tcp_stop_listen(void);

TAPP_IMPORT("sys_tcp", "send")
int32_t sys_tcp_send(int32_t sock_id, const void *buf, int32_t byte_len);

TAPP_IMPORT("sys_tcp", "recv")
int32_t sys_tcp_recv(int32_t sock_id, void *out_buf, int32_t max_len);

TAPP_IMPORT("sys_tcp", "close")
void sys_tcp_close(int32_t sock_id);

/* ============================================================================
 * Module: sys_httpd (Embedded HTTP Server)
 * ========================================================================== */
#define TAPP_HTTP_OTHER  0
#define TAPP_HTTP_GET    1
#define TAPP_HTTP_POST   2
#define TAPP_HTTP_PUT    3
#define TAPP_HTTP_DELETE 4

TAPP_IMPORT("sys_httpd", "start")
int32_t sys_httpd_start(int32_t port, int32_t cb_id);

TAPP_IMPORT("sys_httpd", "stop")
void sys_httpd_stop(void);

TAPP_IMPORT("sys_httpd", "read_path")
int32_t sys_httpd_read_path(int32_t req_id, char *out_buf, int32_t max_len);

TAPP_IMPORT("sys_httpd", "read_body")
int32_t sys_httpd_read_body(int32_t req_id, char *out_buf, int32_t max_len);

TAPP_IMPORT("sys_httpd", "respond")
int32_t sys_httpd_respond(int32_t req_id, int32_t status_code, const char *content_type,
                          const void *body, int32_t body_len);

/* ============================================================================
 * Module: sys_mqtt (Async MQTT 3.1.1 Client)
 * ========================================================================== */
#define TAPP_MQTT_CONNECTED    1
#define TAPP_MQTT_MESSAGE      2
#define TAPP_MQTT_DISCONNECTED 3
#define TAPP_MQTT_ERROR        4

TAPP_IMPORT("sys_mqtt", "connect")
int32_t sys_mqtt_connect(const char *host, int32_t port, const char *client_id, int32_t cb_id);

TAPP_IMPORT("sys_mqtt", "subscribe")
int32_t sys_mqtt_subscribe(int32_t mid, const char *topic, int32_t qos);

TAPP_IMPORT("sys_mqtt", "publish")
int32_t sys_mqtt_publish(int32_t mid, const char *topic, const void *payload,
                         int32_t payload_len, int32_t qos);

TAPP_IMPORT("sys_mqtt", "read_topic")
int32_t sys_mqtt_read_topic(int32_t mid, char *out_buf, int32_t max_len);

TAPP_IMPORT("sys_mqtt", "read_payload")
int32_t sys_mqtt_read_payload(int32_t mid, void *out_buf, int32_t max_len);

TAPP_IMPORT("sys_mqtt", "close")
void sys_mqtt_close(int32_t mid);

/* ============================================================================
 * Module: sys_res (Sandboxed Read-Only Assets in /apps/<id>/assets/)
 * ========================================================================== */
TAPP_IMPORT("sys_res", "size")
int32_t sys_res_size(const char *rel_path);

TAPP_IMPORT("sys_res", "read")
int32_t sys_res_read(const char *rel_path, int32_t offset, void *out_buf, int32_t max_len);

/* ============================================================================
 * Module: sys_audio (Speaker Tone/WAV Playback + Microphone Level/PCM)
 * ========================================================================== */
TAPP_IMPORT("sys_audio", "play_tone")
int32_t sys_audio_play_tone(int32_t freq_hz, int32_t duration_ms);

TAPP_IMPORT("sys_audio", "play_asset")
int32_t sys_audio_play_asset(const char *rel_path);

TAPP_IMPORT("sys_audio", "set_volume")
void sys_audio_set_volume(int32_t vol_0_100);

TAPP_IMPORT("sys_audio", "stop")
void sys_audio_stop(void);

TAPP_IMPORT("sys_audio", "mic_start")
int32_t sys_audio_mic_start(void);

TAPP_IMPORT("sys_audio", "mic_stop")
void sys_audio_mic_stop(void);

TAPP_IMPORT("sys_audio", "mic_get_level")
int32_t sys_audio_mic_get_level(void);

TAPP_IMPORT("sys_audio", "mic_read")
int32_t sys_audio_mic_read(void *out_pcm, int32_t max_bytes);

/* ============================================================================
 * Module: sys_asr (Speech Recognition / Voice Commands)
 * ========================================================================== */
#define TAPP_ASR_VAD_START 1
#define TAPP_ASR_PARTIAL   2
#define TAPP_ASR_FINAL     3
#define TAPP_ASR_CMD_MATCH 4

TAPP_IMPORT("sys_asr", "start")
int32_t sys_asr_start(int32_t cb_id);

TAPP_IMPORT("sys_asr", "stop")
void sys_asr_stop(void);

TAPP_IMPORT("sys_asr", "read_text")
int32_t sys_asr_read_text(char *out_buf, int32_t max_len);

/* ============================================================================
 * Module: sys_tts (Tuya Cloud Text-to-Speech Playback)
 * ========================================================================== */
#define TAPP_TTS_START 1
#define TAPP_TTS_STOP  2
#define TAPP_TTS_ERROR 3

TAPP_IMPORT("sys_tts", "speak")
int32_t sys_tts_speak(const char *text, int32_t cb_id);

TAPP_IMPORT("sys_tts", "stop")
void sys_tts_stop(void);

TAPP_IMPORT("sys_tts", "is_speaking")
int32_t sys_tts_is_speaking(void);

/* ============================================================================
 * Module: sys_ai (TuyaOpen AI Voice Conversation: ASR + LLM + TTS + KWS)
 * ========================================================================== */
#define TAPP_AI_STATE_IDLE      0
#define TAPP_AI_STATE_LISTENING 1
#define TAPP_AI_STATE_THINKING  2
#define TAPP_AI_STATE_SPEAKING  3
#define TAPP_AI_STATE_OFFLINE   4
#define TAPP_AI_STATE_UNBOUND   5
#define TAPP_AI_STATE_NO_PID    6
#define TAPP_AI_STATE_ERROR     7

#define TAPP_AI_EVT_STATE       1
#define TAPP_AI_EVT_ASR         2 /* arg: 0=ok, 1=empty */
#define TAPP_AI_EVT_REPLY_START 3
#define TAPP_AI_EVT_REPLY_DELTA 4
#define TAPP_AI_EVT_REPLY_END   5
#define TAPP_AI_EVT_TTS_START   6
#define TAPP_AI_EVT_TTS_STOP    7
#define TAPP_AI_EVT_ERROR       8 /* arg: error code */
#define TAPP_AI_EVT_EMOTION     9
#define TAPP_AI_EVT_WAKEUP      10 /* arg: wake word id (1="你好涂鸦") */

#define TAPP_AI_TEXT_ASR     0
#define TAPP_AI_TEXT_REPLY   1
#define TAPP_AI_TEXT_ERROR   2
#define TAPP_AI_TEXT_EMOTION 3

#define TAPP_AI_READY_WIFI  (1u << 0)
#define TAPP_AI_READY_PID   (1u << 1)
#define TAPP_AI_READY_MQTT  (1u << 2)
#define TAPP_AI_READY_AGENT (1u << 3)

TAPP_IMPORT("sys_ai", "init")
int32_t sys_ai_init(int32_t cb_id);

TAPP_IMPORT("sys_ai", "get_state")
int32_t sys_ai_get_state(void);

TAPP_IMPORT("sys_ai", "get_ready_mask")
int32_t sys_ai_get_ready_mask(void);

/* mode: 0 = manual (hold/tap start-stop), 1 = auto-VAD */
TAPP_IMPORT("sys_ai", "listen_start")
int32_t sys_ai_listen_start(int32_t mode);

TAPP_IMPORT("sys_ai", "listen_stop")
void sys_ai_listen_stop(void);

TAPP_IMPORT("sys_ai", "send_text")
int32_t sys_ai_send_text(const char *text);

TAPP_IMPORT("sys_ai", "interrupt")
void sys_ai_interrupt(void);

TAPP_IMPORT("sys_ai", "read_text")
int32_t sys_ai_read_text(int32_t which, char *out_buf, int32_t max_len);

/* Enable/disable local wake word detection ("你好涂鸦") */
TAPP_IMPORT("sys_ai", "kws_enable")
int32_t sys_ai_kws_enable(int32_t enable);

/* Override continuous conversation mode for this mini-program (0=single turn, 1=continuous) */
TAPP_IMPORT("sys_ai", "set_continuous")
int32_t sys_ai_set_continuous(int32_t enable);

/* Register a mini-program MCP tool callable by the AI assistant (max 8 per app) */
TAPP_IMPORT("sys_ai", "register_tool")
int32_t sys_ai_register_tool(const char *name, const char *desc, int32_t cb_id);

/* Read JSON arguments string of the latest tool call dispatched to on_ai_tool() */
TAPP_IMPORT("sys_ai", "read_tool_args")
int32_t sys_ai_read_tool_args(char *out_buf, int32_t max_len);

/* ============================================================================
 * Module: sys_lan (UDP LAN Room Discovery & Advertising)
 * ========================================================================== */
TAPP_IMPORT("sys_lan", "advertise_start")
int32_t sys_lan_advertise_start(const char *room_name, int32_t tcp_port, const char *meta);

TAPP_IMPORT("sys_lan", "advertise_stop")
void sys_lan_advertise_stop(void);

TAPP_IMPORT("sys_lan", "scan_start")
int32_t sys_lan_scan_start(int32_t cb_id);

TAPP_IMPORT("sys_lan", "scan_stop")
void sys_lan_scan_stop(void);

TAPP_IMPORT("sys_lan", "get_peer")
int32_t sys_lan_get_peer(int32_t idx, char *out_buf, int32_t max_len);

/* ============================================================================
 * Module: sys_imu (6-Axis Accelerometer + Gyroscope, e.g. QMI8658)
 * ========================================================================== */
/* Returns 1 if 6-axis IMU hardware is available, 0 otherwise */
TAPP_IMPORT("sys_imu", "is_ready")
int32_t sys_imu_is_ready(void);

/* Reads 6 int32_t values (24 bytes): [ax_mg, ay_mg, az_mg, gx_ddps, gy_ddps, gz_ddps]
 * Accel is in milli-g (1g = 1000); Gyro is in 0.1 deg/s. Returns 0 on success. */
TAPP_IMPORT("sys_imu", "read")
int32_t sys_imu_read(int32_t *out_6, int32_t byte_len);

/* Reads 2 int32_t values (8 bytes): [roll_0p1deg, pitch_0p1deg]. Returns 0 on success. */
TAPP_IMPORT("sys_imu", "get_tilt")
int32_t sys_imu_get_tilt(int32_t *out_2, int32_t byte_len);

/* Returns IMU die temperature in 0.1 deg C (e.g. 265 = 26.5 C) */
TAPP_IMPORT("sys_imu", "get_temp")
int32_t sys_imu_get_temp(void);

/* ============================================================================
 * Standard Exports (implemented by mini-programs)
 * ========================================================================== */
TAPP_EXPORT void app_on_launch(void);
TAPP_EXPORT void app_on_destroy(void);

TAPP_EXPORT void page_on_load(int32_t page_id, int32_t param);
TAPP_EXPORT void page_on_show(int32_t page_id);
TAPP_EXPORT void page_on_hide(int32_t page_id);
TAPP_EXPORT void page_on_unload(int32_t page_id);

TAPP_EXPORT void on_ui_event(int32_t cb_id, int32_t event_type);
TAPP_EXPORT void on_tick(uint32_t dt_ms);
TAPP_EXPORT void on_touch(int32_t x, int32_t y, int32_t pressed);

TAPP_EXPORT void on_net_event(int32_t cb_id, int32_t req_id, int32_t status, int32_t body_len);
TAPP_EXPORT void on_tcp_event(int32_t cb_id, int32_t sock_id, int32_t event_type, int32_t arg);
TAPP_EXPORT void on_http_req(int32_t cb_id, int32_t req_id, int32_t method, int32_t body_len);
TAPP_EXPORT void on_mqtt_event(int32_t cb_id, int32_t mid, int32_t event_type, int32_t payload_len);
TAPP_EXPORT void on_asr_event(int32_t cb_id, int32_t evt_type, int32_t cmd_id, int32_t text_len);
TAPP_EXPORT void on_tts_event(int32_t cb_id, int32_t evt_type, int32_t arg);
TAPP_EXPORT void on_ai_event(int32_t cb_id, int32_t evt_type, int32_t arg, int32_t text_len);
TAPP_EXPORT void on_lan_event(int32_t cb_id, int32_t peer_count);

#ifdef __cplusplus
}
#endif

#endif /* TAPP_SDK_H */
