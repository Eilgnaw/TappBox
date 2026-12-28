#ifndef TAPP_EMBEDDED_H
#define TAPP_EMBEDDED_H

#include "tapp_embedded_apps.h"
#include "lvgl.h"
#include <stdbool.h>
#include <stdint.h>

typedef void (*tapp_exit_cb_t)(const char *trap_or_reason);

/* 6-axis IMU reading (QMI8658) */
typedef struct {
    int32_t ax_mg;      /* milli-g (1g = 1000) */
    int32_t ay_mg;
    int32_t az_mg;
    int32_t gx_ddps;    /* 0.1 deg/s */
    int32_t gy_ddps;
    int32_t gz_ddps;
    int32_t roll_ddeg;  /* 0.1 deg */
    int32_t pitch_ddeg; /* 0.1 deg */
    int32_t temp_dc;    /* 0.1 deg C */
} tapp_imu_data_t;

/* Hardware Audio (Speaker + Mic via TDL Audio) */
typedef void (*tapp_audio_pcm_cb_t)(const uint8_t *data, uint32_t len);
bool    tapp_audio_init(void);
bool    tapp_audio_is_ready(void);
uint8_t tapp_audio_get_volume(void);
void    tapp_audio_set_volume(int32_t vol);
void    tapp_audio_stop(void);
int32_t tapp_audio_play_tone(int32_t freq_hz, int32_t duration_ms);
int32_t tapp_audio_play_wav_mem(const uint8_t *wav_data, uint32_t wav_len);
int32_t tapp_audio_mic_start(void);
void    tapp_audio_mic_stop(void);
int32_t tapp_audio_mic_get_level(void);
int32_t tapp_audio_mic_read(uint8_t *out, uint32_t max_len);
void    tapp_audio_set_pcm_tap(tapp_audio_pcm_cb_t cb);
void    tapp_audio_set_ai_mic_active(bool active);
void    tapp_audio_set_tts_playing_flag(bool playing);

/* TuyaOpen AI (ASR / TTS / LLM / KWS "你好涂鸦") */
void    tapp_ai_boot(void);
void    tapp_ai_on_app_stop(void);
bool    tapp_ai_is_tts_playing(void);
int32_t tapp_ai_get_ready_mask(void);
int32_t tapp_ai_get_state(void);
int32_t tapp_ai_init(int32_t cb_id);
int32_t tapp_ai_listen_start(int32_t mode);
void    tapp_ai_listen_stop(void);
int32_t tapp_ai_send_text(const char *text);
void    tapp_ai_interrupt(void);
int32_t tapp_ai_read_text(int32_t which, char *out, uint32_t max_len);
int32_t tapp_ai_kws_enable(int32_t enable);
bool    tapp_ai_get_continuous(void);
void    tapp_ai_set_continuous(bool enable);
bool    tapp_ai_get_sys_assistant(void);
void    tapp_ai_set_sys_assistant(bool enable);
bool    tapp_ai_get_proactive(void);
void    tapp_ai_set_proactive(bool enable);
bool    tapp_ai_is_busy(void);
int32_t tapp_ai_proactive_speak(const char *prompt);
int32_t tapp_ai_register_tool(const char *name, const char *desc, int32_t cb_id);
int32_t tapp_ai_read_tool_args(char *out, uint32_t max_len);

int32_t tapp_asr_start(int32_t cb_id);
void    tapp_asr_stop(void);
int32_t tapp_asr_read_text(char *out, uint32_t max_len);

int32_t tapp_tts_speak(const char *text, int32_t cb_id);
void    tapp_tts_stop(void);
int32_t tapp_tts_is_speaking(void);

/* Hardware 6-Axis IMU (QMI8658 on I2C0) */
bool    tapp_imu_init(void);
bool    tapp_imu_is_ready(void);
bool    tapp_imu_read(tapp_imu_data_t *out);
void    tapp_imu_set_sleep(bool sleep);

/* Battery Monitoring, Charging Status & Tiered Power Management */
typedef enum {
    TAPP_CHG_NONE = 0,     /* Battery powered (discharging) */
    TAPP_CHG_CHARGING,     /* Charging via USB */
    TAPP_CHG_FULL,         /* Fully charged on USB */
} tapp_chg_state_t;

typedef struct {
    int32_t          adc_mv;        /* Raw calibrated ADC pin voltage (mV) */
    int32_t          bat_mv;        /* Computed battery voltage (mV) */
    uint8_t          percent;       /* 0..100 */
    tapp_chg_state_t chg_state;     /* Charging status */
    bool             on_battery;    /* true when discharging on battery */
    bool             low_battery;   /* true when on battery and <= 15% */
    bool             valid;         /* true after first ADC reading */
} tapp_power_info_t;

void     tapp_power_init(void);
void     tapp_power_get_info(tapp_power_info_t *out);
bool     tapp_power_is_screen_off(void);
void     tapp_power_screen_off(void);
void     tapp_power_wake(void);
void     tapp_power_tick_lv(void);
void     tapp_power_set_save_mode(bool enable);
bool     tapp_power_get_save_mode(void);
void     tapp_power_set_screen_off_sec(uint32_t sec);
uint32_t tapp_power_get_screen_off_sec(void);
void     tapp_power_set_kws_in_sleep(bool enable);
bool     tapp_power_get_kws_in_sleep(void);
uint8_t  tapp_power_effective_brightness(uint8_t user_pct);
void     tapp_power_shutdown(void);

/* AI sleep-mode hook (suspends KWS/VAD when screen is off if configured) */
void     tapp_ai_set_power_sleep(bool sleep);
/* Pet sleep-mode hook (pauses animation/IMU/scheduler timers when screen is off) */
void     tapp_pet_set_sleep(bool sleep);

/* WAMR Mini-Program Runtime */
bool tapp_runtime_init(void);
void tapp_runtime_set_exit_cb(tapp_exit_cb_t cb);
bool tapp_runtime_launch(const tapp_builtin_app_t *app, char *err_buf, size_t err_sz);
void tapp_runtime_back(void);
void tapp_runtime_request_exit(const char *reason);
bool tapp_runtime_is_running(void);
const char *tapp_runtime_get_active_app_id(void);
const char *tapp_runtime_get_active_app_name(void);

/* Standby Mode (0 = Clock Watchface, 1 = Emoji Pet Face) */
#define TAPP_STANDBY_CLOCK 0
#define TAPP_STANDBY_PET   1

/* Launcher & Lock Screen */
void     tapp_launcher_init(void);
void     tapp_launcher_show(const char *status_banner);
void     tapp_launcher_lock(bool animate);
void     tapp_launcher_unlock(bool animate);
bool     tapp_launcher_is_locked(void);
void     tapp_launcher_set_auto_lock_sec(uint32_t sec);
uint32_t tapp_launcher_get_auto_lock_sec(void);
void     tapp_launcher_set_honeycomb_mode(bool enable);
bool     tapp_launcher_get_honeycomb_mode(void);
void     tapp_launcher_set_standby_mode(uint8_t mode);
uint8_t  tapp_launcher_get_standby_mode(void);
bool     tapp_launcher_is_pet_visible(void);
void     tapp_launcher_on_ai_conv_active(bool active);
void     tapp_launcher_show_shutdown_ui(bool show);

/* Desktop Emoji Pet Face & Proactive Companion */
lv_obj_t *tapp_pet_create(lv_obj_t *parent);
void      tapp_pet_set_visible(bool visible);
void      tapp_pet_on_tap(int32_t x, int32_t y);
void      tapp_pet_update_status(bool wifi_up, bool ai_ok, uint32_t hr, uint32_t min);
void      tapp_pet_on_ai_state(int32_t state);
void      tapp_pet_on_ai_emotion(const char *emotion);
void      tapp_pet_on_ai_text(bool is_asr, const char *text);

/* Built-in Firmware System Apps (Settings, App Store, Files, Gallery) */
void tapp_sys_settings_open(void);
bool tapp_sys_settings_is_open(void);
void tapp_sys_settings_close(void);
void tapp_sys_store_open(void);
bool tapp_sys_store_is_open(void);
void tapp_sys_store_close(void);
void tapp_sys_files_open(void);
bool tapp_sys_files_is_open(void);
void tapp_sys_files_close(void);
void tapp_sys_gallery_open(const char *initial_png_path);
bool tapp_sys_gallery_is_open(void);
void tapp_sys_gallery_close(void);

/* SD Card (/sdcard) & Dynamic .tapp Installer */
bool                      tapp_sdcard_init(void);
bool                      tapp_sdcard_remount(void);
bool                      tapp_sdcard_is_mounted(void);
uint8_t                  *tapp_sdcard_read_file(const char *path, uint32_t *out_size);
bool                      tapp_sdcard_install_tapp(const uint8_t *buf, uint32_t len,
                                                   char *out_id, size_t id_sz,
                                                   char *err, size_t err_sz);
bool                      tapp_sdcard_install_tapp_file(const char *tapp_path,
                                                        char *out_id, size_t id_sz,
                                                        char *err, size_t err_sz);
void                      tapp_sdcard_scan_apps(void);
int                       tapp_sdcard_get_app_count(void);
const tapp_builtin_app_t *tapp_sdcard_get_app(int index);
void                      tapp_launcher_refresh_cloud(void);

/* Physical Home Key & System AI helpers (must be called on LVGL thread) */
void tapp_launcher_on_home_key(bool long_press);
void tapp_launcher_go_home(void);
bool tapp_launcher_launch_app_by_id(const char *app_id, char *err_buf, size_t err_sz);

/* Display Backlight Brightness (10..100%) & Rotation (0=0, 1=90, 2=180, 3=270 deg) */
void    tapp_display_set_brightness(uint8_t pct);
uint8_t tapp_display_get_brightness(void);
void    tapp_display_set_rotation(uint8_t rot_idx);
uint8_t tapp_display_get_rotation(void);

/* Real Embedded Network Bridge (sys_httpd, sys_net, sys_tcp on LwIP/tal_network) */
void    tapp_net_on_app_stop(void);
int32_t tapp_net_httpd_start(int32_t port, int32_t cb_id);
void    tapp_net_httpd_stop(void);
int32_t tapp_net_httpd_read_path(int32_t req_id, char *out, uint32_t max_len);
int32_t tapp_net_httpd_read_body(int32_t req_id, char *out, uint32_t max_len);
int32_t tapp_net_httpd_respond(int32_t req_id, int32_t status, const char *ctype,
                               const void *body, uint32_t body_len);
int32_t tapp_net_http_get(const char *url, int32_t cb_id);
int32_t tapp_net_http_read(int32_t req_id, char *out, uint32_t max_len);
int32_t tapp_net_tcp_connect(const char *host, int32_t port, int32_t cb_id);
int32_t tapp_net_tcp_listen(int32_t port, int32_t cb_id);
void    tapp_net_tcp_stop_listen(void);
int32_t tapp_net_tcp_send(int32_t sock_id, const void *buf, uint32_t len);
int32_t tapp_net_tcp_recv(int32_t sock_id, void *out, uint32_t max_len);
void    tapp_net_tcp_close(int32_t sock_id);
int32_t tapp_net_lan_adv_start(const char *room_name, int32_t tcp_port, const char *meta);
void    tapp_net_lan_adv_stop(void);
int32_t tapp_net_lan_scan_start(int32_t cb_id);
void    tapp_net_lan_scan_stop(void);
int32_t tapp_net_lan_get_peer(int32_t idx, char *out, uint32_t max_len);

/* Runtime dispatchers called on LVGL thread by tapp_net / tapp_ai */
void tapp_runtime_dispatch_http_req(int32_t cb_id, int32_t req_id, int32_t method, int32_t body_len);
void tapp_runtime_dispatch_net_evt(int32_t cb_id, int32_t req_id, int32_t status, int32_t body_len);
void tapp_runtime_dispatch_tcp_evt(int32_t cb_id, int32_t sock_id, int32_t evt_type, int32_t arg);
void tapp_runtime_dispatch_lan_evt(int32_t cb_id, int32_t peer_count);
void tapp_runtime_dispatch_asr_event(int32_t cb_id, int32_t evt_type, int32_t cmd_id, int32_t text_len);
void tapp_runtime_dispatch_tts_event(int32_t cb_id, int32_t evt_type, int32_t arg);
void tapp_runtime_dispatch_ai_event(int32_t cb_id, int32_t evt_type, int32_t arg, int32_t text_len);
void tapp_runtime_dispatch_ai_tool(int32_t cb_id, int32_t args_len);

/* Automatic SNTP Time Sync (UTC+8) when Wi-Fi connects */
void tapp_time_try_sync_async(void);
bool tapp_time_is_synced(void);
void tapp_time_get_hms(uint32_t *hr, uint32_t *min, uint32_t *sec);
bool tapp_time_get_date(int *year, int *month, int *day, int *wday);

/* Runtime installed apps (built-in + Store-downloaded in PSRAM) */
int                       tapp_store_get_app_count(void);
const tapp_builtin_app_t *tapp_store_get_app(int index);

#endif /* TAPP_EMBEDDED_H */
