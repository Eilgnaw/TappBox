#include "tapp_sdk.h"

#define NUM_FISH    6
#define NUM_BUBBLES 6
#define NUM_WEEDS   4
#define MAX_FOOD    4

#define WATER_TOP   104
#define WATER_BOT   338
#define CENTER_X    233
#define CENTER_Y    233
#define BOWL_R      184

#define CB_FEED     1
#define CB_EXIT     2
#define CB_ASR      10

typedef struct {
    int32_t lbl;
    float   x, y;
    float   vx;
    int32_t dir;
    int32_t phase;
    int32_t color;
    const char *art_r;
    const char *art_l;
    int32_t half_w;
} fish_t;

typedef struct {
    int32_t lbl;
    float   x, y;
    float   vy;
    int32_t phase;
} bubble_t;

typedef struct {
    int32_t lbl;
    int32_t active;
    float   x, y;
} food_t;

static fish_t   g_fish[NUM_FISH];
static bubble_t g_bubbles[NUM_BUBBLES];
static food_t   g_food[MAX_FOOD];
static int32_t  g_weeds[NUM_WEEDS];
static int32_t  g_wave_lbl = -1;
static int32_t  g_stat_lbl = -1;

static uint32_t g_rng = 0xF1547A4Cu;
static uint32_t g_frame = 0;
static int32_t  g_fed_count = 0;
static int32_t  g_touch_was_down = 0;
static int32_t  g_mic_lvl = 0;

static uint32_t rand_u32(void) {
    uint32_t x = g_rng;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    g_rng = x;
    return x;
}

static void int_to_str(int32_t v, char *buf) {
    char tmp[16]; int n = 0;
    if (v == 0) { buf[0] = '0'; buf[1] = '\0'; return; }
    if (v < 0) { *buf++ = '-'; v = -v; }
    while (v > 0) { tmp[n++] = (char)('0' + (v % 10)); v /= 10; }
    for (int i = n - 1; i >= 0; i--) *buf++ = tmp[i];
    *buf = '\0';
}

static int32_t str_to_int(const char *s) {
    int32_t val = 0;
    while (*s >= '0' && *s <= '9') { val = val * 10 + (*s - '0'); s++; }
    return val;
}

static void append_str(char *dst, int *pos, const char *src) {
    while (*src) dst[(*pos)++] = *src++;
    dst[*pos] = '\0';
}

static int32_t bowl_half_width(float y) {
    float dy = y - (float)CENTER_Y;
    float r2 = (float)(BOWL_R * BOWL_R) - dy * dy;
    if (r2 <= 100.0f) return 10;
    float x = 140.0f;
    for (int i = 0; i < 4; i++) x = 0.5f * (x + r2 / x);
    return (int32_t)x;
}

static void update_stats(void) {
    if (g_stat_lbl <= 0) return;
    char buf[64], num[16];
    int p = 0;
    append_str(buf, &p, "已投喂 ");
    int_to_str(g_fed_count, num);
    append_str(buf, &p, num);
    append_str(buf, &p, " · 吹气 ");
    int_to_str(g_mic_lvl, num);
    append_str(buf, &p, num);
    append_str(buf, &p, "%");
    sys_ui_set_text(g_stat_lbl, buf);
}

static void save_fed_count(void) {
    char num[16];
    int_to_str(g_fed_count, num);
    sys_sys_storage_set("fed", num);
}

static void drop_food(float x, float y) {
    if (y < (float)WATER_TOP) y = (float)WATER_TOP;
    if (y > (float)(WATER_BOT - 30)) y = (float)(WATER_BOT - 30);

    int32_t hw = bowl_half_width(y) - 16;
    if (x < (float)(CENTER_X - hw)) x = (float)(CENTER_X - hw);
    if (x > (float)(CENTER_X + hw)) x = (float)(CENTER_X + hw);

    for (int i = 0; i < MAX_FOOD; i++) {
        if (!g_food[i].active) {
            g_food[i].active = 1;
            g_food[i].x = x;
            g_food[i].y = y;
            sys_ui_set_text(g_food[i].lbl, "*");
            sys_ui_set_pos(g_food[i].lbl, (int32_t)x, (int32_t)y, 0);
            return;
        }
    }
}

static void init_fish_species(void) {
    static const char *r_arts[NUM_FISH] = {
        "><(((*>", ">==(*>", "><>", "><>", ">->", "><((>"
    };
    static const char *l_arts[NUM_FISH] = {
        "<*)))><", "<*)==<", "<><", "<><", "<-<", "<))><"
    };
    static const int32_t colors[NUM_FISH] = {
        0xFB923C, 0x34D399, 0x38BDF8, 0xF472B6, 0xC084FC, 0xFACC15
    };
    static const int32_t half_ws[NUM_FISH] = { 34, 28, 16, 16, 14, 24 };
    static const float speeds[NUM_FISH]    = { 1.4f, 1.1f, 2.0f, 1.8f, 2.3f, 1.5f };

    for (int i = 0; i < NUM_FISH; i++) {
        g_fish[i].art_r = r_arts[i];
        g_fish[i].art_l = l_arts[i];
        g_fish[i].color = colors[i];
        g_fish[i].half_w = half_ws[i];
        g_fish[i].dir = (i % 2 == 0) ? 1 : -1;
        g_fish[i].vx = speeds[i] * (float)g_fish[i].dir;
        g_fish[i].x = (float)(160 + (i * 27) % 140);
        g_fish[i].y = (float)(126 + i * 32);
        g_fish[i].phase = i * 11;

        const char *art = (g_fish[i].dir > 0) ? g_fish[i].art_r : g_fish[i].art_l;
        g_fish[i].lbl = sys_ui_create_label((int32_t)g_fish[i].x, (int32_t)g_fish[i].y, art);
        sys_ui_set_color(g_fish[i].lbl, g_fish[i].color);
    }
}

TAPP_EXPORT void app_on_launch(void) {
    g_rng = (uint32_t)sys_sys_get_time_ms() ^ 0xF1547A4Cu;
    if (g_rng == 0) g_rng = 1;
    char saved[16];
    if (sys_sys_storage_get("fed", saved, sizeof(saved)) > 0) g_fed_count = str_to_int(saved);
}

TAPP_EXPORT void app_on_destroy(void) {}

TAPP_EXPORT void page_on_load(int32_t page_id, int32_t param) {
    (void)page_id; (void)param;

    /* Deep aquatic backdrop + sandy bottom */
    sys_ui_create_rect(0, 96, 466, 260, 0x061A2B);
    sys_ui_create_rect(0, 352, 466, 114, 0x162236);

    /* Circular glass-bowl rim highlight */
    int32_t rim = sys_ui_create_arc(0, 0, 444, 0, 100);
    sys_ui_set_align(rim, TAPP_ALIGN_CENTER, 0, 0);
    sys_ui_set_arc_style(rim, 3, 0x0E3A5C, 270, 360);
    sys_ui_set_color(rim, 0x0E3A5C);
    sys_ui_set_value(rim, 100);

    char title_buf[40] = "趣味水族箱";
    int32_t tlen = sys_res_read("tank_title.txt", 0, title_buf, sizeof(title_buf) - 1);
    if (tlen > 0) {
        while (tlen > 0 && (title_buf[tlen - 1] == '\n' || title_buf[tlen - 1] == '\r')) tlen--;
        title_buf[tlen] = '\0';
    }
    int32_t title = sys_ui_create_label(0, 0, title_buf);
    sys_ui_set_align(title, TAPP_ALIGN_TOP_MID, 0, 46);
    sys_ui_set_color(title, 0x38BDF8);

    sys_ui_create_image(225, 356, "assets/star.png");

    g_stat_lbl = sys_ui_create_label(0, 0, "已投喂 0 · 吹气 0%");
    sys_ui_set_align(g_stat_lbl, TAPP_ALIGN_TOP_MID, 0, 70);
    sys_ui_set_color(g_stat_lbl, 0x94A3B8);
    update_stats();

    g_wave_lbl = sys_ui_create_label(76, 90, "~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~ ~");
    sys_ui_set_color(g_wave_lbl, 0x0EA5E9);

    static const int32_t weed_x[NUM_WEEDS] = { 126, 188, 268, 322 };
    static const int32_t weed_c[NUM_WEEDS] = { 0x10B981, 0x34D399, 0x059669, 0x10B981 };
    for (int i = 0; i < NUM_WEEDS; i++) {
        g_weeds[i] = sys_ui_create_label(weed_x[i], 300 + (i % 2) * 12, ")\n(\n)");
        sys_ui_set_color(g_weeds[i], weed_c[i]);
    }

    static const char *b_chars[3] = { ".", "o", "O" };
    for (int i = 0; i < NUM_BUBBLES; i++) {
        g_bubbles[i].x = (float)(120 + (rand_u32() % 220u));
        g_bubbles[i].y = (float)(126 + (rand_u32() % 200u));
        g_bubbles[i].vy = 0.8f + (float)(i % 3) * 0.45f;
        g_bubbles[i].phase = i * 7;
        g_bubbles[i].lbl = sys_ui_create_label((int32_t)g_bubbles[i].x,
                                               (int32_t)g_bubbles[i].y, b_chars[i % 3]);
        sys_ui_set_color(g_bubbles[i].lbl, 0x7DD3FC);
    }

    for (int i = 0; i < MAX_FOOD; i++) {
        g_food[i].active = 0;
        g_food[i].lbl = sys_ui_create_label(-20, -20, "");
        sys_ui_set_color(g_food[i].lbl, 0xFDE047);
    }

    init_fish_species();

    sys_audio_mic_start();
    sys_asr_start(CB_ASR);

    int32_t feed_btn = sys_ui_create_button(0, 0, 108, 36, "投喂鱼食");
    sys_ui_set_align(feed_btn, TAPP_ALIGN_TOP_MID, -56, 384);
    sys_ui_set_radius(feed_btn, TAPP_RADIUS_CIRCLE);
    sys_ui_set_color(feed_btn, 0x0284C7);
    sys_ui_on_click(feed_btn, CB_FEED);

    int32_t exit_btn = sys_ui_create_button(0, 0, 96, 36, "退出");
    sys_ui_set_align(exit_btn, TAPP_ALIGN_TOP_MID, 54, 384);
    sys_ui_set_radius(exit_btn, TAPP_RADIUS_CIRCLE);
    sys_ui_set_color(exit_btn, 0x334155);
    sys_ui_on_click(exit_btn, CB_EXIT);
}

TAPP_EXPORT void on_ui_event(int32_t cb_id, int32_t event_type) {
    (void)event_type;
    if (cb_id == CB_FEED) {
        float rx = (float)(140 + (rand_u32() % 186u));
        drop_food(rx, (float)(WATER_TOP + 8));
        sys_audio_play_tone(780, 55);
    } else if (cb_id == CB_EXIT) {
        sys_sys_exit();
    }
}

TAPP_EXPORT void on_asr_event(int32_t cb_id, int32_t evt_type, int32_t cmd_id, int32_t text_len) {
    (void)cb_id; (void)evt_type; (void)text_len;
    if (cmd_id == 1) {
        drop_food((float)(150 + (rand_u32() % 160u)), (float)(WATER_TOP + 10));
        drop_food((float)(150 + (rand_u32() % 160u)), (float)(WATER_TOP + 18));
        sys_audio_play_tone(880, 75);
    } else if (cmd_id == 3) {
        sys_sys_exit();
    }
}

TAPP_EXPORT void on_touch(int32_t x, int32_t y, int32_t pressed) {
    if (pressed && !g_touch_was_down) {
        if (y >= WATER_TOP && y <= WATER_BOT) {
            drop_food((float)x, (float)y);
            sys_audio_play_tone(780, 50);
        }
    }
    g_touch_was_down = pressed;
}

TAPP_EXPORT void on_tick(uint32_t dt_ms) {
    (void)dt_ms;
    g_frame++;

    if (g_wave_lbl > 0) {
        int32_t wx = 70 + ((int32_t)((g_frame / 4u) % 12u) < 6
                           ? (int32_t)((g_frame / 4u) % 6u)
                           : (int32_t)(6u - ((g_frame / 4u) % 6u)));
        sys_ui_set_pos(g_wave_lbl, wx, 90, 0);
    }

    if ((g_frame % 14u) == 0u) {
        int32_t flip = (int32_t)((g_frame / 14u) & 1u);
        for (int i = 0; i < NUM_WEEDS; i++) {
            int32_t odd = (i & 1) ^ flip;
            sys_ui_set_text(g_weeds[i], odd ? "(\n)\n(" : ")\n(\n)");
        }
    }

    for (int i = 0; i < MAX_FOOD; i++) {
        if (!g_food[i].active) continue;
        g_food[i].y += 0.9f;
        if (g_food[i].y >= (float)WATER_BOT) {
            g_food[i].active = 0;
            sys_ui_set_text(g_food[i].lbl, "");
        } else {
            sys_ui_set_pos(g_food[i].lbl, (int32_t)g_food[i].x, (int32_t)g_food[i].y, 0);
        }
    }

    int32_t mic = sys_audio_mic_get_level();
    if (mic != g_mic_lvl && (g_frame % 4u) == 0u) {
        g_mic_lvl = mic;
        update_stats();
    }
    float bubble_boost = (mic > 25) ? (1.0f + (float)(mic - 25) * 0.06f) : 1.0f;

    for (int i = 0; i < NUM_BUBBLES; i++) {
        g_bubbles[i].y -= g_bubbles[i].vy * bubble_boost;
        int32_t wig = ((int32_t)(g_frame + (uint32_t)g_bubbles[i].phase) & 8) ? 1 : -1;
        if ((g_frame % 4u) == 0u || mic > 30) {
            g_bubbles[i].x += (float)wig * (mic > 30 ? 1.8f : 0.6f);
        }
        if (g_bubbles[i].y < (float)WATER_TOP) {
            g_bubbles[i].y = (float)(WATER_BOT - 4);
            g_bubbles[i].x = (float)(128 + (rand_u32() % 210u));
        }
        sys_ui_set_pos(g_bubbles[i].lbl, (int32_t)g_bubbles[i].x, (int32_t)g_bubbles[i].y, 0);
    }

    for (int i = 0; i < NUM_FISH; i++) {
        fish_t *f = &g_fish[i];
        int target = -1;
        float best_d2 = 999999.0f;
        for (int k = 0; k < MAX_FOOD; k++) {
            if (!g_food[k].active) continue;
            float dx = g_food[k].x - f->x;
            float dy = g_food[k].y - f->y;
            float d2 = dx * dx + dy * dy;
            if (d2 < best_d2) { best_d2 = d2; target = k; }
        }

        if (target >= 0) {
            float dx = g_food[target].x - f->x;
            float dy = g_food[target].y - f->y;
            if (dx * dx + dy * dy < 320.0f) {
                g_food[target].active = 0;
                sys_ui_set_text(g_food[target].lbl, "");
                g_fed_count++;
                sys_audio_play_tone(1046, 55);
                save_fed_count();
                update_stats();
            } else {
                int32_t want_dir = (dx >= 0.0f) ? 1 : -1;
                if (want_dir != f->dir) {
                    f->dir = want_dir;
                    f->vx = (f->vx < 0 ? -f->vx : f->vx) * (float)f->dir;
                    sys_ui_set_text(f->lbl, f->dir > 0 ? f->art_r : f->art_l);
                }
                f->x += f->vx * 1.45f;
                f->y += (dy > 2.0f) ? 1.2f : ((dy < -2.0f) ? -1.2f : 0.0f);
            }
        } else {
            f->x += f->vx;
            int32_t bob_t = (int32_t)((g_frame + (uint32_t)f->phase) % 40u);
            f->y += (bob_t < 20) ? 0.25f : -0.25f;
        }

        if (f->y < (float)(WATER_TOP + 12)) f->y = (float)(WATER_TOP + 12);
        if (f->y > (float)(WATER_BOT - 24)) f->y = (float)(WATER_BOT - 24);

        int32_t hw = bowl_half_width(f->y);
        float min_x = (float)(CENTER_X - hw + 8);
        float max_x = (float)(CENTER_X + hw - f->half_w * 2);
        if (max_x < min_x + 10.0f) max_x = min_x + 10.0f;

        if (f->x <= min_x && f->dir < 0) {
            f->x = min_x; f->dir = 1;
            f->vx = (f->vx < 0) ? -f->vx : f->vx;
            sys_ui_set_text(f->lbl, f->art_r);
        } else if (f->x >= max_x && f->dir > 0) {
            f->x = max_x; f->dir = -1;
            f->vx = (f->vx > 0) ? -f->vx : f->vx;
            sys_ui_set_text(f->lbl, f->art_l);
        }
        sys_ui_set_pos(f->lbl, (int32_t)f->x, (int32_t)f->y, 0);
    }
}
