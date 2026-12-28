#ifndef TAPP_BRIDGE_H
#define TAPP_BRIDGE_H

#include "lvgl.h"
#include "wasm_export.h"

#include <stdbool.h>
#include <stdint.h>

/* Register all 5 NativeSymbol modules with WAMR */
bool bridge_register_all(void);

/* Per-app lifecycle hooks for bridge state cleanup */
void bridge_on_app_start(lv_obj_t *app_screen, const char *app_dir);
void bridge_on_app_stop(void);

/* Thread-safe background->main event queue (mirrors FreeRTOS xQueue) */
typedef void (*bridge_event_fn_t)(void *user_data);
void bridge_post_event(bridge_event_fn_t fn, void *user_data, uint32_t session_id);
void bridge_poll_events(void);

/* sys_ui helpers */
void sys_ui_init(void);
void sys_ui_cleanup_all(void);
void sys_ui_cleanup_page(int32_t page_id);
lv_obj_t *sys_router_get_current_container(void);
int32_t sys_router_get_current_page_id(void);
bool sys_router_has_pages(void);
void sys_router_push_internal(int32_t page_id, int32_t param);
void sys_router_pop_internal(void);
void sys_router_cleanup_all(void);

/* sys_gfx helpers */
void sys_gfx_init(lv_obj_t *app_screen);
void sys_gfx_cleanup(void);
bool sys_gfx_has_canvas(void);

/* sys_timer helpers */
void sys_timer_init(void);
void sys_timer_cleanup_page(int32_t page_id);
void sys_timer_cleanup_all(void);

/* sys_sys helpers */
void sys_sys_init(const char *app_dir);
void sys_sys_cleanup(void);

/* Network modules lifecycle helpers */
void sys_net_init(void);
void sys_net_cleanup(void);
void sys_tcp_init(void);
void sys_tcp_cleanup(void);
void sys_httpd_init(void);
void sys_httpd_cleanup(void);
void sys_mqtt_init(void);
void sys_mqtt_cleanup(void);

/* sys_res helpers */
void sys_res_init(const char *app_dir);
void sys_res_cleanup(void);
bool sys_res_resolve_path(const char *rel_path, bool allow_icon, char *out_full, size_t out_len);

/* sys_audio & sys_asr helpers */
void sys_audio_init(void);
void sys_audio_cleanup(void);
void sys_audio_set_global_volume(int32_t vol_0_100);
void sys_audio_play_tone_host(int32_t freq_hz, int32_t duration_ms);
void sys_asr_init(void);
void sys_asr_cleanup(void);
void sys_asr_inject_text(const char *text);

void sys_tts_init(void);
void sys_tts_cleanup(void);
int32_t sys_tts_speak_host(const char *text, int32_t cb_id);
bool sys_tts_is_speaking_host(void);

void sys_ai_init_host(void);
void sys_ai_cleanup(void);
void sys_ai_inject_text(const char *text);

/* sys_lan (UDP room discovery) helpers */
void sys_lan_init(void);
void sys_lan_cleanup(void);

/* sys_admin (Firmware-only Settings + Online/Local App Store backend) */
void sys_admin_init_host(const char *apps_dir, const char *store_dir, const char *store_url);
bool sys_admin_is_wifi_enabled(void);
void sys_admin_set_wifi_enabled(bool enabled);
const char *sys_admin_get_wifi_ssid(void);
int32_t sys_admin_get_auto_lock_sec(void);
void sys_admin_set_auto_lock_sec(int32_t sec);
int32_t sys_admin_get_volume(void);
void sys_admin_set_volume(int32_t vol);

typedef void (*store_cb_t)(bool ok, const char *msg);
void sys_admin_store_fetch_async(store_cb_t done_cb);
int  sys_admin_store_count_cached(void);
bool sys_admin_store_get(int idx, char *id_out, size_t id_sz,
                         char *name_out, size_t name_sz,
                         char *ver_out, size_t ver_sz,
                         char *inst_ver_out, size_t inst_sz,
                         bool *is_remote_out);
void sys_admin_store_install_async(int idx, store_cb_t done_cb);
bool sys_admin_uninstall_app(const char *app_id);

/* NativeSymbol table getters */
NativeSymbol *sys_ui_get_natives(uint32_t *count);
NativeSymbol *sys_gfx_get_natives(uint32_t *count);
NativeSymbol *sys_router_get_natives(uint32_t *count);
NativeSymbol *sys_timer_get_natives(uint32_t *count);
NativeSymbol *sys_sys_get_natives(uint32_t *count);
NativeSymbol *sys_net_get_natives(uint32_t *count);
NativeSymbol *sys_tcp_get_natives(uint32_t *count);
NativeSymbol *sys_httpd_get_natives(uint32_t *count);
NativeSymbol *sys_mqtt_get_natives(uint32_t *count);
NativeSymbol *sys_res_get_natives(uint32_t *count);
NativeSymbol *sys_audio_get_natives(uint32_t *count);
NativeSymbol *sys_asr_get_natives(uint32_t *count);
NativeSymbol *sys_tts_get_natives(uint32_t *count);
NativeSymbol *sys_ai_get_natives(uint32_t *count);
NativeSymbol *sys_lan_get_natives(uint32_t *count);

#endif /* TAPP_BRIDGE_H */
