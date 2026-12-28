#include "tapp_sdk.h"

#define NUM_PARTICLES 400
#define CENTER_X 233.0f
#define CENTER_Y 233.0f
#define MAX_RADIUS 224.0f

typedef struct {
    float x, y;
    float vx, vy;
    uint16_t color;
    uint8_t size;
} sim_particle_t;

static sim_particle_t  g_pts[NUM_PARTICLES];
static tapp_particle_t g_render_buf[NUM_PARTICLES];

static uint32_t g_rng = 0x12345678u;
static int32_t  g_touch_x = 233;
static int32_t  g_touch_y = 233;
static int32_t  g_touch_down = 0;

static uint32_t rand_u32(void) {
    uint32_t x = g_rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    g_rng = x;
    return x;
}

static float rand_f(void) {
    return (float)(rand_u32() & 0xFFFFu) / 65535.0f;
}

static float fast_inv_sqrt(float x) {
    if (x <= 0.0001f) return 100.0f;
    float xhalf = 0.5f * x;
    union { float f; uint32_t i; } u = { x };
    u.i = 0x5f3759dfu - (u.i >> 1);
    float y = u.f;
    y = y * (1.5f - xhalf * y * y);
    y = y * (1.5f - xhalf * y * y);
    return y;
}

static uint16_t palette_color(uint32_t idx) {
    switch (idx % 6u) {
        case 0: return tapp_rgb565(56, 189, 248);
        case 1: return tapp_rgb565(168, 85, 247);
        case 2: return tapp_rgb565(244, 114, 182);
        case 3: return tapp_rgb565(52, 211, 153);
        case 4: return tapp_rgb565(250, 204, 21);
        default: return tapp_rgb565(96, 165, 250);
    }
}

static void init_particles(void) {
    g_rng = (uint32_t)sys_sys_get_time_ms() ^ 0xA5A55A5Au;
    if (g_rng == 0) g_rng = 1;

    for (int i = 0; i < NUM_PARTICLES; i++) {
        float rx = (rand_f() * 2.0f - 1.0f) * 180.0f;
        float ry = (rand_f() * 2.0f - 1.0f) * 180.0f;
        float dist2 = rx * rx + ry * ry;
        if (dist2 > 190.0f * 190.0f) { rx *= 0.6f; ry *= 0.6f; }
        g_pts[i].x = CENTER_X + rx;
        g_pts[i].y = CENTER_Y + ry;

        float inv_r = fast_inv_sqrt(dist2 + 20.0f);
        float speed = 0.6f + rand_f() * 1.4f;
        g_pts[i].vx = -ry * inv_r * speed;
        g_pts[i].vy =  rx * inv_r * speed;
        g_pts[i].color = palette_color((uint32_t)i);
        g_pts[i].size = (i % 7 == 0) ? 3 : 2;
    }
}

TAPP_EXPORT void app_on_launch(void) {
    sys_gfx_canvas_init(TAPP_SCREEN_W, TAPP_SCREEN_H);
    init_particles();
}

TAPP_EXPORT void app_on_destroy(void) {}

TAPP_EXPORT void page_on_load(int32_t page_id, int32_t param) {
    (void)page_id; (void)param;
    int32_t title = sys_ui_create_label(0, 0, "星云粒子");
    sys_ui_set_align(title, TAPP_ALIGN_TOP_MID, 0, 48);
    sys_ui_set_color(title, 0x38BDF8);

    int32_t hint = sys_ui_create_label(0, 0, "单指拖动引导星云漩涡");
    sys_ui_set_align(hint, TAPP_ALIGN_BOTTOM_MID, 0, -28);
    sys_ui_set_color(hint, 0x94A3B8);
}

TAPP_EXPORT void on_touch(int32_t x, int32_t y, int32_t pressed) {
    g_touch_x = x;
    g_touch_y = y;
    g_touch_down = pressed;
}

TAPP_EXPORT void on_tick(uint32_t dt_ms) {
    float dt = (float)dt_ms * 0.03f;
    if (dt > 2.0f) dt = 2.0f;

    float tx = g_touch_down ? (float)g_touch_x : CENTER_X;
    float ty = g_touch_down ? (float)g_touch_y : CENTER_Y;
    float pull = g_touch_down ? 1.8f : 0.28f;
    float swirl = g_touch_down ? 1.25f : 0.14f;

    for (int i = 0; i < NUM_PARTICLES; i++) {
        sim_particle_t *p = &g_pts[i];
        float dx = tx - p->x;
        float dy = ty - p->y;
        float d2 = dx * dx + dy * dy + 64.0f;
        float inv_d = fast_inv_sqrt(d2);

        float ax = (dx * pull - dy * swirl) * inv_d;
        float ay = (dy * pull + dx * swirl) * inv_d;

        p->vx = (p->vx + ax * dt) * 0.985f;
        p->vy = (p->vy + ay * dt) * 0.985f;

        p->x += p->vx * dt * 2.2f;
        p->y += p->vy * dt * 2.2f;

        float cx = p->x - CENTER_X;
        float cy = p->y - CENTER_Y;
        float r2 = cx * cx + cy * cy;
        if (r2 > MAX_RADIUS * MAX_RADIUS) {
            float inv_r = fast_inv_sqrt(r2);
            float nx = cx * inv_r;
            float ny = cy * inv_r;
            p->x = CENTER_X + nx * MAX_RADIUS;
            p->y = CENTER_Y + ny * MAX_RADIUS;
            float dot = p->vx * nx + p->vy * ny;
            p->vx -= 1.8f * dot * nx;
            p->vy -= 1.8f * dot * ny;
        }

        g_render_buf[i].x = (int16_t)p->x;
        g_render_buf[i].y = (int16_t)p->y;
        g_render_buf[i].color = p->color;
        g_render_buf[i].size = p->size;
        g_render_buf[i].alpha = g_touch_down ? 255 : 220;
    }

    sys_gfx_canvas_fade(214);
    sys_gfx_render_particles(g_render_buf, (int32_t)sizeof(g_render_buf));
}
