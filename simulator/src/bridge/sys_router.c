#include "bridge.h"
#include "wasm_container.h"

#include <string.h>

#define MAX_PAGE_STACK 8
#define PAGE_ANIM_MS   260
#define PAGE_SCREEN_W  466
#define PAGE_PARALLAX  (-140)

typedef struct {
    int32_t   page_id;
    lv_obj_t *container;
} page_frame_t;

static page_frame_t g_stack[MAX_PAGE_STACK];
static int g_sp = 0; /* stack depth */

static void anim_hide_on_complete(lv_anim_t *a) {
    lv_obj_t *obj = (lv_obj_t *)a->var;
    if (obj) {
        lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_x(obj, 0);
    }
}

static void anim_delete_on_complete(lv_anim_t *a) {
    lv_obj_t *obj = (lv_obj_t *)a->var;
    if (obj) {
        lv_obj_delete(obj);
    }
}

static void start_slide_x(lv_obj_t *obj, int32_t from_x, int32_t to_x,
                          lv_anim_completed_cb_t done_cb) {
    if (!obj) return;
    lv_anim_delete(obj, NULL);
    lv_obj_set_x(obj, from_x);

    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, obj);
    lv_anim_set_values(&a, from_x, to_x);
    lv_anim_set_duration(&a, PAGE_ANIM_MS);
    lv_anim_set_exec_cb(&a, (lv_anim_exec_xcb_t)lv_obj_set_x);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    if (done_cb) {
        lv_anim_set_completed_cb(&a, done_cb);
    }
    lv_anim_start(&a);
}

static lv_obj_t *create_page_container(bool opaque_bg) {
    lv_obj_t *scr = wasm_container_get_app_screen();
    if (!scr) return NULL;

    lv_obj_t *cont = lv_obj_create(scr);
    lv_obj_remove_style_all(cont);
    lv_obj_set_size(cont, PAGE_SCREEN_W, PAGE_SCREEN_W);
    lv_obj_set_pos(cont, 0, 0);
    if (opaque_bg) {
        lv_obj_set_style_bg_color(cont, lv_color_hex(0x000000), 0);
        lv_obj_set_style_bg_opa(cont, LV_OPA_COVER, 0);
    } else {
        lv_obj_set_style_bg_opa(cont, LV_OPA_TRANSP, 0);
    }
    lv_obj_remove_flag(cont, LV_OBJ_FLAG_SCROLLABLE);
    return cont;
}

lv_obj_t *sys_router_get_current_container(void) {
    if (g_sp <= 0) return NULL;
    return g_stack[g_sp - 1].container;
}

int32_t sys_router_get_current_page_id(void) {
    if (g_sp <= 0) return -1;
    return g_stack[g_sp - 1].page_id;
}

bool sys_router_has_pages(void) {
    return g_sp > 0;
}

void sys_router_push_internal(int32_t page_id, int32_t param) {
    if (g_sp >= MAX_PAGE_STACK) return;

    bool animate = (g_sp > 0);
    lv_obj_t *prev_cont = NULL;

    /* Hide current top page (animated parallax slide-out) */
    if (g_sp > 0) {
        page_frame_t *cur = &g_stack[g_sp - 1];
        wasm_container_dispatch_page_lifecycle(TAPP_PAGE_HIDE, cur->page_id, 0);
        prev_cont = cur->container;
    }

    lv_obj_t *cont = create_page_container(animate && !sys_gfx_has_canvas());
    g_stack[g_sp].page_id = page_id;
    g_stack[g_sp].container = cont;
    g_sp++;

    wasm_container_dispatch_page_lifecycle(TAPP_PAGE_LOAD, page_id, param);
    wasm_container_dispatch_page_lifecycle(TAPP_PAGE_SHOW, page_id, 0);

    if (animate) {
        if (prev_cont) {
            start_slide_x(prev_cont, lv_obj_get_x(prev_cont), PAGE_PARALLAX,
                          anim_hide_on_complete);
        }
        if (cont) {
            lv_obj_move_foreground(cont);
            start_slide_x(cont, PAGE_SCREEN_W, 0, NULL);
        }
    }
}

void sys_router_pop_internal(void) {
    if (g_sp <= 0) {
        wasm_container_request_exit(NULL);
        return;
    }

    page_frame_t top = g_stack[g_sp - 1];
    g_sp--;

    wasm_container_dispatch_page_lifecycle(TAPP_PAGE_HIDE, top.page_id, 0);
    wasm_container_dispatch_page_lifecycle(TAPP_PAGE_UNLOAD, top.page_id, 0);

    sys_timer_cleanup_page(top.page_id);
    sys_ui_cleanup_page(top.page_id);

    if (g_sp == 0) {
        if (top.container) {
            lv_anim_delete(top.container, NULL);
            lv_obj_delete(top.container);
        }
        wasm_container_request_exit(NULL);
        return;
    }

    page_frame_t *prev = &g_stack[g_sp - 1];
    if (prev->container) {
        lv_anim_delete(prev->container, NULL);
        lv_obj_remove_flag(prev->container, LV_OBJ_FLAG_HIDDEN);
        start_slide_x(prev->container, PAGE_PARALLAX, 0, NULL);
    }
    wasm_container_dispatch_page_lifecycle(TAPP_PAGE_SHOW, prev->page_id, 0);

    if (top.container) {
        lv_obj_move_foreground(top.container);
        lv_obj_remove_flag(top.container, LV_OBJ_FLAG_CLICKABLE);
        start_slide_x(top.container, lv_obj_get_x(top.container), PAGE_SCREEN_W,
                      anim_delete_on_complete);
    }
}

void sys_router_cleanup_all(void) {
    for (int i = g_sp - 1; i >= 0; i--) {
        if (g_stack[i].container) {
            lv_anim_delete(g_stack[i].container, NULL);
            lv_obj_delete(g_stack[i].container);
            g_stack[i].container = NULL;
        }
    }
    g_sp = 0;
}

/* Native: push(page_id, param) */
static void native_push(wasm_exec_env_t env, int32_t page_id, int32_t param) {
    (void)env;
    sys_router_push_internal(page_id, param);
}

/* Native: pop() */
static void native_pop(wasm_exec_env_t env) {
    (void)env;
    sys_router_pop_internal();
}

/* Native: replace(page_id, param) */
static void native_replace(wasm_exec_env_t env, int32_t page_id, int32_t param) {
    (void)env;
    lv_obj_t *old_cont = NULL;
    if (g_sp > 0) {
        page_frame_t top = g_stack[g_sp - 1];
        g_sp--;
        wasm_container_dispatch_page_lifecycle(TAPP_PAGE_HIDE, top.page_id, 0);
        wasm_container_dispatch_page_lifecycle(TAPP_PAGE_UNLOAD, top.page_id, 0);
        sys_timer_cleanup_page(top.page_id);
        sys_ui_cleanup_page(top.page_id);
        old_cont = top.container;
    }

    bool animate = (old_cont != NULL);
    lv_obj_t *cont = create_page_container((g_sp > 0 || animate) && !sys_gfx_has_canvas());
    g_stack[g_sp].page_id = page_id;
    g_stack[g_sp].container = cont;
    g_sp++;

    wasm_container_dispatch_page_lifecycle(TAPP_PAGE_LOAD, page_id, param);
    wasm_container_dispatch_page_lifecycle(TAPP_PAGE_SHOW, page_id, 0);

    if (animate) {
        lv_obj_remove_flag(old_cont, LV_OBJ_FLAG_CLICKABLE);
        start_slide_x(old_cont, lv_obj_get_x(old_cont), -PAGE_SCREEN_W,
                      anim_delete_on_complete);
        if (cont) {
            lv_obj_move_foreground(cont);
            start_slide_x(cont, PAGE_SCREEN_W, 0, NULL);
        }
    }
}

static NativeSymbol g_sys_router_natives[] = {
    { "push",    (void *)native_push,    "(ii)", NULL },
    { "pop",     (void *)native_pop,     "()",   NULL },
    { "replace", (void *)native_replace, "(ii)", NULL },
};

NativeSymbol *sys_router_get_natives(uint32_t *count) {
    *count = (uint32_t)(sizeof(g_sys_router_natives) / sizeof(g_sys_router_natives[0]));
    return g_sys_router_natives;
}
