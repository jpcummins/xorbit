/*
 * xorbit-pi Narrow UX Interface Contract
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * Viewport-independent contract supporting multiple Waveshare Pico-LCD boards
 * (e.g. Pico-LCD-1.14 240x135 and Pico-LCD-1.3 240x240) with 5-way joystick +
 * buttons A/B.
 */
#ifndef XORBIT_UX_INTERFACE_H
#define XORBIT_UX_INTERFACE_H

#include "entropy/xorbit_entropy.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Maximum buffered dice rolls for undo support (lives in .secret_bss). */
#define UX_MAX_DICE_ROLLS 2048U

/* Shows the brief "xorbit" widescreen boot splash (900 ms or skip on press). */
void ux_show_boot_splash(void);

/* On-device beta software notice shown at boot on pre-1.0 beta builds.
 * Returns true if the user presses A to continue, or false on B (wipe & halt). */
bool ux_confirm_beta_warning(void);

/* High-contrast boot-time tamper/glitch alert shown when POWMAN->CHIP_RESET
 * reports HAD_GLITCH_DETECT or GLITCH_DETECTOR->TRIG_STATUS was latched.
 * Returns true ONLY if the user explicitly presses A to acknowledge, or false
 * if the user presses B to wipe & halt immediately. */
bool ux_confirm_glitch_warning(uint32_t trig_status);

/* Horizontal-scroll card carousel for explicit mode selection.
 * If rng90_present == false, the 3-Source XOR option is hidden from the menu. */
xorbit_mode_t ux_select_mode(bool rng90_present);

/* Mandatory non-production warning screen for RNG-Only mode.
 * Returns XORBIT_RNG_ONLY_CONSENT_TOKEN if user presses A (accept), or 0 on B. */
uint32_t ux_confirm_rng_only_risk(void);

/* Interactive 100+ roll d6 entry screen with visual die, live progress bar,
 * 18-roll tape, Hold-A finish (>= 100 rolls), Hold-B cancel, and dedicated
 * confirmation screens. Writes raw ASCII '1'..'6' into rolls_out.
 * Returns XORBIT_OK on confirmed finish, or XORBIT_ERR_CANCELLED on back/abort. */
xorbit_err_t ux_collect_dice(xorbit_mode_t mode,
                             uint8_t *rolls_out, size_t max_rolls,
                             size_t *roll_count_out);

/* Generation pipeline view: call ux_gen_begin() before xorbit_derive_*(),
 * and pass ux_gen_progress_cb as the progress_cb argument. After a successful
 * derivation call ux_gen_wait_continue(), which keeps the completed pipeline
 * screen visible until the user presses A/B/center to continue. */
void ux_gen_begin(xorbit_mode_t mode);
void ux_gen_progress_cb(uint8_t step_index, xorbit_step_status_t status, void *user_ctx);
void ux_gen_wait_continue(void);

/* Presents the 24 BIP39 words (3 words/page x 8 pages), runs the 24-word
 * shuffled 2x2 verification quiz (with B-to-review-and-resume), and requires
 * final WIPE_CONFIRM before returning. */
void ux_present_mnemonic(const uint16_t word_indices[XORBIT_BIP39_WORD_COUNT]);

/* High-contrast fail-closed error screen (NO FALLBACK ALLOWED). Waits for
 * button press before returning so caller can wipe GRAM + RAM and halt. */
void ux_show_error(xorbit_err_t err);

/* Displays the final halted state after ST7789 GRAM + RAM wipe. */
void ux_show_wiped_halt(void);

#ifdef __cplusplus
}
#endif

#endif /* XORBIT_UX_INTERFACE_H */
