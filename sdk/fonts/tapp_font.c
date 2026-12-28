#include "tapp_font.h"

static lv_font_t g_puhui_fallback;
static bool      g_inited = false;

const lv_font_t *tapp_font_cjk(void)
{
    if (!g_inited) {
        g_puhui_fallback = font_puhui_16_2;
        g_puhui_fallback.fallback = &lv_font_montserrat_16;
        g_inited = true;
    }
    return &g_puhui_fallback;
}

void tapp_font_apply_default(void)
{
    const lv_font_t *f = tapp_font_cjk();
    lv_display_t *disp = lv_display_get_default();
    if (disp) {
        lv_theme_t *th = lv_theme_default_init(
            disp,
            lv_palette_main(LV_PALETTE_BLUE),
            lv_palette_main(LV_PALETTE_CYAN),
            true,
            f);
        if (th) {
            lv_display_set_theme(disp, th);
        }
    }
}
