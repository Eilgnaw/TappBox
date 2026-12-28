#include "lvgl.h"
#include "launcher.h"
#include "tapp_pkg.h"
#include "wasm_container.h"
#include "bridge/bridge.h"
#include "sys_apps/sys_apps.h"
#include "tapp_font.h"

#include <SDL2/SDL.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define SIM_SCREEN_W 466
#define SIM_SCREEN_H 466

static volatile bool g_back_requested = false;
static volatile bool g_asr_hotkey = false;
static volatile uint32_t g_last_activity_ms = 0;
static lv_indev_t *g_mouse_indev = NULL;
static bool g_last_pressed = false;
static int32_t g_last_x = -1;
static int32_t g_last_y = -1;

static int sdl_key_event_watch(void *userdata, SDL_Event *event) {
    (void)userdata;
    if (event->type == SDL_KEYDOWN || event->type == SDL_MOUSEBUTTONDOWN ||
        event->type == SDL_MOUSEMOTION) {
        g_last_activity_ms = lv_tick_get();
    }
    if (event->type == SDL_KEYDOWN && !event->key.repeat) {
        if (event->key.keysym.sym == SDLK_ESCAPE ||
            event->key.keysym.sym == SDLK_BACKSPACE) {
            g_back_requested = true;
        } else if (event->key.keysym.sym == SDLK_v) {
            g_asr_hotkey = true;
        }
    }
    return 1;
}

static void create_circular_bezel_overlay(void) {
    lv_obj_t *top = lv_layer_top();
    lv_obj_remove_flag(top, LV_OBJ_FLAG_SCROLLABLE);

    /* Circular AMOLED bezel ring + black corner mask */
    lv_obj_t *bezel = lv_obj_create(top);
    lv_obj_remove_style_all(bezel);
    lv_obj_set_size(bezel, SIM_SCREEN_W, SIM_SCREEN_H);
    lv_obj_center(bezel);
    lv_obj_set_style_radius(bezel, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(bezel, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(bezel, 3, 0);
    lv_obj_set_style_border_color(bezel, lv_color_hex(0x334155), 0);
    lv_obj_set_style_border_opa(bezel, LV_OPA_COVER, 0);
    lv_obj_set_style_outline_width(bezel, 180, 0);
    lv_obj_set_style_outline_color(bezel, lv_color_hex(0x000000), 0);
    lv_obj_set_style_outline_opa(bezel, LV_OPA_COVER, 0);
    lv_obj_set_style_outline_pad(bezel, 0, 0);
    lv_obj_remove_flag(bezel, LV_OBJ_FLAG_CLICKABLE);
}

static void poll_touch_for_wasm(void) {
    if (!g_mouse_indev || !wasm_container_is_running()) {
        g_last_pressed = false;
        return;
    }

    lv_point_t pt;
    lv_indev_get_point(g_mouse_indev, &pt);
    bool pressed = (lv_indev_get_state(g_mouse_indev) == LV_INDEV_STATE_PRESSED);

    if (pressed != g_last_pressed || (pressed && (pt.x != g_last_x || pt.y != g_last_y))) {
        g_last_pressed = pressed;
        g_last_x = pt.x;
        g_last_y = pt.y;
        wasm_container_dispatch_touch(pt.x, pt.y, pressed ? 1 : 0);
    }
}

static void print_usage(const char *prog) {
    printf("Usage: %s [options]\n"
           "  --apps-dir <dir>     Directory simulating LittleFS /apps/ (default: ./apps)\n"
           "  --store-url <url>    HTTP App Store index.json URL (default: http://127.0.0.1:9000/index.json)\n"
           "  --install <file>     Verify CRC32 and install a .tapp package (repeatable)\n"
           "  --run <app_id>       Launch the specified app immediately\n"
           "  --check-only         Exit after --install validation without opening GUI\n"
           "  --self-test          Run automated 20x WAMR launch/exit stress test\n"
           "  --help               Show this help message\n",
           prog);
}

/* Dummy display flush for headless --self-test / --dump-ppm mode */
static uint16_t *g_dump_fb = NULL;
static void dummy_flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map) {
    if (g_dump_fb) {
        const uint16_t *src = (const uint16_t *)px_map;
        for (int32_t y = area->y1; y <= area->y2; y++) {
            for (int32_t x = area->x1; x <= area->x2; x++) {
                if (x >= 0 && x < SIM_SCREEN_W && y >= 0 && y < SIM_SCREEN_H) {
                    g_dump_fb[y * SIM_SCREEN_W + x] = *src;
                }
                src++;
            }
        }
    }
    lv_display_flush_ready(disp);
}

static void save_fb_ppm(const char *path, const uint16_t *fb) {
    FILE *fp = fopen(path, "wb");
    if (!fp) return;
    fprintf(fp, "P6\n%d %d\n255\n", SIM_SCREEN_W, SIM_SCREEN_H);
    for (int i = 0; i < SIM_SCREEN_W * SIM_SCREEN_H; i++) {
        uint16_t p = fb[i];
        uint8_t rgb[3] = {
            (uint8_t)(((p >> 11) & 0x1F) * 255 / 31),
            (uint8_t)(((p >> 5)  & 0x3F) * 255 / 63),
            (uint8_t)((p & 0x1F) * 255 / 31)
        };
        fwrite(rgb, 1, 3, fp);
    }
    fclose(fp);
}

int main(int argc, char **argv) {
    const char *apps_dir = "./apps";
    const char *store_url = "http://127.0.0.1:9000/index.json";
    const char *run_app_id = NULL;
    const char *dump_ppm = NULL;
    const char *install_files[16];
    int install_count = 0;
    bool check_only = false;
    bool self_test = false;
    bool start_unlocked = false;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--apps-dir") == 0 && i + 1 < argc) {
            apps_dir = argv[++i];
        } else if (strcmp(argv[i], "--store-url") == 0 && i + 1 < argc) {
            store_url = argv[++i];
        } else if (strcmp(argv[i], "--install") == 0 && i + 1 < argc) {
            if (install_count < 16) install_files[install_count++] = argv[++i];
        } else if (strcmp(argv[i], "--run") == 0 && i + 1 < argc) {
            run_app_id = argv[++i];
        } else if (strcmp(argv[i], "--dump-ppm") == 0 && i + 1 < argc) {
            dump_ppm = argv[++i];
        } else if (strcmp(argv[i], "--unlock") == 0) {
            start_unlocked = true;
        } else if (strcmp(argv[i], "--check-only") == 0) {
            check_only = true;
        } else if (strcmp(argv[i], "--self-test") == 0) {
            self_test = true;
        } else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            print_usage(argv[0]);
            return 0;
        }
    }

    /* Install any requested .tapp packages */
    for (int i = 0; i < install_count; i++) {
        char app_id[64] = {0};
        char err[256] = {0};
        if (!tapp_pkg_install(install_files[i], apps_dir, app_id, sizeof(app_id), err, sizeof(err))) {
            fprintf(stderr, "[INSTALL] FAILED %s: %s\n", install_files[i], err);
            return 1;
        }
        printf("[INSTALL] Installed '%s' from %s -> %s/%s/\n",
               app_id, install_files[i], apps_dir, app_id);
    }

    if (check_only) {
        return 0;
    }

    /* Initialize LVGL */
    lv_init();

    if (self_test) {
        static uint16_t headless_buf[SIM_SCREEN_W * 16];
        lv_display_t *disp = lv_display_create(SIM_SCREEN_W, SIM_SCREEN_H);
        lv_display_set_flush_cb(disp, dummy_flush_cb);
        lv_display_set_buffers(disp, headless_buf, NULL, sizeof(headless_buf),
                               LV_DISPLAY_RENDER_MODE_PARTIAL);

        if (!wasm_container_init()) return 1;
        int rc = wasm_container_run_self_test(apps_dir);
        wasm_container_shutdown();
        return rc;
    }

    if (dump_ppm) {
        static uint16_t headless_buf[SIM_SCREEN_W * 32];
        static uint16_t full_fb[SIM_SCREEN_W * SIM_SCREEN_H];
        memset(full_fb, 0, sizeof(full_fb));
        g_dump_fb = full_fb;
        lv_display_t *disp = lv_display_create(SIM_SCREEN_W, SIM_SCREEN_H);
        lv_display_set_flush_cb(disp, dummy_flush_cb);
        lv_display_set_buffers(disp, headless_buf, NULL, sizeof(headless_buf),
                               LV_DISPLAY_RENDER_MODE_PARTIAL);
        tapp_font_apply_default();
        create_circular_bezel_overlay();
        if (!wasm_container_init()) return 1;
        sys_admin_init_host(apps_dir, "./store", store_url);
        launcher_init(apps_dir);
        launcher_show(NULL);
        if (start_unlocked) launcher_unlock(false);
        if (run_app_id) {
            if (strcmp(run_app_id, "sys:settings") == 0) { launcher_unlock(false); sys_app_settings_open(); }
            else if (strcmp(run_app_id, "sys:store") == 0) { launcher_unlock(false); sys_app_store_open(); }
            else launcher_launch_by_id(run_app_id);
        }
        for (int f = 0; f < 6; f++) {
            lv_tick_inc(40);
            lv_timer_handler();
            lv_refr_now(disp);
        }
        save_fb_ppm(dump_ppm, full_fb);
        wasm_container_shutdown();
        return 0;
    }

    /* Initialize SDL2 display & mouse input via LVGL v9 built-in driver */
    lv_display_t *disp = lv_sdl_window_create(SIM_SCREEN_W, SIM_SCREEN_H);
    if (!disp) {
        fprintf(stderr, "[SIM] Failed to create SDL2 display window\n");
        return 1;
    }
    lv_sdl_window_set_title(disp, "TappBox 模拟器 (466x466) - ESC: 返回/锁屏");
    lv_sdl_window_set_resizeable(disp, false);
    tapp_font_apply_default();

    g_mouse_indev = lv_sdl_mouse_create();
    lv_sdl_mousewheel_create();
    SDL_AddEventWatch(sdl_key_event_watch, NULL);

    create_circular_bezel_overlay();

    if (!wasm_container_init()) {
        fprintf(stderr, "[SIM] Failed to initialize WAMR container\n");
        return 1;
    }

    sys_admin_init_host(apps_dir, "./store", store_url);
    g_last_activity_ms = lv_tick_get();

    launcher_init(apps_dir);
    launcher_show(NULL);

    if (run_app_id) {
        launcher_launch_by_id(run_app_id);
    }

    /* Single-threaded main loop (matches FreeRTOS LVGL + WAMR design) */
    while (1) {
        if (g_back_requested) {
            g_back_requested = false;
            if (wasm_container_is_running()) {
                wasm_container_dispatch_back();
            } else if (sys_app_is_active()) {
                sys_app_close_active();
            } else if (!launcher_is_locked()) {
                launcher_lock(true);
            }
        }

        /* Idle Auto-Lock (configured in built-in Settings app) */
        int32_t auto_lock = sys_admin_get_auto_lock_sec();
        if (auto_lock > 0 && !launcher_is_locked() &&
            !wasm_container_is_running() && !sys_app_is_active()) {
            uint32_t idle_ms = lv_tick_get() - g_last_activity_ms;
            if (idle_ms >= (uint32_t)auto_lock * 1000u) {
                launcher_lock(true);
            }
        }

        if (g_asr_hotkey) {
            g_asr_hotkey = false;
            if (wasm_container_is_running()) {
                sys_asr_inject_text("feed");
            }
        }

        poll_touch_for_wasm();
        bridge_poll_events();

        uint32_t delay_ms = lv_timer_handler();
        if (delay_ms > 16) delay_ms = 16;
        if (delay_ms < 2) delay_ms = 2;
        usleep(delay_ms * 1000);
    }

    wasm_container_shutdown();
    return 0;
}
