/*
 * Xorbit-Pi Viewport-Independent RGB565 Bitmap Renderer
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef XORBIT_GFX_H
#define XORBIT_GFX_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Special character code for the XOR circled-plus glyph (⊕) in 5x7 font */
#define GFX_CHAR_XOR "\x01"

/* Convert 24-bit RGB to byte-swapped RGB565 for direct ST7789 SPI flush */
#define RGB565_BE(r, g, b) ((uint16_t)( \
    ((((uint16_t)(r) & 0xF8U) << 8) | (((uint16_t)(g) & 0xFCU) << 3) | ((uint16_t)(b) >> 3)) >> 8 | \
    (((((uint16_t)(r) & 0xF8U) << 8) | (((uint16_t)(g) & 0xFCU) << 3) | ((uint16_t)(b) >> 3)) & 0xFFU) << 8 ))

/* High-contrast WCAG AA/AAA RGB565 palette tuned for Gamma 2.2 ST7789 IPS panels:
 * - True 0x0000 black background with stepped deep-navy / tinted dark card surfaces
 * - Elevated 1px border & divider tones so card structure stays crisp under Gamma 2.2
 * - High-luminance font hierarchy (even muted/secondary text stays >= 5.2:1 .. 19:1)
 * - Vivid, luminous primary & secondary accents for sharp 1px/2px bitmap glyphs */
#define COL_BLACK        RGB565_BE(0x00, 0x00, 0x00) /* #000000 */
#define COL_BG           RGB565_BE(0x00, 0x00, 0x00) /* #000000 */
#define COL_HEADER_BG    RGB565_BE(0x08, 0x18, 0x28) /* #081828 */
#define COL_CARD_BG      RGB565_BE(0x08, 0x1c, 0x30) /* #081c30 */
#define COL_CARD_DARK    RGB565_BE(0x08, 0x10, 0x20) /* #081020 */
#define COL_CARD_WORD    RGB565_BE(0x08, 0x14, 0x28) /* #081428 */
#define COL_CARD_SEL     RGB565_BE(0x10, 0x2c, 0x50) /* #102c50 */
#define COL_CARD_WARN    RGB565_BE(0x20, 0x10, 0x00) /* #201000 */
#define COL_CARD_ERR     RGB565_BE(0x28, 0x04, 0x08) /* #280408 */
#define COL_CARD_ABORT   RGB565_BE(0x20, 0x10, 0x00) /* #201000 */
#define COL_CARD_OK      RGB565_BE(0x00, 0x1c, 0x10) /* #001c10 */
#define COL_DIE_BG       RGB565_BE(0x10, 0x20, 0x38) /* #102038 */
#define COL_TRACK_BG     RGB565_BE(0x08, 0x10, 0x18) /* #081018 */

#define COL_DIV_BLUE1    RGB565_BE(0x28, 0x58, 0x88) /* #285888 */
#define COL_DIV_BLUE2    RGB565_BE(0x20, 0x44, 0x70) /* #204470 */
#define COL_DIV_WARN1    RGB565_BE(0x70, 0x40, 0x08) /* #704008 */
#define COL_DIV_WARN2    RGB565_BE(0x58, 0x30, 0x00) /* #583000 */
#define COL_DIV_ABORT    RGB565_BE(0x68, 0x40, 0x10) /* #684010 */
#define COL_DIV_ERR      RGB565_BE(0x70, 0x18, 0x28) /* #701828 */
#define COL_DIV_ROW      RGB565_BE(0x20, 0x30, 0x48) /* #203048 */

#define COL_BORDER       RGB565_BE(0x38, 0x4c, 0x68) /* #384c68 */
#define COL_DOT_OFF      RGB565_BE(0x40, 0x58, 0x70) /* #405870 */
#define COL_DOT_WARN     RGB565_BE(0x70, 0x44, 0x10) /* #704410 */
#define COL_SLATE_700    RGB565_BE(0x58, 0x6c, 0x88) /* #586c88 */
#define COL_SLATE_600    RGB565_BE(0x70, 0x88, 0xa0) /* #7088a0 (~5.2:1 AA) */
#define COL_SLATE_500    RGB565_BE(0x90, 0xa4, 0xb8) /* #90a4b8 (~7.5:1 AAA) */
#define COL_SLATE_400    RGB565_BE(0xb0, 0xc0, 0xd8) /* #b0c0d8 (~10.3:1 AAA) */
#define COL_SLATE_300    RGB565_BE(0xd0, 0xdc, 0xe8) /* #d0dce8 (~13.8:1 AAA) */
#define COL_SLATE_200    RGB565_BE(0xe8, 0xf0, 0xf8) /* #e8f0f8 (~16.8:1 AAA) */
#define COL_WHITE        RGB565_BE(0xff, 0xff, 0xff) /* #ffffff (~19.1:1 AAA) */

#define COL_CYAN         RGB565_BE(0x18, 0xcc, 0xff) /* #18ccff (Primary Cyan) */
#define COL_CYAN_LIGHT   RGB565_BE(0x78, 0xe4, 0xff) /* #78e4ff (Secondary Cyan) */
#define COL_GREEN        RGB565_BE(0x18, 0xe0, 0x60) /* #18e060 (Primary Green) */
#define COL_GREEN_LIGHT  RGB565_BE(0x70, 0xf4, 0x98) /* #70f498 (Secondary Green) */
#define COL_GREEN_DARK   RGB565_BE(0x00, 0x58, 0x20) /* #005820 (Hold Fill Green) */
#define COL_AMBER        RGB565_BE(0xff, 0xac, 0x08) /* #ffac08 (Primary Amber) */
#define COL_AMBER_LIGHT  RGB565_BE(0xff, 0xcc, 0x48) /* #ffcc48 (Secondary Amber) */
#define COL_AMBER_DARK   RGB565_BE(0x78, 0x3c, 0x00) /* #783c00 (Hold Fill Amber) */
#define COL_RED          RGB565_BE(0xff, 0x44, 0x48) /* #ff4448 (Primary Red) */
#define COL_RED_LIGHT    RGB565_BE(0xff, 0x88, 0x90) /* #ff8890 (Secondary Red) */

#define COL_PILL_INFO_BG RGB565_BE(0x08, 0x24, 0x40) /* #082440 */
#define COL_PILL_GOOD_BG RGB565_BE(0x00, 0x28, 0x18) /* #002818 */
#define COL_PILL_WARN_BG RGB565_BE(0x40, 0x08, 0x10) /* #400810 */

int  gfx_width(void);
int  gfx_height(void);
int  gfx_header_height(void);
int  gfx_footer_height(void);

void gfx_clear(uint16_t color);
void gfx_fill_rect(int x, int y, int w, int h, uint16_t color);
void gfx_stroke_rect(int x, int y, int w, int h, uint16_t color, int thickness);
void gfx_hline(int x, int y, int w, uint16_t color);
void gfx_fill_circle(int cx, int cy, int r, uint16_t color);

int  gfx_measure_text(const char *text, int scale);
void gfx_draw_text(const char *text, int x, int y, uint16_t color, int scale);
void gfx_draw_text_centered(const char *text, int y, uint16_t color, int scale, int x_start, int width);
void gfx_draw_text_right(const char *text, int x_right, int y, uint16_t color, int scale);

void gfx_draw_die(uint8_t value, int x, int y, int size,
                  uint16_t bg_color, uint16_t border_color, uint16_t pip_color);
void gfx_draw_header(const char *title, const char *right_label, uint16_t accent_color);
void gfx_draw_footer(const char *left_hint, const char *right_hint, uint16_t right_color);
void gfx_draw_hold_bar(const char *label, int progress_pct_0_to_100,
                       uint16_t color, uint16_t fill_dark);

#ifdef __cplusplus
}
#endif

#endif /* XORBIT_GFX_H */
