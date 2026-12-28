#ifndef TAPP_FONT_H
#define TAPP_FONT_H

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

LV_FONT_DECLARE(font_puhui_16_2);

/* Returns Alibaba PuHuiTi 16px (2bpp) font with fallback to Montserrat 16
 * so both Chinese/ASCII glyphs and LV_SYMBOL_* icons render cleanly. */
const lv_font_t *tapp_font_cjk(void);

/* Applies the CJK font as the default font on the active display theme. */
void tapp_font_apply_default(void);

#ifdef __cplusplus
}
#endif

#endif /* TAPP_FONT_H */
