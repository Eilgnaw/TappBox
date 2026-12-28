#include "tapp_sdk.h"

#define GRID_N      4
#define CELL_SIZE   60
#define CELL_GAP    6
#define CELL_STRIDE (CELL_SIZE + CELL_GAP)
#define BOARD_SIZE  (GRID_N * CELL_SIZE + (GRID_N + 1) * CELL_GAP)
#define BOARD_X     ((TAPP_SCREEN_W - BOARD_SIZE) / 2)
#define BOARD_Y     96
#define CELL_X0     (BOARD_X + CELL_GAP)
#define CELL_Y0     (BOARD_Y + CELL_GAP)

#define SWIPE_MIN_PX 24

#define CB_NEW_GAME    1
#define CB_EXIT        2
#define CB_TOOL_NEW    10
#define CB_TOOL_EXIT   11
#define CB_TOOL_UP     12
#define CB_TOOL_LEFT   13
#define CB_TOOL_RIGHT  14
#define CB_TOOL_DOWN   15

static int32_t g_board[GRID_N][GRID_N];
static int32_t g_cell_rect[GRID_N][GRID_N];
static int32_t g_cell_lbl[GRID_N][GRID_N];

static int32_t g_score_lbl  = -1;
static int32_t g_best_lbl   = -1;
static int32_t g_status_lbl = -1;

static int32_t g_score = 0;
static int32_t g_best = 0;
static int32_t g_won = 0;
static int32_t g_game_over = 0;
static int32_t g_max_merged = 0;

static uint32_t g_rng = 0x2048CAFEu;

/* Swipe tracking */
static int32_t g_swiping = 0;
static int32_t g_start_x = 0;
static int32_t g_start_y = 0;
static int32_t g_last_x = 0;
static int32_t g_last_y = 0;

static uint32_t rand_u32(void) {
    uint32_t x = g_rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    g_rng = x;
    return x;
}

static int32_t abs_i32(int32_t v) { return v < 0 ? -v : v; }

static int int_to_str(int32_t v, char *buf) {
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
    int32_t val = 0;
    while (*s >= '0' && *s <= '9') { val = val * 10 + (*s - '0'); s++; }
    return val;
}

static void append_str(char *dst, int *pos, const char *src) {
    while (*src) dst[(*pos)++] = *src++;
    dst[*pos] = '\0';
}

static int32_t tile_bg_color(int32_t v) {
    switch (v) {
        case 0:    return 0x1E293B;
        case 2:    return 0xE2E8F0;
        case 4:    return 0xFDE68A;
        case 8:    return 0xFDBA74;
        case 16:   return 0xFB923C;
        case 32:   return 0xF87171;
        case 64:   return 0xEF4444;
        case 128:  return 0xFACC15;
        case 256:  return 0xEAB308;
        case 512:  return 0x34D399;
        case 1024: return 0x38BDF8;
        case 2048: return 0xA855F7;
        default:   return 0xEC4899;
    }
}

static int32_t tile_text_color(int32_t v) {
    if (v == 2 || v == 4 || v == 8 || v == 128 || v == 256) return 0x0F172A;
    return 0xFFFFFF;
}

static void save_best_score(void) {
    if (g_score > g_best) {
        g_best = g_score;
        char num[16];
        int_to_str(g_best, num);
        sys_sys_storage_set("best", num);
    }
}

static void spawn_tile(void) {
    int empty_r[16], empty_c[16], count = 0;
    for (int r = 0; r < GRID_N; r++) {
        for (int c = 0; c < GRID_N; c++) {
            if (g_board[r][c] == 0) {
                empty_r[count] = r;
                empty_c[count] = c;
                count++;
            }
        }
    }
    if (count == 0) return;
    int pick = (int)(rand_u32() % (uint32_t)count);
    int32_t val = ((rand_u32() % 10u) == 0u) ? 4 : 2;
    g_board[empty_r[pick]][empty_c[pick]] = val;
}

static int32_t can_move_any(void) {
    for (int r = 0; r < GRID_N; r++) {
        for (int c = 0; c < GRID_N; c++) {
            int32_t v = g_board[r][c];
            if (v == 0) return 1;
            if (c + 1 < GRID_N && g_board[r][c + 1] == v) return 1;
            if (r + 1 < GRID_N && g_board[r + 1][c] == v) return 1;
        }
    }
    return 0;
}

static void refresh_ui(void) {
    for (int r = 0; r < GRID_N; r++) {
        for (int c = 0; c < GRID_N; c++) {
            int32_t v = g_board[r][c];
            int32_t cx = CELL_X0 + c * CELL_STRIDE;
            int32_t cy = CELL_Y0 + r * CELL_STRIDE;

            sys_ui_set_color(g_cell_rect[r][c], tile_bg_color(v));

            if (v == 0) {
                sys_ui_set_text(g_cell_lbl[r][c], "");
            } else {
                char txt[16];
                int digits = int_to_str(v, txt);
                int32_t fpx = (digits <= 2) ? 24 : (digits == 3 ? 20 : 16);
                sys_ui_set_font_size(g_cell_lbl[r][c], fpx);
                sys_ui_set_text(g_cell_lbl[r][c], txt);
                sys_ui_set_color(g_cell_lbl[r][c], tile_text_color(v));
                int32_t ly = cy + (CELL_SIZE - fpx) / 2 - 1;
                sys_ui_set_pos(g_cell_lbl[r][c], cx, ly, 0);
            }
        }
    }

    if (g_score_lbl > 0) {
        char line[32], num[16];
        int p = 0;
        append_str(line, &p, "得分 ");
        int_to_str(g_score, num);
        append_str(line, &p, num);
        sys_ui_set_text(g_score_lbl, line);
    }
    if (g_best_lbl > 0) {
        char line[32], num[16];
        int p = 0;
        append_str(line, &p, "最高 ");
        int_to_str(g_best, num);
        append_str(line, &p, num);
        sys_ui_set_text(g_best_lbl, line);
    }

    if (g_status_lbl > 0) {
        if (g_game_over) {
            sys_ui_set_text(g_status_lbl, "游戏结束 · 点新开再来");
            sys_ui_set_color(g_status_lbl, 0xF87171);
        } else if (g_won) {
            sys_ui_set_text(g_status_lbl, "达成 2048！可继续挑战");
            sys_ui_set_color(g_status_lbl, 0x34D399);
        } else {
            sys_ui_set_text(g_status_lbl, "滑动或语音控制方向");
            sys_ui_set_color(g_status_lbl, 0x64748B);
        }
    }
}

static void reset_game(void) {
    for (int r = 0; r < GRID_N; r++)
        for (int c = 0; c < GRID_N; c++)
            g_board[r][c] = 0;
    g_score = 0;
    g_won = 0;
    g_game_over = 0;
    spawn_tile();
    spawn_tile();
    refresh_ui();
}

static int32_t slide_line(int32_t line[GRID_N]) {
    int32_t out[GRID_N] = { 0, 0, 0, 0 };
    int idx = 0;
    for (int i = 0; i < GRID_N; i++)
        if (line[i] != 0) out[idx++] = line[i];
    for (int i = 0; i < GRID_N - 1; i++) {
        if (out[i] != 0 && out[i] == out[i + 1]) {
            out[i] *= 2;
            g_score += out[i];
            if (out[i] > g_max_merged) g_max_merged = out[i];
            if (out[i] >= 2048) g_won = 1;
            for (int j = i + 1; j < GRID_N - 1; j++) out[j] = out[j + 1];
            out[GRID_N - 1] = 0;
        }
    }
    int32_t changed = 0;
    for (int i = 0; i < GRID_N; i++) {
        if (line[i] != out[i]) changed = 1;
        line[i] = out[i];
    }
    return changed;
}

static void save_game_state(void) {
    char buf[160], num[16];
    int p = 0;
    int_to_str(g_score, num);     append_str(buf, &p, num); append_str(buf, &p, ",");
    int_to_str(g_won, num);       append_str(buf, &p, num); append_str(buf, &p, ",");
    int_to_str(g_game_over, num); append_str(buf, &p, num);
    for (int r = 0; r < GRID_N; r++) {
        for (int c = 0; c < GRID_N; c++) {
            append_str(buf, &p, ",");
            int_to_str(g_board[r][c], num);
            append_str(buf, &p, num);
        }
    }
    sys_sys_storage_set("state", buf);
}

static int32_t parse_next_int(const char **pp, int32_t *out) {
    const char *s = *pp;
    if (!s || !*s) return 0;
    if (*s == ',') s++;
    if (*s < '0' || *s > '9') return 0;
    int32_t v = 0;
    while (*s >= '0' && *s <= '9') { v = v * 10 + (*s - '0'); s++; }
    *out = v;
    *pp = s;
    return 1;
}

static int32_t load_game_state(void) {
    char buf[160];
    if (sys_sys_storage_get("state", buf, sizeof(buf)) <= 0) return 0;
    const char *p = buf;
    int32_t sc = 0, wn = 0, go = 0;
    if (!parse_next_int(&p, &sc) || !parse_next_int(&p, &wn) || !parse_next_int(&p, &go)) return 0;
    int32_t tmp[GRID_N][GRID_N], non_zero = 0;
    for (int r = 0; r < GRID_N; r++) {
        for (int c = 0; c < GRID_N; c++) {
            if (!parse_next_int(&p, &tmp[r][c])) return 0;
            if (tmp[r][c] > 0) non_zero++;
        }
    }
    if (non_zero == 0) return 0;
    g_score = sc; g_won = wn; g_game_over = go;
    for (int r = 0; r < GRID_N; r++)
        for (int c = 0; c < GRID_N; c++)
            g_board[r][c] = tmp[r][c];
    return 1;
}

static void move_board(int32_t dir) {
    if (g_game_over) return;
    int32_t moved = 0, line[GRID_N];
    g_max_merged = 0;

    for (int i = 0; i < GRID_N; i++) {
        if (dir == 0) {
            for (int j = 0; j < GRID_N; j++) line[j] = g_board[i][j];
            if (slide_line(line)) moved = 1;
            for (int j = 0; j < GRID_N; j++) g_board[i][j] = line[j];
        } else if (dir == 1) {
            for (int j = 0; j < GRID_N; j++) line[j] = g_board[i][GRID_N - 1 - j];
            if (slide_line(line)) moved = 1;
            for (int j = 0; j < GRID_N; j++) g_board[i][GRID_N - 1 - j] = line[j];
        } else if (dir == 2) {
            for (int j = 0; j < GRID_N; j++) line[j] = g_board[j][i];
            if (slide_line(line)) moved = 1;
            for (int j = 0; j < GRID_N; j++) g_board[j][i] = line[j];
        } else if (dir == 3) {
            for (int j = 0; j < GRID_N; j++) line[j] = g_board[GRID_N - 1 - j][i];
            if (slide_line(line)) moved = 1;
            for (int j = 0; j < GRID_N; j++) g_board[GRID_N - 1 - j][i] = line[j];
        }
    }

    if (moved) {
        if (g_max_merged >= 128)     sys_audio_play_tone(1046, 95);
        else if (g_max_merged >= 32) sys_audio_play_tone(880, 75);
        else if (g_max_merged >= 8)  sys_audio_play_tone(659, 65);
        else if (g_max_merged >= 4)  sys_audio_play_tone(523, 55);
        else                         sys_audio_play_tone(330, 30);

        save_best_score();
        spawn_tile();
        if (!can_move_any()) {
            g_game_over = 1;
            sys_audio_play_tone(220, 220);
        }
        save_game_state();
        refresh_ui();
    }
}

TAPP_EXPORT void app_on_launch(void) {
    g_rng = (uint32_t)sys_sys_get_time_ms() ^ 0x2048CAFEu;
    if (g_rng == 0) g_rng = 1;
    char saved[16];
    if (sys_sys_storage_get("best", saved, sizeof(saved)) > 0) g_best = str_to_int(saved);
}

TAPP_EXPORT void app_on_destroy(void) {}

TAPP_EXPORT void page_on_load(int32_t page_id, int32_t param) {
    (void)page_id; (void)param;

    /* Dual pill score cards following top curve */
    int32_t sc_card = sys_ui_create_rect(0, 0, 114, 34, 0x0F172A);
    sys_ui_set_align(sc_card, TAPP_ALIGN_TOP_MID, -62, 50);
    sys_ui_set_radius(sc_card, TAPP_RADIUS_CIRCLE);
    sys_ui_set_border(sc_card, 1, 0x1E2E4A, 255);

    g_score_lbl = sys_ui_create_label(0, 0, "得分 0");
    sys_ui_set_align(g_score_lbl, TAPP_ALIGN_TOP_MID, -62, 58);
    sys_ui_set_color(g_score_lbl, 0xFACC15);

    int32_t bs_card = sys_ui_create_rect(0, 0, 114, 34, 0x0F172A);
    sys_ui_set_align(bs_card, TAPP_ALIGN_TOP_MID, 62, 50);
    sys_ui_set_radius(bs_card, TAPP_RADIUS_CIRCLE);
    sys_ui_set_border(bs_card, 1, 0x1E2E4A, 255);

    g_best_lbl = sys_ui_create_label(0, 0, "最高 0");
    sys_ui_set_align(g_best_lbl, TAPP_ALIGN_TOP_MID, 62, 58);
    sys_ui_set_color(g_best_lbl, 0x38BDF8);

    /* Centered 4x4 board frame */
    int32_t frame = sys_ui_create_rect(BOARD_X, BOARD_Y, BOARD_SIZE, BOARD_SIZE, 0x0F172A);
    sys_ui_set_radius(frame, 18);
    sys_ui_set_border(frame, 1, 0x1E2E4A, 255);

    for (int r = 0; r < GRID_N; r++) {
        for (int c = 0; c < GRID_N; c++) {
            int32_t cx = CELL_X0 + c * CELL_STRIDE;
            int32_t cy = CELL_Y0 + r * CELL_STRIDE;
            g_cell_rect[r][c] = sys_ui_create_rect(cx, cy, CELL_SIZE, CELL_SIZE, 0x1E293B);
            sys_ui_set_radius(g_cell_rect[r][c], 12);
            g_cell_lbl[r][c]  = sys_ui_create_label(cx, cy + 20, "");
            sys_ui_set_text_width(g_cell_lbl[r][c], CELL_SIZE, 1);
        }
    }

    /* Circular-safe bottom capsule buttons */
    int32_t new_btn = sys_ui_create_button(0, 0, 108, 36, "新开一局");
    sys_ui_set_align(new_btn, TAPP_ALIGN_TOP_MID, -58, 376);
    sys_ui_set_radius(new_btn, TAPP_RADIUS_CIRCLE);
    sys_ui_set_color(new_btn, 0x2563EB);
    sys_ui_on_click(new_btn, CB_NEW_GAME);

    int32_t exit_btn = sys_ui_create_button(0, 0, 96, 36, "退出");
    sys_ui_set_align(exit_btn, TAPP_ALIGN_TOP_MID, 54, 376);
    sys_ui_set_radius(exit_btn, TAPP_RADIUS_CIRCLE);
    sys_ui_set_color(exit_btn, 0x334155);
    sys_ui_on_click(exit_btn, CB_EXIT);

    g_status_lbl = sys_ui_create_label(0, 0, "滑动或语音控制方向");
    sys_ui_set_align(g_status_lbl, TAPP_ALIGN_BOTTOM_MID, 0, -24);
    sys_ui_set_color(g_status_lbl, 0x64748B);

    sys_ai_register_tool("game2048_new",   "新开一局2048游戏 (new game)", CB_TOOL_NEW);
    sys_ai_register_tool("game2048_exit",  "退出2048游戏 (exit game)",    CB_TOOL_EXIT);
    sys_ai_register_tool("game2048_up",    "2048向上滑动 (swipe up)",     CB_TOOL_UP);
    sys_ai_register_tool("game2048_left",  "2048向左滑动 (swipe left)",   CB_TOOL_LEFT);
    sys_ai_register_tool("game2048_right", "2048向右滑动 (swipe right)",  CB_TOOL_RIGHT);
    sys_ai_register_tool("game2048_down",  "2048向下滑动 (swipe down)",   CB_TOOL_DOWN);

    if (load_game_state()) refresh_ui();
    else { reset_game(); save_game_state(); }
}

TAPP_EXPORT void on_ai_tool(int32_t cb_id, int32_t args_len) {
    (void)args_len;
    if (cb_id == CB_TOOL_NEW)       { reset_game(); save_game_state(); }
    else if (cb_id == CB_TOOL_EXIT) { save_game_state(); sys_sys_exit(); }
    else if (cb_id == CB_TOOL_UP)   move_board(2);
    else if (cb_id == CB_TOOL_LEFT) move_board(0);
    else if (cb_id == CB_TOOL_RIGHT) move_board(1);
    else if (cb_id == CB_TOOL_DOWN) move_board(3);
}

TAPP_EXPORT void on_ui_event(int32_t cb_id, int32_t event_type) {
    (void)event_type;
    if (cb_id == CB_NEW_GAME) { reset_game(); save_game_state(); }
    else if (cb_id == CB_EXIT) { save_game_state(); sys_sys_exit(); }
}

TAPP_EXPORT void on_touch(int32_t x, int32_t y, int32_t pressed) {
    if (pressed) {
        if (!g_swiping) { g_swiping = 1; g_start_x = x; g_start_y = y; }
        g_last_x = x; g_last_y = y;
    } else if (g_swiping) {
        g_swiping = 0;
        int32_t dx = g_last_x - g_start_x;
        int32_t dy = g_last_y - g_start_y;
        if (abs_i32(dx) >= SWIPE_MIN_PX || abs_i32(dy) >= SWIPE_MIN_PX) {
            if (abs_i32(dx) > abs_i32(dy)) move_board(dx > 0 ? 1 : 0);
            else move_board(dy > 0 ? 3 : 2);
        }
    }
}
