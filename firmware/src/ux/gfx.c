/*
 * xorbit-pi Viewport-Independent RGB565 Bitmap Renderer
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "gfx.h"
#include "drivers/display.h"
#include <stddef.h>
#include <string.h>

/* Classic 5x7 ASCII bitmap font (0x20..0x7E, 5 columns per char, bit 0 = top row) */
static const uint8_t FONT_5X7[95][5] = {
    {0x00, 0x00, 0x00, 0x00, 0x00}, /* ' ' */
    {0x00, 0x00, 0x5f, 0x00, 0x00}, /* '!' */
    {0x00, 0x07, 0x00, 0x07, 0x00}, /* '"' */
    {0x14, 0x7f, 0x14, 0x7f, 0x14}, /* '#' */
    {0x24, 0x2a, 0x7f, 0x2a, 0x12}, /* '$' */
    {0x23, 0x13, 0x08, 0x64, 0x62}, /* '%' */
    {0x36, 0x49, 0x55, 0x22, 0x50}, /* '&' */
    {0x00, 0x05, 0x03, 0x00, 0x00}, /* ''' */
    {0x00, 0x1c, 0x22, 0x41, 0x00}, /* '(' */
    {0x00, 0x41, 0x22, 0x1c, 0x00}, /* ')' */
    {0x14, 0x08, 0x3e, 0x08, 0x14}, /* '*' */
    {0x08, 0x08, 0x3e, 0x08, 0x08}, /* '+' */
    {0x00, 0x50, 0x30, 0x00, 0x00}, /* ',' */
    {0x08, 0x08, 0x08, 0x08, 0x08}, /* '-' */
    {0x00, 0x60, 0x60, 0x00, 0x00}, /* '.' */
    {0x20, 0x10, 0x08, 0x04, 0x02}, /* '/' */
    {0x3e, 0x51, 0x49, 0x45, 0x3e}, /* '0' */
    {0x00, 0x42, 0x7f, 0x40, 0x00}, /* '1' */
    {0x42, 0x61, 0x51, 0x49, 0x46}, /* '2' */
    {0x21, 0x41, 0x45, 0x4b, 0x31}, /* '3' */
    {0x18, 0x14, 0x12, 0x7f, 0x10}, /* '4' */
    {0x27, 0x45, 0x45, 0x45, 0x39}, /* '5' */
    {0x3c, 0x4a, 0x49, 0x49, 0x30}, /* '6' */
    {0x01, 0x71, 0x09, 0x05, 0x03}, /* '7' */
    {0x36, 0x49, 0x49, 0x49, 0x36}, /* '8' */
    {0x06, 0x49, 0x49, 0x29, 0x1e}, /* '9' */
    {0x00, 0x36, 0x36, 0x00, 0x00}, /* ':' */
    {0x00, 0x56, 0x36, 0x00, 0x00}, /* ';' */
    {0x08, 0x14, 0x22, 0x41, 0x00}, /* '<' */
    {0x14, 0x14, 0x14, 0x14, 0x14}, /* '=' */
    {0x00, 0x41, 0x22, 0x14, 0x08}, /* '>' */
    {0x02, 0x01, 0x51, 0x09, 0x06}, /* '?' */
    {0x32, 0x49, 0x79, 0x41, 0x3e}, /* '@' */
    {0x7e, 0x11, 0x11, 0x11, 0x7e}, /* 'A' */
    {0x7f, 0x49, 0x49, 0x49, 0x36}, /* 'B' */
    {0x3e, 0x41, 0x41, 0x41, 0x22}, /* 'C' */
    {0x7f, 0x41, 0x41, 0x22, 0x1c}, /* 'D' */
    {0x7f, 0x49, 0x49, 0x49, 0x41}, /* 'E' */
    {0x7f, 0x09, 0x09, 0x09, 0x01}, /* 'F' */
    {0x3e, 0x41, 0x49, 0x49, 0x7a}, /* 'G' */
    {0x7f, 0x08, 0x08, 0x08, 0x7f}, /* 'H' */
    {0x00, 0x41, 0x7f, 0x41, 0x00}, /* 'I' */
    {0x20, 0x40, 0x41, 0x3f, 0x01}, /* 'J' */
    {0x7f, 0x08, 0x14, 0x22, 0x41}, /* 'K' */
    {0x7f, 0x40, 0x40, 0x40, 0x40}, /* 'L' */
    {0x7f, 0x02, 0x0c, 0x02, 0x7f}, /* 'M' */
    {0x7f, 0x04, 0x08, 0x10, 0x7f}, /* 'N' */
    {0x3e, 0x41, 0x41, 0x41, 0x3e}, /* 'O' */
    {0x7f, 0x09, 0x09, 0x09, 0x06}, /* 'P' */
    {0x3e, 0x41, 0x51, 0x21, 0x5e}, /* 'Q' */
    {0x7f, 0x09, 0x19, 0x29, 0x46}, /* 'R' */
    {0x46, 0x49, 0x49, 0x49, 0x31}, /* 'S' */
    {0x01, 0x01, 0x7f, 0x01, 0x01}, /* 'T' */
    {0x3f, 0x40, 0x40, 0x40, 0x3f}, /* 'U' */
    {0x1f, 0x20, 0x40, 0x20, 0x1f}, /* 'V' */
    {0x3f, 0x40, 0x38, 0x40, 0x3f}, /* 'W' */
    {0x63, 0x14, 0x08, 0x14, 0x63}, /* 'X' */
    {0x07, 0x08, 0x70, 0x08, 0x07}, /* 'Y' */
    {0x61, 0x51, 0x49, 0x45, 0x43}, /* 'Z' */
    {0x00, 0x7f, 0x41, 0x41, 0x00}, /* '[' */
    {0x02, 0x04, 0x08, 0x10, 0x20}, /* '\' */
    {0x00, 0x41, 0x41, 0x7f, 0x00}, /* ']' */
    {0x04, 0x02, 0x01, 0x02, 0x04}, /* '^' */
    {0x40, 0x40, 0x40, 0x40, 0x40}, /* '_' */
    {0x00, 0x01, 0x02, 0x04, 0x00}, /* '`' */
    {0x20, 0x54, 0x54, 0x54, 0x78}, /* 'a' */
    {0x7f, 0x48, 0x44, 0x44, 0x38}, /* 'b' */
    {0x38, 0x44, 0x44, 0x44, 0x20}, /* 'c' */
    {0x38, 0x44, 0x44, 0x48, 0x7f}, /* 'd' */
    {0x38, 0x54, 0x54, 0x54, 0x18}, /* 'e' */
    {0x08, 0x7e, 0x09, 0x01, 0x02}, /* 'f' */
    {0x0c, 0x52, 0x52, 0x52, 0x3e}, /* 'g' */
    {0x7f, 0x08, 0x04, 0x04, 0x78}, /* 'h' */
    {0x00, 0x44, 0x7d, 0x40, 0x00}, /* 'i' */
    {0x20, 0x40, 0x44, 0x3d, 0x00}, /* 'j' */
    {0x7f, 0x10, 0x28, 0x44, 0x00}, /* 'k' */
    {0x00, 0x41, 0x7f, 0x40, 0x00}, /* 'l' */
    {0x7c, 0x04, 0x18, 0x04, 0x78}, /* 'm' */
    {0x7c, 0x08, 0x04, 0x04, 0x78}, /* 'n' */
    {0x38, 0x44, 0x44, 0x44, 0x38}, /* 'o' */
    {0x7c, 0x14, 0x14, 0x14, 0x08}, /* 'p' */
    {0x08, 0x14, 0x14, 0x18, 0x7c}, /* 'q' */
    {0x7c, 0x08, 0x04, 0x04, 0x08}, /* 'r' */
    {0x48, 0x54, 0x54, 0x54, 0x20}, /* 's' */
    {0x04, 0x3f, 0x44, 0x40, 0x20}, /* 't' */
    {0x3c, 0x40, 0x40, 0x20, 0x7c}, /* 'u' */
    {0x1c, 0x20, 0x40, 0x20, 0x1c}, /* 'v' */
    {0x3c, 0x40, 0x30, 0x40, 0x3c}, /* 'w' */
    {0x44, 0x28, 0x10, 0x28, 0x44}, /* 'x' */
    {0x0c, 0x50, 0x50, 0x50, 0x3c}, /* 'y' */
    {0x44, 0x64, 0x54, 0x4c, 0x44}, /* 'z' */
    {0x00, 0x08, 0x36, 0x41, 0x00}, /* '{' */
    {0x00, 0x00, 0x7f, 0x00, 0x00}, /* '|' */
    {0x00, 0x41, 0x36, 0x08, 0x00}, /* '}' */
    {0x10, 0x08, 0x08, 0x10, 0x08}  /* '~' */
};

static const uint8_t GLYPH_XOR[5] = {0x1c, 0x2a, 0x3e, 0x2a, 0x1c};

int gfx_width(void) {
    return display_width();
}

int gfx_height(void) {
    return display_height();
}

int gfx_header_height(void) {
    return (display_height() >= 180) ? 22 : 18;
}

int gfx_footer_height(void) {
    return (display_height() >= 180) ? 20 : 16;
}

static inline void put_pixel(uint16_t *fb, int w, int h, int x, int y, uint16_t color) {
    if (x >= 0 && x < w && y >= 0 && y < h) {
        fb[y * w + x] = color;
    }
}

void gfx_clear(uint16_t color) {
    uint16_t *fb = display_framebuffer();
    int total = display_width() * display_height();
    for (int i = 0; i < total; i++) {
        fb[i] = color;
    }
}

void gfx_fill_rect(int x, int y, int w, int h, uint16_t color) {
    if (w <= 0 || h <= 0) {
        return;
    }
    int dw = display_width();
    int dh = display_height();
    int x0 = (x < 0) ? 0 : x;
    int y0 = (y < 0) ? 0 : y;
    int x1 = (x + w > dw) ? dw : (x + w);
    int y1 = (y + h > dh) ? dh : (y + h);
    if (x0 >= x1 || y0 >= y1) {
        return;
    }

    uint16_t *fb = display_framebuffer();
    for (int row = y0; row < y1; row++) {
        uint16_t *line = &fb[row * dw + x0];
        for (int col = x0; col < x1; col++) {
            *line++ = color;
        }
    }
}

void gfx_stroke_rect(int x, int y, int w, int h, uint16_t color, int thickness) {
    if (thickness <= 0 || w <= 0 || h <= 0) {
        return;
    }
    gfx_fill_rect(x, y, w, thickness, color);
    gfx_fill_rect(x, y + h - thickness, w, thickness, color);
    gfx_fill_rect(x, y, thickness, h, color);
    gfx_fill_rect(x + w - thickness, y, thickness, h, color);
}

void gfx_hline(int x, int y, int w, uint16_t color) {
    gfx_fill_rect(x, y, w, 1, color);
}

void gfx_fill_circle(int cx, int cy, int r, uint16_t color) {
    uint16_t *fb = display_framebuffer();
    int dw = display_width();
    int dh = display_height();
    int r2 = r * r;
    for (int dy = -r; dy <= r; dy++) {
        for (int dx = -r; dx <= r; dx++) {
            if (dx * dx + dy * dy <= r2) {
                put_pixel(fb, dw, dh, cx + dx, cy + dy, color);
            }
        }
    }
}

int gfx_measure_text(const char *text, int scale) {
    if (text == NULL || text[0] == '\0' || scale <= 0) {
        return 0;
    }
    int len = (int)strlen(text);
    return len * 6 * scale - scale;
}

void gfx_draw_text(const char *text, int x, int y, uint16_t color, int scale) {
    if (text == NULL || scale <= 0) {
        return;
    }
    int cx = x;
    for (size_t i = 0U; text[i] != '\0'; i++) {
        unsigned char ch = (unsigned char)text[i];
        const uint8_t *glyph;
        if (ch == 0x01U) {
            glyph = GLYPH_XOR;
        } else if (ch >= 0x20U && ch <= 0x7EU) {
            glyph = FONT_5X7[ch - 0x20U];
        } else {
            glyph = FONT_5X7['?' - 0x20U];
        }

        for (int col = 0; col < 5; col++) {
            uint8_t bits = glyph[col];
            for (int row = 0; row < 7; row++) {
                if (bits & (1U << row)) {
                    gfx_fill_rect(cx + col * scale, y + row * scale, scale, scale, color);
                }
            }
        }
        cx += 6 * scale;
    }
}

void gfx_draw_text_centered(const char *text, int y, uint16_t color, int scale, int x_start, int width) {
    int w = gfx_measure_text(text, scale);
    int x = x_start + (width - w) / 2;
    gfx_draw_text(text, x, y, color, scale);
}

void gfx_draw_text_right(const char *text, int x_right, int y, uint16_t color, int scale) {
    int w = gfx_measure_text(text, scale);
    gfx_draw_text(text, x_right - w, y, color, scale);
}

void gfx_draw_die(uint8_t value, int x, int y, int size,
                  uint16_t bg_color, uint16_t border_color, uint16_t pip_color) {
    gfx_fill_rect(x, y, size, size, bg_color);
    gfx_stroke_rect(x, y, size, size, border_color, 2);

    int pad = (size * 23 + 50) / 100;
    int mid = size / 2;
    int lo  = x + pad;
    int hi  = x + size - pad;
    int cx  = x + mid;
    int ty  = y + pad;
    int by  = y + size - pad;
    int cy  = y + mid;
    int r   = (size * 85 + 500) / 1000;
    if (r < 3) {
        r = 3;
    }

    switch (value) {
        case 1:
            gfx_fill_circle(cx, cy, r, pip_color);
            break;
        case 2:
            gfx_fill_circle(lo, ty, r, pip_color);
            gfx_fill_circle(hi, by, r, pip_color);
            break;
        case 3:
            gfx_fill_circle(lo, ty, r, pip_color);
            gfx_fill_circle(cx, cy, r, pip_color);
            gfx_fill_circle(hi, by, r, pip_color);
            break;
        case 4:
            gfx_fill_circle(lo, ty, r, pip_color);
            gfx_fill_circle(hi, ty, r, pip_color);
            gfx_fill_circle(lo, by, r, pip_color);
            gfx_fill_circle(hi, by, r, pip_color);
            break;
        case 5:
            gfx_fill_circle(lo, ty, r, pip_color);
            gfx_fill_circle(hi, ty, r, pip_color);
            gfx_fill_circle(cx, cy, r, pip_color);
            gfx_fill_circle(lo, by, r, pip_color);
            gfx_fill_circle(hi, by, r, pip_color);
            break;
        case 6:
            gfx_fill_circle(lo, ty, r, pip_color);
            gfx_fill_circle(hi, ty, r, pip_color);
            gfx_fill_circle(lo, cy, r, pip_color);
            gfx_fill_circle(hi, cy, r, pip_color);
            gfx_fill_circle(lo, by, r, pip_color);
            gfx_fill_circle(hi, by, r, pip_color);
            break;
        default:
            break;
    }
}

void gfx_draw_header(const char *title, const char *right_label, uint16_t accent_color) {
    int dw = display_width();
    int hh = gfx_header_height();
    int ty = (hh - 7) / 2;
    gfx_fill_rect(0, 0, dw, hh, COL_HEADER_BG);
    gfx_hline(0, hh, dw, accent_color);
    gfx_draw_text(title, 6, ty, COL_WHITE, 1);
    if (right_label != NULL && right_label[0] != '\0') {
        gfx_draw_text_right(right_label, dw - 6, ty, accent_color, 1);
    }
}

void gfx_draw_footer(const char *left_hint, const char *right_hint, uint16_t right_color) {
    int dw = display_width();
    int fh = gfx_footer_height();
    int fy = display_height() - fh;
    int ty = fy + (fh - 7) / 2 + 1;
    gfx_fill_rect(0, fy, dw, fh, COL_HEADER_BG);
    gfx_hline(0, fy, dw, COL_DOT_OFF);
    if (left_hint != NULL && left_hint[0] != '\0') {
        gfx_draw_text(left_hint, 6, ty, COL_SLATE_300, 1);
    }
    if (right_hint != NULL && right_hint[0] != '\0') {
        gfx_draw_text_right(right_hint, dw - 6, ty, right_color, 1);
    }
}

void gfx_draw_hold_bar(const char *label, int progress_pct_0_to_100,
                       uint16_t color, uint16_t fill_dark) {
    int dw = display_width();
    int fh = gfx_footer_height();
    int fy = display_height() - fh;
    int pct = progress_pct_0_to_100;
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    int fill_w = (dw * pct) / 100;

    gfx_fill_rect(0, fy, dw, fh, COL_TRACK_BG);
    if (fill_w > 0) {
        gfx_fill_rect(0, fy, fill_w, 3, color);
        gfx_fill_rect(0, fy + 3, fill_w, fh - 3, fill_dark);
    }
    gfx_hline(0, fy, dw, color);
    gfx_draw_text_centered(label, fy + (fh - 7) / 2 + 2, COL_WHITE, 1, 0, dw);
}
