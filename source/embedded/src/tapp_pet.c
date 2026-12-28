#include "tapp_embedded.h"
#include "tapp_font.h"
#include "tal_api.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WATCH_SIZE       466
#define WATCH_CENTER     233

#define EYE_L_CX         156
#define EYE_R_CX         310
#define EYE_CY           210
#define MOUTH_CX         233
#define MOUTH_CY         302

/* AI states matching tapp_ai.c */
#define PET_AI_IDLE      0
#define PET_AI_LISTENING 1
#define PET_AI_THINKING  2
#define PET_AI_SPEAKING  3

/* Proactive companion timing safeguards */
#define PROACT_AUTO_COOLDOWN_MS   (15u * 60u * 1000u)  /* 15 min between automatic speeches */
#define PROACT_INTERACT_CD_MS     (90u * 1000u)        /* 90 s between tap/knock speeches */
#define PROACT_SEDENTARY_SEC      (50u * 60u)          /* 50 min desk idle reminder */
#define PROACT_BOOT_DELAY_MS      4500u                /* wait 4.5s after agent ready */

typedef enum {
    PET_EXPR_IDLE = 0,
    PET_EXPR_HAPPY,
    PET_EXPR_LISTENING,
    PET_EXPR_THINKING,
    PET_EXPR_SPEAKING,
    PET_EXPR_SURPRISED,
    PET_EXPR_SHY,
    PET_EXPR_LOVE,
    PET_EXPR_SAD,
    PET_EXPR_ANGRY,
    PET_EXPR_SLEEPY,
    PET_EXPR_WINK,
} pet_expr_t;

typedef struct {
    lv_obj_t *bg;
    lv_obj_t *glint1;
    lv_obj_t *glint2;
    lv_obj_t *lid_top;
    lv_obj_t *lid_bot;
    lv_obj_t *arc;
    lv_obj_t *brow;
    /* Dirty-check cache to avoid redundant LVGL invalidations */
    int32_t   cx, cy, w, h, rad;
    int32_t   g1x, g1y;
    int32_t   lt_pct, lb_pct;
    int32_t   brow_dy;
    uint32_t  col;
    bool      arc_mode;
    bool      glint_vis;
    bool      show_brow;
    bool      inited;
} pet_eye_t;

static lv_obj_t   *g_pet_root = NULL;
static lv_obj_t   *g_top_wifi = NULL;
static lv_obj_t   *g_top_time = NULL;
static lv_obj_t   *g_top_ai_dot = NULL;
static pet_eye_t   g_eye_l;
static pet_eye_t   g_eye_r;
static lv_obj_t   *g_blush_l = NULL;
static lv_obj_t   *g_blush_r = NULL;
static lv_obj_t   *g_mouth_arc = NULL;
static lv_obj_t   *g_mouth_pill = NULL;
static lv_obj_t   *g_deco_lbl = NULL;
static lv_obj_t   *g_think_dots[3] = { NULL, NULL, NULL };

static lv_timer_t *g_anim_tmr = NULL;
static lv_timer_t *g_sched_tmr = NULL;
static lv_timer_t *g_imu_tmr = NULL;

/* Visual animation state */
static bool       g_visible = false;
static int32_t    g_ai_state = PET_AI_IDLE;
static pet_expr_t g_cloud_expr = PET_EXPR_IDLE;
static pet_expr_t g_temp_expr = PET_EXPR_IDLE;
static uint32_t   g_temp_expr_until_ms = 0;
static pet_expr_t g_active_expr = PET_EXPR_IDLE;

static uint32_t   g_frame_tick = 0;
static int32_t    g_last_mouth_mode = -1; /* 0=arc, 1=pill */
static int32_t    g_last_mw = -1, g_last_mh = -1, g_last_my = -999;
static int32_t    g_last_ma1 = -1, g_last_ma2 = -1;
static uint32_t   g_last_mcol = 0;
static int32_t    g_last_blush_opa = -1;
static int32_t    g_last_deco_mode = -1; /* 0=none, 1=zzz, 2=bang */

static float      g_gaze_x = 0.0f;
static float      g_gaze_y = 0.0f;
static float      g_gaze_tx = 0.0f;
static float      g_gaze_ty = 0.0f;
static uint32_t   g_next_gaze_ms = 0;
static uint32_t   g_next_blink_ms = 0;
static int8_t     g_blink_step = -1;   /* -1=idle, 0..9=smooth squash blink LUT */
static bool       g_double_blink = false;

/* Proactive companion state */
static bool       g_boot_greeted = false;
static uint32_t   g_agent_ready_since_ms = 0;
static uint32_t   g_last_auto_speak_ms = 0;
static uint32_t   g_last_interact_speak_ms = 0;
static uint32_t   g_sedentary_sec = 0;
static int        g_slot_day_key = -1;
static uint8_t    g_slot_fired_mask = 0;
static uint8_t    g_tap_combo = 0;
static uint32_t   g_last_tap_ms = 0;

/* IMU desk-knock detection state */
static bool       g_imu_has_base = false;
static int32_t    g_imu_prev_ax = 0;
static int32_t    g_imu_prev_ay = 0;
static int32_t    g_imu_prev_az = 0;
static uint32_t   g_last_knock_ms = 0;

/* Simple fast PRNG */
static uint32_t g_rng = 0x5A17C321u;
static uint32_t pet_rand(void)
{
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 17;
    g_rng ^= g_rng << 5;
    return g_rng;
}

static bool is_night_quiet_hours(void)
{
    if (!tapp_time_is_synced()) return false;
    uint32_t hr = 12, min = 0, sec = 0;
    tapp_time_get_hms(&hr, &min, &sec);
    uint32_t hm = hr * 60u + min;
    return (hm >= 23u * 60u || hm < 7u * 60u + 30u);
}

static void show_caption(const char *txt, uint32_t duration_ms)
{
    (void)txt;
    (void)duration_ms;
}

static void trigger_temp_expr(pet_expr_t expr, uint32_t duration_ms)
{
    g_temp_expr = expr;
    g_temp_expr_until_ms = (uint32_t)tal_system_get_millisecond() + duration_ms;
}

static pet_expr_t parse_cloud_emotion(const char *emo)
{
    if (!emo || !emo[0]) return PET_EXPR_IDLE;
    if (strstr(emo, "happy") || strstr(emo, "joy") || strstr(emo, "laugh") ||
        strstr(emo, "excited") || strstr(emo, "smile") || strstr(emo, "开心") || strstr(emo, "高兴")) {
        return PET_EXPR_HAPPY;
    }
    if (strstr(emo, "love") || strstr(emo, "kiss") || strstr(emo, "like") ||
        strstr(emo, "heart") || strstr(emo, "爱") || strstr(emo, "喜欢")) {
        return PET_EXPR_LOVE;
    }
    if (strstr(emo, "shy") || strstr(emo, "embarrass") || strstr(emo, "blush") || strstr(emo, "害羞")) {
        return PET_EXPR_SHY;
    }
    if (strstr(emo, "surpris") || strstr(emo, "shock") || strstr(emo, "wow") ||
        strstr(emo, "amaze") || strstr(emo, "惊讶") || strstr(emo, "震惊")) {
        return PET_EXPR_SURPRISED;
    }
    if (strstr(emo, "sad") || strstr(emo, "cry") || strstr(emo, "sorry") ||
        strstr(emo, "lonely") || strstr(emo, "伤心") || strstr(emo, "难过")) {
        return PET_EXPR_SAD;
    }
    if (strstr(emo, "angry") || strstr(emo, "mad") || strstr(emo, "annoy") ||
        strstr(emo, "生气") || strstr(emo, "愤怒")) {
        return PET_EXPR_ANGRY;
    }
    if (strstr(emo, "sleep") || strstr(emo, "tired") || strstr(emo, "yawn") ||
        strstr(emo, "困") || strstr(emo, "睡")) {
        return PET_EXPR_SLEEPY;
    }
    if (strstr(emo, "wink") || strstr(emo, "playful") || strstr(emo, "cool") ||
        strstr(emo, "调皮") || strstr(emo, "眨眼")) {
        return PET_EXPR_WINK;
    }
    if (strstr(emo, "think") || strstr(emo, "confus") || strstr(emo, "curious") ||
        strstr(emo, "思考") || strstr(emo, "疑惑")) {
        return PET_EXPR_THINKING;
    }
    return PET_EXPR_IDLE;
}

static uint32_t expr_primary_color(pet_expr_t e)
{
    switch (e) {
    case PET_EXPR_HAPPY:     return 0x38BDF8;
    case PET_EXPR_LISTENING: return 0x34D399;
    case PET_EXPR_THINKING:  return 0xFBBF24;
    case PET_EXPR_SPEAKING:  return (g_cloud_expr != PET_EXPR_IDLE) ? expr_primary_color(g_cloud_expr) : 0x38BDF8;
    case PET_EXPR_SURPRISED: return 0xA78BFA;
    case PET_EXPR_SHY:       return 0xF472B6;
    case PET_EXPR_LOVE:      return 0xFB7185;
    case PET_EXPR_SAD:       return 0x60A5FA;
    case PET_EXPR_ANGRY:     return 0xF97316;
    case PET_EXPR_SLEEPY:    return 0x818CF8;
    case PET_EXPR_WINK:      return 0x22D3EE;
    case PET_EXPR_IDLE:
    default:                 return 0x38BDF8;
    }
}

static pet_expr_t resolve_current_expr(uint32_t now)
{
    if (g_ai_state == PET_AI_LISTENING) return PET_EXPR_LISTENING;
    if (g_ai_state == PET_AI_THINKING)  return PET_EXPR_THINKING;
    if (g_ai_state == PET_AI_SPEAKING)  return PET_EXPR_SPEAKING;
    if (g_temp_expr != PET_EXPR_IDLE && (int32_t)(g_temp_expr_until_ms - now) > 0) {
        return g_temp_expr;
    }
    if (g_temp_expr != PET_EXPR_IDLE) {
        g_temp_expr = PET_EXPR_IDLE;
    }
    if (is_night_quiet_hours()) return PET_EXPR_SLEEPY;
    return PET_EXPR_IDLE;
}

static void layout_single_eye(pet_eye_t *e, int32_t cx, int32_t cy,
                              int32_t w, int32_t h, int32_t rad,
                              uint32_t col, bool arc_happy,
                              int32_t top_lid_pct, int32_t bot_lid_pct,
                              bool show_brow, int32_t brow_dy, uint32_t brow_col,
                              int32_t gx, int32_t gy)
{
    if (!e->bg) return;

    int32_t ex = cx + gx;
    int32_t ey = cy + gy;
    bool first = !e->inited;

    if (first || e->arc_mode != arc_happy) {
        e->arc_mode = arc_happy;
        if (arc_happy) {
            lv_obj_add_flag(e->bg, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(e->lid_top, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(e->lid_bot, LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(e->arc, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(e->arc, LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(e->bg, LV_OBJ_FLAG_HIDDEN);
        }
        first = true;
    }

    if (arc_happy) {
        if (first || e->cx != ex || e->cy != ey) {
            lv_obj_set_pos(e->arc, ex - 44, ey - 32);
        }
        if (first || e->col != col) {
            lv_obj_set_style_arc_color(e->arc, lv_color_hex(col), LV_PART_INDICATOR);
        }
    } else {
        if (first || e->w != w || e->h != h) {
            lv_obj_set_size(e->bg, w, h);
        }
        if (first || e->cx != ex || e->cy != ey || e->w != w || e->h != h) {
            lv_obj_set_pos(e->bg, ex - w / 2, ey - h / 2);
        }
        if (first || e->rad != rad) {
            lv_obj_set_style_radius(e->bg, rad, 0);
        }
        if (first || e->col != col) {
            lv_obj_set_style_bg_color(e->bg, lv_color_hex(col), 0);
        }

        /* Specular glints: hide cleanly when eye squashes during blink */
        bool gvis = (h >= 38);
        if (first || e->glint_vis != gvis) {
            e->glint_vis = gvis;
            if (gvis) {
                lv_obj_remove_flag(e->glint1, LV_OBJ_FLAG_HIDDEN);
                lv_obj_remove_flag(e->glint2, LV_OBJ_FLAG_HIDDEN);
            } else {
                lv_obj_add_flag(e->glint1, LV_OBJ_FLAG_HIDDEN);
                lv_obj_add_flag(e->glint2, LV_OBJ_FLAG_HIDDEN);
            }
        }
        if (gvis) {
            int32_t g1x = w / 2 - 18 + (gx / 2);
            int32_t g1y = h / 2 - 26 + (gy / 2);
            if (g1x < 8) g1x = 8;
            if (g1x > w - 24) g1x = w - 24;
            if (g1y < 6) g1y = 6;
            if (g1y > h - 24) g1y = h - 24;
            if (first || e->g1x != g1x || e->g1y != g1y) {
                lv_obj_set_pos(e->glint1, g1x, g1y);
                lv_obj_set_pos(e->glint2, g1x + 18, g1y + 20);
                e->g1x = g1x;
                e->g1y = g1y;
            }
        }

        /* Top eyelid cover (only used for sleepy / angry / sad / shy, NOT blinking) */
        if (first || e->lt_pct != top_lid_pct || (top_lid_pct > 0 && (e->cx != ex || e->cy != ey || e->w != w || e->h != h))) {
            if (top_lid_pct > 0) {
                int32_t lh = (h * top_lid_pct) / 100;
                if (lh > h + 4) lh = h + 4;
                lv_obj_remove_flag(e->lid_top, LV_OBJ_FLAG_HIDDEN);
                lv_obj_set_size(e->lid_top, w + 8, lh);
                lv_obj_set_pos(e->lid_top, ex - w / 2 - 4, ey - h / 2 - 2);
            } else {
                lv_obj_add_flag(e->lid_top, LV_OBJ_FLAG_HIDDEN);
            }
        }

        /* Bottom eyelid cover */
        if (first || e->lb_pct != bot_lid_pct || (bot_lid_pct > 0 && (e->cx != ex || e->cy != ey || e->w != w || e->h != h))) {
            if (bot_lid_pct > 0) {
                int32_t lh = (h * bot_lid_pct) / 100;
                if (lh > h + 4) lh = h + 4;
                lv_obj_remove_flag(e->lid_bot, LV_OBJ_FLAG_HIDDEN);
                lv_obj_set_size(e->lid_bot, w + 8, lh);
                lv_obj_set_pos(e->lid_bot, ex - w / 2 - 4, ey + h / 2 - lh + 2);
            } else {
                lv_obj_add_flag(e->lid_bot, LV_OBJ_FLAG_HIDDEN);
            }
        }
    }

    if (e->brow) {
        if (first || e->show_brow != show_brow) {
            e->show_brow = show_brow;
            if (show_brow) lv_obj_remove_flag(e->brow, LV_OBJ_FLAG_HIDDEN);
            else lv_obj_add_flag(e->brow, LV_OBJ_FLAG_HIDDEN);
        }
        if (show_brow && (first || e->cx != ex || e->cy != ey || e->h != h || e->brow_dy != brow_dy || e->col != brow_col)) {
            lv_obj_set_pos(e->brow, ex - 34, ey - h / 2 - 18 + brow_dy);
            lv_obj_set_style_bg_color(e->brow, lv_color_hex(brow_col), 0);
        }
    }

    e->cx = ex;
    e->cy = ey;
    e->w = w;
    e->h = h;
    e->rad = rad;
    e->col = col;
    e->lt_pct = top_lid_pct;
    e->lb_pct = bot_lid_pct;
    e->brow_dy = brow_dy;
    e->inited = true;
}

/* 10-step 50Hz squash-and-stretch blink height scale (%) — silky 200ms blink */
static const uint8_t k_blink_scale_pct[10] = { 84, 56, 26, 10, 7, 10, 28, 60, 88, 100 };

static void pet_anim_cb(lv_timer_t *t)
{
    (void)t;
    if (!g_visible || !g_pet_root) return;

    /* Throttle animation rate during TTS playback (~16 FPS vs 30 FPS idle) to keep audio silky smooth */
    if (g_anim_tmr) {
        uint32_t want_period = tapp_ai_is_tts_playing() ? 60u : 33u;
        if (g_anim_tmr->period != want_period) {
            lv_timer_set_period(g_anim_tmr, want_period);
        }
    }

    uint32_t now = (uint32_t)tal_system_get_millisecond();
    g_frame_tick++;

    pet_expr_t expr = resolve_current_expr(now);
    g_active_expr = expr;

    /* Determine effective eye emotion when speaking */
    pet_expr_t eye_style = expr;
    if (expr == PET_EXPR_SPEAKING && g_cloud_expr != PET_EXPR_IDLE &&
        g_cloud_expr != PET_EXPR_LISTENING && g_cloud_expr != PET_EXPR_THINKING) {
        eye_style = g_cloud_expr;
    }

    /* 1. Natural 50Hz Squash-and-Stretch Blinking State Machine */
    bool allow_blink = (eye_style != PET_EXPR_HAPPY && eye_style != PET_EXPR_SLEEPY &&
                        eye_style != PET_EXPR_WINK);
    int32_t blink_scale = 100;
    if (allow_blink) {
        if (g_blink_step < 0) {
            if ((int32_t)(now - g_next_blink_ms) >= 0) {
                g_blink_step = 0;
            }
        }
        if (g_blink_step >= 0) {
            blink_scale = k_blink_scale_pct[g_blink_step];
            g_blink_step++;
            if (g_blink_step >= (int8_t)(sizeof(k_blink_scale_pct) / sizeof(k_blink_scale_pct[0]))) {
                g_blink_step = -1;
                if (g_double_blink) {
                    g_double_blink = false;
                    g_next_blink_ms = now + 160u;
                } else {
                    g_double_blink = ((pet_rand() % 6u) == 0u);
                    g_next_blink_ms = now + 2600u + (pet_rand() % 3000u);
                }
            }
        }
    } else {
        g_blink_step = -1;
    }

    /* 2. Smooth Gaze Target & Interpolation (snap cleanly when close so idle frames do 0 redraws) */
    if (expr == PET_EXPR_THINKING) {
        g_gaze_tx = 16.0f;
        g_gaze_ty = -14.0f;
    } else if (expr == PET_EXPR_LISTENING) {
        g_gaze_tx = 0.0f;
        g_gaze_ty = -4.0f;
    } else if (expr == PET_EXPR_SHY) {
        g_gaze_tx = -12.0f;
        g_gaze_ty = 8.0f;
    } else if (expr == PET_EXPR_SAD) {
        g_gaze_tx = 0.0f;
        g_gaze_ty = 12.0f;
    } else if (expr == PET_EXPR_SLEEPY) {
        g_gaze_tx = 0.0f;
        g_gaze_ty = 6.0f;
    } else if ((int32_t)(now - g_next_gaze_ms) >= 0) {
        int32_t r = (int32_t)(pet_rand() % 10u);
        if (r < 4) {
            g_gaze_tx = 0.0f;
            g_gaze_ty = 0.0f;
        } else {
            g_gaze_tx = (float)((int32_t)(pet_rand() % 33u) - 16);
            g_gaze_ty = (float)((int32_t)(pet_rand() % 21u) - 10);
        }
        g_next_gaze_ms = now + 2200u + (pet_rand() % 2800u);
    }
    float dx_g = g_gaze_tx - g_gaze_x;
    float dy_g = g_gaze_ty - g_gaze_y;
    if (dx_g > -0.4f && dx_g < 0.4f) g_gaze_x = g_gaze_tx;
    else g_gaze_x += dx_g * 0.22f;
    if (dy_g > -0.4f && dy_g < 0.4f) g_gaze_y = g_gaze_ty;
    else g_gaze_y += dy_g * 0.22f;

    int32_t gx = (int32_t)g_gaze_x;
    int32_t gy = (int32_t)g_gaze_y;

    /* 3. Compute Eye Geometry & Colors */
    uint32_t col = expr_primary_color(eye_style);
    int32_t ew = 78, eh = 104, erad = 36;
    int32_t lid_t = 0;
    int32_t lid_b = 0;
    bool arc_l = false, arc_r = false;
    bool show_brow = false;
    int32_t brow_dy = 0;

    switch (eye_style) {
    case PET_EXPR_HAPPY:
        arc_l = true;
        arc_r = true;
        break;
    case PET_EXPR_WINK:
        arc_l = true;
        arc_r = false;
        ew = 80; eh = 108; erad = 38;
        break;
    case PET_EXPR_LISTENING: {
        int32_t mic = tapp_audio_mic_get_level();
        int32_t boost = (mic / 16) * 2;
        ew = 84 + boost;
        eh = 112 + boost;
        erad = 40;
        show_brow = true;
        brow_dy = -6;
        break;
    }
    case PET_EXPR_THINKING:
        ew = 74; eh = 96; erad = 34;
        lid_t = 18;
        break;
    case PET_EXPR_SURPRISED:
        ew = 92; eh = 116; erad = 46;
        show_brow = true;
        brow_dy = -12;
        break;
    case PET_EXPR_SHY:
        ew = 78; eh = 92; erad = 36;
        lid_t = 24;
        lid_b = 26;
        break;
    case PET_EXPR_LOVE:
        ew = 86; eh = 106; erad = 42;
        lid_b = 20;
        break;
    case PET_EXPR_SAD:
        ew = 76; eh = 92; erad = 34;
        lid_t = 32;
        show_brow = true;
        brow_dy = 6;
        break;
    case PET_EXPR_ANGRY:
        ew = 82; eh = 88; erad = 26;
        lid_t = 36;
        show_brow = true;
        brow_dy = 10;
        break;
    case PET_EXPR_SLEEPY:
        ew = 82; eh = 84; erad = 34;
        lid_t = 68;
        lid_b = 10;
        break;
    case PET_EXPR_SPEAKING:
    case PET_EXPR_IDLE:
    default:
        break;
    }

    /* Apply smooth vertical squash-and-stretch during blink (zero lid overdraw!) */
    if (blink_scale < 100) {
        eh = (eh * blink_scale) / 100;
        if (eh < 8) eh = 8;
        ew += (100 - blink_scale) / 14; /* subtle horizontal widen on squash */
        if (erad > eh / 2) erad = eh / 2;
        lid_t = 0;
        lid_b = 0;
    }

    layout_single_eye(&g_eye_l, EYE_L_CX, EYE_CY, ew, eh, erad, col, arc_l,
                      lid_t, lid_b, show_brow, brow_dy, col, gx, gy);
    layout_single_eye(&g_eye_r, EYE_R_CX, EYE_CY, ew, eh, erad, col, arc_r,
                      lid_t, lid_b, show_brow, brow_dy, col, gx, gy);

    /* 4. Blush Cheeks (dirty-checked) */
    int32_t want_blush = 0;
    if (eye_style == PET_EXPR_SHY || eye_style == PET_EXPR_LOVE) want_blush = LV_OPA_70;
    else if (eye_style == PET_EXPR_HAPPY || eye_style == PET_EXPR_WINK) want_blush = LV_OPA_40;
    if (g_blush_l && g_blush_r && g_last_blush_opa != want_blush) {
        g_last_blush_opa = want_blush;
        if (want_blush > 0) {
            lv_obj_set_style_bg_opa(g_blush_l, (lv_opa_t)want_blush, 0);
            lv_obj_set_style_bg_opa(g_blush_r, (lv_opa_t)want_blush, 0);
            lv_obj_remove_flag(g_blush_l, LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(g_blush_r, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(g_blush_l, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(g_blush_r, LV_OBJ_FLAG_HIDDEN);
        }
    }

    /* 5. Expressive Mouth (dirty-checked) */
    if (g_mouth_arc && g_mouth_pill) {
        int32_t want_mode = 0; /* 0=arc, 1=pill */
        int32_t mw = 28, mh = 16, my = MOUTH_CY - 26;
        int32_t ma1 = 45, ma2 = 135;

        if (expr == PET_EXPR_SPEAKING) {
            want_mode = 1;
            uint32_t ph = (g_frame_tick * 2u) % 16u;
            int32_t open = (ph < 8u) ? (int32_t)ph : (int32_t)(16u - ph);
            mw = 32 + open * 3;
            mh = 12 + open * 3;
            my = MOUTH_CY - mh / 2;
        } else if (eye_style == PET_EXPR_SURPRISED) {
            want_mode = 1;
            mw = 24; mh = 28; my = MOUTH_CY - 12;
        } else if (eye_style == PET_EXPR_LISTENING) {
            want_mode = 1;
            int32_t mic = tapp_audio_mic_get_level();
            mw = 18 + (mic / 8) * 2;
            mh = 8 + (mic / 20) * 2;
            my = MOUTH_CY - mh / 2;
        } else if (eye_style == PET_EXPR_SAD || eye_style == PET_EXPR_ANGRY) {
            want_mode = 0;
            ma1 = 215; ma2 = 325; my = MOUTH_CY - 4;
        } else if (eye_style == PET_EXPR_HAPPY || eye_style == PET_EXPR_LOVE ||
                   eye_style == PET_EXPR_WINK || eye_style == PET_EXPR_SHY) {
            want_mode = 0;
            ma1 = 25; ma2 = 155; my = MOUTH_CY - 28;
        }

        if (g_last_mouth_mode != want_mode) {
            g_last_mouth_mode = want_mode;
            if (want_mode == 1) {
                lv_obj_add_flag(g_mouth_arc, LV_OBJ_FLAG_HIDDEN);
                lv_obj_remove_flag(g_mouth_pill, LV_OBJ_FLAG_HIDDEN);
            } else {
                lv_obj_add_flag(g_mouth_pill, LV_OBJ_FLAG_HIDDEN);
                lv_obj_remove_flag(g_mouth_arc, LV_OBJ_FLAG_HIDDEN);
            }
            g_last_mw = -1;
            g_last_ma1 = -1;
            g_last_mcol = 0;
        }

        if (want_mode == 1) {
            if (g_last_mw != mw || g_last_mh != mh || g_last_my != my) {
                lv_obj_set_size(g_mouth_pill, mw, mh);
                lv_obj_set_pos(g_mouth_pill, MOUTH_CX - mw / 2, my);
                lv_obj_set_style_radius(g_mouth_pill, mh / 2, 0);
                g_last_mw = mw; g_last_mh = mh; g_last_my = my;
            }
            if (g_last_mcol != col) {
                lv_obj_set_style_bg_color(g_mouth_pill, lv_color_hex(col), 0);
                g_last_mcol = col;
            }
        } else {
            if (g_last_ma1 != ma1 || g_last_ma2 != ma2) {
                lv_arc_set_angles(g_mouth_arc, (lv_value_precise_t)ma1, (lv_value_precise_t)ma2);
                g_last_ma1 = ma1; g_last_ma2 = ma2;
            }
            if (g_last_my != my) {
                lv_obj_set_pos(g_mouth_arc, MOUTH_CX - 34, my);
                g_last_my = my;
            }
            if (g_last_mcol != col) {
                lv_obj_set_style_arc_color(g_mouth_arc, lv_color_hex(col), LV_PART_INDICATOR);
                g_last_mcol = col;
            }
        }
    }

    /* 6. Decorations (Thinking Dots / Sleepy Zzz / Surprised !) */
    for (int i = 0; i < 3; i++) {
        if (!g_think_dots[i]) continue;
        if (expr == PET_EXPR_THINKING) {
            lv_obj_remove_flag(g_think_dots[i], LV_OBJ_FLAG_HIDDEN);
            if ((g_frame_tick % 2u) == 0u) {
                int32_t wave = (int32_t)(((g_frame_tick / 2u) + (uint32_t)i * 5u) % 20u);
                int32_t dy = (wave < 10) ? -wave / 2 : -(20 - wave) / 2;
                lv_obj_set_pos(g_think_dots[i], 208 + i * 22, 344 + dy);
            }
        } else if (!lv_obj_has_flag(g_think_dots[i], LV_OBJ_FLAG_HIDDEN)) {
            lv_obj_add_flag(g_think_dots[i], LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (g_deco_lbl) {
        int32_t want_deco = (eye_style == PET_EXPR_SLEEPY) ? 1 :
                            (eye_style == PET_EXPR_SURPRISED) ? 2 : 0;
        if (g_last_deco_mode != want_deco) {
            g_last_deco_mode = want_deco;
            if (want_deco == 1) {
                lv_label_set_text(g_deco_lbl, "Zzz");
                lv_obj_set_style_text_color(g_deco_lbl, lv_color_hex(0x818CF8), 0);
                lv_obj_set_pos(g_deco_lbl, 330, 118);
                lv_obj_remove_flag(g_deco_lbl, LV_OBJ_FLAG_HIDDEN);
            } else if (want_deco == 2) {
                lv_label_set_text(g_deco_lbl, "!");
                lv_obj_set_style_text_color(g_deco_lbl, lv_color_hex(0xA78BFA), 0);
                lv_obj_set_pos(g_deco_lbl, 348, 122);
                lv_obj_remove_flag(g_deco_lbl, LV_OBJ_FLAG_HIDDEN);
            } else {
                lv_obj_add_flag(g_deco_lbl, LV_OBJ_FLAG_HIDDEN);
            }
        }
    }
}

/* ---- Proactive Companion Engine ---- */
static bool can_proactive_auto_speak(uint32_t now, bool ignore_cooldown)
{
    if (!tapp_ai_get_proactive() || !tapp_ai_get_sys_assistant()) return false;
    if (!tapp_launcher_is_locked()) return false;
    if (tapp_runtime_is_running() || tapp_sys_settings_is_open() ||
        tapp_sys_store_is_open() || tapp_sys_files_is_open() || tapp_sys_gallery_is_open()) {
        return false;
    }
    if (tapp_ai_is_busy()) return false;
    if ((tapp_ai_get_ready_mask() & (1 << 3)) == 0) return false;
    if (!ignore_cooldown && g_last_auto_speak_ms != 0 &&
        (now - g_last_auto_speak_ms) < PROACT_AUTO_COOLDOWN_MS) {
        return false;
    }
    return true;
}

static void fire_proactive_prompt(const char *prompt, const char *caption, pet_expr_t expr, bool is_auto)
{
    uint32_t now = (uint32_t)tal_system_get_millisecond();
    if (tapp_ai_proactive_speak(prompt) == 0) {
        if (is_auto) g_last_auto_speak_ms = now;
        else g_last_interact_speak_ms = now;
        g_sedentary_sec = 0;
        trigger_temp_expr(expr, 5000);
        if (caption) show_caption(caption, 5000);
        PR_NOTICE("[TappPet] Proactive speak triggered (%s)", is_auto ? "auto" : "interact");
    }
}

static void pet_scheduler_cb(lv_timer_t *t)
{
    (void)t;
    uint32_t now = (uint32_t)tal_system_get_millisecond();
    bool agent_ok = ((tapp_ai_get_ready_mask() & (1 << 3)) != 0);

    if (agent_ok && g_agent_ready_since_ms == 0) {
        g_agent_ready_since_ms = now;
    }

    /* Reset sedentary timer whenever unlocked or busy */
    if (!tapp_launcher_is_locked() || tapp_ai_is_busy()) {
        g_sedentary_sec = 0;
        return;
    }

    /* 1. Boot Greeting (once after AI agent settles) */
    if (!g_boot_greeted && agent_ok && g_agent_ready_since_ms != 0 &&
        (now - g_agent_ready_since_ms) >= PROACT_BOOT_DELAY_MS) {
        g_boot_greeted = true;
        if (can_proactive_auto_speak(now, true) && !is_night_quiet_hours()) {
            char prompt[220];
            if (tapp_time_is_synced()) {
                uint32_t hr = 12, min = 0, sec = 0;
                tapp_time_get_hms(&hr, &min, &sec);
                snprintf(prompt, sizeof(prompt),
                         "系统提示：你刚在桌面上开机联网就绪，现在是%u点%02u分，请用俏皮温暖的语气主动跟桌前的主人打个招呼，只说一两句简短的话。",
                         (unsigned)hr, (unsigned)min);
            } else {
                snprintf(prompt, sizeof(prompt),
                         "系统提示：你刚在桌面上开机联网就绪，请用俏皮温暖的语气主动跟桌前的主人打个招呼，只说一两句简短的话。");
            }
            fire_proactive_prompt(prompt, "你好呀~", PET_EXPR_WINK, true);
            return;
        }
    }

    /* Night quiet hours suppress timed & sedentary reminders */
    if (is_night_quiet_hours()) {
        g_sedentary_sec = 0;
        return;
    }

    /* 2. Time-of-Day Care Slots (once per slot per day) */
    if (tapp_time_is_synced()) {
        int yr = 0, mo = 1, dy = 1, wd = 0;
        tapp_time_get_date(&yr, &mo, &dy, &wd);
        int day_key = yr * 10000 + mo * 100 + dy;
        if (day_key != g_slot_day_key) {
            g_slot_day_key = day_key;
            g_slot_fired_mask = 0;
        }

        uint32_t hr = 12, min = 0, sec = 0;
        tapp_time_get_hms(&hr, &min, &sec);
        uint32_t hm = hr * 60u + min;

        static const struct {
            uint16_t   start_hm;
            uint16_t   end_hm;
            uint8_t    bit;
            pet_expr_t expr;
            const char *prompt;
            const char *cap;
        } k_slots[] = {
            {  8 * 60,       9 * 60 + 30, 0, PET_EXPR_HAPPY,
               "系统提示：现在是早上，请用元气可爱的语气主动跟桌前的主人道一声早安，顺便鼓励一下新的一天，只说一两句话。",
               "早安呀~" },
            { 12 * 60,      13 * 60,      1, PET_EXPR_HAPPY,
               "系统提示：现在是中午午饭时间，请用关心俏皮的语气提醒桌前的主人按时吃午饭、休息一会儿，只说一两句话。",
               "该吃午饭啦~" },
            { 15 * 60 + 30, 16 * 60 + 30, 2, PET_EXPR_WINK,
               "系统提示：现在是下午茶时间，请用轻松可爱的语气提醒桌前的主人喝杯水、放松一下眼睛，只说一两句话。",
               "下午茶时间~" },
            { 18 * 60 + 30, 19 * 60 + 30, 3, PET_EXPR_HAPPY,
               "系统提示：现在是傍晚，请用温暖的语气跟桌前的主人说一句辛苦了，提醒注意吃晚饭，只说一两句话。",
               "辛苦啦~" },
            { 22 * 60,      22 * 60 + 45, 4, PET_EXPR_SLEEPY,
               "系统提示：现在已经晚上十点多了，请用温柔关心的语气提醒桌前的主人早点休息别熬夜，只说一两句话。",
               "早点休息哦~" },
        };

        for (size_t i = 0; i < sizeof(k_slots) / sizeof(k_slots[0]); i++) {
            uint8_t mask = (uint8_t)(1u << k_slots[i].bit);
            if ((g_slot_fired_mask & mask) == 0 &&
                hm >= k_slots[i].start_hm && hm <= k_slots[i].end_hm) {
                if (can_proactive_auto_speak(now, false)) {
                    g_slot_fired_mask |= mask;
                    fire_proactive_prompt(k_slots[i].prompt, k_slots[i].cap, k_slots[i].expr, true);
                    return;
                }
            }
        }
    }

    /* 3. Desk Sedentary Reminder (50 min continuous quiet standby during daytime) */
    g_sedentary_sec++;
    if (g_sedentary_sec >= PROACT_SEDENTARY_SEC) {
        if (can_proactive_auto_speak(now, false)) {
            fire_proactive_prompt(
                "系统提示：主人已经在桌前安静忙了快一个小时了，请用温和俏皮的语气提醒主人站起来活动一下、喝口水、看看远处，只说一两句话。",
                "起来活动一下吧~", PET_EXPR_HAPPY, true);
        } else {
            g_sedentary_sec = PROACT_SEDENTARY_SEC - 120u; /* retry in 2 min */
        }
    }
}

/* 4. IMU Desk-Knock / Shake Sensor Monitor */
static void pet_imu_cb(lv_timer_t *t)
{
    (void)t;
    if (!tapp_launcher_is_locked() || !tapp_imu_is_ready()) {
        g_imu_has_base = false;
        return;
    }
    tapp_imu_data_t d;
    if (!tapp_imu_read(&d)) return;

    if (!g_imu_has_base) {
        g_imu_prev_ax = d.ax_mg;
        g_imu_prev_ay = d.ay_mg;
        g_imu_prev_az = d.az_mg;
        g_imu_has_base = true;
        return;
    }

    int32_t dax = d.ax_mg - g_imu_prev_ax;
    int32_t day = d.ay_mg - g_imu_prev_ay;
    int32_t daz = d.az_mg - g_imu_prev_az;
    if (dax < 0) dax = -dax;
    if (day < 0) day = -day;
    if (daz < 0) daz = -daz;
    g_imu_prev_ax = d.ax_mg;
    g_imu_prev_ay = d.ay_mg;
    g_imu_prev_az = d.az_mg;

    int32_t delta = dax + day + daz;
    uint32_t now = (uint32_t)tal_system_get_millisecond();
    if (delta >= 780 && (now - g_last_knock_ms) >= 1800u) {
        g_last_knock_ms = now;
        g_sedentary_sec = 0;
        trigger_temp_expr(PET_EXPR_SURPRISED, 2800);
        if (!tapp_ai_is_busy()) {
            tapp_audio_play_tone(1046, 70);
        }
        if (tapp_ai_get_proactive() && tapp_ai_get_sys_assistant() &&
            !tapp_ai_is_busy() && (tapp_ai_get_ready_mask() & (1 << 3)) != 0 &&
            (g_last_interact_speak_ms == 0 || (now - g_last_interact_speak_ms) >= PROACT_INTERACT_CD_MS)) {
            fire_proactive_prompt(
                "系统提示：主人刚刚轻轻敲了敲你的桌面支架或者晃了晃你，请用可爱略带惊讶的语气回应主人一句，简短自然。",
                "哎呀，谁敲我~", PET_EXPR_SURPRISED, false);
        }
    }
}

/* ---- Eye Widget Builder ---- */
static void build_eye_widgets(lv_obj_t *parent, pet_eye_t *e, int32_t cx, int32_t cy)
{
    memset(e, 0, sizeof(*e));

    e->bg = lv_obj_create(parent);
    lv_obj_remove_style_all(e->bg);
    lv_obj_set_size(e->bg, 78, 104);
    lv_obj_set_pos(e->bg, cx - 39, cy - 52);
    lv_obj_set_style_radius(e->bg, 36, 0);
    lv_obj_set_style_bg_color(e->bg, lv_color_hex(0x38BDF8), 0);
    lv_obj_set_style_bg_opa(e->bg, LV_OPA_COVER, 0);
    lv_obj_remove_flag(e->bg, LV_OBJ_FLAG_CLICKABLE);

    e->glint1 = lv_obj_create(e->bg);
    lv_obj_remove_style_all(e->glint1);
    lv_obj_set_size(e->glint1, 18, 18);
    lv_obj_set_style_radius(e->glint1, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(e->glint1, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_bg_opa(e->glint1, LV_OPA_90, 0);
    lv_obj_remove_flag(e->glint1, LV_OBJ_FLAG_CLICKABLE);

    e->glint2 = lv_obj_create(e->bg);
    lv_obj_remove_style_all(e->glint2);
    lv_obj_set_size(e->glint2, 8, 8);
    lv_obj_set_style_radius(e->glint2, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(e->glint2, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_bg_opa(e->glint2, LV_OPA_70, 0);
    lv_obj_remove_flag(e->glint2, LV_OBJ_FLAG_CLICKABLE);

    /* Black eyelid covers for smooth blinking/squinting */
    e->lid_top = lv_obj_create(parent);
    lv_obj_remove_style_all(e->lid_top);
    lv_obj_set_style_bg_color(e->lid_top, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(e->lid_top, LV_OPA_COVER, 0);
    lv_obj_remove_flag(e->lid_top, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(e->lid_top, LV_OBJ_FLAG_HIDDEN);

    e->lid_bot = lv_obj_create(parent);
    lv_obj_remove_style_all(e->lid_bot);
    lv_obj_set_style_bg_color(e->lid_bot, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(e->lid_bot, LV_OPA_COVER, 0);
    lv_obj_remove_flag(e->lid_bot, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(e->lid_bot, LV_OBJ_FLAG_HIDDEN);

    /* Happy crescent ^ eye arc */
    e->arc = lv_arc_create(parent);
    lv_obj_set_size(e->arc, 88, 88);
    lv_obj_set_pos(e->arc, cx - 44, cy - 32);
    lv_arc_set_bg_angles(e->arc, 0, 360);
    lv_arc_set_angles(e->arc, 200, 340);
    lv_obj_remove_style(e->arc, NULL, LV_PART_KNOB);
    lv_obj_remove_flag(e->arc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_arc_opa(e->arc, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_arc_width(e->arc, 12, LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(e->arc, true, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(e->arc, lv_color_hex(0x38BDF8), LV_PART_INDICATOR);
    lv_obj_add_flag(e->arc, LV_OBJ_FLAG_HIDDEN);

    /* Eyebrow bar */
    e->brow = lv_obj_create(parent);
    lv_obj_remove_style_all(e->brow);
    lv_obj_set_size(e->brow, 68, 8);
    lv_obj_set_style_radius(e->brow, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(e->brow, lv_color_hex(0x38BDF8), 0);
    lv_obj_set_style_bg_opa(e->brow, LV_OPA_80, 0);
    lv_obj_remove_flag(e->brow, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(e->brow, LV_OBJ_FLAG_HIDDEN);
}

/* ---- Public API ---- */
lv_obj_t *tapp_pet_create(lv_obj_t *parent)
{
    g_pet_root = lv_obj_create(parent);
    lv_obj_remove_style_all(g_pet_root);
    lv_obj_set_size(g_pet_root, WATCH_SIZE, WATCH_SIZE);
    lv_obj_set_style_radius(g_pet_root, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(g_pet_root, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(g_pet_root, LV_OPA_COVER, 0);
    lv_obj_remove_flag(g_pet_root, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(g_pet_root, LV_OBJ_FLAG_CLICKABLE);

    /* Keep pure AMOLED black face in pet mode (no outer aura or top status bar clutter) */
    g_top_wifi = NULL;
    g_top_time = NULL;
    g_top_ai_dot = NULL;

    /* Blush ovals */
    g_blush_l = lv_obj_create(g_pet_root);
    lv_obj_remove_style_all(g_blush_l);
    lv_obj_set_size(g_blush_l, 44, 22);
    lv_obj_set_pos(g_blush_l, 96, 266);
    lv_obj_set_style_radius(g_blush_l, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(g_blush_l, lv_color_hex(0xF472B6), 0);
    lv_obj_set_style_bg_opa(g_blush_l, LV_OPA_50, 0);
    lv_obj_remove_flag(g_blush_l, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(g_blush_l, LV_OBJ_FLAG_HIDDEN);

    g_blush_r = lv_obj_create(g_pet_root);
    lv_obj_remove_style_all(g_blush_r);
    lv_obj_set_size(g_blush_r, 44, 22);
    lv_obj_set_pos(g_blush_r, 326, 266);
    lv_obj_set_style_radius(g_blush_r, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(g_blush_r, lv_color_hex(0xF472B6), 0);
    lv_obj_set_style_bg_opa(g_blush_r, LV_OPA_50, 0);
    lv_obj_remove_flag(g_blush_r, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(g_blush_r, LV_OBJ_FLAG_HIDDEN);

    /* Eyes */
    build_eye_widgets(g_pet_root, &g_eye_l, EYE_L_CX, EYE_CY);
    build_eye_widgets(g_pet_root, &g_eye_r, EYE_R_CX, EYE_CY);

    /* Mouth Arc (smile / frown) */
    g_mouth_arc = lv_arc_create(g_pet_root);
    lv_obj_set_size(g_mouth_arc, 68, 52);
    lv_obj_set_pos(g_mouth_arc, MOUTH_CX - 34, MOUTH_CY - 26);
    lv_arc_set_bg_angles(g_mouth_arc, 0, 360);
    lv_arc_set_angles(g_mouth_arc, 45, 135);
    lv_obj_remove_style(g_mouth_arc, NULL, LV_PART_KNOB);
    lv_obj_remove_flag(g_mouth_arc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_arc_opa(g_mouth_arc, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_arc_width(g_mouth_arc, 7, LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(g_mouth_arc, true, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(g_mouth_arc, lv_color_hex(0x38BDF8), LV_PART_INDICATOR);

    /* Mouth Pill (speaking / surprised / listening) */
    g_mouth_pill = lv_obj_create(g_pet_root);
    lv_obj_remove_style_all(g_mouth_pill);
    lv_obj_set_size(g_mouth_pill, 28, 16);
    lv_obj_set_pos(g_mouth_pill, MOUTH_CX - 14, MOUTH_CY - 8);
    lv_obj_set_style_radius(g_mouth_pill, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(g_mouth_pill, lv_color_hex(0x38BDF8), 0);
    lv_obj_set_style_bg_opa(g_mouth_pill, LV_OPA_COVER, 0);
    lv_obj_remove_flag(g_mouth_pill, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(g_mouth_pill, LV_OBJ_FLAG_HIDDEN);

    /* Thinking bouncing dots */
    for (int i = 0; i < 3; i++) {
        lv_obj_t *d = lv_obj_create(g_pet_root);
        lv_obj_remove_style_all(d);
        lv_obj_set_size(d, 10, 10);
        lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(d, lv_color_hex(0xFBBF24), 0);
        lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0);
        lv_obj_remove_flag(d, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(d, LV_OBJ_FLAG_HIDDEN);
        g_think_dots[i] = d;
    }

    /* Accent label (Zzz / !) */
    g_deco_lbl = lv_label_create(g_pet_root);
    lv_label_set_text(g_deco_lbl, "Zzz");
    lv_obj_set_style_text_font(g_deco_lbl, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(g_deco_lbl, lv_color_hex(0x818CF8), 0);
    lv_obj_add_flag(g_deco_lbl, LV_OBJ_FLAG_HIDDEN);

    uint32_t now = (uint32_t)tal_system_get_millisecond();
    g_next_blink_ms = now + 2000u;
    g_next_gaze_ms = now + 1500u;

    g_anim_tmr = lv_timer_create(pet_anim_cb, 33, NULL);
    lv_timer_pause(g_anim_tmr);
    g_sched_tmr = lv_timer_create(pet_scheduler_cb, 1000, NULL);
    g_imu_tmr = lv_timer_create(pet_imu_cb, 200, NULL);

    return g_pet_root;
}

static bool g_pet_sleeping = false;

void tapp_pet_set_visible(bool visible)
{
    g_visible = visible;
    if (g_anim_tmr) {
        if (visible && !g_pet_sleeping) {
            lv_timer_resume(g_anim_tmr);
            pet_anim_cb(NULL);
        } else {
            lv_timer_pause(g_anim_tmr);
        }
    }
}

void tapp_pet_set_sleep(bool sleep)
{
    g_pet_sleeping = sleep;
    if (sleep) {
        if (g_anim_tmr)  lv_timer_pause(g_anim_tmr);
        if (g_imu_tmr)   lv_timer_pause(g_imu_tmr);
        if (g_sched_tmr) lv_timer_pause(g_sched_tmr);
        g_imu_has_base = false;
    } else {
        if (g_imu_tmr)   lv_timer_resume(g_imu_tmr);
        if (g_sched_tmr) lv_timer_resume(g_sched_tmr);
        if (g_anim_tmr && g_visible) {
            lv_timer_resume(g_anim_tmr);
            pet_anim_cb(NULL);
        }
    }
}

void tapp_pet_update_status(bool wifi_up, bool ai_ok, uint32_t hr, uint32_t min)
{
    if (g_top_wifi) {
        lv_obj_set_style_text_color(g_top_wifi, lv_color_hex(wifi_up ? 0x38BDF8 : 0x334155), 0);
    }
    if (g_top_ai_dot) {
        lv_obj_set_style_bg_color(g_top_ai_dot, lv_color_hex(ai_ok ? 0x34D399 : 0x334155), 0);
    }
    if (g_top_time) {
        char buf[12];
        snprintf(buf, sizeof(buf), "%02u:%02u", (unsigned)hr, (unsigned)min);
        lv_label_set_text(g_top_time, buf);
    }
}

void tapp_pet_on_tap(int32_t x, int32_t y)
{
    uint32_t now = (uint32_t)tal_system_get_millisecond();
    g_sedentary_sec = 0;

    /* If AI is actively conversing, tap interrupts gracefully */
    if (tapp_ai_is_busy()) {
        tapp_ai_interrupt();
        trigger_temp_expr(PET_EXPR_WINK, 1400);
        show_caption(NULL, 0);
        return;
    }

    if (now - g_last_tap_ms < 2500u) g_tap_combo++;
    else g_tap_combo = 1;
    g_last_tap_ms = now;

    /* Look toward tap point */
    g_gaze_tx = (float)(x - WATCH_CENTER) * 0.12f;
    g_gaze_ty = (float)(y - WATCH_CENTER) * 0.12f;
    if (g_gaze_tx > 18.0f) g_gaze_tx = 18.0f;
    if (g_gaze_tx < -18.0f) g_gaze_tx = -18.0f;
    if (g_gaze_ty > 14.0f) g_gaze_ty = 14.0f;
    if (g_gaze_ty < -14.0f) g_gaze_ty = -14.0f;
    g_next_gaze_ms = now + 2600u;

    pet_expr_t reaction = PET_EXPR_HAPPY;
    const char *prompt = NULL;
    const char *cap = NULL;
    int32_t tone_hz = 880;

    if (y < 165) {
        /* Head pat */
        reaction = (g_tap_combo >= 2) ? PET_EXPR_LOVE : PET_EXPR_HAPPY;
        tone_hz = 1046;
        cap = "好舒服呀~";
        prompt = "系统提示：主人刚刚在屏幕上温柔地摸了摸你的头，请用开心撒娇的语气回应主人一句，简短自然。";
    } else if (y < 275) {
        /* Eye poke */
        reaction = (g_tap_combo >= 3) ? PET_EXPR_SHY : PET_EXPR_SURPRISED;
        tone_hz = 784;
        cap = (reaction == PET_EXPR_SHY) ? "别老戳人家嘛~" : "干嘛戳我呀~";
        prompt = "系统提示：主人刚刚调皮地戳了戳你的屏幕脸蛋，请用俏皮可爱的语气跟主人互动一句，简短自然。";
    } else {
        /* Chin / cheek tickle */
        reaction = PET_EXPR_WINK;
        tone_hz = 988;
        cap = "嘿嘿~";
        prompt = "系统提示：主人刚刚逗了逗桌面上的你，请用活泼轻松的语气搭一句话，只说一句简短的话。";
    }

    trigger_temp_expr(reaction, 2800);
    tapp_audio_play_tone(tone_hz, 65);
    show_caption(cap, 2400);

    /* Trigger proactive cloud banter if enabled & cooldown elapsed */
    if (tapp_ai_get_proactive() && tapp_ai_get_sys_assistant() &&
        (tapp_ai_get_ready_mask() & (1 << 3)) != 0 &&
        (g_last_interact_speak_ms == 0 || (now - g_last_interact_speak_ms) >= PROACT_INTERACT_CD_MS)) {
        fire_proactive_prompt(prompt, cap, reaction, false);
    }
}

void tapp_pet_on_ai_state(int32_t state)
{
    g_ai_state = state;
    g_sedentary_sec = 0;

    if (state == PET_AI_LISTENING) {
        g_cloud_expr = PET_EXPR_IDLE;
    } else if (state == PET_AI_IDLE) {
        if (g_cloud_expr != PET_EXPR_IDLE) {
            trigger_temp_expr(g_cloud_expr, 1800);
            g_cloud_expr = PET_EXPR_IDLE;
        }
    }
}

void tapp_pet_on_ai_emotion(const char *emotion)
{
    if (!emotion || !emotion[0]) return;
    pet_expr_t e = parse_cloud_emotion(emotion);
    if (e != PET_EXPR_IDLE) {
        g_cloud_expr = e;
        if (g_ai_state == PET_AI_IDLE) {
            trigger_temp_expr(e, 3200);
        }
        PR_DEBUG("[TappPet] Cloud emotion '%s' -> expr=%d", emotion, (int)e);
    }
}

void tapp_pet_on_ai_text(bool is_asr, const char *text)
{
    if (!text || !text[0]) return;
    (void)is_asr;
    show_caption(text, 0);
}
