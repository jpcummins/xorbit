/*
 * xorbit-pi Viewport-Adaptive UX Presenter
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * Renders all xorbit-pi screens against the hardware-agnostic display/gfx layer.
 * Adapts layout metrics to the active viewport:
 *   - Compact wide (h < 180, e.g. Pico-LCD-1.14 240x135): 1:1 validated layout,
 *     side-by-side dice entry, 3 words/page x 8 pages.
 *   - Tall / square (h >= 180, e.g. Pico-LCD-1.3 240x240 or 320x240):
 *     spacious cards, stacked dice entry with 3-row roll tape, 6 words/page x 4 pages.
 */
#include "ux_view.h"
#include "drivers/display.h"
#include "gfx.h"

#include <stdio.h>
#include <string.h>

#ifndef XORBIT_FIRMWARE_VERSION
#define XORBIT_FIRMWARE_VERSION "0.3.0-beta"
#endif

#ifndef XORBIT_BETA_BUILD
#define XORBIT_BETA_BUILD 1
#endif

/* =========================================================================
 * Viewport Metrics Helper
 * ========================================================================= */

typedef struct {
    int  w;
    int  h;
    int  hdr_h;
    int  ftr_h;
    int  content_top;    /* First pixel below header divider */
    int  content_bottom; /* Exclusive bottom (top of footer) */
    int  content_h;
    bool tall;           /* true for >= 180px tall viewports (e.g. 240x240) */
} viewport_t;

static viewport_t get_viewport(void) {
    viewport_t vp;
    vp.w              = gfx_width();
    vp.h              = gfx_height();
    vp.hdr_h          = gfx_header_height();
    vp.ftr_h          = gfx_footer_height();
    vp.content_top    = vp.hdr_h + 1;
    vp.content_bottom = vp.h - vp.ftr_h;
    vp.content_h      = vp.content_bottom - vp.content_top;
    vp.tall           = (vp.h >= 180);
    return vp;
}

uint8_t ux_view_words_per_page(void) {
    return (gfx_height() >= 180) ? 6U : 3U;
}

static uint16_t toast_color(ux_toast_style_t style) {
    switch (style) {
        case UX_TOAST_GOOD: return COL_GREEN;
        case UX_TOAST_WARN: return COL_AMBER;
        case UX_TOAST_INFO:
        default:            return COL_CYAN;
    }
}

static void draw_toast(const viewport_t *vp, const ux_toast_vm_t *toast) {
    if (toast == NULL || !toast->active || toast->text == NULL) {
        return;
    }
    uint16_t col = toast_color(toast->style);
    int th = vp->tall ? 20 : 19;
    int ty = vp->tall ? (vp->content_bottom - th - 4) : 96;
    gfx_fill_rect(12, ty, vp->w - 24, th, COL_HEADER_BG);
    gfx_stroke_rect(12, ty, vp->w - 24, th, col, 1);
    gfx_draw_text_centered(toast->text, ty + (th - 7) / 2, col, 1, 0, vp->w);
}

/* Draws a roll history row with the final character optionally highlighted. */
static void draw_tape_row(const uint8_t *rolls, size_t offset, size_t count,
                          int x, int y, bool highlight_last) {
    if (count == 0U) {
        return;
    }
    char row[48];
    size_t p = 0U;
    for (size_t i = 0U; i < count && (p + 2U) < sizeof(row); i++) {
        if (i > 0U) {
            row[p++] = ' ';
        }
        row[p++] = (char)rolls[offset + i];
    }
    row[p] = '\0';

    if (highlight_last) {
        if (count > 1U) {
            char head[48];
            memcpy(head, row, p - 1U);
            head[p - 1U] = '\0';
            char last[2] = {row[p - 1U], '\0'};
            gfx_draw_text(head, x, y, COL_SLATE_300, 1);
            gfx_draw_text(last, x + (int)(p - 1U) * 6, y, COL_CYAN_LIGHT, 1);
        } else {
            gfx_draw_text(row, x, y, COL_CYAN_LIGHT, 1);
        }
    } else {
        gfx_draw_text(row, x, y, COL_SLATE_300, 1);
    }
}

/* =========================================================================
 * 1. BOOT SPLASH
 * ========================================================================= */

void ux_view_boot_splash(void) {
    viewport_t vp = get_viewport();
    gfx_clear(COL_BG);

    char ver_line[64];
    snprintf(ver_line, sizeof(ver_line), "xorbit %s", XORBIT_FIRMWARE_VERSION);

    if (!vp.tall) {
        gfx_stroke_rect(6, 6, vp.w - 12, vp.h - 12, COL_BORDER, 2);
#if XORBIT_BETA_BUILD
        gfx_draw_text_centered("xorbit", 16, COL_CYAN, 3, 0, vp.w);
        gfx_hline(44, 43, vp.w - 88, COL_DIV_BLUE1);
        gfx_draw_text_centered("24-WORD BIP39 GENERATOR", 50, COL_WHITE, 1, 0, vp.w);
        gfx_draw_text_centered("AIRGAPPED  *  FAIL-CLOSED", 62, COL_SLATE_300, 1, 0, vp.w);
        gfx_fill_rect(18, 76, vp.w - 36, 18, COL_CARD_WARN);
        gfx_stroke_rect(18, 76, vp.w - 36, 18, COL_AMBER, 1);
        gfx_draw_text_centered("BETA - NOT FOR REAL FUNDS", 82, COL_AMBER_LIGHT, 1, 0, vp.w);
        gfx_draw_text_centered(ver_line, 108, COL_AMBER, 1, 0, vp.w);
#else
        gfx_draw_text_centered("xorbit", 24, COL_CYAN, 3, 0, vp.w);
        gfx_hline(44, 52, vp.w - 88, COL_DIV_BLUE1);
        gfx_draw_text_centered("24-WORD BIP39 GENERATOR", 62, COL_WHITE, 1, 0, vp.w);
        gfx_draw_text_centered("AIRGAPPED  *  FAIL-CLOSED", 76, COL_SLATE_300, 1, 0, vp.w);
        gfx_draw_text_centered(ver_line, 108, COL_SLATE_500, 1, 0, vp.w);
#endif
    } else {
        int cy = vp.h / 2;
        int logo_scale = (gfx_measure_text("xorbit", 4) <= vp.w - 32) ? 4 : 3;
        int logo_h = 7 * logo_scale;
        int logo_y = cy - 64;

        gfx_stroke_rect(8, 8, vp.w - 16, vp.h - 16, COL_BORDER, 2);
        gfx_draw_text_centered("xorbit", logo_y, COL_CYAN, logo_scale, 0, vp.w);
        gfx_hline(36, logo_y + logo_h + 10, vp.w - 72, COL_DIV_BLUE1);
        gfx_draw_text_centered("24-WORD BIP39 GENERATOR", logo_y + logo_h + 24,
                               COL_WHITE, 1, 0, vp.w);
        gfx_draw_text_centered("AIRGAPPED  *  FAIL-CLOSED", logo_y + logo_h + 42,
                               COL_SLATE_300, 1, 0, vp.w);
#if XORBIT_BETA_BUILD
        int pill_y = logo_y + logo_h + 62;
        gfx_fill_rect(18, pill_y, vp.w - 36, 24, COL_CARD_WARN);
        gfx_stroke_rect(18, pill_y, vp.w - 36, 24, COL_AMBER, 1);
        gfx_draw_text_centered("BETA - NOT FOR REAL FUNDS", pill_y + 8,
                               COL_AMBER_LIGHT, 1, 0, vp.w);
        gfx_draw_text_centered(ver_line, vp.h - 36, COL_AMBER, 1, 0, vp.w);
#else
        gfx_draw_text_centered(ver_line, vp.h - 36, COL_SLATE_500, 1, 0, vp.w);
#endif
    }

    display_flush();
}

/* =========================================================================
 * 1a. BOOT-TIME BETA SOFTWARE NOTICE
 * ========================================================================= */

void ux_view_beta_warning(void) {
    viewport_t vp = get_viewport();
    gfx_clear(COL_BG);
    gfx_draw_header("BETA SOFTWARE", XORBIT_FIRMWARE_VERSION, COL_AMBER);

    if (!vp.tall) {
        gfx_fill_rect(6, 21, vp.w - 12, 95, COL_CARD_WARN);
        gfx_stroke_rect(6, 21, vp.w - 12, 95, COL_AMBER, 2);

        gfx_draw_text_centered("BETA SOFTWARE", 27, COL_AMBER, 2, 0, vp.w);
        gfx_hline(16, 45, vp.w - 32, COL_DIV_WARN1);

        gfx_draw_text_centered("Not audited for real funds.", 52, COL_AMBER_LIGHT, 1, 0, vp.w);
        gfx_draw_text_centered("Only use if you reviewed and", 66, COL_SLATE_200, 1, 0, vp.w);
        gfx_draw_text_centered("trust the source and build.", 78, COL_SLATE_200, 1, 0, vp.w);
        gfx_draw_text_centered("PRESS A TO CONTINUE", 99, COL_AMBER, 1, 0, vp.w);
    } else {
        int card_y = vp.content_top + 9;
        int card_h = vp.content_h - 18;
        gfx_fill_rect(8, card_y, vp.w - 16, card_h, COL_CARD_WARN);
        gfx_stroke_rect(8, card_y, vp.w - 16, card_h, COL_AMBER, 2);

        gfx_draw_text_centered("BETA SOFTWARE", card_y + 14, COL_AMBER, 2, 0, vp.w);
        gfx_hline(18, card_y + 38, vp.w - 36, COL_DIV_WARN1);

        gfx_draw_text_centered("Not audited for real funds.", card_y + 54, COL_AMBER_LIGHT, 1, 0, vp.w);
        gfx_draw_text_centered("Only use if you reviewed and", card_y + 78, COL_SLATE_200, 1, 0, vp.w);
        gfx_draw_text_centered("trust the source and build.", card_y + 94, COL_SLATE_200, 1, 0, vp.w);
        gfx_hline(18, card_y + card_h - 42, vp.w - 36, COL_DIV_WARN1);
        gfx_draw_text_centered("PRESS A TO CONTINUE", card_y + card_h - 26, COL_AMBER, 1, 0, vp.w);
    }

    gfx_draw_footer("B:Wipe & Halt", "A:Continue", COL_AMBER_LIGHT);
    display_flush();
}

/* =========================================================================
 * 1b. BOOT-TIME GLITCH / TAMPER ALERT SCREEN
 * ========================================================================= */

void ux_view_glitch_warning(uint32_t trig_status) {
    viewport_t vp = get_viewport();
    gfx_clear(COL_BG);
    gfx_draw_header("TAMPER ALERT", "GLITCH", COL_RED);

    char det_line[40];
    if (trig_status != 0U) {
        snprintf(det_line, sizeof(det_line), "HW Glitch Reset (DET=0x%X)",
                 (unsigned)(trig_status & 0xFU));
    } else {
        snprintf(det_line, sizeof(det_line), "HW Glitch Reset (POWMAN)");
    }

    if (!vp.tall) {
        gfx_fill_rect(6, 21, vp.w - 12, 95, COL_CARD_ERR);
        gfx_stroke_rect(6, 21, vp.w - 12, 95, COL_RED, 2);

        gfx_draw_text_centered("GLITCH DETECTED!", 27, COL_RED, 1, 0, vp.w);
        gfx_draw_text_centered(det_line, 38, COL_RED_LIGHT, 1, 0, vp.w);
        gfx_hline(16, 49, vp.w - 32, COL_DIV_ERR);

        gfx_draw_text_centered("Power/clock disturbance or", 56, COL_SLATE_200, 1, 0, vp.w);
        gfx_draw_text_centered("physical tamper tripped reset.", 68, COL_SLATE_200, 1, 0, vp.w);
        gfx_draw_text_centered("Check 5V USB supply or halt.", 84, COL_AMBER, 1, 0, vp.w);
        gfx_draw_text_centered("B=WIPE+HALT   A=ACK+CONTINUE", 101, COL_SLATE_300, 1, 0, vp.w);
    } else {
        int card_y = vp.content_top + 9;
        int card_h = vp.content_h - 18;
        gfx_fill_rect(8, card_y, vp.w - 16, card_h, COL_CARD_ERR);
        gfx_stroke_rect(8, card_y, vp.w - 16, card_h, COL_RED, 2);

        gfx_draw_text_centered("GLITCH ALERT!", card_y + 14, COL_RED, 2, 0, vp.w);
        gfx_draw_text_centered(det_line, card_y + 36, COL_RED_LIGHT, 1, 0, vp.w);
        gfx_hline(18, card_y + 50, vp.w - 36, COL_DIV_ERR);

        gfx_draw_text_centered("Power/clock disturbance or", card_y + 66, COL_SLATE_200, 1, 0, vp.w);
        gfx_draw_text_centered("physical tamper tripped the", card_y + 82, COL_SLATE_200, 1, 0, vp.w);
        gfx_draw_text_centered("RP2350 hardware detector.", card_y + 98, COL_SLATE_200, 1, 0, vp.w);
        gfx_draw_text_centered("Check 5V USB supply or halt.", card_y + 120, COL_AMBER, 1, 0, vp.w);
        gfx_hline(18, card_y + card_h - 40, vp.w - 36, COL_DIV_ERR);
        gfx_draw_text_centered("PRESS A TO ACKNOWLEDGE", card_y + card_h - 24, COL_AMBER, 1, 0, vp.w);
    }

    gfx_draw_footer("B:Wipe & Halt", "A:Acknowledge", COL_RED_LIGHT);
    display_flush();
}

/* =========================================================================
 * 2. MODE SELECT (Horizontal-Scroll Card Carousel)
 * ========================================================================= */

void ux_view_mode_select(const ux_mode_select_vm_t *vm) {
    viewport_t vp = get_viewport();
    const ux_mode_info_t *c = vm->modes[vm->cursor];
    uint16_t accent = c->warning ? COL_AMBER : COL_CYAN;
    bool has_left   = (vm->cursor > 0U);
    bool has_right  = (vm->cursor + 1U < vm->count);

    gfx_clear(COL_BG);

    char right_lbl[16];
    snprintf(right_lbl, sizeof(right_lbl), "MODE %u/%u",
             (unsigned)(vm->cursor + 1U), (unsigned)vm->count);
    gfx_draw_header("SELECT MODE", right_lbl, accent);

    const int card_x = 14;
    const int card_w = vp.w - 28;
    const int card_y = vp.tall ? (vp.content_top + 13) : 22;
    const int card_h = vp.tall ? (vp.content_h - 46) : 84;
    const int chev_y = vp.tall ? (card_y + (card_h - 14) / 2) : 57;

    /* Left / right chevrons (scale-2: 10x14 px) */
    gfx_draw_text("<", 2, chev_y, has_left ? accent : COL_BORDER, 2);
    gfx_draw_text(">", vp.w - 12, chev_y, has_right ? accent : COL_BORDER, 2);

    uint16_t card_bg = c->warning ? COL_CARD_WARN : COL_CARD_BG;
    uint16_t div1    = c->warning ? COL_DIV_WARN1 : COL_DIV_BLUE1;
    uint16_t div2    = c->warning ? COL_DIV_WARN2 : COL_DIV_BLUE2;

    gfx_fill_rect(card_x, card_y, card_w, card_h, card_bg);
    gfx_stroke_rect(card_x, card_y, card_w, card_h, accent, 2);

    /* Card header: scale-2 title + right-aligned tag pill */
    int hdr_pad_y = vp.tall ? 12 : 6;
    gfx_draw_text(c->title, card_x + 7, card_y + hdr_pad_y, accent, 2);

    int badge_w = gfx_measure_text(c->badge, 1);
    int pill_w  = badge_w + 8;
    int pill_h  = vp.tall ? 15 : 13;
    int pill_x  = card_x + card_w - 7 - pill_w;
    int pill_y  = card_y + hdr_pad_y;

    uint16_t pill_bg = COL_PILL_INFO_BG;
    uint16_t pill_bd = COL_CYAN;
    uint16_t pill_fg = COL_CYAN_LIGHT;
    if (c->badge_style == UX_BADGE_GOOD) {
        pill_bg = COL_PILL_GOOD_BG;
        pill_bd = COL_GREEN;
        pill_fg = COL_GREEN_LIGHT;
    } else if (c->badge_style == UX_BADGE_WARN) {
        pill_bg = COL_PILL_WARN_BG;
        pill_bd = COL_RED;
        pill_fg = COL_RED_LIGHT;
    }

    gfx_fill_rect(pill_x, pill_y, pill_w, pill_h, pill_bg);
    gfx_stroke_rect(pill_x, pill_y, pill_w, pill_h, pill_bd, 1);
    gfx_draw_text(c->badge, pill_x + 4, pill_y + (pill_h - 7) / 2, pill_fg, 1);

    /* Entropy sources formula band */
    int div1_y = vp.tall ? (card_y + 38) : (card_y + 24);
    int src_y  = vp.tall ? (card_y + 48) : (card_y + 29);
    int div2_y = vp.tall ? (card_y + 64) : (card_y + 40);
    int desc_y = vp.tall ? (card_y + 78) : (card_y + 46);
    int desc_step = vp.tall ? 18 : 12;

    gfx_hline(card_x + 7, div1_y, card_w - 14, div1);
    gfx_draw_text(c->sources, card_x + 7, src_y,
                  c->warning ? COL_AMBER_LIGHT : COL_CYAN_LIGHT, 1);
    gfx_hline(card_x + 7, div2_y, card_w - 14, div2);

    /* Explanation copy */
    for (uint8_t i = 0U; i < c->desc_lines; i++) {
        uint16_t lcol = COL_SLATE_300;
        if (c->warning && i == 1U) {
            lcol = COL_RED_LIGHT;
        } else if (i == 0U) {
            lcol = COL_WHITE;
        }
        gfx_draw_text(c->desc[i], card_x + 7, desc_y + (int)i * desc_step, lcol, 1);
    }

    /* Horizontal pagination track */
    const int active_w = vp.tall ? 24 : 18;
    const int dot_w    = vp.tall ? 10 : 8;
    const int dot_h    = vp.tall ? 6  : 4;
    const int dot_gap  = vp.tall ? 6  : 5;
    int total_dots_w   = active_w + (int)(vm->count - 1U) * (dot_w + dot_gap);
    int dot_x          = (vp.w - total_dots_w) / 2;
    int dot_y          = vp.tall ? (card_y + card_h + 14) : 110;

    for (size_t i = 0U; i < vm->count; i++) {
        bool is_curr = (i == vm->cursor);
        int w = is_curr ? active_w : dot_w;
        uint16_t dcol = is_curr ? accent : (vm->modes[i]->warning ? COL_DOT_WARN : COL_DOT_OFF);
        gfx_fill_rect(dot_x, dot_y, w, dot_h, dcol);
        dot_x += w + dot_gap;
    }

    gfx_draw_footer("JOY:Mode/Dim  B:Gamma", "A:Select", c->warning ? COL_AMBER : COL_SLATE_200);
    draw_toast(&vp, &vm->toast);
    display_flush();
}

/* =========================================================================
 * 3. RNG-ONLY NON-PRODUCTION WARNING SCREEN
 * ========================================================================= */

void ux_view_rng_warning(void) {
    viewport_t vp = get_viewport();
    gfx_clear(COL_BG);
    gfx_draw_header("WARNING", "NON-PROD", COL_RED);

    if (!vp.tall) {
        gfx_fill_rect(6, 21, vp.w - 12, 95, COL_CARD_ERR);
        gfx_stroke_rect(6, 21, vp.w - 12, 95, COL_RED, 2);

        gfx_draw_text_centered("NOT FOR PROD!", 27, COL_RED, 2, 0, vp.w);
        gfx_hline(16, 45, vp.w - 32, COL_DIV_ERR);

        gfx_draw_text_centered("RNG-Only uses NO dice (1 source).", 51, COL_RED_LIGHT, 1, 0, vp.w);
        gfx_draw_text_centered("Do NOT use for real funds.", 63, COL_AMBER, 1, 0, vp.w);
        gfx_draw_text_centered("Continue only if you know what", 78, COL_SLATE_300, 1, 0, vp.w);
        gfx_draw_text_centered("you are doing & accept the risk.", 90, COL_SLATE_300, 1, 0, vp.w);
        gfx_draw_text_centered("PRESS A = I ACCEPT THE RISK", 104, COL_AMBER, 1, 0, vp.w);
    } else {
        int card_y = vp.content_top + 9;
        int card_h = vp.content_h - 18;
        gfx_fill_rect(8, card_y, vp.w - 16, card_h, COL_CARD_ERR);
        gfx_stroke_rect(8, card_y, vp.w - 16, card_h, COL_RED, 2);

        gfx_draw_text_centered("NOT FOR PROD!", card_y + 14, COL_RED, 2, 0, vp.w);
        gfx_hline(18, card_y + 38, vp.w - 36, COL_DIV_ERR);

        gfx_draw_text_centered("RNG-Only uses NO dice (1 source).", card_y + 52, COL_RED_LIGHT, 1, 0, vp.w);
        gfx_draw_text_centered("Do NOT use for real funds.", card_y + 72, COL_AMBER, 1, 0, vp.w);
        gfx_draw_text_centered("Continue only if you know what", card_y + 96, COL_SLATE_300, 1, 0, vp.w);
        gfx_draw_text_centered("you are doing & accept the risk.", card_y + 112, COL_SLATE_300, 1, 0, vp.w);
        gfx_hline(18, card_y + card_h - 42, vp.w - 36, COL_DIV_ERR);
        gfx_draw_text_centered("PRESS A = I ACCEPT THE RISK", card_y + card_h - 26, COL_AMBER, 1, 0, vp.w);
    }

    gfx_draw_footer("B:Cancel", "A:Accept Risk", COL_SLATE_200);
    display_flush();
}

/* =========================================================================
 * 4. DICE ENTRY + CONFIRM FINISH / CONFIRM ABORT
 * ========================================================================= */

static void draw_dice_footer(const ux_dice_entry_vm_t *vm, bool ready) {
    if (vm->hold_btn != UX_HOLD_NONE && vm->show_hold_bar) {
        if (vm->hold_btn == UX_HOLD_A) {
            char hlbl[32];
            if (ready) {
                snprintf(hlbl, sizeof(hlbl), "HOLD A TO FINISH...");
                gfx_draw_hold_bar(hlbl, vm->hold_pct, COL_GREEN, COL_GREEN_DARK);
            } else {
                snprintf(hlbl, sizeof(hlbl), "NEED %u MORE ROLLS",
                         (unsigned)(XORBIT_MIN_DICE_ROLLS - vm->count));
                gfx_draw_hold_bar(hlbl, vm->hold_pct, COL_AMBER, COL_AMBER_DARK);
            }
        } else {
            gfx_draw_hold_bar("HOLD B TO CANCEL...", vm->hold_pct, COL_AMBER, COL_AMBER_DARK);
        }
    } else if (vm->count == 0U) {
        gfx_draw_footer("B:Back", "A:Add (Min 100)", COL_SLATE_200);
    } else if (ready) {
        gfx_draw_footer("Hold B:Quit", "Hold A:Finish!", COL_GREEN);
    } else {
        gfx_draw_footer("B:Undo  Hold B:Quit", "A:Add", COL_SLATE_200);
    }
}

void ux_view_dice_entry(const ux_dice_entry_vm_t *vm) {
    viewport_t vp = get_viewport();
    bool ready = (vm->count >= XORBIT_MIN_DICE_ROLLS);
    uint16_t accent = ready ? COL_GREEN : COL_CYAN;

    gfx_clear(COL_BG);

    char title[24];
    char count_lbl[20];
    snprintf(title, sizeof(title), "DICE (%s)", vm->mode_info->short_label);
    if (ready) {
        snprintf(count_lbl, sizeof(count_lbl), "%u READY", (unsigned)vm->count);
    } else {
        snprintf(count_lbl, sizeof(count_lbl), "%u/%u",
                 (unsigned)vm->count, XORBIT_MIN_DICE_ROLLS);
    }
    gfx_draw_header(title, count_lbl, accent);

    if (!vp.tall) {
        /* Compact wide layout (240x135): side-by-side die & 2-row 18-roll tape */
        const int bar_x = 6;
        const int bar_y = 21;
        const int bar_w = vp.w - 12;
        const int bar_h = 5;
        gfx_fill_rect(bar_x, bar_y, bar_w, bar_h, COL_BORDER);
        int fill_w = ready ? bar_w : (int)((vm->count * (size_t)bar_w) / XORBIT_MIN_DICE_ROLLS);
        if (fill_w > 0) {
            gfx_fill_rect(bar_x, bar_y, fill_w, bar_h, accent);
        }

        const int die_size = 64;
        const int die_x    = 24;
        const int die_y    = 38;
        gfx_draw_text("<", 8, die_y + 25, COL_SLATE_400, 2);
        gfx_draw_die(vm->current_die, die_x, die_y, die_size, COL_DIE_BG, accent, COL_WHITE);
        gfx_draw_text(">", die_x + die_size + 4, die_y + 25, COL_SLATE_400, 2);
        gfx_draw_text_centered("JOY: 1-6", 107, COL_SLATE_400, 1, die_x, die_size);

        char die_str[2] = {(char)('0' + vm->current_die), '\0'};
        gfx_draw_text(die_str, 116, 35, COL_WHITE, 4);
        gfx_draw_text("A:ADD", 148, 33, COL_GREEN, 1);
        gfx_draw_text(vm->count > 0U ? "B:UNDO" : "B:BACK", 148, 44,
                      vm->count > 0U ? COL_AMBER : COL_SLATE_300, 1);
        gfx_draw_text("HOLD A:DONE", 148, 55, ready ? COL_GREEN : COL_SLATE_500, 1);

        const int tape_x = 112;
        const int tape_y = 70;
        const int tape_w = vp.w - tape_x - 6;
        const int tape_h = 44;
        gfx_fill_rect(tape_x, tape_y, tape_w, tape_h, COL_CARD_DARK);
        gfx_stroke_rect(tape_x, tape_y, tape_w, tape_h, COL_BORDER, 1);
        gfx_draw_text(vm->count > 18U ? "LAST 18:" : "RECENT:",
                      tape_x + 5, tape_y + 4, COL_SLATE_400, 1);
        if (vm->count > 0U) {
            char num_lbl[12];
            snprintf(num_lbl, sizeof(num_lbl), "#%u", (unsigned)vm->count);
            gfx_draw_text_right(num_lbl, tape_x + tape_w - 5, tape_y + 4, COL_SLATE_400, 1);
        }

        if (vm->count == 0U) {
            gfx_draw_text("Roll d6, pick 1-6,", tape_x + 5, tape_y + 17, COL_SLATE_300, 1);
            gfx_draw_text("then press A.", tape_x + 5, tape_y + 29, COL_SLATE_300, 1);
        } else {
            size_t start = (vm->count > 18U) ? (vm->count - 18U) : 0U;
            size_t shown = vm->count - start;
            size_t r1_n  = (shown > 9U) ? 9U : shown;
            size_t r2_n  = (shown > 9U) ? (shown - 9U) : 0U;

            if (r2_n == 0U) {
                draw_tape_row(vm->rolls, start, r1_n, tape_x + 6, tape_y + 18, true);
            } else {
                draw_tape_row(vm->rolls, start, r1_n, tape_x + 6, tape_y + 17, false);
                draw_tape_row(vm->rolls, start + 9U, r2_n, tape_x + 6, tape_y + 30, true);
            }
        }
    } else {
        /* Tall / square layout (e.g. 240x240): larger die + full-width 3-row tape */
        const int bar_x = 8;
        const int bar_y = vp.content_top + 5;
        const int bar_w = vp.w - 16;
        const int bar_h = 8;
        gfx_fill_rect(bar_x, bar_y, bar_w, bar_h, COL_BORDER);
        int fill_w = ready ? bar_w : (int)((vm->count * (size_t)bar_w) / XORBIT_MIN_DICE_ROLLS);
        if (fill_w > 0) {
            gfx_fill_rect(bar_x, bar_y, fill_w, bar_h, accent);
        }

        /* Upper zone: visual die on left, big numeral + controls on right */
        const int die_size = 76;
        const int die_x    = 24;
        const int die_y    = bar_y + bar_h + 10;
        gfx_draw_text("<", 8, die_y + (die_size - 14) / 2, COL_SLATE_400, 2);
        gfx_draw_die(vm->current_die, die_x, die_y, die_size, COL_DIE_BG, accent, COL_WHITE);
        gfx_draw_text(">", die_x + die_size + 4, die_y + (die_size - 14) / 2, COL_SLATE_400, 2);
        gfx_draw_text_centered("JOY: 1-6", die_y + die_size + 5, COL_SLATE_400, 1, die_x, die_size);

        const int info_x = die_x + die_size + 26;
        char die_str[2] = {(char)('0' + vm->current_die), '\0'};
        gfx_draw_text(die_str, info_x, die_y + 2, COL_WHITE, 5);

        const int leg_x = info_x + 34;
        gfx_draw_text("A:ADD", leg_x, die_y + 4, COL_GREEN, 1);
        gfx_draw_text(vm->count > 0U ? "B:UNDO" : "B:BACK", leg_x, die_y + 18,
                      vm->count > 0U ? COL_AMBER : COL_SLATE_300, 1);
        gfx_draw_text("HOLD A:DONE", leg_x, die_y + 32, ready ? COL_GREEN : COL_SLATE_500, 1);

        gfx_hline(info_x, die_y + 46, vp.w - info_x - 8, COL_BORDER);
        if (ready) {
            gfx_draw_text("MIN 100 MET!", info_x, die_y + 54, COL_GREEN, 1);
            gfx_draw_text("ADD MORE OR", info_x, die_y + 66, COL_SLATE_300, 1);
            gfx_draw_text("HOLD A TO END", info_x, die_y + 78, COL_SLATE_300, 1);
        } else {
            char rem_lbl[24];
            snprintf(rem_lbl, sizeof(rem_lbl), "%u LEFT",
                     (unsigned)(XORBIT_MIN_DICE_ROLLS - vm->count));
            gfx_draw_text(rem_lbl, info_x, die_y + 54, COL_CYAN_LIGHT, 1);
            gfx_draw_text("HOLD B:QUIT", info_x, die_y + 68, COL_SLATE_400, 1);
        }

        /* Lower zone: full-width 3-row recent roll history tape */
        const int tape_x = 8;
        const int tape_y = die_y + die_size + 18;
        const int tape_w = vp.w - 16;
        const int tape_h = vp.content_bottom - tape_y - 6;

        size_t per_row = (size_t)((tape_w - 16) / 12);
        if (per_row > 16U) per_row = 16U;
        if (per_row < 9U)  per_row = 9U;
        const size_t max_rows   = 3U;
        const size_t max_shown  = per_row * max_rows;

        gfx_fill_rect(tape_x, tape_y, tape_w, tape_h, COL_CARD_DARK);
        gfx_stroke_rect(tape_x, tape_y, tape_w, tape_h, COL_BORDER, 1);

        char tape_hdr[20];
        if (vm->count > max_shown) {
            snprintf(tape_hdr, sizeof(tape_hdr), "LAST %u:", (unsigned)max_shown);
        } else {
            snprintf(tape_hdr, sizeof(tape_hdr), "RECENT ROLLS:");
        }
        gfx_draw_text(tape_hdr, tape_x + 6, tape_y + 5, COL_SLATE_400, 1);
        if (vm->count > 0U) {
            char num_lbl[12];
            snprintf(num_lbl, sizeof(num_lbl), "#%u", (unsigned)vm->count);
            gfx_draw_text_right(num_lbl, tape_x + tape_w - 6, tape_y + 5, COL_SLATE_400, 1);
        }
        gfx_hline(tape_x + 6, tape_y + 15, tape_w - 12, COL_DIV_ROW);

        if (vm->count == 0U) {
            gfx_draw_text_centered("Roll a real d6, select 1-6",
                                   tape_y + 27, COL_SLATE_300, 1, tape_x, tape_w);
            gfx_draw_text_centered("with joystick, then press A.",
                                   tape_y + 43, COL_SLATE_300, 1, tape_x, tape_w);
        } else {
            size_t start = (vm->count > max_shown) ? (vm->count - max_shown) : 0U;
            size_t shown = vm->count - start;
            size_t rows_used = (shown + per_row - 1U) / per_row;
            int row_step = (tape_h - 22) / (int)max_rows;
            if (row_step < 13) row_step = 13;
            int row_y0 = tape_y + 21;
            int row_x  = tape_x + 10;

            for (size_t r = 0U; r < rows_used; r++) {
                size_t off = start + r * per_row;
                size_t rem = vm->count - off;
                size_t n   = (rem > per_row) ? per_row : rem;
                bool is_last = (r + 1U == rows_used);
                draw_tape_row(vm->rolls, off, n, row_x, row_y0 + (int)r * row_step, is_last);
            }
        }
    }

    draw_dice_footer(vm, ready);
    draw_toast(&vp, &vm->toast);
    display_flush();
}

void ux_view_confirm_dice_finish(const ux_mode_info_t *mode_info, size_t count) {
    viewport_t vp = get_viewport();
    gfx_clear(COL_BG);

    char hdr_r[20];
    snprintf(hdr_r, sizeof(hdr_r), "%u ROLLS", (unsigned)count);
    gfx_draw_header("CONFIRM DICE", hdr_r, COL_GREEN);

    char headline[24];
    if (count >= 1000U) {
        snprintf(headline, sizeof(headline), "%u ROLLS OK", (unsigned)count);
    } else {
        snprintf(headline, sizeof(headline), "%u ROLLS READY", (unsigned)count);
    }
    char mode_lbl[32];
    snprintf(mode_lbl, sizeof(mode_lbl), "Mode: %s", mode_info->full_label);

    if (!vp.tall) {
        gfx_fill_rect(8, 24, vp.w - 16, 88, COL_CARD_DARK);
        gfx_stroke_rect(8, 24, vp.w - 16, 88, COL_GREEN, 1);

        gfx_draw_text_centered(headline, 34, COL_GREEN, 2, 0, vp.w);
        gfx_hline(20, 54, vp.w - 40, COL_BORDER);

        gfx_draw_text_centered(mode_lbl, 63, COL_WHITE, 1, 0, vp.w);
        gfx_draw_text_centered("Generate 24-word BIP39", 80, COL_SLATE_300, 1, 0, vp.w);
        gfx_draw_text_centered("mnemonic now?", 93, COL_SLATE_300, 1, 0, vp.w);
    } else {
        int card_y = vp.content_top + 15;
        int card_h = vp.content_h - 30;
        gfx_fill_rect(10, card_y, vp.w - 20, card_h, COL_CARD_DARK);
        gfx_stroke_rect(10, card_y, vp.w - 20, card_h, COL_GREEN, 2);

        gfx_draw_text_centered(headline, card_y + 18, COL_GREEN, 2, 0, vp.w);
        gfx_hline(24, card_y + 46, vp.w - 48, COL_BORDER);

        gfx_draw_text_centered(mode_lbl, card_y + 64, COL_WHITE, 1, 0, vp.w);
        gfx_draw_text_centered("Generate 24-word BIP39", card_y + 92, COL_SLATE_300, 1, 0, vp.w);
        gfx_draw_text_centered("mnemonic now?", card_y + 110, COL_SLATE_300, 1, 0, vp.w);
    }

    gfx_draw_footer("B:More Rolls", "A:Generate", COL_GREEN);
    display_flush();
}

void ux_view_confirm_weak_dice(const ux_mode_info_t *mode_info, size_t count,
                               xorbit_dice_quality_t quality) {
    viewport_t vp = get_viewport();
    bool dice_only = (mode_info->id == XORBIT_MODE_DICE_ONLY);

    uint16_t accent       = dice_only ? COL_RED : COL_AMBER;
    uint16_t accent_light = dice_only ? COL_RED_LIGHT : COL_AMBER_LIGHT;
    uint16_t card_bg      = dice_only ? COL_CARD_ERR : COL_CARD_WARN;
    uint16_t div_col      = dice_only ? COL_DIV_ERR : COL_DIV_WARN1;
    uint16_t line1_col    = dice_only ? COL_AMBER : COL_WHITE;

    const char *hdr_title = dice_only ? "WARNING" : "WEAK DICE";
    const char *reason    = (quality == XORBIT_DICE_QUALITY_SKEWED)
                                ? "Rolls look heavily skewed."
                                : "Rolls look patterned/repeated.";
    const char *line1     = dice_only ? "Seed may be guessed & swept!"
                                      : "Dice add weak/no entropy here.";
    const char *line2     = dice_only ? "Roll real fair dice for funds."
                                      : "Only chip RNG protects seed.";

    gfx_clear(COL_BG);

    char hdr_r[20];
    snprintf(hdr_r, sizeof(hdr_r), "%u ROLLS", (unsigned)count);
    gfx_draw_header(hdr_title, hdr_r, accent);

    if (!vp.tall) {
        gfx_fill_rect(6, 21, vp.w - 12, 95, card_bg);
        gfx_stroke_rect(6, 21, vp.w - 12, 95, accent, 2);

        gfx_draw_text_centered("WEAK DICE!", 27, accent, 2, 0, vp.w);
        gfx_hline(16, 45, vp.w - 32, div_col);

        gfx_draw_text_centered(reason, 52, accent_light, 1, 0, vp.w);
        gfx_draw_text_centered(line1, 66, line1_col, 1, 0, vp.w);
        gfx_draw_text_centered(line2, 79, COL_SLATE_300, 1, 0, vp.w);
        gfx_draw_text_centered("B=BACK TO ROLLS  A=USE ANYWAY", 100, COL_AMBER, 1, 0, vp.w);
    } else {
        int card_y = vp.content_top + 9;
        int card_h = vp.content_h - 18;
        gfx_fill_rect(8, card_y, vp.w - 16, card_h, card_bg);
        gfx_stroke_rect(8, card_y, vp.w - 16, card_h, accent, 2);

        gfx_draw_text_centered("WEAK DICE!", card_y + 14, accent, 2, 0, vp.w);
        gfx_hline(18, card_y + 38, vp.w - 36, div_col);

        gfx_draw_text_centered(reason, card_y + 52, accent_light, 1, 0, vp.w);
        gfx_draw_text_centered(line1, card_y + 72, line1_col, 1, 0, vp.w);
        gfx_draw_text_centered(line2, card_y + 92, COL_SLATE_300, 1, 0, vp.w);
        gfx_draw_text_centered("Press B to undo or re-roll.", card_y + 114, COL_SLATE_400, 1, 0, vp.w);
        gfx_hline(18, card_y + card_h - 40, vp.w - 36, div_col);
        gfx_draw_text_centered("PRESS A = USE ROLLS ANYWAY", card_y + card_h - 24, COL_AMBER, 1, 0, vp.w);
    }

    gfx_draw_footer("B:Back", "A:Use Anyway", accent_light);
    display_flush();
}

void ux_view_confirm_dice_abort(size_t count) {
    viewport_t vp = get_viewport();
    gfx_clear(COL_BG);
    gfx_draw_header("CANCEL SESSION", "", COL_AMBER);

    char cnt_lbl[28];
    snprintf(cnt_lbl, sizeof(cnt_lbl), "Current count: %u", (unsigned)count);

    if (!vp.tall) {
        gfx_fill_rect(8, 24, vp.w - 16, 88, COL_CARD_ABORT);
        gfx_stroke_rect(8, 24, vp.w - 16, 88, COL_AMBER, 1);

        gfx_draw_text_centered("DISCARD ROLLS?", 34, COL_AMBER, 2, 0, vp.w);
        gfx_hline(20, 54, vp.w - 40, COL_DIV_ABORT);

        gfx_draw_text_centered(cnt_lbl, 63, COL_WHITE, 1, 0, vp.w);
        gfx_draw_text_centered("All entered rolls will be", 80, COL_SLATE_300, 1, 0, vp.w);
        gfx_draw_text_centered("cleared immediately.", 93, COL_SLATE_300, 1, 0, vp.w);
    } else {
        int card_y = vp.content_top + 15;
        int card_h = vp.content_h - 30;
        gfx_fill_rect(10, card_y, vp.w - 20, card_h, COL_CARD_ABORT);
        gfx_stroke_rect(10, card_y, vp.w - 20, card_h, COL_AMBER, 2);

        gfx_draw_text_centered("DISCARD ROLLS?", card_y + 18, COL_AMBER, 2, 0, vp.w);
        gfx_hline(24, card_y + 46, vp.w - 48, COL_DIV_ABORT);

        gfx_draw_text_centered(cnt_lbl, card_y + 64, COL_WHITE, 1, 0, vp.w);
        gfx_draw_text_centered("All entered rolls will be", card_y + 92, COL_SLATE_300, 1, 0, vp.w);
        gfx_draw_text_centered("cleared immediately.", card_y + 110, COL_SLATE_300, 1, 0, vp.w);
    }

    gfx_draw_footer("B:Keep Going", "A:Discard", COL_AMBER);
    display_flush();
}

/* =========================================================================
 * 5. GENERATING PIPELINE VIEW
 * ========================================================================= */

void ux_view_generating(const ux_gen_vm_t *vm) {
    viewport_t vp = get_viewport();
    gfx_clear(COL_BG);
    gfx_draw_header("GENERATING", vm->mode_info->full_label, COL_CYAN);

    int row_step;
    int start_y;
    int div_off;
    if (!vp.tall) {
        row_step = (vm->step_count >= 5U) ? 18 : 22;
        start_y  = (vm->step_count >= 5U) ? 25 : 28;
        div_off  = 11;
    } else {
        row_step = (vm->step_count >= 5U) ? 34 : 40;
        int total_h = (int)vm->step_count * row_step;
        start_y  = vp.content_top + (vp.content_h - total_h) / 2 + 6;
        div_off  = 17;
    }

    for (uint8_t i = 0U; i < vm->step_count; i++) {
        int y = start_y + (int)i * row_step;
        const char *badge = "[ .. ]";
        uint16_t bcol = COL_SLATE_500;
        if (vm->status[i] == (uint8_t)XORBIT_STEP_RUNNING) {
            badge = "[....]";
            bcol  = COL_CYAN;
        } else if (vm->status[i] == (uint8_t)XORBIT_STEP_OK) {
            badge = "[ OK ]";
            bcol  = COL_GREEN;
        } else if (vm->status[i] == (uint8_t)XORBIT_STEP_FAIL) {
            badge = "[FAIL]";
            bcol  = COL_RED;
        }

        gfx_draw_text(vm->labels[i], 10, y,
                      (vm->status[i] == 0U) ? COL_SLATE_400 : COL_WHITE, 1);
        gfx_draw_text_right(badge, vp.w - 10, y, bcol, 1);
        gfx_hline(10, y + div_off, vp.w - 20, COL_DIV_ROW);
    }

    bool all_ok   = (vm->step_count > 0U);
    bool any_fail = false;
    for (uint8_t i = 0U; i < vm->step_count; i++) {
        if (vm->status[i] != (uint8_t)XORBIT_STEP_OK) {
            all_ok = false;
        }
        if (vm->status[i] == (uint8_t)XORBIT_STEP_FAIL) {
            any_fail = true;
        }
    }

    if (all_ok) {
        gfx_draw_footer("Press A to continue", "Complete", COL_GREEN);
    } else if (any_fail) {
        gfx_draw_footer("Entropy failed", "FAILED", COL_RED);
    } else {
        gfx_draw_footer("Please wait...", "Fail-closed", COL_SLATE_200);
    }
    display_flush();
}

/* =========================================================================
 * 6. MNEMONIC VIEW + QUIZ INTRO + QUIZ QUESTION + WIPE CONFIRM
 * ========================================================================= */

void ux_view_mnemonic_page(const uint16_t word_indices[XORBIT_BIP39_WORD_COUNT],
                           uint8_t page, uint8_t words_per_page, uint8_t total_pages) {
    viewport_t vp = get_viewport();
    gfx_clear(COL_BG);

    char hdr_r[16];
    snprintf(hdr_r, sizeof(hdr_r), "PAGE %u/%u",
             (unsigned)(page + 1U), (unsigned)total_pages);
    gfx_draw_header("SEED WORDS", hdr_r, COL_CYAN);

    int card_h   = 28;
    int row_step = vp.tall ? 31 : 32;
    int start_y;
    if (!vp.tall) {
        start_y = 23;
    } else {
        int total_h = (int)(words_per_page - 1U) * row_step + card_h;
        start_y = vp.content_top + (vp.content_h - total_h) / 2;
    }

    uint8_t start = (uint8_t)(page * words_per_page);
    for (uint8_t i = 0U; i < words_per_page; i++) {
        uint8_t idx = (uint8_t)(start + i);
        if (idx >= XORBIT_BIP39_WORD_COUNT) {
            break;
        }
        const char *word = xorbit_bip39_word(word_indices[idx]);
        if (word == NULL) {
            word = "???";
        }

        char num_str[8];
        snprintf(num_str, sizeof(num_str), "%02u.", (unsigned)(idx + 1U));
        int y = start_y + (int)i * row_step;

        gfx_fill_rect(8, y, vp.w - 16, card_h, COL_CARD_WORD);
        gfx_stroke_rect(8, y, vp.w - 16, card_h, COL_BORDER, 1);

        gfx_draw_text(num_str, 18, y + 7, COL_CYAN, 2);
        gfx_draw_text(word, 62, y + 7, COL_WHITE, 2);
    }

    const char *left_hint  = (page > 0U) ? "B/LT:Prev" : "Write down";
    const char *right_hint = (page + 1U < total_pages) ? "A/RT:Next" : "A:Verify >";
    gfx_draw_footer(left_hint, right_hint, COL_SLATE_200);
    display_flush();
}

void ux_view_quiz_intro(bool quiz_ready, uint8_t quiz_idx) {
    viewport_t vp = get_viewport();
    gfx_clear(COL_BG);
    gfx_draw_header("VERIFY BACKUP", "24 CHECKS", COL_CYAN);

    if (!vp.tall) {
        gfx_fill_rect(8, 23, vp.w - 16, 90, COL_CARD_DARK);
        gfx_stroke_rect(8, 23, vp.w - 16, 90, COL_CYAN, 1);

        gfx_draw_text_centered("QUIZ", 31, COL_CYAN, 2, 0, vp.w);
        gfx_draw_text_centered("Confirm all 24 words in random", 53, COL_WHITE, 1, 0, vp.w);
        gfx_draw_text_centered("order from your written backup", 66, COL_WHITE, 1, 0, vp.w);
        gfx_draw_text_centered("before memory wipe.", 79, COL_SLATE_300, 1, 0, vp.w);
        gfx_draw_text_centered("Press B anytime to re-read.", 97, COL_SLATE_400, 1, 0, vp.w);
    } else {
        int card_y = vp.content_top + 12;
        int card_h = vp.content_h - 24;
        gfx_fill_rect(10, card_y, vp.w - 20, card_h, COL_CARD_DARK);
        gfx_stroke_rect(10, card_y, vp.w - 20, card_h, COL_CYAN, 2);

        gfx_draw_text_centered("QUIZ", card_y + 18, COL_CYAN, 2, 0, vp.w);
        gfx_hline(24, card_y + 44, vp.w - 48, COL_DIV_BLUE1);
        gfx_draw_text_centered("Confirm all 24 words in random", card_y + 62, COL_WHITE, 1, 0, vp.w);
        gfx_draw_text_centered("order from your written backup", card_y + 80, COL_WHITE, 1, 0, vp.w);
        gfx_draw_text_centered("before memory wipe.", card_y + 98, COL_SLATE_300, 1, 0, vp.w);
        gfx_draw_text_centered("Press B anytime to re-read.", card_y + card_h - 28,
                               COL_SLATE_400, 1, 0, vp.w);
    }

    char start_hint[24];
    if (quiz_ready && quiz_idx > 0U) {
        snprintf(start_hint, sizeof(start_hint), "A:Resume %u/24", (unsigned)(quiz_idx + 1U));
    } else {
        snprintf(start_hint, sizeof(start_hint), "A:Start");
    }
    gfx_draw_footer("B:Re-read", start_hint, COL_SLATE_200);
    display_flush();
}

void ux_view_quiz_question(const ux_quiz_vm_t *vm) {
    viewport_t vp = get_viewport();
    gfx_clear(COL_BG);

    char hdr_l[20];
    char hdr_r[16];
    snprintf(hdr_l, sizeof(hdr_l), "VERIFY %u/24", (unsigned)(vm->quiz_idx + 1U));
    snprintf(hdr_r, sizeof(hdr_r), "WORD #%02u", (unsigned)(vm->word_pos + 1U));
    gfx_draw_header(hdr_l, hdr_r, COL_CYAN);

    int prompt_y = vp.tall ? (vp.content_top + 8) : 22;
    char prompt[24];
    snprintf(prompt, sizeof(prompt), "Select word #%02u:", (unsigned)(vm->word_pos + 1U));
    gfx_draw_text(prompt, 8, prompt_y, COL_SLATE_300, 1);

    if (vm->wrong_feedback) {
        gfx_draw_text_right("WRONG! B:Check", vp.w - 8, prompt_y, COL_RED, 1);
    }

    const int margin  = 6;
    const int col_gap = 6;
    const int card_w  = (vp.w - 2 * margin - col_gap) / 2;
    const int col_x[2] = {margin, margin + card_w + col_gap};

    int card_h;
    int row_y[2];
    if (!vp.tall) {
        card_h   = 36;
        row_y[0] = 35;
        row_y[1] = 77;
    } else {
        int grid_top    = prompt_y + 18;
        int grid_bottom = vp.content_bottom - 10;
        int row_gap     = 10;
        card_h   = (grid_bottom - grid_top - row_gap) / 2;
        row_y[0] = grid_top;
        row_y[1] = grid_top + card_h + row_gap;
    }

    for (uint8_t i = 0U; i < 4U; i++) {
        int x = col_x[i & 1U];
        int y = row_y[i >> 1];
        bool sel = (vm->cursor == i);

        gfx_fill_rect(x, y, card_w, card_h, sel ? COL_CARD_SEL : COL_CARD_DARK);
        gfx_stroke_rect(x, y, card_w, card_h, sel ? COL_CYAN : COL_BORDER, sel ? 2 : 1);
        if (sel) {
            int bar_pad = vp.tall ? 10 : 6;
            gfx_fill_rect(x + 4, y + bar_pad, 3, card_h - 2 * bar_pad, COL_CYAN);
        }

        const char *w = xorbit_bip39_word(vm->choices[i]);
        if (w == NULL) {
            w = "???";
        }
        int text_y = y + (card_h - 14) / 2;
        gfx_draw_text(w, x + 11, text_y, sel ? COL_WHITE : COL_SLATE_200, 2);
    }

    gfx_draw_footer("B:Review", "JOY:Pick  A:OK", COL_SLATE_200);
    display_flush();
}

void ux_view_wipe_confirm(void) {
    viewport_t vp = get_viewport();
    gfx_clear(COL_BG);
    gfx_draw_header("VERIFIED", "24/24 OK", COL_GREEN);

    if (!vp.tall) {
        gfx_fill_rect(8, 23, vp.w - 16, 90, COL_CARD_OK);
        gfx_stroke_rect(8, 23, vp.w - 16, 90, COL_GREEN, 1);

        gfx_draw_text_centered("BACKUP OK!", 32, COL_GREEN, 2, 0, vp.w);
        gfx_draw_text_centered("All 24 words matched.", 54, COL_WHITE, 1, 0, vp.w);
        gfx_draw_text_centered("Wipe display GRAM, RAM, and", 70, COL_SLATE_300, 1, 0, vp.w);
        gfx_draw_text_centered("halt device now?", 82, COL_SLATE_300, 1, 0, vp.w);
        gfx_draw_text_centered("(Requires USB power-cycle)", 98, COL_SLATE_400, 1, 0, vp.w);
    } else {
        int card_y = vp.content_top + 12;
        int card_h = vp.content_h - 24;
        gfx_fill_rect(10, card_y, vp.w - 20, card_h, COL_CARD_OK);
        gfx_stroke_rect(10, card_y, vp.w - 20, card_h, COL_GREEN, 2);

        gfx_draw_text_centered("BACKUP OK!", card_y + 18, COL_GREEN, 2, 0, vp.w);
        gfx_hline(24, card_y + 44, vp.w - 48, COL_GREEN_DARK);
        gfx_draw_text_centered("All 24 words matched.", card_y + 62, COL_WHITE, 1, 0, vp.w);
        gfx_draw_text_centered("Wipe display GRAM, RAM, and", card_y + 88, COL_SLATE_300, 1, 0, vp.w);
        gfx_draw_text_centered("halt device now?", card_y + 104, COL_SLATE_300, 1, 0, vp.w);
        gfx_draw_text_centered("(Requires USB power-cycle)", card_y + card_h - 28,
                               COL_SLATE_400, 1, 0, vp.w);
    }

    gfx_draw_footer("B:Re-read", "A:Wipe & Halt", COL_GREEN);
    display_flush();
}

/* =========================================================================
 * 7. ERROR HALT & WIPED HALT SCREENS
 * ========================================================================= */

void ux_view_error(const ux_error_vm_t *vm) {
    viewport_t vp = get_viewport();
    gfx_clear(COL_BG);
    gfx_draw_header("FAIL-CLOSED", "ABORT", COL_RED);

    if (!vp.tall) {
        gfx_fill_rect(6, 21, vp.w - 12, 95, COL_CARD_ERR);
        gfx_stroke_rect(6, 21, vp.w - 12, 95, COL_RED, 2);

        gfx_draw_text_centered(vm->title, 27, COL_RED, 1, 0, vp.w);
        gfx_draw_text_centered(vm->code, 38, COL_RED_LIGHT, 1, 0, vp.w);
        gfx_hline(18, 49, vp.w - 36, COL_DIV_ERR);

        gfx_draw_text_centered(vm->line1, 58, COL_SLATE_200, 1, 0, vp.w);
        gfx_draw_text_centered(vm->line2, 71, COL_SLATE_200, 1, 0, vp.w);

        gfx_draw_text_centered("NO FALLBACK ALLOWED", 101, COL_AMBER, 1, 0, vp.w);
    } else {
        int card_y = vp.content_top + 9;
        int card_h = vp.content_h - 18;
        gfx_fill_rect(8, card_y, vp.w - 16, card_h, COL_CARD_ERR);
        gfx_stroke_rect(8, card_y, vp.w - 16, card_h, COL_RED, 2);

        int title_scale = (gfx_measure_text(vm->title, 2) <= vp.w - 28) ? 2 : 1;
        int title_h = 7 * title_scale;
        gfx_draw_text_centered(vm->title, card_y + 14, COL_RED, title_scale, 0, vp.w);
        gfx_draw_text_centered(vm->code, card_y + 22 + title_h, COL_RED_LIGHT, 1, 0, vp.w);
        gfx_hline(18, card_y + 38 + title_h, vp.w - 36, COL_DIV_ERR);

        gfx_draw_text_centered(vm->line1, card_y + 56 + title_h, COL_SLATE_200, 1, 0, vp.w);
        gfx_draw_text_centered(vm->line2, card_y + 72 + title_h, COL_SLATE_200, 1, 0, vp.w);

        gfx_hline(18, card_y + card_h - 42, vp.w - 36, COL_DIV_ERR);
        gfx_draw_text_centered("NO FALLBACK ALLOWED", card_y + card_h - 26, COL_AMBER, 1, 0, vp.w);
    }

    gfx_draw_footer("Secrets will wipe", "A:Wipe & Halt", COL_RED_LIGHT);
    display_flush();
}

void ux_view_wiped_halt(void) {
    viewport_t vp = get_viewport();
    gfx_clear(COL_BLACK);

    if (!vp.tall) {
        gfx_stroke_rect(16, 22, vp.w - 32, vp.h - 44, COL_BORDER, 1);
        gfx_draw_text_centered("MEMORY WIPED", 38, COL_SLATE_200, 2, 0, vp.w);
        gfx_draw_text_centered("GRAM + RAM ZEROIZED", 66, COL_SLATE_400, 1, 0, vp.w);
        gfx_draw_text_centered("UNPLUG USB POWER", 88, COL_CYAN_LIGHT, 1, 0, vp.w);
    } else {
        int cy = vp.h / 2;
        gfx_stroke_rect(16, 36, vp.w - 32, vp.h - 72, COL_BORDER, 1);
        gfx_draw_text_centered("MEMORY WIPED", cy - 34, COL_SLATE_200, 2, 0, vp.w);
        gfx_hline(40, cy - 8, vp.w - 80, COL_BORDER);
        gfx_draw_text_centered("GRAM + RAM ZEROIZED", cy + 8, COL_SLATE_400, 1, 0, vp.w);
        gfx_draw_text_centered("UNPLUG USB POWER", cy + 32, COL_CYAN_LIGHT, 1, 0, vp.w);
    }

    display_flush();
}
