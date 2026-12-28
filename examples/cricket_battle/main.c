#include "tapp_sdk.h"

/* Pages */
#define PAGE_HOME  0
#define PAGE_HOST  1
#define PAGE_FIND  2
#define PAGE_PIN   3
#define PAGE_ARENA 4

/* UI Event IDs */
#define CB_HOME_HOST   1
#define CB_HOME_FIND   2
#define CB_HOME_SOLO   3
#define CB_HOME_CATCH  4
#define CB_HOME_EXIT   5
#define CB_HOST_NEWPIN 10
#define CB_HOST_CANCEL 11
#define CB_FIND_BACK   20
#define CB_FIND_ROOM0  21
#define CB_PIN_DIGIT0  30
#define CB_PIN_DEL     40
#define CB_PIN_JOIN    41
#define CB_PIN_BACK    42
#define CB_ACT_BITE    50
#define CB_ACT_GUARD   51
#define CB_ACT_CHIRP   52
#define CB_ACT_CHEER   53
#define CB_ACT_BACK    55

/* Network Callback IDs */
#define CB_LAN_SCAN    100
#define CB_TCP_HOST    101
#define CB_TCP_GUEST   102

/* Skills */
#define SKILL_NONE  0
#define SKILL_BITE  1
#define SKILL_GUARD 2
#define SKILL_CHIRP 3
#define SKILL_ULT   4

/* Canvas particle batch & FX pool */
#define MAX_DRAW_PTS 480
#define MAX_SPARKS   72

typedef struct {
    const char *name;
    const char *rarity;
    int32_t ui_color;
    uint16_t body_col;
    uint16_t wing_col;
    uint16_t accent_col;
    uint16_t leg_col;
    int32_t base_hp;
    int32_t base_atk;
    int32_t base_def;
    int32_t base_crit;
} species_t;

static species_t g_species[4];

typedef struct {
    int32_t sp;
    int32_t lv;
    int32_t max_hp;
    int32_t hp;
    int32_t atk;
    int32_t def;
    int32_t crit;
    int32_t rage;
    int32_t buff;
} fighter_t;

typedef struct {
    float    x, y;
    float    vx, vy;
    uint16_t color;
    uint8_t  size;
    int16_t  life;
} spark_t;

/* Sprite asset paths by species (0..3) */
static const char *g_spr_r[4]  = { "assets/c0_r.png",  "assets/c1_r.png",  "assets/c2_r.png",  "assets/c3_r.png"  };
static const char *g_spr_l[4]  = { "assets/c0_l.png",  "assets/c1_l.png",  "assets/c2_l.png",  "assets/c3_l.png"  };
static const char *g_spr_kr[4] = { "assets/c0_kr.png", "assets/c1_kr.png", "assets/c2_kr.png", "assets/c3_kr.png" };
static const char *g_spr_kl[4] = { "assets/c0_kl.png", "assets/c1_kl.png", "assets/c2_kl.png", "assets/c3_kl.png" };

/* Persistent player state */
static int32_t  g_my_sp   = 0;
static int32_t  g_my_lv   = 1;
static int32_t  g_wins    = 0;
static int32_t  g_losses  = 0;
static uint32_t g_rng     = 0xC121C4E7u;
static uint32_t g_tick    = 0;
static int32_t  g_page    = PAGE_HOME;

/* Canvas draw buffers */
static tapp_particle_t g_draw_buf[MAX_DRAW_PTS];
static int32_t         g_draw_n = 0;
static spark_t         g_sparks[MAX_SPARKS];
#define UI_SPARK_CNT   16
static int32_t         g_spark_ui[UI_SPARK_CNT];

static int32_t rgb565_to_hex(uint16_t c) {
    int32_t r = ((c >> 11) & 0x1F) * 255 / 31;
    int32_t g = ((c >> 5)  & 0x3F) * 255 / 63;
    int32_t b = (c & 0x1F) * 255 / 31;
    return (r << 16) | (g << 8) | b;
}

/* Home UI handles */
static int32_t g_home_img  = -1;
static int32_t g_home_name = -1;
static int32_t g_home_stat = -1;
static int32_t g_home_rec  = -1;

/* Host / Find / PIN state */
static int32_t g_host_pin = 2580;
static int32_t g_host_port = 18188;
static int32_t g_host_pin_lbl = -1;
static int32_t g_host_st_lbl  = -1;

static char    g_peer_room[4][48];
static char    g_peer_ip[4][48];
static int32_t g_peer_port[4];
static char    g_peer_meta[4][64];
static int32_t g_peer_count = 0;
static int32_t g_find_btns[4];
static int32_t g_find_st_lbl = -1;

static int32_t g_sel_room = 0;
static char    g_pin_input[8];
static int32_t g_pin_len = 0;
static int32_t g_pin_disp_lbl = -1;
static int32_t g_pin_err_lbl  = -1;

/* Multiplayer / Battle state */
static int32_t   g_is_online   = 0;
static int32_t   g_is_host     = 0;
static int32_t   g_sock_id     = -1;
static fighter_t g_me;
static fighter_t g_opp;
static int32_t   g_my_move     = SKILL_NONE;
static int32_t   g_opp_move    = SKILL_NONE;
static int32_t   g_last_m1     = SKILL_NONE;
static int32_t   g_last_m2     = SKILL_NONE;
static int32_t   g_battle_over = 0;
static int32_t   g_mic_cd      = 0;

/* Multi-phase clash animation state (30 FPS, 32 frames ~= 1.06s) */
static int32_t g_anim_frame  = 0; /* > 0 while animating */
static int32_t g_pend_impact = 0;
static int32_t g_pend_dmg_opp = 0;
static int32_t g_pend_dmg_me  = 0;
static int32_t g_pend_sfx     = 0; /* 1=clash, 2=chirp */
static int32_t g_pend_spark   = 0;
static char    g_pend_msg[96];
static void    apply_round_impact(void);
static int32_t g_hit_me_fx   = 0;
static int32_t g_hit_opp_fx  = 0;
static int32_t g_shield_me   = 0;
static int32_t g_shield_opp  = 0;
static int32_t g_wave_me     = 0;
static int32_t g_wave_opp    = 0;
static int32_t g_ult_fx      = 0;

/* Arena UI handles */
static int32_t g_ar_me_img    = -1;
static int32_t g_ar_opp_img   = -1;
static int32_t g_ar_me_hp_arc = -1;
static int32_t g_ar_opp_hp_arc= -1;
static int32_t g_ar_me_hp     = -1;
static int32_t g_ar_opp_hp    = -1;
static int32_t g_ar_me_rage   = -1;
static int32_t g_ar_log       = -1;
static int32_t g_ar_callout   = -1;
static int32_t g_ar_bite_btn  = -1;

/* Minimal string / math helpers (-nostdlib) */
static uint32_t rand_u32(void) {
    uint32_t x = g_rng;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    g_rng = x;
    return x;
}

static int32_t str_len(const char *s) {
    int32_t n = 0;
    while (s[n]) n++;
    return n;
}

static int32_t str_starts(const char *s, const char *prefix) {
    while (*prefix) {
        if (*s++ != *prefix++) return 0;
    }
    return 1;
}

static int32_t int_to_str(int32_t v, char *buf) {
    char tmp[16];
    int n = 0, out = 0;
    if (v == 0) { buf[0] = '0'; buf[1] = '\0'; return 1; }
    if (v < 0) { buf[out++] = '-'; v = -v; }
    while (v > 0) { tmp[n++] = (char)('0' + (v % 10)); v /= 10; }
    for (int i = n - 1; i >= 0; i--) buf[out++] = tmp[i];
    buf[out] = '\0';
    return out;
}

static int32_t str_to_int(const char *s) {
    int32_t sign = 1, val = 0;
    if (*s == '-') { sign = -1; s++; }
    while (*s >= '0' && *s <= '9') { val = val * 10 + (*s - '0'); s++; }
    return val * sign;
}

static void app_s(char *dst, int *pos, const char *src) {
    while (*src) dst[(*pos)++] = *src++;
    dst[*pos] = '\0';
}

static void app_i(char *dst, int *pos, int32_t v) {
    char num[16];
    int_to_str(v, num);
    app_s(dst, pos, num);
}

static const char *next_field(const char *p, char *out, int32_t max_len) {
    int32_t i = 0;
    while (*p && *p != '|' && *p != '\n' && *p != '\r') {
        if (i < max_len - 1) out[i++] = *p;
        p++;
    }
    out[i] = '\0';
    if (*p == '|') p++;
    return p;
}

static void init_species_table(void) {
    g_species[0] = (species_t){
        "青瓷玉将军", "良品", 0xE2E8F0,
        tapp_rgb565(218, 220, 216), tapp_rgb565(245, 247, 245),
        tapp_rgb565(255, 255, 255), tapp_rgb565(45, 45, 52),
        100, 20, 6, 15
    };
    g_species[1] = (species_t){
        "靛青大元帅", "珍品", 0x818CF8,
        tapp_rgb565(108, 138, 198), tapp_rgb565(165, 188, 235),
        tapp_rgb565(222, 234, 252), tapp_rgb565(32, 34, 46),
        125, 21, 11, 18
    };
    g_species[2] = (species_t){
        "赤焰铁牙王", "珍品", 0xFB923C,
        tapp_rgb565(196, 82, 58), tapp_rgb565(245, 130, 82),
        tapp_rgb565(254, 215, 170), tapp_rgb565(48, 28, 24),
        108, 26, 6, 28
    };
    g_species[3] = (species_t){
        "御赐金丝王", "极品", 0xFACC15,
        tapp_rgb565(204, 154, 42), tapp_rgb565(250, 204, 21),
        tapp_rgb565(254, 249, 195), tapp_rgb565(48, 36, 18),
        130, 27, 10, 30
    };
}

/* ============================================================================
 * Pixel-Art Cricket & Particle FX Renderer (sys_gfx RGB565 Canvas)
 * ========================================================================== */
static void push_pt(int32_t x, int32_t y, uint16_t color, uint8_t size, uint8_t alpha) {
    if (g_draw_n >= MAX_DRAW_PTS) return;
    if (x < 4 || x >= TAPP_SCREEN_W - 4 || y < 4 || y >= TAPP_SCREEN_H - 4) return;
    g_draw_buf[g_draw_n].x     = (int16_t)x;
    g_draw_buf[g_draw_n].y     = (int16_t)y;
    g_draw_buf[g_draw_n].color = color;
    g_draw_buf[g_draw_n].size  = size;
    g_draw_buf[g_draw_n].alpha = alpha;
    g_draw_n++;
}

static void spawn_sparks(float cx, float cy, int count, uint16_t c1, uint16_t c2, float speed, int16_t life) {
    int spawned = 0;
    for (int i = 0; i < MAX_SPARKS && spawned < count; i++) {
        if (g_sparks[i].life > 0) continue;
        float ang = (float)(rand_u32() % 628u) * 0.01f;
        /* Cheap sin/cos approx via quarter-wave */
        float vx = (float)((int32_t)(rand_u32() % 200u) - 100) * 0.01f;
        float vy = (float)((int32_t)(rand_u32() % 200u) - 120) * 0.01f;
        (void)ang;
        g_sparks[i].x     = cx + vx * 6.0f;
        g_sparks[i].y     = cy + vy * 6.0f;
        g_sparks[i].vx    = vx * speed;
        g_sparks[i].vy    = vy * speed;
        g_sparks[i].color = (spawned & 1) ? c1 : c2;
        g_sparks[i].size  = (spawned % 3 == 0) ? 3 : 2;
        g_sparks[i].life  = life + (int16_t)(rand_u32() % 8u);
        if (i < UI_SPARK_CNT && g_page == PAGE_ARENA && g_spark_ui[i] > 0) {
            sys_ui_set_color(g_spark_ui[i], rgb565_to_hex(g_sparks[i].color));
            int32_t sz = (g_sparks[i].size >= 3) ? 9 : 6;
            sys_ui_set_size(g_spark_ui[i], sz, sz);
        }
        spawned++;
    }
}

static void draw_ring_fx(int32_t cx, int32_t cy, int32_t rad, uint16_t color, int32_t step_deg) {
    static const int8_t ctab[16] = { 100, 92, 71, 38, 0, -38, -71, -92, -100, -92, -71, -38, 0, 38, 71, 92 };
    static const int8_t stab[16] = { 0, 38, 71, 92, 100, 92, 71, 38, 0, -38, -71, -92, -100, -92, -71, -38 };
    int step = (step_deg > 1) ? 2 : 1;
    for (int i = 0; i < 16; i += step) {
        int32_t x = cx + (rad * ctab[i]) / 100;
        int32_t y = cy + (rad * stab[i]) / 100;
        push_pt(x, y, color, 2, 230);
    }
}

static void draw_shield_arc(int32_t cx, int32_t cy, int32_t facing_right) {
    static const int8_t dx_t[7] = { 42, 48, 52, 54, 52, 48, 42 };
    static const int8_t dy_t[7] = { -30, -20, -10, 0, 10, 20, 30 };
    uint16_t c1 = tapp_rgb565(56, 189, 248);
    uint16_t c2 = tapp_rgb565(186, 230, 253);
    for (int i = 0; i < 7; i++) {
        int32_t sx = cx + (facing_right ? dx_t[i] : -dx_t[i]);
        int32_t sy = cy + dy_t[i];
        push_pt(sx, sy, (i & 1) ? c1 : c2, 4, 240);
    }
}

static void render_canvas_frame(void) {
    if (g_page != PAGE_HOME && g_page != PAGE_ARENA) {
        sys_gfx_canvas_fade(0);
        return;
    }

    g_draw_n = 0;

    if (g_page == PAGE_HOME) {
        /* Warm ceramic jar glow behind top-down PNG cricket showcase */
        sys_gfx_canvas_fade(175);
        int32_t bob = ((g_tick / 10u) & 1u) ? -2 : 2;
        if (g_home_img > 0) {
            sys_ui_set_pos(g_home_img, 165, 68 + bob, 0);
        }
        if ((g_tick % 10u) == 0u) {
            spawn_sparks(233.0f, 124.0f, 1, g_species[g_my_sp].wing_col,
                         tapp_rgb565(250, 204, 21), 1.4f, 16);
        }
    } else if (g_page == PAGE_ARENA) {
        sys_gfx_canvas_fade(192);

        /* Base top-left coords for 136x112 top-down PNG sprites inside 340x190 jar */
        int32_t me_x = 80,  opp_x = 250;
        int32_t me_y = 142, opp_y = 142;
        int32_t shake_x = 0, shake_y = 0;

        if (g_anim_frame > 0) {
            int32_t f = 32 - g_anim_frame;
            if (f < 7) {
                /* Phase 1: Wind-up pull back */
                me_x  -= f * 2;
                opp_x += f * 2;
            } else if (f < 14) {
                /* Phase 2: Fast dart forward to lock jaws head-to-head! */
                int32_t t = f - 7; /* 0..6 */
                me_x  = 66 + t * 12;
                opp_x = 264 - t * 12;
                int32_t wiggle = (t & 1) ? -3 : 3;
                me_y  += wiggle;
                opp_y -= wiggle;
            } else if (f < 21) {
                /* Phase 3: Head-to-head jaw lock + intense shake! */
                if (f == 14 && g_pend_impact) {
                    apply_round_impact();
                }
                me_x = 134;
                opp_x = 196;
                shake_x = ((f & 1) ? 5 : -5);
                shake_y = ((f & 2) ? 4 : -4);
            } else {
                /* Phase 4: Recoil scuttle back */
                int32_t t = f - 21; /* 0..10 */
                me_x  = 134 - (t * 54) / 10;
                opp_x = 196 + (t * 54) / 10;
            }
            g_anim_frame--;
        } else {
            int32_t idle = ((g_tick / 12u) & 1u) ? -2 : 2;
            if (g_me.hp > 0)  me_y  += idle;
            else              me_y  = 148;
            if (g_opp.hp > 0) opp_y -= idle;
            else              opp_y = 148;
        }

        if (g_hit_me_fx > 0)  { shake_x += (g_hit_me_fx & 1) ? -3 : 3; g_hit_me_fx--; }
        if (g_hit_opp_fx > 0) { shake_x += (g_hit_opp_fx & 1) ? 3 : -3; g_hit_opp_fx--; }

        if (g_ar_me_img > 0)  sys_ui_set_pos(g_ar_me_img,  me_x + shake_x,  me_y + shake_y,  0);
        if (g_ar_opp_img > 0) sys_ui_set_pos(g_ar_opp_img, opp_x + shake_x, opp_y + shake_y, 0);

        int32_t me_cx = me_x + 68, me_cy = me_y + 56;
        int32_t opp_cx = opp_x + 68, opp_cy = opp_y + 56;

        if (g_shield_me > 0)  { draw_shield_arc(me_cx, me_cy, 1); g_shield_me--; }
        if (g_shield_opp > 0) { draw_shield_arc(opp_cx, opp_cy, 0); g_shield_opp--; }

        if (g_wave_me > 0) {
            draw_ring_fx(me_cx + 22, me_cy - 6, (18 - g_wave_me) * 5 + 16, tapp_rgb565(192, 132, 252), 1);
            g_wave_me--;
        }
        if (g_wave_opp > 0) {
            draw_ring_fx(opp_cx - 22, opp_cy - 6, (18 - g_wave_opp) * 5 + 16, tapp_rgb565(192, 132, 252), 1);
            g_wave_opp--;
        }
        if (g_ult_fx > 0) {
            int32_t r = (20 - g_ult_fx) * 6 + 18;
            draw_ring_fx(233, 198, r, tapp_rgb565(250, 204, 21), 1);
            draw_ring_fx(233, 198, r / 2, tapp_rgb565(254, 240, 138), 2);
            g_ult_fx--;
        }

        /* Swirling dizzy stars above knocked-out loser! */
        if (g_battle_over && (g_tick % 6u) == 0u) {
            if (g_opp.hp <= 0) {
                spawn_sparks((float)(opp_cx - 10), (float)(opp_y + 18), 2,
                             tapp_rgb565(250, 204, 21), tapp_rgb565(255, 255, 255), 1.6f, 14);
            }
            if (g_me.hp <= 0) {
                spawn_sparks((float)(me_cx + 10), (float)(me_y + 18), 2,
                             tapp_rgb565(250, 204, 21), tapp_rgb565(255, 255, 255), 1.6f, 14);
            }
        }

        /* Full-Rage golden aura around your cricket */
        if (!g_battle_over && g_me.rage >= 100 && (g_tick % 4u) == 0u) {
            spawn_sparks((float)me_cx, (float)(me_cy + 14), 2,
                         tapp_rgb565(250, 204, 21), tapp_rgb565(251, 146, 60), 2.2f, 12);
        }
    }

    for (int i = 0; i < MAX_SPARKS; i++) {
        if (g_sparks[i].life <= 0) continue;
        g_sparks[i].x += g_sparks[i].vx;
        g_sparks[i].y += g_sparks[i].vy;
        g_sparks[i].vy += 0.14f;
        g_sparks[i].vx *= 0.96f;
        g_sparks[i].life--;
        if (i < UI_SPARK_CNT && g_page == PAGE_ARENA && g_spark_ui[i] > 0) {
            if (g_sparks[i].life > 0) {
                sys_ui_set_pos(g_spark_ui[i], (int32_t)g_sparks[i].x - 3, (int32_t)g_sparks[i].y - 3, 0);
            } else {
                sys_ui_set_pos(g_spark_ui[i], -30, -30, 0);
            }
        }
        uint8_t a = (g_sparks[i].life > 8) ? 255 : (uint8_t)(g_sparks[i].life * 28);
        push_pt((int32_t)g_sparks[i].x, (int32_t)g_sparks[i].y,
                g_sparks[i].color, g_sparks[i].size, a);
    }

    if (g_draw_n > 0) {
        sys_gfx_render_particles(g_draw_buf, g_draw_n * (int32_t)sizeof(tapp_particle_t));
    }
}

/* ============================================================================
 * Persistence & Game Logic
 * ========================================================================== */
static void save_profile(void) {
    char buf[16];
    int_to_str(g_my_sp, buf);  sys_sys_storage_set("sp", buf);
    int_to_str(g_my_lv, buf);  sys_sys_storage_set("lv", buf);
    int_to_str(g_wins, buf);   sys_sys_storage_set("wins", buf);
    int_to_str(g_losses, buf); sys_sys_storage_set("losses", buf);
}

static void load_profile(void) {
    char buf[16];
    if (sys_sys_storage_get("sp", buf, sizeof(buf)) > 0)     g_my_sp = str_to_int(buf) & 3;
    if (sys_sys_storage_get("lv", buf, sizeof(buf)) > 0)     g_my_lv = str_to_int(buf);
    if (sys_sys_storage_get("wins", buf, sizeof(buf)) > 0)   g_wins = str_to_int(buf);
    if (sys_sys_storage_get("losses", buf, sizeof(buf)) > 0) g_losses = str_to_int(buf);
    if (g_my_lv < 1) g_my_lv = 1;
}

static void init_fighter(fighter_t *f, int32_t sp, int32_t lv) {
    if (sp < 0 || sp > 3) sp = 0;
    if (lv < 1) lv = 1;
    const species_t *s = &g_species[sp];
    f->sp     = sp;
    f->lv     = lv;
    f->max_hp = s->base_hp + (lv - 1) * 10;
    f->hp     = f->max_hp;
    f->atk    = s->base_atk + (lv - 1) * 2;
    f->def    = s->base_def + (lv - 1);
    f->crit   = s->base_crit;
    f->rage   = 20;
    f->buff   = 0;
}

static void close_net_all(void) {
    sys_lan_advertise_stop();
    sys_lan_scan_stop();
    sys_tcp_stop_listen();
    if (g_sock_id > 0) {
        sys_tcp_close(g_sock_id);
        g_sock_id = -1;
    }
}

static void refresh_home_ui(void) {
    if (g_page != PAGE_HOME) return;
    fighter_t tmp;
    init_fighter(&tmp, g_my_sp, g_my_lv);
    const species_t *s = &g_species[g_my_sp];

    if (g_home_img > 0) {
        sys_ui_set_image(g_home_img, g_spr_r[g_my_sp & 3]);
    }

    if (g_home_name > 0) {
        char buf[64]; int p = 0;
        app_s(buf, &p, "【"); app_s(buf, &p, s->rarity); app_s(buf, &p, "】");
        app_s(buf, &p, s->name); app_s(buf, &p, " "); app_i(buf, &p, g_my_lv); app_s(buf, &p, "级");
        sys_ui_set_text(g_home_name, buf);
        sys_ui_set_color(g_home_name, 0x0F172A);
    }
    if (g_home_stat > 0) {
        char buf[64]; int p = 0;
        app_s(buf, &p, "血量 "); app_i(buf, &p, tmp.max_hp);
        app_s(buf, &p, " · 攻击 "); app_i(buf, &p, tmp.atk);
        app_s(buf, &p, " · 防御 "); app_i(buf, &p, tmp.def);
        sys_ui_set_text(g_home_stat, buf);
    }
    if (g_home_rec > 0) {
        char buf[48]; int p = 0;
        app_s(buf, &p, "战绩："); app_i(buf, &p, g_wins);
        app_s(buf, &p, " 胜 "); app_i(buf, &p, g_losses); app_s(buf, &p, " 负");
        sys_ui_set_text(g_home_rec, buf);
    }
}

static void refresh_arena_ui(const char *log_msg, int32_t log_color) {
    if (g_page != PAGE_ARENA) return;
    int32_t me_pct  = (g_me.max_hp  > 0) ? (g_me.hp  * 100) / g_me.max_hp  : 0;
    int32_t opp_pct = (g_opp.max_hp > 0) ? (g_opp.hp * 100) / g_opp.max_hp : 0;
    if (me_pct < 0) me_pct = 0; if (me_pct > 100) me_pct = 100;
    if (opp_pct < 0) opp_pct = 0; if (opp_pct > 100) opp_pct = 100;

    if (g_ar_me_hp_arc > 0) {
        sys_ui_set_value(g_ar_me_hp_arc, me_pct);
        sys_ui_set_color(g_ar_me_hp_arc, me_pct <= 25 ? 0xEF4444 : (me_pct <= 50 ? 0xF59E0B : 0x10B981));
    }
    if (g_ar_opp_hp_arc > 0) {
        sys_ui_set_value(g_ar_opp_hp_arc, opp_pct);
        sys_ui_set_color(g_ar_opp_hp_arc, opp_pct <= 25 ? 0xF59E0B : 0xEF4444);
    }
    if (g_ar_me_hp > 0) {
        char buf[32]; int p = 0;
        app_s(buf, &p, "我 "); app_i(buf, &p, g_me.hp);
        sys_ui_set_text(g_ar_me_hp, buf);
    }
    if (g_ar_opp_hp > 0) {
        char buf[32]; int p = 0;
        app_s(buf, &p, "敌 "); app_i(buf, &p, g_opp.hp);
        sys_ui_set_text(g_ar_opp_hp, buf);
    }
    if (g_ar_me_rage > 0) {
        char buf[48]; int p = 0;
        app_s(buf, &p, "怒气 "); app_i(buf, &p, g_me.rage);
        app_s(buf, &p, "%（喊声助威可充能）");
        sys_ui_set_text(g_ar_me_rage, buf);
        sys_ui_set_color(g_ar_me_rage, g_me.rage >= 100 ? 0xB45309 : 0x1D4ED8);
    }
    if (g_ar_bite_btn > 0 && !g_battle_over) {
        if (g_me.rage >= 100) {
            sys_ui_set_text(g_ar_bite_btn, "金牙绝招!");
            sys_ui_set_color(g_ar_bite_btn, 0xD97706);
        } else {
            sys_ui_set_text(g_ar_bite_btn, "撕咬");
            sys_ui_set_color(g_ar_bite_btn, 0xDC2626);
        }
    }
    if (log_msg && g_ar_log > 0) {
        sys_ui_set_text(g_ar_log, log_msg);
        sys_ui_set_color(g_ar_log, log_color);
    }
}

static void resolve_round(void) {
    int32_t m1 = g_my_move;
    int32_t m2 = g_opp_move;
    g_last_m1 = m1;
    g_last_m2 = m2;
    g_my_move = SKILL_NONE;
    g_opp_move = SKILL_NONE;

    g_anim_frame = 32;
    g_pend_impact = 1;
    g_pend_sfx = 1;
    g_pend_spark = 1;
    if (m1 == SKILL_GUARD) g_shield_me = 22;
    if (m2 == SKILL_GUARD) g_shield_opp = 22;
    if (m1 == SKILL_CHIRP) g_wave_me = 18;
    if (m2 == SKILL_CHIRP) g_wave_opp = 18;

    int32_t dmg_to_opp = 0;
    int32_t dmg_to_me  = 0;
    int p = 0;
    g_pend_msg[0] = '\0';

    int32_t my_atk  = g_me.atk  + (g_me.buff ? 8 : 0);
    int32_t opp_atk = g_opp.atk + (g_opp.buff ? 8 : 0);
    g_me.buff = 0;
    g_opp.buff = 0;

    if (m1 == SKILL_ULT) {
        g_me.rage = 0;
        g_ult_fx = 20;
        dmg_to_opp = (my_atk * 18) / 10;
        app_s(g_pend_msg, &p, "金牙必杀！造成 ");
        g_pend_spark = 4;
    } else if (m1 == SKILL_BITE && m2 == SKILL_CHIRP) {
        dmg_to_opp = (my_atk * 14) / 10 - g_opp.def / 2;
        app_s(g_pend_msg, &p, "撕咬克鸣叫！伤害 ");
        g_pend_spark = 2;
    } else if (m1 == SKILL_BITE && m2 == SKILL_GUARD) {
        dmg_to_opp = 4;
        dmg_to_me = 10;
        app_s(g_pend_msg, &p, "被格挡！遭反震 -10");
        g_pend_spark = 3;
    } else if (m1 == SKILL_GUARD && m2 == SKILL_BITE) {
        dmg_to_me = 4;
        dmg_to_opp = 10;
        app_s(g_pend_msg, &p, "成功反震！伤害 ");
        g_pend_spark = 3;
    } else if (m1 == SKILL_CHIRP && m2 == SKILL_GUARD) {
        dmg_to_opp = my_atk;
        g_me.rage += 35;
        g_me.buff = 1;
        app_s(g_pend_msg, &p, "鸣叫破防！伤害 ");
        g_pend_sfx = 2;
        g_pend_spark = 5;
    } else if (m1 == SKILL_CHIRP && m2 == SKILL_BITE) {
        dmg_to_me = (opp_atk * 14) / 10 - g_me.def / 2;
        app_s(g_pend_msg, &p, "鸣叫被打断！受损 ");
        app_i(g_pend_msg, &p, dmg_to_me);
        g_pend_spark = 2;
    } else if (m1 == SKILL_CHIRP && m2 == SKILL_CHIRP) {
        g_me.rage += 25; g_me.buff = 1;
        g_opp.rage += 25; g_opp.buff = 1;
        app_s(g_pend_msg, &p, "双方齐鸣！怒气大增");
        g_pend_sfx = 2;
        g_pend_spark = 0;
    } else if (m1 == SKILL_GUARD && m2 == SKILL_GUARD) {
        g_me.rage += 15; g_opp.rage += 15;
        app_s(g_pend_msg, &p, "双方僵持！各自蓄力");
        g_pend_sfx = 2;
        g_pend_spark = 0;
    } else {
        dmg_to_opp = my_atk - g_opp.def / 2;
        dmg_to_me  = opp_atk - g_me.def / 2;
        app_s(g_pend_msg, &p, "正面对咬！造成 ");
        g_pend_spark = 1;
    }

    if (m2 == SKILL_ULT) {
        g_opp.rage = 0;
        g_ult_fx = 20;
        dmg_to_me = (opp_atk * 18) / 10;
    }

    if (dmg_to_opp < 0) dmg_to_opp = 0;
    if (dmg_to_me < 0)  dmg_to_me = 0;

    g_pend_dmg_opp = dmg_to_opp;
    g_pend_dmg_me  = dmg_to_me;
    if (dmg_to_opp > 0 && m1 != SKILL_BITE + 99) {
        if (!(m1 == SKILL_BITE && m2 == SKILL_GUARD)) {
            app_i(g_pend_msg, &p, dmg_to_opp);
        }
    }
    refresh_arena_ui("双方蓄势冲锋...", 0x1E293B);
}

static void apply_round_impact(void) {
    g_pend_impact = 0;
    int32_t m1 = g_last_m1;
    int32_t m2 = g_last_m2;

    if (g_pend_spark == 4) {
        spawn_sparks(233.0f, 196.0f, 44, tapp_rgb565(250, 204, 21), tapp_rgb565(255, 255, 255), 6.2f, 22);
    } else if (g_pend_spark == 2) {
        spawn_sparks(238.0f, 196.0f, 28, tapp_rgb565(251, 146, 60), tapp_rgb565(250, 204, 21), 4.8f, 18);
    } else if (g_pend_spark == 3) {
        spawn_sparks(233.0f, 196.0f, 24, tapp_rgb565(56, 189, 248), tapp_rgb565(255, 255, 255), 4.2f, 16);
    } else if (g_pend_spark == 5) {
        spawn_sparks(245.0f, 196.0f, 26, tapp_rgb565(192, 132, 252), tapp_rgb565(244, 114, 182), 4.5f, 18);
    } else if (g_pend_spark == 1) {
        spawn_sparks(233.0f, 196.0f, 32, tapp_rgb565(250, 204, 21), tapp_rgb565(248, 113, 113), 5.0f, 18);
    }

    if (g_pend_dmg_opp > 0) g_hit_opp_fx = 18;
    if (g_pend_dmg_me > 0)  g_hit_me_fx  = 18;

    g_opp.hp -= g_pend_dmg_opp;
    g_me.hp  -= g_pend_dmg_me;
    if (g_opp.hp < 0) g_opp.hp = 0;
    if (g_me.hp < 0)  g_me.hp = 0;

    g_me.rage += 15;
    if (g_me.rage > 100) g_me.rage = 100;

    if (g_ar_callout > 0) {
        if (m1 == SKILL_ULT)                            { sys_ui_set_text(g_ar_callout, "金牙必杀!"); sys_ui_set_color(g_ar_callout, 0xD97706); }
        else if (m1 == SKILL_BITE && m2 == SKILL_CHIRP) { sys_ui_set_text(g_ar_callout, "暴击!");     sys_ui_set_color(g_ar_callout, 0xDC2626); }
        else if (m1 == SKILL_CHIRP && m2 == SKILL_GUARD){ sys_ui_set_text(g_ar_callout, "破防!");     sys_ui_set_color(g_ar_callout, 0x7C3AED); }
        else if (m1 == SKILL_GUARD && m2 == SKILL_BITE) { sys_ui_set_text(g_ar_callout, "反震!");     sys_ui_set_color(g_ar_callout, 0x0284C7); }
        else                                            { sys_ui_set_text(g_ar_callout, "交锋!");     sys_ui_set_color(g_ar_callout, 0xB45309); }
        sys_ui_set_pos(g_ar_callout, 204, 124, 0);
        sys_ui_set_pos(g_ar_callout, 204, 108, 280);
    }

    if (g_opp.hp <= 0 || g_me.hp <= 0) {
        g_battle_over = 1;
        if (g_opp.hp <= 0 && g_ar_opp_img > 0) sys_ui_set_image(g_ar_opp_img, g_spr_kl[g_opp.sp & 3]);
        if (g_me.hp <= 0 && g_ar_me_img > 0)   sys_ui_set_image(g_ar_me_img, g_spr_kr[g_me.sp & 3]);
        if (g_opp.hp <= 0 && g_me.hp > 0) {
            g_wins++;
            if (g_wins % 2 == 0) g_my_lv++;
            save_profile();
            spawn_sparks(233.0f, 190.0f, 50, tapp_rgb565(52, 211, 153), tapp_rgb565(250, 204, 21), 5.5f, 26);
            sys_audio_play_asset("assets/win.wav");
            refresh_arena_ui("大获全胜！爱虫晋级", 0x047857);
        } else if (g_me.hp <= 0 && g_opp.hp > 0) {
            g_losses++;
            save_profile();
            sys_audio_play_asset("assets/ko.wav");
            refresh_arena_ui("惜败！重整旗鼓再战", 0xB91C1C);
        } else {
            sys_audio_play_asset("assets/ko.wav");
            refresh_arena_ui("势均力敌！双双倒地", 0xB45309);
        }
        if (g_ar_bite_btn > 0) {
            sys_ui_set_text(g_ar_bite_btn, "再来一局");
            sys_ui_set_color(g_ar_bite_btn, 0x2563EB);
        }
    } else {
        if (g_pend_sfx == 2) sys_audio_play_asset("assets/chirp.wav");
        else if (g_pend_sfx == 1) sys_audio_play_asset("assets/clash.wav");
        refresh_arena_ui(g_pend_msg, 0x1E293B);
    }
}

static void send_tcp_line(const char *line) {
    if (g_sock_id > 0) sys_tcp_send(g_sock_id, line, str_len(line));
}

static void start_battle(int32_t opp_sp, int32_t opp_lv) {
    init_fighter(&g_me, g_my_sp, g_my_lv);
    init_fighter(&g_opp, opp_sp, opp_lv);
    g_my_move = SKILL_NONE;
    g_opp_move = SKILL_NONE;
    g_battle_over = 0;
    g_anim_frame = 0;
    sys_router_push(PAGE_ARENA, 0);
}

static void refresh_room_buttons(void) {
    if (g_page != PAGE_FIND) return;
    if (g_find_st_lbl > 0) {
        char msg[48]; int p = 0;
        if (g_peer_count == 0) app_s(msg, &p, "正在搜索附近斗蟋房...");
        else { app_s(msg, &p, "发现 "); app_i(msg, &p, g_peer_count); app_s(msg, &p, " 个房间"); }
        sys_ui_set_text(g_find_st_lbl, msg);
    }
    for (int i = 0; i < 4; i++) {
        if (g_find_btns[i] <= 0) continue;
        if (i < g_peer_count) {
            char lbl[96]; int p = 0;
            app_s(lbl, &p, g_peer_room[i]);
            app_s(lbl, &p, " · ");
            app_s(lbl, &p, g_peer_meta[i]);
            sys_ui_set_text(g_find_btns[i], lbl);
            sys_ui_set_color(g_find_btns[i], 0x1E3A8A);
        } else {
            sys_ui_set_text(g_find_btns[i], "暂无房间");
            sys_ui_set_color(g_find_btns[i], 0x1E293B);
        }
    }
}

static void refresh_pin_ui(void) {
    if (g_page != PAGE_PIN || g_pin_disp_lbl <= 0) return;
    char buf[32] = "密码：";
    int p = str_len(buf);
    for (int i = 0; i < 4; i++) {
        buf[p++] = (i < g_pin_len) ? g_pin_input[i] : '_';
        buf[p++] = ' ';
    }
    buf[p] = '\0';
    sys_ui_set_text(g_pin_disp_lbl, buf);
}

static void start_host_room(void) {
    close_net_all();
    g_is_online = 1;
    g_is_host = 1;
    g_host_port = sys_tcp_listen(18188, CB_TCP_HOST);
    if (g_host_port > 0) {
        char rname[32]; int p = 0;
        app_s(rname, &p, "斗蟋房#"); app_i(rname, &p, g_host_port % 100);
        char meta[64]; p = 0;
        app_s(meta, &p, g_species[g_my_sp].name);
        app_s(meta, &p, " "); app_i(meta, &p, g_my_lv); app_s(meta, &p, "级");
        sys_lan_advertise_start(rname, g_host_port, meta);
    }
}

TAPP_EXPORT void app_on_launch(void) {
    init_species_table();
    sys_gfx_canvas_init(TAPP_SCREEN_W, TAPP_SCREEN_H);
    g_rng = (uint32_t)sys_sys_get_time_ms() ^ 0xC121C4E7u;
    if (g_rng == 0) g_rng = 1;
    load_profile();
}

TAPP_EXPORT void app_on_destroy(void) {
    close_net_all();
    sys_audio_mic_stop();
}

TAPP_EXPORT void page_on_load(int32_t page_id, int32_t param) {
    (void)param;
    g_page = page_id;

    if (page_id == PAGE_HOME) {
        close_net_all();
        sys_audio_mic_stop();

        sys_ui_create_image(0, 0, "assets/jar_bg.png");

        int32_t t = sys_ui_create_label(0, 0, "电子斗蛐蛐");
        sys_ui_set_align(t, TAPP_ALIGN_TOP_MID, 0, 44);
        sys_ui_set_color(t, 0x78350F);

        g_home_img  = sys_ui_create_image(165, 68, g_spr_r[g_my_sp & 3]);
        g_home_name = sys_ui_create_label(0, 0, "");
        sys_ui_set_align(g_home_name, TAPP_ALIGN_TOP_MID, 0, 178);
        g_home_stat = sys_ui_create_label(0, 0, "");
        sys_ui_set_align(g_home_stat, TAPP_ALIGN_TOP_MID, 0, 200);
        sys_ui_set_color(g_home_stat, 0x1E293B);
        g_home_rec  = sys_ui_create_label(0, 0, "");
        sys_ui_set_align(g_home_rec, TAPP_ALIGN_TOP_MID, 0, 222);
        sys_ui_set_color(g_home_rec, 0x475569);

        int32_t b1 = sys_ui_create_button(0, 0, 130, 42, "创建房间");
        sys_ui_set_align(b1, TAPP_ALIGN_TOP_MID, -70, 250);
        sys_ui_set_radius(b1, TAPP_RADIUS_CIRCLE);
        sys_ui_set_color(b1, 0xD97706); sys_ui_on_click(b1, CB_HOME_HOST);

        int32_t b2 = sys_ui_create_button(0, 0, 130, 42, "寻找对手");
        sys_ui_set_align(b2, TAPP_ALIGN_TOP_MID, 70, 250);
        sys_ui_set_radius(b2, TAPP_RADIUS_CIRCLE);
        sys_ui_set_color(b2, 0x2563EB); sys_ui_on_click(b2, CB_HOME_FIND);

        int32_t b3 = sys_ui_create_button(0, 0, 130, 40, "单人挑战");
        sys_ui_set_align(b3, TAPP_ALIGN_TOP_MID, -70, 302);
        sys_ui_set_radius(b3, TAPP_RADIUS_CIRCLE);
        sys_ui_set_color(b3, 0x059669); sys_ui_on_click(b3, CB_HOME_SOLO);

        int32_t b4 = sys_ui_create_button(0, 0, 130, 40, "野外捉虫");
        sys_ui_set_align(b4, TAPP_ALIGN_TOP_MID, 70, 302);
        sys_ui_set_radius(b4, TAPP_RADIUS_CIRCLE);
        sys_ui_set_color(b4, 0x7C3AED); sys_ui_on_click(b4, CB_HOME_CATCH);

        int32_t bx = sys_ui_create_button(0, 0, 124, 34, "退出");
        sys_ui_set_align(bx, TAPP_ALIGN_TOP_MID, 0, 356);
        sys_ui_set_radius(bx, TAPP_RADIUS_CIRCLE);
        sys_ui_set_color(bx, 0x475569); sys_ui_on_click(bx, CB_HOME_EXIT);

        refresh_home_ui();
    } else if (page_id == PAGE_HOST) {
        g_host_pin = (int32_t)(1000u + (rand_u32() % 9000u));
        start_host_room();

        int32_t t = sys_ui_create_label(0, 0, "创建斗蟋房");
        sys_ui_set_align(t, TAPP_ALIGN_TOP_MID, 0, 50);
        sys_ui_set_color(t, 0xFACC15);

        int32_t card = sys_ui_create_rect(0, 0, 260, 118, 0x0F172A);
        sys_ui_set_align(card, TAPP_ALIGN_TOP_MID, 0, 96);
        sys_ui_set_radius(card, 22);
        sys_ui_set_border(card, 1, 0x1E2E4A, 255);

        char pbuf[32]; int p = 0;
        app_s(pbuf, &p, "房间码："); app_i(pbuf, &p, g_host_pin);
        g_host_pin_lbl = sys_ui_create_label(0, 0, pbuf);
        sys_ui_set_align(g_host_pin_lbl, TAPP_ALIGN_TOP_MID, 0, 124);
        sys_ui_set_color(g_host_pin_lbl, 0x38BDF8);

        g_host_st_lbl = sys_ui_create_label(0, 0,
            g_host_port > 0 ? "等待挑战者输入房间码加入..." : "端口监听失败！");
        sys_ui_set_align(g_host_st_lbl, TAPP_ALIGN_TOP_MID, 0, 168);
        sys_ui_set_color(g_host_st_lbl, 0x94A3B8);

        int32_t bpin = sys_ui_create_button(0, 0, 176, 42, "刷新房间码");
        sys_ui_set_align(bpin, TAPP_ALIGN_TOP_MID, 0, 240);
        sys_ui_set_radius(bpin, TAPP_RADIUS_CIRCLE);
        sys_ui_set_color(bpin, 0x2563EB); sys_ui_on_click(bpin, CB_HOST_NEWPIN);

        int32_t bc = sys_ui_create_button(0, 0, 144, 40, "取消返回");
        sys_ui_set_align(bc, TAPP_ALIGN_TOP_MID, 0, 300);
        sys_ui_set_radius(bc, TAPP_RADIUS_CIRCLE);
        sys_ui_set_color(bc, 0x334155); sys_ui_on_click(bc, CB_HOST_CANCEL);
    } else if (page_id == PAGE_FIND) {
        close_net_all();
        g_peer_count = 0;
        sys_lan_scan_start(CB_LAN_SCAN);

        int32_t t = sys_ui_create_label(0, 0, "搜索附近房间");
        sys_ui_set_align(t, TAPP_ALIGN_TOP_MID, 0, 48);
        sys_ui_set_color(t, 0x38BDF8);

        g_find_st_lbl = sys_ui_create_label(0, 0, "正在搜索局域网房间...");
        sys_ui_set_align(g_find_st_lbl, TAPP_ALIGN_TOP_MID, 0, 74);
        sys_ui_set_color(g_find_st_lbl, 0x94A3B8);

        for (int i = 0; i < 4; i++) {
            int32_t rw = (i == 0 || i == 3) ? 276 : 306;
            g_find_btns[i] = sys_ui_create_button(0, 0, rw, 46, "暂无房间");
            sys_ui_set_align(g_find_btns[i], TAPP_ALIGN_TOP_MID, 0, 106 + i * 56);
            sys_ui_set_radius(g_find_btns[i], 20);
            sys_ui_set_color(g_find_btns[i], 0x0F172A);
            sys_ui_set_border(g_find_btns[i], 1, 0x1E2E4A, 255);
            sys_ui_on_click(g_find_btns[i], CB_FIND_ROOM0 + i);
        }

        int32_t bb = sys_ui_create_button(0, 0, 136, 38, "← 返回");
        sys_ui_set_align(bb, TAPP_ALIGN_TOP_MID, 0, 348);
        sys_ui_set_radius(bb, TAPP_RADIUS_CIRCLE);
        sys_ui_set_color(bb, 0x334155); sys_ui_on_click(bb, CB_FIND_BACK);
    } else if (page_id == PAGE_PIN) {
        g_pin_len = 0;
        g_pin_input[0] = '\0';

        int32_t t = sys_ui_create_label(0, 0, "输入 4 位房间码");
        sys_ui_set_align(t, TAPP_ALIGN_TOP_MID, 0, 44);
        sys_ui_set_color(t, 0xFACC15);

        g_pin_disp_lbl = sys_ui_create_label(0, 0, "密码：_ _ _ _");
        sys_ui_set_align(g_pin_disp_lbl, TAPP_ALIGN_TOP_MID, 0, 70);
        sys_ui_set_color(g_pin_disp_lbl, 0x38BDF8);

        g_pin_err_lbl = sys_ui_create_label(0, 0, "");
        sys_ui_set_align(g_pin_err_lbl, TAPP_ALIGN_TOP_MID, 0, 94);
        sys_ui_set_color(g_pin_err_lbl, 0xF87171);

        static const char *d_lbl[10] = { "0","1","2","3","4","5","6","7","8","9" };
        for (int d = 1; d <= 9; d++) {
            int r = (d - 1) / 3;
            int c = (d - 1) % 3;
            int32_t b = sys_ui_create_button(124 + c * 76, 118 + r * 52, 66, 44, d_lbl[d]);
            sys_ui_set_radius(b, TAPP_RADIUS_CIRCLE);
            sys_ui_set_color(b, 0x1E293B);
            sys_ui_on_click(b, CB_PIN_DIGIT0 + d);
        }
        int32_t bdel = sys_ui_create_button(124, 274, 66, 44, "退格");
        sys_ui_set_radius(bdel, TAPP_RADIUS_CIRCLE);
        sys_ui_set_color(bdel, 0x475569); sys_ui_on_click(bdel, CB_PIN_DEL);

        int32_t b0 = sys_ui_create_button(200, 274, 66, 44, "0");
        sys_ui_set_radius(b0, TAPP_RADIUS_CIRCLE);
        sys_ui_set_color(b0, 0x1E293B); sys_ui_on_click(b0, CB_PIN_DIGIT0);

        int32_t bgo = sys_ui_create_button(276, 274, 66, 44, "加入");
        sys_ui_set_radius(bgo, TAPP_RADIUS_CIRCLE);
        sys_ui_set_color(bgo, 0x059669); sys_ui_on_click(bgo, CB_PIN_JOIN);

        int32_t bbk = sys_ui_create_button(0, 0, 128, 36, "← 返回");
        sys_ui_set_align(bbk, TAPP_ALIGN_TOP_MID, 0, 336);
        sys_ui_set_radius(bbk, TAPP_RADIUS_CIRCLE);
        sys_ui_set_color(bbk, 0x334155); sys_ui_on_click(bbk, CB_PIN_BACK);
    } else if (page_id == PAGE_ARENA) {
        sys_audio_mic_start();

        sys_ui_create_image(0, 0, "assets/jar_bg.png");

        /* Top-left & Top-right curved bezel HP arcs hugging circular rim */
        g_ar_me_hp_arc = sys_ui_create_arc(0, 0, 446, 0, 100);
        sys_ui_set_align(g_ar_me_hp_arc, TAPP_ALIGN_CENTER, 0, 0);
        sys_ui_set_arc_style(g_ar_me_hp_arc, 10, 0x3A2A1A, 192, -62);
        sys_ui_set_color(g_ar_me_hp_arc, 0x10B981);

        g_ar_opp_hp_arc = sys_ui_create_arc(0, 0, 446, 0, 100);
        sys_ui_set_align(g_ar_opp_hp_arc, TAPP_ALIGN_CENTER, 0, 0);
        sys_ui_set_arc_style(g_ar_opp_hp_arc, 10, 0x3A2A1A, 286, 62);
        sys_ui_set_color(g_ar_opp_hp_arc, 0xEF4444);

        g_ar_me_hp  = sys_ui_create_label(0, 0, "");
        sys_ui_set_align(g_ar_me_hp, TAPP_ALIGN_TOP_MID, -88, 52);
        sys_ui_set_color(g_ar_me_hp, 0x047857);

        g_ar_opp_hp = sys_ui_create_label(0, 0, "");
        sys_ui_set_align(g_ar_opp_hp, TAPP_ALIGN_TOP_MID, 88, 52);
        sys_ui_set_color(g_ar_opp_hp, 0xB91C1C);

        g_ar_me_rage = sys_ui_create_label(0, 0, "");
        sys_ui_set_align(g_ar_me_rage, TAPP_ALIGN_TOP_MID, 0, 74);

        g_ar_log = sys_ui_create_label(0, 0, "请选择招式：撕咬 / 防守 / 鸣叫");
        sys_ui_set_align(g_ar_log, TAPP_ALIGN_TOP_MID, 0, 98);
        sys_ui_set_color(g_ar_log, 0x78350F);

        g_ar_me_img  = sys_ui_create_image(76,  144, g_spr_r[g_me.sp & 3]);
        g_ar_opp_img = sys_ui_create_image(254, 144, g_spr_l[g_opp.sp & 3]);
        for (int i = 0; i < UI_SPARK_CNT; i++) {
            g_spark_ui[i] = sys_ui_create_rect(-30, -30, 7, 7, 0xFACC15);
            sys_ui_set_radius(g_spark_ui[i], TAPP_RADIUS_CIRCLE);
            g_sparks[i].life = 0;
        }
        g_ar_callout = sys_ui_create_label(204, 120, "");

        /* Circular-safe bottom controls */
        g_ar_bite_btn = sys_ui_create_button(0, 0, 96, 42, "撕咬");
        sys_ui_set_align(g_ar_bite_btn, TAPP_ALIGN_TOP_MID, -104, 304);
        sys_ui_set_radius(g_ar_bite_btn, TAPP_RADIUS_CIRCLE);
        sys_ui_set_color(g_ar_bite_btn, 0xDC2626); sys_ui_on_click(g_ar_bite_btn, CB_ACT_BITE);

        int32_t b_grd = sys_ui_create_button(0, 0, 96, 42, "防守");
        sys_ui_set_align(b_grd, TAPP_ALIGN_TOP_MID, 0, 304);
        sys_ui_set_radius(b_grd, TAPP_RADIUS_CIRCLE);
        sys_ui_set_color(b_grd, 0x2563EB); sys_ui_on_click(b_grd, CB_ACT_GUARD);

        int32_t b_chp = sys_ui_create_button(0, 0, 96, 42, "鸣叫");
        sys_ui_set_align(b_chp, TAPP_ALIGN_TOP_MID, 104, 304);
        sys_ui_set_radius(b_chp, TAPP_RADIUS_CIRCLE);
        sys_ui_set_color(b_chp, 0x7C3AED); sys_ui_on_click(b_chp, CB_ACT_CHIRP);

        int32_t b_chr = sys_ui_create_button(0, 0, 104, 36, "助威 +");
        sys_ui_set_align(b_chr, TAPP_ALIGN_TOP_MID, -58, 358);
        sys_ui_set_radius(b_chr, TAPP_RADIUS_CIRCLE);
        sys_ui_set_color(b_chr, 0x059669); sys_ui_on_click(b_chr, CB_ACT_CHEER);

        int32_t bbk = sys_ui_create_button(0, 0, 104, 36, "撤退");
        sys_ui_set_align(bbk, TAPP_ALIGN_TOP_MID, 58, 358);
        sys_ui_set_radius(bbk, TAPP_RADIUS_CIRCLE);
        sys_ui_set_color(bbk, 0x475569); sys_ui_on_click(bbk, CB_ACT_BACK);

        refresh_arena_ui(NULL, 0xFACC15);
    }
}

TAPP_EXPORT void page_on_show(int32_t page_id) {
    g_page = page_id;
    if (page_id == PAGE_HOME) refresh_home_ui();
}

static void choose_skill(int32_t sk) {
    if (g_battle_over || g_anim_frame > 0) return;
    if (g_my_move != SKILL_NONE) return;

    if (sk == SKILL_BITE && g_me.rage >= 100) sk = SKILL_ULT;
    g_my_move = sk;

    if (!g_is_online) {
        g_opp_move = (g_opp.rage >= 100) ? SKILL_ULT : (int32_t)(1u + (rand_u32() % 3u));
        resolve_round();
    } else {
        char line[32]; int p = 0;
        app_s(line, &p, "MOVE|"); app_i(line, &p, sk); app_s(line, &p, "\n");
        send_tcp_line(line);
        if (g_opp_move != SKILL_NONE) resolve_round();
        else refresh_arena_ui("已出招！等待对手出招...", 0x1D4ED8);
    }
}

TAPP_EXPORT void on_ui_event(int32_t cb_id, int32_t event_type) {
    (void)event_type;

    if (cb_id == CB_HOME_HOST) {
        sys_router_push(PAGE_HOST, 0);
    } else if (cb_id == CB_HOME_FIND) {
        sys_router_push(PAGE_FIND, 0);
    } else if (cb_id == CB_HOME_SOLO) {
        g_is_online = 0;
        start_battle((int32_t)(rand_u32() % 4u), g_my_lv);
    } else if (cb_id == CB_HOME_CATCH) {
        uint32_t r = rand_u32() % 100u;
        g_my_sp = (r < 18u) ? 3 : ((r < 48u) ? 2 : ((r < 76u) ? 1 : 0));
        g_my_lv = 1;
        save_profile();
        spawn_sparks(233.0f, 124.0f, 28, g_species[g_my_sp].wing_col,
                     tapp_rgb565(255, 255, 255), 4.0f, 20);
        sys_audio_play_asset("assets/chirp.wav");
        refresh_home_ui();
    } else if (cb_id == CB_HOME_EXIT) {
        sys_sys_exit();
    } else if (cb_id == CB_HOST_NEWPIN) {
        g_host_pin = (int32_t)(1000u + (rand_u32() % 9000u));
        char pbuf[32]; int p = 0;
        app_s(pbuf, &p, "房间码："); app_i(pbuf, &p, g_host_pin);
        if (g_host_pin_lbl > 0) sys_ui_set_text(g_host_pin_lbl, pbuf);
        sys_audio_play_tone(640, 45);
    } else if (cb_id == CB_HOST_CANCEL || cb_id == CB_FIND_BACK || cb_id == CB_PIN_BACK) {
        sys_router_pop();
    } else if (cb_id >= CB_FIND_ROOM0 && cb_id < CB_FIND_ROOM0 + 4) {
        int idx = cb_id - CB_FIND_ROOM0;
        if (idx < g_peer_count) {
            g_sel_room = idx;
            sys_router_push(PAGE_PIN, idx);
        }
    } else if (cb_id >= CB_PIN_DIGIT0 && cb_id <= CB_PIN_DIGIT0 + 9) {
        if (g_pin_len < 4) {
            g_pin_input[g_pin_len++] = (char)('0' + (cb_id - CB_PIN_DIGIT0));
            g_pin_input[g_pin_len] = '\0';
            refresh_pin_ui();
        }
    } else if (cb_id == CB_PIN_DEL) {
        if (g_pin_len > 0) { g_pin_input[--g_pin_len] = '\0'; refresh_pin_ui(); }
    } else if (cb_id == CB_PIN_JOIN) {
        if (g_pin_len < 4) {
            if (g_pin_err_lbl > 0) sys_ui_set_text(g_pin_err_lbl, "请输入完整 4 位房间码");
            return;
        }
        if (g_pin_err_lbl > 0) sys_ui_set_text(g_pin_err_lbl, "正在连接房间...");
        g_is_online = 1;
        g_is_host = 0;
        if (g_sock_id > 0) sys_tcp_close(g_sock_id);
        g_sock_id = sys_tcp_connect(g_peer_ip[g_sel_room], g_peer_port[g_sel_room], CB_TCP_GUEST);
    } else if (cb_id == CB_ACT_BITE) {
        if (g_battle_over) {
            if (!g_is_online) {
                init_fighter(&g_me, g_my_sp, g_my_lv);
                init_fighter(&g_opp, (int32_t)(rand_u32() % 4u), g_my_lv);
                g_battle_over = 0;
                if (g_ar_me_img > 0)  sys_ui_set_image(g_ar_me_img,  g_spr_r[g_me.sp & 3]);
                if (g_ar_opp_img > 0) sys_ui_set_image(g_ar_opp_img, g_spr_l[g_opp.sp & 3]);
                refresh_arena_ui("再战一局！请出招", 0x78350F);
            } else {
                send_tcp_line("REMATCH\n");
                init_fighter(&g_me, g_my_sp, g_my_lv);
                init_fighter(&g_opp, g_opp.sp, g_opp.lv);
                g_battle_over = 0;
                if (g_ar_me_img > 0)  sys_ui_set_image(g_ar_me_img,  g_spr_r[g_me.sp & 3]);
                if (g_ar_opp_img > 0) sys_ui_set_image(g_ar_opp_img, g_spr_l[g_opp.sp & 3]);
                refresh_arena_ui("已发起再战！请出招", 0x78350F);
            }
        } else {
            choose_skill(SKILL_BITE);
        }
    } else if (cb_id == CB_ACT_GUARD) {
        choose_skill(SKILL_GUARD);
    } else if (cb_id == CB_ACT_CHIRP) {
        choose_skill(SKILL_CHIRP);
    } else if (cb_id == CB_ACT_CHEER) {
        if (!g_battle_over && g_me.rage < 100) {
            g_me.rage += 12;
            if (g_me.rage > 100) g_me.rage = 100;
            spawn_sparks(152.0f, 206.0f, 10, tapp_rgb565(250, 204, 21), tapp_rgb565(56, 189, 248), 2.8f, 14);
            sys_audio_play_asset("assets/chirp.wav");
            refresh_arena_ui(NULL, 0x1D4ED8);
        }
    } else if (cb_id == CB_ACT_BACK) {
        close_net_all();
        sys_audio_mic_stop();
        sys_router_replace(PAGE_HOME, 0);
    }
}

TAPP_EXPORT void on_lan_event(int32_t cb_id, int32_t peer_count) {
    (void)cb_id;
    g_peer_count = (peer_count > 4) ? 4 : peer_count;
    for (int i = 0; i < g_peer_count; i++) {
        char raw[220];
        if (sys_lan_get_peer(i, raw, sizeof(raw)) > 0) {
            const char *p = raw;
            char port_s[16];
            p = next_field(p, g_peer_room[i], sizeof(g_peer_room[i]));
            p = next_field(p, g_peer_ip[i], sizeof(g_peer_ip[i]));
            p = next_field(p, port_s, sizeof(port_s));
            next_field(p, g_peer_meta[i], sizeof(g_peer_meta[i]));
            g_peer_port[i] = str_to_int(port_s);
        }
    }
    refresh_room_buttons();
}

TAPP_EXPORT void on_tcp_event(int32_t cb_id, int32_t sock_id, int32_t event_type, int32_t arg) {
    (void)arg;
    if (event_type == TAPP_TCP_ACCEPTED && cb_id == CB_TCP_HOST) {
        g_sock_id = sock_id;
        if (g_host_st_lbl > 0) sys_ui_set_text(g_host_st_lbl, "挑战者正在验证房间码...");
    } else if (event_type == TAPP_TCP_CONNECTED && cb_id == CB_TCP_GUEST) {
        char line[96]; int p = 0;
        app_s(line, &p, "JOIN|"); app_s(line, &p, g_pin_input);
        app_s(line, &p, "|"); app_i(line, &p, g_my_sp);
        app_s(line, &p, "|"); app_i(line, &p, g_my_lv);
        app_s(line, &p, "\n");
        send_tcp_line(line);
    } else if (event_type == TAPP_TCP_DATA) {
        char buf[192];
        int32_t n = sys_tcp_recv(sock_id, buf, sizeof(buf) - 1);
        if (n <= 0) return;
        buf[n] = '\0';

        if (str_starts(buf, "JOIN|") && g_is_host) {
            char pin_s[16], sp_s[16], lv_s[16];
            const char *p = buf + 5;
            p = next_field(p, pin_s, sizeof(pin_s));
            p = next_field(p, sp_s, sizeof(sp_s));
            next_field(p, lv_s, sizeof(lv_s));

            if (str_to_int(pin_s) != g_host_pin) {
                send_tcp_line("ERR|WRONG_PIN\n");
                sys_tcp_close(sock_id);
                g_sock_id = -1;
                if (g_host_st_lbl > 0) sys_ui_set_text(g_host_st_lbl, "已拒绝错误的房间码");
                return;
            }
            char ok[64]; int op = 0;
            app_s(ok, &op, "OK|"); app_i(ok, &op, g_my_sp);
            app_s(ok, &op, "|"); app_i(ok, &op, g_my_lv); app_s(ok, &op, "\n");
            send_tcp_line(ok);
            sys_lan_advertise_stop();
            sys_audio_play_tone(880, 80);
            start_battle(str_to_int(sp_s), str_to_int(lv_s));
        } else if (str_starts(buf, "ERR|") && !g_is_host) {
            if (g_pin_err_lbl > 0) sys_ui_set_text(g_pin_err_lbl, "房间码错误，请重试");
            sys_audio_play_tone(240, 120);
            g_pin_len = 0;
            refresh_pin_ui();
        } else if (str_starts(buf, "OK|") && !g_is_host) {
            char sp_s[16], lv_s[16];
            const char *p = buf + 3;
            p = next_field(p, sp_s, sizeof(sp_s));
            next_field(p, lv_s, sizeof(lv_s));
            sys_lan_scan_stop();
            sys_audio_play_tone(880, 80);
            start_battle(str_to_int(sp_s), str_to_int(lv_s));
        } else if (str_starts(buf, "MOVE|")) {
            g_opp_move = str_to_int(buf + 5);
            if (g_my_move != SKILL_NONE) resolve_round();
            else refresh_arena_ui("对手已出招！请快选择", 0xB45309);
        } else if (str_starts(buf, "REMATCH")) {
            init_fighter(&g_me, g_my_sp, g_my_lv);
            init_fighter(&g_opp, g_opp.sp, g_opp.lv);
            g_battle_over = 0;
            if (g_ar_me_img > 0)  sys_ui_set_image(g_ar_me_img,  g_spr_r[g_me.sp & 3]);
            if (g_ar_opp_img > 0) sys_ui_set_image(g_ar_opp_img, g_spr_l[g_opp.sp & 3]);
            refresh_arena_ui("对手发起再战！请出招", 0x1D4ED8);
        }
    } else if (event_type == TAPP_TCP_CLOSED || event_type == TAPP_TCP_ERROR) {
        if (g_page == PAGE_PIN && g_pin_err_lbl > 0) {
            sys_ui_set_text(g_pin_err_lbl, "连接房间失败");
        } else if (g_page == PAGE_ARENA) {
            refresh_arena_ui("对手已断开连接", 0xB91C1C);
        }
    }
}

TAPP_EXPORT void on_tick(uint32_t dt_ms) {
    (void)dt_ms;
    g_tick++;

    /* Mic voice cheer: shouting/blowing charges Rage with rising golden sparks! */
    if (g_page == PAGE_ARENA && !g_battle_over) {
        if (g_mic_cd > 0) g_mic_cd--;
        int32_t mic = sys_audio_mic_get_level();
        if (mic > 35 && g_mic_cd == 0 && g_me.rage < 100) {
            g_me.rage += 10;
            if (g_me.rage > 100) g_me.rage = 100;
            g_mic_cd = 12;
            spawn_sparks(152.0f, 206.0f, 10, tapp_rgb565(250, 204, 21), tapp_rgb565(251, 146, 60), 2.8f, 14);
            refresh_arena_ui(NULL, 0x38BDF8);
        }
    }

    render_canvas_frame();
}
