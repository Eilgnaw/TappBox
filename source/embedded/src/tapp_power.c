#include "tapp_embedded.h"
#include "tal_api.h"
#include "tal_kv.h"
#include "tal_mutex.h"
#include "tal_sleep.h"
#include "tal_thread.h"
#if defined(ENABLE_WIFI) && (ENABLE_WIFI == 1)
#include "tal_wifi.h"
#endif
#include "tkl_adc.h"
#include "tkl_gpio.h"
#include "tdd_display_qspi.h"
#include "tdd_disp_co5300.h"
#include "lv_vendor.h"
#include "lv_port_disp.h"

#include <string.h>

/* Waveshare T5AI Touch AMOLED 1.75" onboard power management pins */
#define PWR_EN_PIN            TUYA_GPIO_NUM_19  /* Active HIGH power latch */
#define PWR_BTN_PIN           TUYA_GPIO_NUM_18  /* Active LOW power button */
#define BAT_ADC_PIN           TUYA_GPIO_NUM_13  /* ADC0 CH15 */
#define BAT_ADC_PORT          TUYA_ADC_NUM_0
#define BAT_ADC_CH            15u
#define BAT_CHG_PIN           TUYA_GPIO_NUM_30  /* Active LOW open-drain charge status */

/* CO5300 AMOLED sleep/display commands */
#define CO5300_CMD_SLPIN      0x10
#define CO5300_CMD_SLPOUT     0x11
#define CO5300_CMD_DISPOFF    0x28
#define CO5300_CMD_DISPON     0x29

/* Battery thresholds */
#define BAT_LOW_PCT           15u
#define BAT_CRIT_MV           3350
#define BAT_CRIT_MIN_VALID_MV 2500
#define BAT_CRIT_CONFIRM_CNT  5u
#define BAT_BRIGHT_CAP_PCT    65u

/* Power button short-press window (long-press >= 3000ms is handled by board_com_api.c) */
#define PWR_BTN_SHORT_MIN_MS  40u
#define PWR_BTN_SHORT_MAX_MS  1800u

/* 1S Li-Po open-circuit discharge lookup table (mV -> %) */
typedef struct {
    int32_t mv;
    uint8_t pct;
} bat_lut_pt_t;

static const bat_lut_pt_t k_bat_lut[] = {
    { 4200, 100 },
    { 4120,  95 },
    { 4060,  90 },
    { 3980,  80 },
    { 3920,  70 },
    { 3860,  60 },
    { 3810,  50 },
    { 3770,  40 },
    { 3730,  30 },
    { 3680,  20 },
    { 3600,  10 },
    { 3480,   5 },
    { 3300,   0 },
};

static MUTEX_HANDLE       g_pwr_mtx = NULL;
static THREAD_HANDLE      g_pwr_thrd = NULL;
static tapp_power_info_t  g_info;
static bool               g_inited = false;
static bool               g_screen_off = false;
static bool               g_save_mode = true;        /* KV: tb_pwr_save */
static uint32_t           g_screen_off_sec = 30;     /* KV: tb_pwr_scroff (0=never) */
static bool               g_kws_in_sleep = true;     /* KV: tb_pwr_kwsslp (default ON for voice wake) */
static uint32_t           g_div_scale_milli = 0;     /* Auto-detected 2000 (2:1) or 3000 (3:1) */
static int32_t            g_filtered_mv = 0;
static bool               g_was_charging = false;
static uint32_t           g_crit_cnt = 0;
static bool               g_lp_wifi_active = false;
static uint32_t           g_lp_dtim_cur = 0;
static bool               g_last_on_battery = false;

static DISP_QSPI_BASE_CFG_T g_co5300_qspi_cfg = {
    .port      = TUYA_QSPI_NUM_0,
    .cmd_ramwr = CO5300_WRITE_REG,
};

static uint8_t mv_to_percent(int32_t mv)
{
    const size_t n = sizeof(k_bat_lut) / sizeof(k_bat_lut[0]);
    if (mv >= k_bat_lut[0].mv) return 100;
    if (mv <= k_bat_lut[n - 1].mv) return 0;

    for (size_t i = 0; i + 1 < n; i++) {
        if (mv <= k_bat_lut[i].mv && mv >= k_bat_lut[i + 1].mv) {
            int32_t span_mv = k_bat_lut[i].mv - k_bat_lut[i + 1].mv;
            int32_t span_p  = (int32_t)k_bat_lut[i].pct - (int32_t)k_bat_lut[i + 1].pct;
            if (span_mv <= 0) return k_bat_lut[i].pct;
            int32_t pct = (int32_t)k_bat_lut[i + 1].pct +
                          ((mv - k_bat_lut[i + 1].mv) * span_p) / span_mv;
            if (pct < 0) pct = 0;
            if (pct > 100) pct = 100;
            return (uint8_t)pct;
        }
    }
    return 0;
}

static bool sample_battery_adc_mv(int32_t *out_adc_mv)
{
    int32_t sum = 0;
    int32_t mn = 0x7fffffff;
    int32_t mx = -1;
    int valid = 0;

    for (int i = 0; i < 4; i++) {
        int32_t v = 0;
        if (tkl_adc_read_voltage(BAT_ADC_PORT, &v, 1) == OPRT_OK && v >= 0) {
            valid++;
            sum += v;
            if (v < mn) mn = v;
            if (v > mx) mx = v;
        } else {
            /* Abort immediately on ADC error so we never block/spam AP-CP IPC */
            return false;
        }
        tal_system_sleep(2);
    }
    if (valid < 3) return false;

    /* Trimmed mean: discard highest and lowest sample */
    int32_t avg = (sum - mn - mx) / (valid - 2);
    *out_adc_mv = avg;
    return true;
}

static void apply_low_power_policy(void)
{
    bool on_bat = false;
    bool scr_off = false;
    bool save_en = false;

    if (g_pwr_mtx) tal_mutex_lock(g_pwr_mtx);
    on_bat  = g_info.on_battery;
    scr_off = g_screen_off;
    save_en = g_save_mode;
    if (g_pwr_mtx) tal_mutex_unlock(g_pwr_mtx);

    /* Never throttle CPU/Wi-Fi while AI voice conversation / TTS is actively running */
    bool ai_busy = tapp_ai_is_busy();
    bool want_lp = !ai_busy && (scr_off || (save_en && on_bat));
    uint32_t want_dtim = scr_off ? 5u : 2u;

    if (want_lp) {
        tal_cpu_set_lp_mode(TRUE);
#if defined(ENABLE_WIFI) && (ENABLE_WIFI == 1)
        if (!g_lp_wifi_active || g_lp_dtim_cur != want_dtim) {
            tal_wifi_set_lps_dtim(want_dtim);
            if (!g_lp_wifi_active) {
                tal_wifi_lp_enable();
                g_lp_wifi_active = true;
            }
            g_lp_dtim_cur = want_dtim;
            PR_NOTICE("[TappPower] Low-power active (scr_off=%d, on_bat=%d, dtim=%u)",
                      scr_off ? 1 : 0, on_bat ? 1 : 0, (unsigned)want_dtim);
        }
#endif
    } else {
        tal_cpu_set_lp_mode(FALSE);
#if defined(ENABLE_WIFI) && (ENABLE_WIFI == 1)
        if (g_lp_wifi_active) {
            tal_wifi_lp_disable();
            g_lp_wifi_active = false;
            g_lp_dtim_cur = 0;
            PR_NOTICE("[TappPower] Full-performance mode restored (USB powered)");
        }
#endif
    }
}

uint8_t tapp_power_effective_brightness(uint8_t user_pct)
{
    if (user_pct < 10) user_pct = 10;
    if (user_pct > 100) user_pct = 100;

    bool cap = false;
    if (g_pwr_mtx) tal_mutex_lock(g_pwr_mtx);
    cap = (g_save_mode && g_info.on_battery);
    if (g_pwr_mtx) tal_mutex_unlock(g_pwr_mtx);

    if (cap && user_pct > BAT_BRIGHT_CAP_PCT) {
        return BAT_BRIGHT_CAP_PCT;
    }
    return user_pct;
}

static void lv_sync_brightness_cb(void *ud)
{
    (void)ud;
    if (g_screen_off) return;
    uint8_t eff = tapp_power_effective_brightness(tapp_display_get_brightness());
    disp_set_backlight(NULL, eff);
}

static void lv_enter_screen_off_cb(void *ud)
{
    (void)ud;
    if (g_screen_off) return;
    g_screen_off = true;

    PR_NOTICE("[TappPower] Entering screen-off sleep");

    /* 1. Pause high-frequency LVGL timers & IMU before turning off display */
    tapp_pet_set_sleep(true);
    tapp_imu_set_sleep(true);

    /* 2. Suspend AI KWS/VAD if user disabled KWS during sleep */
    if (!g_kws_in_sleep) {
        tapp_ai_set_power_sleep(true);
    }

    /* 3. Stop LVGL QSPI flushes and send CO5300 Display OFF + Sleep IN */
    disp_disable_update(NULL);
    tdd_disp_qspi_send_cmd(&g_co5300_qspi_cfg, CO5300_CMD_DISPOFF, NULL, 0);
    tal_system_sleep(20);
    tdd_disp_qspi_send_cmd(&g_co5300_qspi_cfg, CO5300_CMD_SLPIN, NULL, 0);

    /* 4. Apply deeper CPU + Wi-Fi low-power mode */
    apply_low_power_policy();
}

static void lv_exit_screen_off_cb(void *ud)
{
    (void)ud;
    if (!g_screen_off) return;
    g_screen_off = false;

    PR_NOTICE("[TappPower] Waking up display");

    /* 1. Adjust CPU/Wi-Fi low-power back to active level */
    apply_low_power_policy();

    /* 2. Wake CO5300 AMOLED panel: Sleep OUT -> 120ms -> Display ON */
    tdd_disp_qspi_send_cmd(&g_co5300_qspi_cfg, CO5300_CMD_SLPOUT, NULL, 0);
    tal_system_sleep(120);
    tdd_disp_qspi_send_cmd(&g_co5300_qspi_cfg, CO5300_CMD_DISPON, NULL, 0);

    uint8_t eff = tapp_power_effective_brightness(tapp_display_get_brightness());
    disp_set_backlight(NULL, eff);
    disp_enable_update(NULL);

    /* 3. Wake IMU, resume pet timers and AI KWS */
    tapp_imu_set_sleep(false);
    tapp_pet_set_sleep(false);
    tapp_ai_set_power_sleep(false);

    /* 4. Reset inactivity timer and force clean screen redraw */
    lv_display_trigger_activity(NULL);
    lv_obj_t *scr = lv_screen_active();
    if (scr) {
        lv_obj_invalidate(scr);
    }
}

static void lv_low_bat_shutdown_cb(void *ud)
{
    (void)ud;
    if (g_screen_off) {
        lv_exit_screen_off_cb(NULL);
    }
    tapp_launcher_show("电量极低，即将自动关机");
}

void tapp_power_shutdown(void)
{
    PR_WARN("[TappPower] Cutting power latch (GPIO19 -> LOW)");
    tal_system_sleep(100);
    tkl_gpio_write(PWR_EN_PIN, TUYA_GPIO_LEVEL_LOW);
}

static void update_battery_reading(bool log_now)
{
    int32_t adc_mv = 0;
    bool got_adc = sample_battery_adc_mv(&adc_mv);

    TUYA_GPIO_LEVEL_E chg_lv = TUYA_GPIO_LEVEL_HIGH;
    tkl_gpio_read(BAT_CHG_PIN, &chg_lv);
    bool chg_pin_active = (chg_lv == TUYA_GPIO_LEVEL_LOW);

    if (got_adc && adc_mv > 200) {
        /* Auto-detect onboard divider ratio once:
         * 1S Li-Po (3.0V..4.35V):
         *   3:1 divider (200k/100k) -> 1000..1450 mV
         *   2:1 divider (100k/100k) -> 1500..2175 mV
         * The two ranges do not overlap. */
        if (g_div_scale_milli == 0) {
            g_div_scale_milli = (adc_mv >= 1480) ? 2000u : 3000u;
            PR_NOTICE("[TappPower] Battery ADC auto-scale=%u.%ux (raw=%d mV)",
                      (unsigned)(g_div_scale_milli / 1000u),
                      (unsigned)((g_div_scale_milli % 1000u) / 100u),
                      (int)adc_mv);
        }

        int32_t raw_bat_mv = (int32_t)(((int64_t)adc_mv * (int64_t)g_div_scale_milli) / 1000);
        if (g_filtered_mv <= 0) {
            g_filtered_mv = raw_bat_mv;
        } else {
            g_filtered_mv = (g_filtered_mv * 3 + raw_bat_mv) / 4;
        }
    }

    tapp_chg_state_t chg_st = TAPP_CHG_NONE;
    if (chg_pin_active) {
        chg_st = TAPP_CHG_CHARGING;
        g_was_charging = true;
    } else if (g_was_charging && g_filtered_mv >= 4120) {
        chg_st = TAPP_CHG_FULL;
    } else {
        if (g_filtered_mv < 4080) {
            g_was_charging = false;
        }
        chg_st = TAPP_CHG_NONE;
    }

    bool on_bat = (chg_st == TAPP_CHG_NONE);
    uint8_t pct = (g_filtered_mv > 0) ? mv_to_percent(g_filtered_mv) : 100;
    if (chg_st == TAPP_CHG_FULL) pct = 100;
    bool low_bat = (on_bat && g_filtered_mv >= BAT_CRIT_MIN_VALID_MV && pct <= BAT_LOW_PCT);

    bool power_source_changed = false;
    if (g_pwr_mtx) tal_mutex_lock(g_pwr_mtx);
    bool had_valid = g_info.valid;
    g_info.adc_mv      = adc_mv;
    g_info.bat_mv      = g_filtered_mv;
    g_info.percent     = pct;
    g_info.chg_state   = chg_st;
    g_info.on_battery  = on_bat;
    g_info.low_battery = low_bat;
    if (got_adc) g_info.valid = true;
    if (!had_valid || on_bat != g_last_on_battery) {
        g_last_on_battery = on_bat;
        power_source_changed = true;
    }
    if (g_pwr_mtx) tal_mutex_unlock(g_pwr_mtx);

    if (log_now || power_source_changed) {
        PR_NOTICE("[TappPower] adc=%d mV bat=%d mV (%u%%) chg=%d on_bat=%d",
                  (int)adc_mv, (int)g_filtered_mv, (unsigned)pct,
                  (int)chg_st, on_bat ? 1 : 0);
    }

    if (power_source_changed) {
        apply_low_power_policy();
        lv_vendor_disp_lock();
        lv_async_call(lv_sync_brightness_cb, NULL);
        lv_vendor_disp_unlock();
    }

    /* Critical low-battery auto-shutdown protection */
    if (on_bat && g_filtered_mv >= BAT_CRIT_MIN_VALID_MV && g_filtered_mv <= BAT_CRIT_MV) {
        g_crit_cnt++;
        if (g_crit_cnt >= BAT_CRIT_CONFIRM_CNT) {
            PR_WARN("[TappPower] Critical battery (%d mV), shutting down to protect cell",
                    (int)g_filtered_mv);
            lv_vendor_disp_lock();
            lv_async_call(lv_low_bat_shutdown_cb, NULL);
            lv_vendor_disp_unlock();
            tal_system_sleep(2000);
            tapp_power_shutdown();
        }
    } else {
        g_crit_cnt = 0;
    }
}

static void lv_shutdown_ui_cb(void *ud)
{
    bool show = (ud != NULL);
    if (show && g_screen_off) {
        lv_exit_screen_off_cb(NULL);
    }
    tapp_launcher_show_shutdown_ui(show);
}

static void power_monitor_thread(void *arg)
{
    (void)arg;
    bool btn_down = false;
    bool shut_ui_shown = false;
    uint32_t btn_down_ms = 0;
    uint32_t last_adc_ms = 0;
    uint32_t log_div = 0;

    /* Initial immediate sample */
    update_battery_reading(true);
    last_adc_ms = (uint32_t)tal_system_get_millisecond();

    while (1) {
        uint32_t now = (uint32_t)tal_system_get_millisecond();

        /* 1. Power button (GPIO18, active LOW):
         *    - Short press (40..1800ms) -> toggle screen ON/OFF
         *    - Hold >= 1800ms -> show "正在关机" countdown UI until board_com_api.c cuts power at 3000ms */
        TUYA_GPIO_LEVEL_E lv = TUYA_GPIO_LEVEL_HIGH;
        if (tkl_gpio_read(PWR_BTN_PIN, &lv) == OPRT_OK) {
            if (lv == TUYA_GPIO_LEVEL_LOW) {
                if (!btn_down) {
                    btn_down = true;
                    shut_ui_shown = false;
                    btn_down_ms = now;
                } else if (!shut_ui_shown && (now - btn_down_ms) >= PWR_BTN_SHORT_MAX_MS) {
                    shut_ui_shown = true;
                    lv_vendor_disp_lock();
                    lv_async_call(lv_shutdown_ui_cb, (void *)(uintptr_t)1);
                    lv_vendor_disp_unlock();
                }
            } else if (btn_down) {
                uint32_t held = now - btn_down_ms;
                btn_down = false;
                if (shut_ui_shown) {
                    shut_ui_shown = false;
                    lv_vendor_disp_lock();
                    lv_async_call(lv_shutdown_ui_cb, NULL);
                    lv_vendor_disp_unlock();
                } else if (held >= PWR_BTN_SHORT_MIN_MS && held < PWR_BTN_SHORT_MAX_MS) {
                    if (g_screen_off) {
                        tapp_power_wake();
                    } else {
                        tapp_power_screen_off();
                    }
                }
            }
        }

        /* 2. Sync LP policy immediately when AI conversation starts/ends */
        {
            static bool last_ai_busy = false;
            bool cur_ai_busy = tapp_ai_is_busy();
            if (cur_ai_busy != last_ai_busy) {
                last_ai_busy = cur_ai_busy;
                apply_low_power_policy();
            }
        }

        /* 3. Periodic battery ADC + charging pin check (skip while AI is actively conversing/playing) */
        static uint32_t adc_fail_backoff_ms = 0;
        uint32_t interval_ms = g_screen_off ? 10000u : 5000u;
        if (adc_fail_backoff_ms > interval_ms) interval_ms = adc_fail_backoff_ms;
        if (!tapp_ai_is_busy() && (now - last_adc_ms) >= interval_ms) {
            last_adc_ms = now;
            log_div++;
            bool prev_valid = g_info.valid;
            update_battery_reading((log_div % 12u) == 0u);
            if (!g_info.valid && !prev_valid) {
                adc_fail_backoff_ms = 30000u; /* Back off to 30s if ADC read fails */
            } else {
                adc_fail_backoff_ms = 0;
            }
        }

        tal_system_sleep(g_screen_off ? 80 : 40);
    }
}

void tapp_power_init(void)
{
    if (g_inited) return;
    g_inited = true;

    memset(&g_info, 0, sizeof(g_info));
    g_info.percent = 100;
    g_info.on_battery = false;

    tal_mutex_create_init(&g_pwr_mtx);

    /* Load saved power settings from KV */
    uint8_t *v = NULL;
    size_t vl = 0;
    if (tal_kv_get("tb_pwr_save", &v, &vl) == OPRT_OK && v && vl >= 1) {
        g_save_mode = (v[0] != 0);
        tal_kv_free(v);
    }
    if (tal_kv_get("tb_pwr_scroff", &v, &vl) == OPRT_OK && v && vl == sizeof(uint32_t)) {
        memcpy(&g_screen_off_sec, v, sizeof(uint32_t));
        tal_kv_free(v);
    }
    if (tal_kv_get("tb_pwr_kwsslp", &v, &vl) == OPRT_OK && v && vl >= 1) {
        g_kws_in_sleep = (v[0] != 0);
        tal_kv_free(v);
    }

    /* Init BAT_CHG (GPIO30) as input with pull-up */
    TUYA_GPIO_BASE_CFG_T chg_cfg;
    memset(&chg_cfg, 0, sizeof(chg_cfg));
    chg_cfg.direct = TUYA_GPIO_INPUT;
    chg_cfg.mode   = TUYA_GPIO_PULLUP;
    if (tkl_gpio_init(BAT_CHG_PIN, &chg_cfg) != OPRT_OK) {
        PR_WARN("[TappPower] Failed to init BAT_CHG GPIO%d", (int)BAT_CHG_PIN);
    }

    /* Init BAT_ADC (GPIO13 -> ADC0 CH15) */
    TUYA_ADC_BASE_CFG_T adc_cfg;
    memset(&adc_cfg, 0, sizeof(adc_cfg));
    adc_cfg.ch_list.data = (1u << BAT_ADC_CH);
    adc_cfg.ch_nums      = 1;
    adc_cfg.width        = 12;
    adc_cfg.mode         = TUYA_ADC_SINGLE;
    adc_cfg.type         = TUYA_ADC_INNER_SAMPLE_VOL;
    adc_cfg.conv_cnt     = 1;
    if (tkl_adc_init(BAT_ADC_PORT, &adc_cfg) != OPRT_OK) {
        PR_WARN("[TappPower] Failed to init BAT_ADC (ADC0 CH%u)", (unsigned)BAT_ADC_CH);
    }

    THREAD_CFG_T thrd = {0};
    thrd.stackDepth = 3072;
    thrd.priority   = THREAD_PRIO_3;
    thrd.thrdname   = "tapp_power";
    tal_thread_create_and_start(&g_pwr_thrd, NULL, NULL, power_monitor_thread, NULL, &thrd);

    PR_NOTICE("[TappPower] Initialized (save=%d, scroff=%us, kws_sleep=%d)",
              g_save_mode ? 1 : 0, (unsigned)g_screen_off_sec, g_kws_in_sleep ? 1 : 0);
}

void tapp_power_get_info(tapp_power_info_t *out)
{
    if (!out) return;
    if (g_pwr_mtx) tal_mutex_lock(g_pwr_mtx);
    *out = g_info;
    if (g_pwr_mtx) tal_mutex_unlock(g_pwr_mtx);
}

bool tapp_power_is_screen_off(void)
{
    return g_screen_off;
}

void tapp_power_screen_off(void)
{
    if (g_screen_off) return;
    lv_vendor_disp_lock();
    lv_async_call(lv_enter_screen_off_cb, NULL);
    lv_vendor_disp_unlock();
}

void tapp_power_wake(void)
{
    if (!g_screen_off) return;
    lv_vendor_disp_lock();
    lv_async_call(lv_exit_screen_off_cb, NULL);
    lv_vendor_disp_unlock();
}

/* Called every 1s on LVGL thread from launcher clock_cb */
void tapp_power_tick_lv(void)
{
    if (g_screen_off) return;
    if (g_screen_off_sec == 0) return;

    /* Don't auto-sleep while AI is actively listening or speaking */
    if (tapp_ai_is_busy()) {
        lv_display_trigger_activity(NULL);
        return;
    }

    /* When USB powered and power-save mode is ON, use 2x timeout; on battery use exact timeout */
    uint32_t eff_sec = g_screen_off_sec;
    bool on_bat = false;
    if (g_pwr_mtx) tal_mutex_lock(g_pwr_mtx);
    on_bat = g_info.on_battery;
    if (g_pwr_mtx) tal_mutex_unlock(g_pwr_mtx);

    if (!on_bat && eff_sec < 60u) {
        eff_sec = eff_sec * 2u;
    }

    if (lv_display_get_inactive_time(NULL) >= eff_sec * 1000u) {
        lv_enter_screen_off_cb(NULL);
    }
}

void tapp_power_set_save_mode(bool enable)
{
    g_save_mode = enable;
    uint8_t v = enable ? 1u : 0u;
    tal_kv_set("tb_pwr_save", &v, 1);
    apply_low_power_policy();
    lv_sync_brightness_cb(NULL);
}

bool tapp_power_get_save_mode(void)
{
    return g_save_mode;
}

void tapp_power_set_screen_off_sec(uint32_t sec)
{
    g_screen_off_sec = sec;
    tal_kv_set("tb_pwr_scroff", (const uint8_t *)&sec, sizeof(sec));
}

uint32_t tapp_power_get_screen_off_sec(void)
{
    return g_screen_off_sec;
}

void tapp_power_set_kws_in_sleep(bool enable)
{
    g_kws_in_sleep = enable;
    uint8_t v = enable ? 1u : 0u;
    tal_kv_set("tb_pwr_kwsslp", &v, 1);
}

bool tapp_power_get_kws_in_sleep(void)
{
    return g_kws_in_sleep;
}
