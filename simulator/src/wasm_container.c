#include "wasm_container.h"
#include "bridge/bridge.h"
#include "wasm_export.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    bool initialized;
    bool running;
    bool trapped;
    bool exit_pending;
    uint32_t session_id;
    char trap_msg[256];

    tapp_manifest_t active_app;

    uint8_t *wasm_file_buf;
    uint32_t wasm_file_size;

    wasm_module_t      module;
    wasm_module_inst_t module_inst;
    wasm_exec_env_t    exec_env;

    /* Cached exported function handles */
    wasm_function_inst_t fn_app_on_launch;
    wasm_function_inst_t fn_app_on_destroy;
    wasm_function_inst_t fn_page_on_load;
    wasm_function_inst_t fn_page_on_show;
    wasm_function_inst_t fn_page_on_hide;
    wasm_function_inst_t fn_page_on_unload;
    wasm_function_inst_t fn_on_ui_event;
    wasm_function_inst_t fn_on_tick;
    wasm_function_inst_t fn_on_touch;
    wasm_function_inst_t fn_on_net_event;
    wasm_function_inst_t fn_on_tcp_event;
    wasm_function_inst_t fn_on_http_req;
    wasm_function_inst_t fn_on_mqtt_event;
    wasm_function_inst_t fn_on_asr_event;
    wasm_function_inst_t fn_on_tts_event;
    wasm_function_inst_t fn_on_ai_event;
    wasm_function_inst_t fn_on_lan_event;

    lv_obj_t   *app_screen;
    lv_timer_t *tick_timer;
    uint32_t    last_tick_ms;

    int32_t touch_x;
    int32_t touch_y;
    int32_t touch_pressed;

    wasm_exit_cb_t on_exit_cb;
} container_state_t;

static container_state_t g_ct = {0};

static void async_exit_handler(void *user_data) {
    (void)user_data;
    if (!g_ct.running) return;

    char reason_copy[256];
    snprintf(reason_copy, sizeof(reason_copy), "%s", g_ct.trap_msg);

    wasm_container_force_destroy();

    if (g_ct.on_exit_cb) {
        g_ct.on_exit_cb(reason_copy[0] ? reason_copy : NULL);
    }
}

static bool call_wasm_safe(wasm_function_inst_t fn, uint32_t argc, uint32_t *argv) {
    if (!g_ct.running || g_ct.trapped || !fn || !g_ct.exec_env) {
        return false;
    }

    if (!wasm_runtime_call_wasm(g_ct.exec_env, fn, argc, argv)) {
        const char *exc = wasm_runtime_get_exception(g_ct.module_inst);
        snprintf(g_ct.trap_msg, sizeof(g_ct.trap_msg), "Wasm Trap: %s",
                 exc ? exc : "unknown exception");
        fprintf(stderr, "[WAMR] %s (app=%s)\n", g_ct.trap_msg, g_ct.active_app.id);
        g_ct.trapped = true;
        if (!g_ct.exit_pending) {
            g_ct.exit_pending = true;
            lv_async_call(async_exit_handler, NULL);
        }
        return false;
    }
    return true;
}

static void tick_timer_cb(lv_timer_t *timer) {
    (void)timer;
    if (!g_ct.running || g_ct.trapped || !g_ct.fn_on_tick) return;

    uint32_t now = lv_tick_get();
    uint32_t dt = (g_ct.last_tick_ms > 0) ? (now - g_ct.last_tick_ms) : (uint32_t)g_ct.active_app.tick_ms;
    g_ct.last_tick_ms = now;
    if (dt == 0) dt = 1;
    if (dt > 200) dt = 200;

    uint32_t argv[1] = { dt };
    call_wasm_safe(g_ct.fn_on_tick, 1, argv);
}

bool wasm_container_init(void) {
    if (g_ct.initialized) return true;

    RuntimeInitArgs init_args;
    memset(&init_args, 0, sizeof(init_args));
    init_args.mem_alloc_type = Alloc_With_System_Allocator;

    if (!wasm_runtime_full_init(&init_args)) {
        fprintf(stderr, "[WAMR] wasm_runtime_full_init failed\n");
        return false;
    }

    if (!bridge_register_all()) {
        fprintf(stderr, "[WAMR] bridge_register_all failed\n");
        wasm_runtime_destroy();
        return false;
    }

    g_ct.initialized = true;
    return true;
}

void wasm_container_shutdown(void) {
    if (!g_ct.initialized) return;
    wasm_container_force_destroy();
    wasm_runtime_destroy();
    g_ct.initialized = false;
}

void wasm_container_set_exit_callback(wasm_exit_cb_t cb) {
    g_ct.on_exit_cb = cb;
}

static void on_sim_back_pill_click(lv_event_t *e) {
    (void)e;
    wasm_container_dispatch_back();
}

bool wasm_container_launch(const tapp_manifest_t *app, char *err_buf, size_t err_size) {
    if (!g_ct.initialized || !app) {
        if (err_buf) snprintf(err_buf, err_size, "Container not initialized");
        return false;
    }
    if (g_ct.running) {
        wasm_container_force_destroy();
    }

    char wasm_path[640];
    snprintf(wasm_path, sizeof(wasm_path), "%s/%s", app->dir_path, app->entry);

    FILE *fp = fopen(wasm_path, "rb");
    if (!fp) {
        if (err_buf) snprintf(err_buf, err_size, "Cannot open %s", wasm_path);
        return false;
    }
    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (sz <= 0 || sz > 4 * 1024 * 1024) {
        fclose(fp);
        if (err_buf) snprintf(err_buf, err_size, "Invalid wasm size (%ld)", sz);
        return false;
    }

    g_ct.wasm_file_buf = (uint8_t *)malloc((size_t)sz);
    if (!g_ct.wasm_file_buf) {
        fclose(fp);
        if (err_buf) snprintf(err_buf, err_size, "Out of memory");
        return false;
    }
    if (fread(g_ct.wasm_file_buf, 1, (size_t)sz, fp) != (size_t)sz) {
        fclose(fp);
        free(g_ct.wasm_file_buf);
        g_ct.wasm_file_buf = NULL;
        if (err_buf) snprintf(err_buf, err_size, "Failed to read wasm");
        return false;
    }
    fclose(fp);
    g_ct.wasm_file_size = (uint32_t)sz;

    char wamr_err[128] = {0};
    g_ct.module = wasm_runtime_load(g_ct.wasm_file_buf, g_ct.wasm_file_size,
                                    wamr_err, sizeof(wamr_err));
    if (!g_ct.module) {
        if (err_buf) snprintf(err_buf, err_size, "WAMR load: %s", wamr_err);
        free(g_ct.wasm_file_buf);
        g_ct.wasm_file_buf = NULL;
        return false;
    }

    uint32_t stack_bytes = (uint32_t)app->stack_size_kb * 1024u;
    uint32_t heap_bytes  = (uint32_t)app->memory_pages * 65536u;

    g_ct.module_inst = wasm_runtime_instantiate(g_ct.module, stack_bytes, heap_bytes,
                                                wamr_err, sizeof(wamr_err));
    if (!g_ct.module_inst) {
        if (err_buf) snprintf(err_buf, err_size, "WAMR instantiate: %s", wamr_err);
        wasm_runtime_unload(g_ct.module);
        g_ct.module = NULL;
        free(g_ct.wasm_file_buf);
        g_ct.wasm_file_buf = NULL;
        return false;
    }

    g_ct.exec_env = wasm_runtime_create_exec_env(g_ct.module_inst, stack_bytes);
    if (!g_ct.exec_env) {
        if (err_buf) snprintf(err_buf, err_size, "WAMR create_exec_env failed");
        wasm_runtime_deinstantiate(g_ct.module_inst);
        wasm_runtime_unload(g_ct.module);
        g_ct.module_inst = NULL;
        g_ct.module = NULL;
        free(g_ct.wasm_file_buf);
        g_ct.wasm_file_buf = NULL;
        return false;
    }

    /* Cache exported functions */
    g_ct.fn_app_on_launch  = wasm_runtime_lookup_function(g_ct.module_inst, "app_on_launch");
    g_ct.fn_app_on_destroy = wasm_runtime_lookup_function(g_ct.module_inst, "app_on_destroy");
    g_ct.fn_page_on_load   = wasm_runtime_lookup_function(g_ct.module_inst, "page_on_load");
    g_ct.fn_page_on_show   = wasm_runtime_lookup_function(g_ct.module_inst, "page_on_show");
    g_ct.fn_page_on_hide   = wasm_runtime_lookup_function(g_ct.module_inst, "page_on_hide");
    g_ct.fn_page_on_unload = wasm_runtime_lookup_function(g_ct.module_inst, "page_on_unload");
    g_ct.fn_on_ui_event    = wasm_runtime_lookup_function(g_ct.module_inst, "on_ui_event");
    g_ct.fn_on_tick        = wasm_runtime_lookup_function(g_ct.module_inst, "on_tick");
    g_ct.fn_on_touch       = wasm_runtime_lookup_function(g_ct.module_inst, "on_touch");
    g_ct.fn_on_net_event   = wasm_runtime_lookup_function(g_ct.module_inst, "on_net_event");
    g_ct.fn_on_tcp_event   = wasm_runtime_lookup_function(g_ct.module_inst, "on_tcp_event");
    g_ct.fn_on_http_req    = wasm_runtime_lookup_function(g_ct.module_inst, "on_http_req");
    g_ct.fn_on_mqtt_event  = wasm_runtime_lookup_function(g_ct.module_inst, "on_mqtt_event");
    g_ct.fn_on_asr_event   = wasm_runtime_lookup_function(g_ct.module_inst, "on_asr_event");
    g_ct.fn_on_tts_event   = wasm_runtime_lookup_function(g_ct.module_inst, "on_tts_event");
    g_ct.fn_on_ai_event    = wasm_runtime_lookup_function(g_ct.module_inst, "on_ai_event");
    g_ct.fn_on_lan_event   = wasm_runtime_lookup_function(g_ct.module_inst, "on_lan_event");

    g_ct.active_app = *app;
    g_ct.running = true;
    g_ct.trapped = false;
    g_ct.exit_pending = false;
    g_ct.session_id++;
    g_ct.trap_msg[0] = '\0';
    g_ct.touch_x = 233;
    g_ct.touch_y = 233;
    g_ct.touch_pressed = 0;

    /* Create isolated App LVGL screen */
    g_ct.app_screen = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(g_ct.app_screen, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(g_ct.app_screen, LV_OPA_COVER, 0);
    lv_obj_remove_flag(g_ct.app_screen, LV_OBJ_FLAG_SCROLLABLE);

    bridge_on_app_start(g_ct.app_screen, app->dir_path);
    lv_screen_load(g_ct.app_screen);

    printf("[WAMR] Launching '%s' (%s) mem=%d pages, stack=%dKB, tick=%dms\n",
           app->name, app->id, app->memory_pages, app->stack_size_kb, app->tick_ms);

    /* Lifecycle: app_on_launch() */
    if (g_ct.fn_app_on_launch) {
        call_wasm_safe(g_ct.fn_app_on_launch, 0, NULL);
    }

    /* If app_on_launch didn't push a page and didn't trap/exit, auto-push page 0 */
    if (g_ct.running && !g_ct.trapped && !g_ct.exit_pending && !sys_router_has_pages()) {
        sys_router_push_internal(0, 0);
    }

    /* Floating top Back pill matching T5AI circular watch hardware */
    if (g_ct.app_screen) {
        lv_obj_t *bp = lv_button_create(g_ct.app_screen);
        lv_obj_set_size(bp, 84, 28);
        lv_obj_align(bp, LV_ALIGN_TOP_MID, 0, 10);
        lv_obj_set_style_radius(bp, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(bp, lv_color_hex(0x0F172A), 0);
        lv_obj_set_style_bg_color(bp, lv_color_hex(0x1E293B), LV_STATE_PRESSED);
        lv_obj_set_style_bg_opa(bp, LV_OPA_80, 0);
        lv_obj_set_style_border_width(bp, 1, 0);
        lv_obj_set_style_border_color(bp, lv_color_hex(0x334155), 0);
        lv_obj_set_style_shadow_width(bp, 0, 0);
        lv_obj_add_event_cb(bp, on_sim_back_pill_click, LV_EVENT_CLICKED, NULL);
        lv_obj_t *bl = lv_label_create(bp);
        lv_label_set_text(bl, LV_SYMBOL_LEFT " 返回");
        lv_obj_set_style_text_color(bl, lv_color_hex(0xE2E8F0), 0);
        lv_obj_center(bl);
        lv_obj_move_foreground(bp);
    }

    /* Start frame tick timer if manifest.tickMs > 0 */
    if (g_ct.running && !g_ct.trapped && !g_ct.exit_pending &&
        app->tick_ms > 0 && g_ct.fn_on_tick) {
        g_ct.last_tick_ms = lv_tick_get();
        g_ct.tick_timer = lv_timer_create(tick_timer_cb, (uint32_t)app->tick_ms, NULL);
    }

    return true;
}

void wasm_container_request_exit(const char *reason) {
    if (!g_ct.running || g_ct.exit_pending) return;
    if (reason && reason[0]) {
        snprintf(g_ct.trap_msg, sizeof(g_ct.trap_msg), "%s", reason);
    }
    g_ct.exit_pending = true;
    lv_async_call(async_exit_handler, NULL);
}

void wasm_container_force_destroy(void) {
    if (!g_ct.running) return;

    printf("[WAMR] Destroying '%s' (trapped=%d)\n", g_ct.active_app.id, g_ct.trapped ? 1 : 0);

    /* 1. Stop tick timer and all sys_timers */
    if (g_ct.tick_timer) {
        lv_timer_delete(g_ct.tick_timer);
        g_ct.tick_timer = NULL;
    }
    sys_timer_cleanup_all();

    /* 2. Call app_on_destroy() if not trapped */
    if (!g_ct.trapped && g_ct.fn_app_on_destroy) {
        call_wasm_safe(g_ct.fn_app_on_destroy, 0, NULL);
    }

    /* 3. Cleanup bridge resources (UI handles, router containers, canvas, storage) */
    bridge_on_app_stop();

    /* Note: Launcher will load its own screen before or after; delete app screen safely */
    lv_obj_t *old_scr = g_ct.app_screen;
    g_ct.app_screen = NULL;

    /* 4. Tear down WAMR instance & module (full linear memory release) */
    if (g_ct.exec_env) {
        wasm_runtime_destroy_exec_env(g_ct.exec_env);
        g_ct.exec_env = NULL;
    }
    if (g_ct.module_inst) {
        wasm_runtime_deinstantiate(g_ct.module_inst);
        g_ct.module_inst = NULL;
    }
    if (g_ct.module) {
        wasm_runtime_unload(g_ct.module);
        g_ct.module = NULL;
    }
    if (g_ct.wasm_file_buf) {
        free(g_ct.wasm_file_buf);
        g_ct.wasm_file_buf = NULL;
        g_ct.wasm_file_size = 0;
    }

    g_ct.fn_app_on_launch  = NULL;
    g_ct.fn_app_on_destroy = NULL;
    g_ct.fn_page_on_load   = NULL;
    g_ct.fn_page_on_show   = NULL;
    g_ct.fn_page_on_hide   = NULL;
    g_ct.fn_page_on_unload = NULL;
    g_ct.fn_on_ui_event    = NULL;
    g_ct.fn_on_tick        = NULL;
    g_ct.fn_on_touch       = NULL;
    g_ct.fn_on_net_event   = NULL;
    g_ct.fn_on_tcp_event   = NULL;
    g_ct.fn_on_http_req    = NULL;
    g_ct.fn_on_mqtt_event  = NULL;
    g_ct.fn_on_asr_event   = NULL;
    g_ct.fn_on_tts_event   = NULL;
    g_ct.fn_on_ai_event    = NULL;
    g_ct.fn_on_lan_event   = NULL;

    g_ct.session_id++;
    g_ct.running = false;
    g_ct.trapped = false;
    g_ct.exit_pending = false;

    if (old_scr) {
        lv_anim_delete(old_scr, NULL);
        if (lv_screen_active() != old_scr) {
            lv_obj_delete(old_scr);
        } else {
            lv_obj_delete_async(old_scr);
        }
    }
}

bool wasm_container_is_running(void) {
    return g_ct.running;
}

const tapp_manifest_t *wasm_container_get_active_app(void) {
    return g_ct.running ? &g_ct.active_app : NULL;
}

lv_obj_t *wasm_container_get_app_screen(void) {
    return g_ct.app_screen;
}

void wasm_container_dispatch_touch(int32_t x, int32_t y, int32_t pressed) {
    g_ct.touch_x = x;
    g_ct.touch_y = y;
    g_ct.touch_pressed = pressed ? 1 : 0;

    if (!g_ct.running || g_ct.trapped || !g_ct.fn_on_touch) return;

    uint32_t argv[3] = { (uint32_t)x, (uint32_t)y, (uint32_t)(pressed ? 1 : 0) };
    call_wasm_safe(g_ct.fn_on_touch, 3, argv);
}

void wasm_container_dispatch_back(void) {
    if (!g_ct.running || g_ct.trapped) return;
    sys_router_pop_internal();
}

void wasm_container_dispatch_ui_event(int32_t cb_id, int32_t event_type) {
    if (!g_ct.running || g_ct.trapped || !g_ct.fn_on_ui_event) return;
    uint32_t argv[2] = { (uint32_t)cb_id, (uint32_t)event_type };
    call_wasm_safe(g_ct.fn_on_ui_event, 2, argv);
}

void wasm_container_dispatch_page_lifecycle(tapp_page_phase_t phase, int32_t page_id, int32_t param) {
    if (!g_ct.running || g_ct.trapped) return;
    uint32_t argv[2] = { (uint32_t)page_id, (uint32_t)param };

    switch (phase) {
        case TAPP_PAGE_LOAD:
            if (g_ct.fn_page_on_load) call_wasm_safe(g_ct.fn_page_on_load, 2, argv);
            break;
        case TAPP_PAGE_SHOW:
            if (g_ct.fn_page_on_show) call_wasm_safe(g_ct.fn_page_on_show, 1, argv);
            break;
        case TAPP_PAGE_HIDE:
            if (g_ct.fn_page_on_hide) call_wasm_safe(g_ct.fn_page_on_hide, 1, argv);
            break;
        case TAPP_PAGE_UNLOAD:
            if (g_ct.fn_page_on_unload) call_wasm_safe(g_ct.fn_page_on_unload, 1, argv);
            break;
    }
}

void wasm_container_get_touch_state(int32_t *x, int32_t *y, int32_t *pressed) {
    if (x) *x = g_ct.touch_x;
    if (y) *y = g_ct.touch_y;
    if (pressed) *pressed = g_ct.touch_pressed;
}

void wasm_container_dispatch_net_event(int32_t cb_id, int32_t req_id, int32_t status, int32_t body_len) {
    if (!g_ct.running || g_ct.trapped || !g_ct.fn_on_net_event) return;
    uint32_t argv[4] = { (uint32_t)cb_id, (uint32_t)req_id, (uint32_t)status, (uint32_t)body_len };
    call_wasm_safe(g_ct.fn_on_net_event, 4, argv);
}

void wasm_container_dispatch_tcp_event(int32_t cb_id, int32_t sock_id, int32_t event_type, int32_t arg) {
    if (!g_ct.running || g_ct.trapped || !g_ct.fn_on_tcp_event) return;
    uint32_t argv[4] = { (uint32_t)cb_id, (uint32_t)sock_id, (uint32_t)event_type, (uint32_t)arg };
    call_wasm_safe(g_ct.fn_on_tcp_event, 4, argv);
}

void wasm_container_dispatch_http_req(int32_t cb_id, int32_t req_id, int32_t method, int32_t body_len) {
    if (!g_ct.running || g_ct.trapped || !g_ct.fn_on_http_req) return;
    uint32_t argv[4] = { (uint32_t)cb_id, (uint32_t)req_id, (uint32_t)method, (uint32_t)body_len };
    call_wasm_safe(g_ct.fn_on_http_req, 4, argv);
}

void wasm_container_dispatch_mqtt_event(int32_t cb_id, int32_t mid, int32_t event_type, int32_t payload_len) {
    if (!g_ct.running || g_ct.trapped || !g_ct.fn_on_mqtt_event) return;
    uint32_t argv[4] = { (uint32_t)cb_id, (uint32_t)mid, (uint32_t)event_type, (uint32_t)payload_len };
    call_wasm_safe(g_ct.fn_on_mqtt_event, 4, argv);
}

void wasm_container_dispatch_asr_event(int32_t cb_id, int32_t evt_type, int32_t cmd_id, int32_t text_len) {
    if (!g_ct.running || g_ct.trapped || !g_ct.fn_on_asr_event) return;
    uint32_t argv[4] = { (uint32_t)cb_id, (uint32_t)evt_type, (uint32_t)cmd_id, (uint32_t)text_len };
    call_wasm_safe(g_ct.fn_on_asr_event, 4, argv);
}

void wasm_container_dispatch_tts_event(int32_t cb_id, int32_t evt_type, int32_t arg) {
    if (!g_ct.running || g_ct.trapped || !g_ct.fn_on_tts_event) return;
    uint32_t argv[3] = { (uint32_t)cb_id, (uint32_t)evt_type, (uint32_t)arg };
    call_wasm_safe(g_ct.fn_on_tts_event, 3, argv);
}

void wasm_container_dispatch_ai_event(int32_t cb_id, int32_t evt_type, int32_t arg, int32_t text_len) {
    if (!g_ct.running || g_ct.trapped || !g_ct.fn_on_ai_event) return;
    uint32_t argv[4] = { (uint32_t)cb_id, (uint32_t)evt_type, (uint32_t)arg, (uint32_t)text_len };
    call_wasm_safe(g_ct.fn_on_ai_event, 4, argv);
}

void wasm_container_dispatch_lan_event(int32_t cb_id, int32_t peer_count) {
    if (!g_ct.running || g_ct.trapped || !g_ct.fn_on_lan_event) return;
    uint32_t argv[2] = { (uint32_t)cb_id, (uint32_t)peer_count };
    call_wasm_safe(g_ct.fn_on_lan_event, 2, argv);
}

bool wasm_container_has_permission(uint32_t perm_flag) {
    if (!g_ct.running) return false;
    return (g_ct.active_app.permissions & perm_flag) != 0;
}

uint32_t wasm_container_get_session_id(void) {
    return g_ct.session_id;
}

int wasm_container_run_self_test(const char *apps_dir) {
    printf("[SELF-TEST] Scanning apps in %s...\n", apps_dir);
    tapp_manifest_t apps[16];
    int count = tapp_manifest_scan_dir(apps_dir, apps, 16);
    if (count <= 0) {
        fprintf(stderr, "[SELF-TEST] FAIL: no apps found in %s\n", apps_dir);
        return 1;
    }
    printf("[SELF-TEST] Found %d app(s).\n", count);

    lv_obj_t *dummy_scr = lv_obj_create(NULL);
    lv_screen_load(dummy_scr);

    /* 20x launch/tick/touch/destroy stress test across installed apps */
    for (int round = 0; round < 20; round++) {
        const tapp_manifest_t *app = &apps[round % count];
        char err[128] = {0};
        if (!wasm_container_launch(app, err, sizeof(err))) {
            fprintf(stderr, "[SELF-TEST] FAIL round %d (%s): %s\n", round, app->id, err);
            return 1;
        }
        /* Simulate a few ticks and a touch event */
        for (int t = 0; t < 3; t++) {
            if (g_ct.fn_on_tick) {
                uint32_t dt = 33;
                call_wasm_safe(g_ct.fn_on_tick, 1, &dt);
            }
        }
        wasm_container_dispatch_touch(233, 233, 1);
        wasm_container_dispatch_touch(233, 233, 0);

        lv_screen_load(dummy_scr);
        wasm_container_force_destroy();
        lv_timer_handler();
    }

    printf("[SELF-TEST] PASS: 20x launch/run/destroy cycles completed with zero crashes!\n");
    return 0;
}
