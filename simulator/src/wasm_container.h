#ifndef WASM_CONTAINER_H
#define WASM_CONTAINER_H

#include "app_manifest.h"
#include "lvgl.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    TAPP_PAGE_LOAD   = 0,
    TAPP_PAGE_SHOW   = 1,
    TAPP_PAGE_HIDE   = 2,
    TAPP_PAGE_UNLOAD = 3
} tapp_page_phase_t;

typedef void (*wasm_exit_cb_t)(const char *trap_or_reason);

bool wasm_container_init(void);
void wasm_container_shutdown(void);

void wasm_container_set_exit_callback(wasm_exit_cb_t cb);

bool wasm_container_launch(const tapp_manifest_t *app, char *err_buf, size_t err_size);
void wasm_container_request_exit(const char *reason);
void wasm_container_force_destroy(void);

bool wasm_container_is_running(void);
const tapp_manifest_t *wasm_container_get_active_app(void);
lv_obj_t *wasm_container_get_app_screen(void);

void wasm_container_dispatch_touch(int32_t x, int32_t y, int32_t pressed);
void wasm_container_dispatch_back(void);
void wasm_container_dispatch_ui_event(int32_t cb_id, int32_t event_type);
void wasm_container_dispatch_page_lifecycle(tapp_page_phase_t phase, int32_t page_id, int32_t param);
void wasm_container_dispatch_net_event(int32_t cb_id, int32_t req_id, int32_t status, int32_t body_len);
void wasm_container_dispatch_tcp_event(int32_t cb_id, int32_t sock_id, int32_t event_type, int32_t arg);
void wasm_container_dispatch_http_req(int32_t cb_id, int32_t req_id, int32_t method, int32_t body_len);
void wasm_container_dispatch_mqtt_event(int32_t cb_id, int32_t mid, int32_t event_type, int32_t payload_len);
void wasm_container_dispatch_asr_event(int32_t cb_id, int32_t evt_type, int32_t cmd_id, int32_t text_len);
void wasm_container_dispatch_tts_event(int32_t cb_id, int32_t evt_type, int32_t arg);
void wasm_container_dispatch_ai_event(int32_t cb_id, int32_t evt_type, int32_t arg, int32_t text_len);
void wasm_container_dispatch_lan_event(int32_t cb_id, int32_t peer_count);

bool wasm_container_has_permission(uint32_t perm_flag);
uint32_t wasm_container_get_session_id(void);

void wasm_container_get_touch_state(int32_t *x, int32_t *y, int32_t *pressed);

/* Automated headless self-test (launch/exit loop + trap recovery) */
int wasm_container_run_self_test(const char *apps_dir);

#endif /* WASM_CONTAINER_H */
