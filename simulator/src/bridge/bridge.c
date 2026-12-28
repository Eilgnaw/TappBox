#include "bridge.h"
#include "wasm_container.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>

#define MAX_BRIDGE_EVENTS 256

typedef struct {
    bridge_event_fn_t fn;
    void             *user_data;
    uint32_t          session_id;
} bridge_event_t;

static pthread_mutex_t g_ev_lock = PTHREAD_MUTEX_INITIALIZER;
static bridge_event_t  g_ev_q[MAX_BRIDGE_EVENTS];
static int             g_ev_head = 0;
static int             g_ev_tail = 0;

void bridge_post_event(bridge_event_fn_t fn, void *user_data, uint32_t session_id) {
    if (!fn) return;
    pthread_mutex_lock(&g_ev_lock);
    int next = (g_ev_tail + 1) % MAX_BRIDGE_EVENTS;
    if (next != g_ev_head) {
        g_ev_q[g_ev_tail].fn = fn;
        g_ev_q[g_ev_tail].user_data = user_data;
        g_ev_q[g_ev_tail].session_id = session_id;
        g_ev_tail = next;
    } else {
        free(user_data);
    }
    pthread_mutex_unlock(&g_ev_lock);
}

void bridge_poll_events(void) {
    for (int i = 0; i < 32; i++) {
        bridge_event_t ev = {0};
        bool has_ev = false;

        pthread_mutex_lock(&g_ev_lock);
        if (g_ev_head != g_ev_tail) {
            ev = g_ev_q[g_ev_head];
            g_ev_head = (g_ev_head + 1) % MAX_BRIDGE_EVENTS;
            has_ev = true;
        }
        pthread_mutex_unlock(&g_ev_lock);

        if (!has_ev) break;

        if (ev.session_id == 0 ||
            (ev.session_id == wasm_container_get_session_id() && wasm_container_is_running())) {
            ev.fn(ev.user_data);
        } else {
            free(ev.user_data);
        }
    }
}

static bool register_mod(const char *mod_name, NativeSymbol *syms, uint32_t count) {
    if (!wasm_runtime_register_natives(mod_name, syms, count)) {
        fprintf(stderr, "[BRIDGE] Failed to register module '%s'\n", mod_name);
        return false;
    }
    return true;
}

/* Simulated 6-axis IMU for desktop simulator */
static int32_t sim_imu_is_ready(wasm_exec_env_t env) { (void)env; return 1; }
static int32_t sim_imu_read(wasm_exec_env_t env, void *out_6, uint32_t len) {
    (void)env;
    if (!out_6 || len < 24) return -1;
    int32_t *v = (int32_t *)out_6;
    v[0] = 0; v[1] = 0; v[2] = 1000;
    v[3] = 0; v[4] = 0; v[5] = 0;
    return 0;
}
static int32_t sim_imu_get_tilt(wasm_exec_env_t env, void *out_2, uint32_t len) {
    (void)env;
    if (!out_2 || len < 8) return -1;
    int32_t *v = (int32_t *)out_2;
    v[0] = 0; v[1] = 0;
    return 0;
}
static int32_t sim_imu_get_temp(wasm_exec_env_t env) { (void)env; return 265; }

static NativeSymbol g_sim_imu_natives[] = {
    { "is_ready", (void *)sim_imu_is_ready, "()i",   NULL },
    { "read",     (void *)sim_imu_read,     "(*~)i", NULL },
    { "get_tilt", (void *)sim_imu_get_tilt, "(*~)i", NULL },
    { "get_temp", (void *)sim_imu_get_temp, "()i",   NULL },
};

bool bridge_register_all(void) {
    uint32_t n = 0;
    NativeSymbol *syms = NULL;

    syms = sys_ui_get_natives(&n);
    if (!register_mod("sys_ui", syms, n)) return false;

    syms = sys_gfx_get_natives(&n);
    if (!register_mod("sys_gfx", syms, n)) return false;

    syms = sys_router_get_natives(&n);
    if (!register_mod("sys_router", syms, n)) return false;

    syms = sys_timer_get_natives(&n);
    if (!register_mod("sys_timer", syms, n)) return false;

    syms = sys_sys_get_natives(&n);
    if (!register_mod("sys_sys", syms, n)) return false;

    syms = sys_net_get_natives(&n);
    if (!register_mod("sys_net", syms, n)) return false;

    syms = sys_tcp_get_natives(&n);
    if (!register_mod("sys_tcp", syms, n)) return false;

    syms = sys_httpd_get_natives(&n);
    if (!register_mod("sys_httpd", syms, n)) return false;

    syms = sys_mqtt_get_natives(&n);
    if (!register_mod("sys_mqtt", syms, n)) return false;

    syms = sys_res_get_natives(&n);
    if (!register_mod("sys_res", syms, n)) return false;

    syms = sys_audio_get_natives(&n);
    if (!register_mod("sys_audio", syms, n)) return false;

    syms = sys_asr_get_natives(&n);
    if (!register_mod("sys_asr", syms, n)) return false;

    syms = sys_tts_get_natives(&n);
    if (!register_mod("sys_tts", syms, n)) return false;

    syms = sys_ai_get_natives(&n);
    if (!register_mod("sys_ai", syms, n)) return false;

    syms = sys_lan_get_natives(&n);
    if (!register_mod("sys_lan", syms, n)) return false;

    if (!register_mod("sys_imu", g_sim_imu_natives,
                      (uint32_t)(sizeof(g_sim_imu_natives) / sizeof(g_sim_imu_natives[0])))) {
        return false;
    }

    return true;
}

void bridge_on_app_start(lv_obj_t *app_screen, const char *app_dir) {
    sys_ui_init();
    sys_gfx_init(app_screen);
    sys_timer_init();
    sys_sys_init(app_dir);
    sys_res_init(app_dir);
    sys_audio_init();
    sys_asr_init();
    sys_tts_init();
    sys_ai_init_host();
    sys_lan_init();
    sys_net_init();
    sys_tcp_init();
    sys_httpd_init();
    sys_mqtt_init();
}

void bridge_on_app_stop(void) {
    sys_lan_cleanup();
    sys_ai_cleanup();
    sys_tts_cleanup();
    sys_asr_cleanup();
    sys_audio_cleanup();
    sys_mqtt_cleanup();
    sys_httpd_cleanup();
    sys_tcp_cleanup();
    sys_net_cleanup();
    sys_res_cleanup();
    sys_timer_cleanup_all();
    sys_ui_cleanup_all();
    sys_router_cleanup_all();
    sys_gfx_cleanup();
    sys_sys_cleanup();
}
