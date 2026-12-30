/*
 * xorbit-pi Viewport-Independent UX Presenter Contract
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * Separates the UX state machine (ux.c) from display rendering (ux_view.c).
 * ux_view.c depends only on gfx.h, display.h, and xorbit_entropy.h (zero SDK
 * or input dependencies), allowing host-side viewport testing and clean
 * support for multiple screen sizes (240x135, 240x240, and future viewports).
 */
#ifndef XORBIT_UX_VIEW_H
#define XORBIT_UX_VIEW_H

#include "entropy/xorbit_entropy.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Special glyph code for the XOR circled-plus symbol in the 5x7 font. */
#define UX_CHAR_XOR "\x01"

typedef enum {
    UX_BADGE_GOOD = 0,
    UX_BADGE_INFO = 1,
    UX_BADGE_WARN = 2
} ux_badge_style_t;

typedef enum {
    UX_TOAST_INFO = 0,
    UX_TOAST_GOOD = 1,
    UX_TOAST_WARN = 2
} ux_toast_style_t;

typedef enum {
    UX_HOLD_NONE = 0,
    UX_HOLD_A    = 1,
    UX_HOLD_B    = 2
} ux_hold_btn_t;

typedef struct {
    xorbit_mode_t    id;
    const char      *short_label;
    const char      *full_label;
    const char      *title;
    const char      *badge;
    ux_badge_style_t badge_style;
    const char      *sources;
    const char      *desc[3];
    uint8_t          desc_lines;
    bool             warning;
} ux_mode_info_t;

typedef struct {
    bool             active;
    const char      *text;
    ux_toast_style_t style;
} ux_toast_vm_t;

typedef struct {
    const ux_mode_info_t * const *modes;
    size_t                        count;
    size_t                        cursor;
    ux_toast_vm_t                 toast;
} ux_mode_select_vm_t;

typedef struct {
    const ux_mode_info_t *mode_info;
    const uint8_t        *rolls;
    size_t                count;
    uint8_t               current_die;
    ux_hold_btn_t         hold_btn;
    bool                  show_hold_bar;
    int                   hold_pct; /* 0..100 */
    ux_toast_vm_t         toast;
} ux_dice_entry_vm_t;

typedef struct {
    const ux_mode_info_t *mode_info;
    const char           *labels[5];
    uint8_t               status[5]; /* 0=PENDING, 1=RUNNING, 2=OK, 3=FAIL */
    uint8_t               step_count;
} ux_gen_vm_t;

typedef struct {
    uint8_t  quiz_idx;    /* 0..23 */
    uint8_t  word_pos;    /* 0..23 */
    uint16_t choices[4];  /* BIP39 wordlist indices */
    uint8_t  cursor;      /* 0..3 */
    bool     wrong_feedback;
} ux_quiz_vm_t;

typedef struct {
    const char *title;
    const char *code;
    const char *line1;
    const char *line2;
} ux_error_vm_t;

/* Layout capability query: number of BIP39 words shown per mnemonic page.
 * Always evenly divides XORBIT_BIP39_WORD_COUNT (e.g. 3 on 240x135, 6 on 240x240). */
uint8_t ux_view_words_per_page(void);

/* Pure rendering entry points (each draws to framebuffer and flushes display). */
void ux_view_boot_splash(void);
void ux_view_beta_warning(void);
void ux_view_glitch_warning(uint32_t trig_status);
void ux_view_mode_select(const ux_mode_select_vm_t *vm);
void ux_view_rng_warning(void);
void ux_view_dice_entry(const ux_dice_entry_vm_t *vm);
void ux_view_confirm_dice_finish(const ux_mode_info_t *mode_info, size_t count);
void ux_view_confirm_weak_dice(const ux_mode_info_t *mode_info, size_t count,
                               xorbit_dice_quality_t quality);
void ux_view_confirm_dice_abort(size_t count);
void ux_view_generating(const ux_gen_vm_t *vm);
void ux_view_mnemonic_page(const uint16_t word_indices[XORBIT_BIP39_WORD_COUNT],
                           uint8_t page, uint8_t words_per_page, uint8_t total_pages);
void ux_view_quiz_intro(bool quiz_ready, uint8_t quiz_idx);
void ux_view_quiz_question(const ux_quiz_vm_t *vm);
void ux_view_wipe_confirm(void);
void ux_view_error(const ux_error_vm_t *vm);
void ux_view_wiped_halt(void);

#ifdef __cplusplus
}
#endif

#endif /* XORBIT_UX_VIEW_H */
