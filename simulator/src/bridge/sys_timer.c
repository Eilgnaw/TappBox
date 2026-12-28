#include "bridge.h"
#include "wasm_container.h"

#include <string.h>

#define MAX_TIMERS 32

typedef struct {
    bool        used;
    bool        one_shot;
    int32_t     page_id;
    int32_t     cb_id;
    lv_timer_t *timer;
} timer_slot_t;

static timer_slot_t g_timers[MAX_TIMERS];

void sys_timer_init(void) {
    memset(g_timers, 0, sizeof(g_timers));
}

void sys_timer_cleanup_page(int32_t page_id) {
    for (int i = 1; i < MAX_TIMERS; i++) {
        if (g_timers[i].used && g_timers[i].page_id == page_id) {
            if (g_timers[i].timer) {
                lv_timer_delete(g_timers[i].timer);
            }
            memset(&g_timers[i], 0, sizeof(g_timers[i]));
        }
    }
}

void sys_timer_cleanup_all(void) {
    for (int i = 1; i < MAX_TIMERS; i++) {
        if (g_timers[i].used) {
            if (g_timers[i].timer) {
                lv_timer_delete(g_timers[i].timer);
            }
            memset(&g_timers[i], 0, sizeof(g_timers[i]));
        }
    }
}

static void timer_trampoline(lv_timer_t *t) {
    int32_t tid = (int32_t)(intptr_t)lv_timer_get_user_data(t);
    if (tid <= 0 || tid >= MAX_TIMERS || !g_timers[tid].used) return;

    int32_t cb_id = g_timers[tid].cb_id;
    bool one_shot = g_timers[tid].one_shot;

    if (one_shot) {
        lv_timer_delete(g_timers[tid].timer);
        memset(&g_timers[tid], 0, sizeof(g_timers[tid]));
    }

    wasm_container_dispatch_ui_event(cb_id, 2); /* TAPP_EVENT_TIMER = 2 */
}

static int32_t create_timer(int32_t cb_id, int32_t ms, bool one_shot) {
    if (ms < 10) ms = 10;
    for (int i = 1; i < MAX_TIMERS; i++) {
        if (!g_timers[i].used) {
            g_timers[i].used = true;
            g_timers[i].one_shot = one_shot;
            g_timers[i].page_id = sys_router_get_current_page_id();
            g_timers[i].cb_id = cb_id;
            g_timers[i].timer = lv_timer_create(timer_trampoline, (uint32_t)ms, (void *)(intptr_t)i);
            return i;
        }
    }
    return -1;
}

static int32_t native_set_timeout(wasm_exec_env_t env, int32_t cb_id, int32_t ms) {
    (void)env;
    return create_timer(cb_id, ms, true);
}

static int32_t native_set_interval(wasm_exec_env_t env, int32_t cb_id, int32_t ms) {
    (void)env;
    return create_timer(cb_id, ms, false);
}

static void native_clear(wasm_exec_env_t env, int32_t tid) {
    (void)env;
    if (tid <= 0 || tid >= MAX_TIMERS || !g_timers[tid].used) return;
    if (g_timers[tid].timer) {
        lv_timer_delete(g_timers[tid].timer);
    }
    memset(&g_timers[tid], 0, sizeof(g_timers[tid]));
}

static NativeSymbol g_sys_timer_natives[] = {
    { "set_timeout",  (void *)native_set_timeout,  "(ii)i", NULL },
    { "set_interval", (void *)native_set_interval, "(ii)i", NULL },
    { "clear",        (void *)native_clear,        "(i)",   NULL },
};

NativeSymbol *sys_timer_get_natives(uint32_t *count) {
    *count = (uint32_t)(sizeof(g_sys_timer_natives) / sizeof(g_sys_timer_natives[0]));
    return g_sys_timer_natives;
}
