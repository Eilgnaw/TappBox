#include "tuya_cloud_types.h"
#include "tal_api.h"
#include "tal_kv.h"
#include "tkl_output.h"
#include "lvgl.h"
#include "lv_vendor.h"
#include "lv_port_disp.h"
#include "board_com_api.h"
#include "tdl_button_manage.h"
#include "netmgr.h"
#if defined(ENABLE_WIFI) && (ENABLE_WIFI == 1)
#include "netconn_wifi.h"
#endif
#if defined(ENABLE_LIBLWIP) && (ENABLE_LIBLWIP == 1)
#include "lwip_init.h"
#endif
#include "tapp_embedded.h"
#include "tapp_font.h"

#if defined(BUTTON_NAME)
static void home_key_lv_async(void *ud)
{
    bool long_press = (ud != NULL);
    tapp_launcher_on_home_key(long_press);
}

static void home_button_cb(char *name, TDL_BUTTON_TOUCH_EVENT_E event, void *argc)
{
    (void)name; (void)argc;
    if (event == TDL_BUTTON_PRESS_SINGLE_CLICK) {
        lv_vendor_disp_lock();
        lv_async_call(home_key_lv_async, NULL);
        lv_vendor_disp_unlock();
    } else if (event == TDL_BUTTON_LONG_PRESS_START) {
        lv_vendor_disp_lock();
        lv_async_call(home_key_lv_async, (void *)(uintptr_t)1);
        lv_vendor_disp_unlock();
    }
}

static void init_home_button(void)
{
    TDL_BUTTON_CFG_T cfg = {
        .long_start_valid_time     = 1200,
        .long_keep_timer           = 1000,
        .button_debounce_time      = 40,
        .button_repeat_valid_count = 0,
        .button_repeat_valid_time  = 0,
    };
    TDL_BUTTON_HANDLE hdl = NULL;
    if (tdl_button_create(BUTTON_NAME, &cfg, &hdl) == OPRT_OK && hdl) {
        tdl_button_event_register(hdl, TDL_BUTTON_PRESS_SINGLE_CLICK, home_button_cb);
        tdl_button_event_register(hdl, TDL_BUTTON_LONG_PRESS_START, home_button_cb);
        PR_NOTICE("[TappBox] Physical Home key bound to %s (GPIO12)", BUTTON_NAME);
    }
}
#endif

static void user_main(void)
{
    tal_log_init(TAL_LOG_LEVEL_DEBUG, 4096, (TAL_LOG_OUTPUT_CB)tkl_log_output);
    PR_NOTICE("=== TappBox WAMR + LVGL v9 Firmware ===");
    PR_NOTICE("Board: %s  Chip: %s", PLATFORM_BOARD, PLATFORM_CHIP);

    board_register_hardware();
    tal_kv_init(&(tal_kv_cfg_t){
        .seed = "vmlkasdh93dlvlcy",
        .key  = "dflfuap134ddlduq",
    });
    tal_sw_timer_init();
    tal_workq_init();
    tal_time_service_init();
#if defined(ENABLE_LIBLWIP) && (ENABLE_LIBLWIP == 1)
    TUYA_LwIP_Init();
#endif
#if defined(ENABLE_WIFI) && (ENABLE_WIFI == 1)
    netmgr_init(NETCONN_WIFI);
    /* Auto-reconnect saved Wi-Fi from KV if configured */
    uint8_t *sv_ssid = NULL, *sv_pswd = NULL;
    size_t slen = 0, plen = 0;
    if (tal_kv_get("tb_wifi_ssid", &sv_ssid, &slen) == OPRT_OK && sv_ssid && slen > 0) {
        netconn_wifi_info_t wi;
        memset(&wi, 0, sizeof(wi));
        if (slen >= sizeof(wi.ssid)) slen = sizeof(wi.ssid) - 1;
        memcpy(wi.ssid, sv_ssid, slen);
        tal_kv_free(sv_ssid);
        if (tal_kv_get("tb_wifi_pswd", &sv_pswd, &plen) == OPRT_OK && sv_pswd) {
            if (plen >= sizeof(wi.pswd)) plen = sizeof(wi.pswd) - 1;
            memcpy(wi.pswd, sv_pswd, plen);
            tal_kv_free(sv_pswd);
        }
        netmgr_conn_set(NETCONN_WIFI, NETCONN_CMD_SSID_PSWD, &wi);
        PR_NOTICE("[TappBox] Auto-connecting saved Wi-Fi: %s", wi.ssid);
    }
#endif
    lv_vendor_init(DISPLAY_NAME);
    /* Restore saved screen brightness */
    {
        uint8_t *bv = NULL; size_t bl = 0;
        uint8_t bright = 85;
        if (tal_kv_get("tb_sys_bright", &bv, &bl) == OPRT_OK && bv && bl >= 1) {
            bright = bv[0];
            tal_kv_free(bv);
        }
        tapp_display_set_brightness(bright);
    }
    tapp_audio_init();
    tapp_imu_init();
    tapp_sdcard_init();
    tapp_power_init();
    tapp_ai_boot();

    lv_vendor_disp_lock();
    {
        uint8_t *rv = NULL; size_t rl = 0;
        uint8_t rot = 1; /* Default 90 deg: USB-C at top */
        if (tal_kv_get("tb_sys_rot", &rv, &rl) == OPRT_OK && rv && rl >= 1) {
            rot = rv[0] & 3u;
            tal_kv_free(rv);
        }
        tapp_display_set_rotation(rot);
    }
    tapp_font_apply_default();
    if (tapp_runtime_init()) {
        tapp_launcher_init();
    }
    lv_vendor_disp_unlock();

#if defined(BUTTON_NAME)
    init_home_button();
#endif

    /* Single FreeRTOS task runs LVGL + WAMR + LodePNG (64 KB stack in PSRAM).
     * Use THREAD_PRIO_4 (low priority) so UI animations NEVER preempt MP3 audio playback or AI VAD/Opus! */
    lv_vendor_start(THREAD_PRIO_4, 1024 * 64);
}

#if OPERATING_SYSTEM == SYSTEM_LINUX
void main(int argc, char *argv[])
{
    (void)argc; (void)argv;
    user_main();
    while (1) { tal_system_sleep(500); }
}
#else
static THREAD_HANDLE ty_app_thread = NULL;

static void tuya_app_thread(void *arg)
{
    (void)arg;
    user_main();
    tal_thread_delete(ty_app_thread);
    ty_app_thread = NULL;
}

void tuya_app_main(void)
{
    THREAD_CFG_T thrd_param;
    memset(&thrd_param, 0, sizeof(thrd_param));
    thrd_param.stackDepth = 1024 * 6;
    thrd_param.priority   = THREAD_PRIO_1;
    thrd_param.thrdname   = "tappbox_main";
    tal_thread_create_and_start(&ty_app_thread, NULL, NULL, tuya_app_thread, NULL, &thrd_param);
}
#endif
