/*
 * Verifier fixture: stands in for src/ux/ux.c (never flashed, never shipped)
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "ux/ux_interface.h"
#include "drivers/display.h"
#include "drivers/input.h"

static volatile uint32_t g_input;

void ux_show_boot_splash(void) { g_input = 1U; }
bool ux_confirm_beta_warning(void) { return g_input != 0U; }
bool ux_confirm_glitch_warning(uint32_t trig_status) { return g_input != trig_status; }
xorbit_mode_t ux_select_mode(bool rng90_present) { return (xorbit_mode_t)(g_input + rng90_present); }
uint32_t ux_confirm_rng_only_risk(void) { return g_input; }

xorbit_err_t ux_collect_dice(xorbit_mode_t mode, uint8_t *rolls_out, size_t max_rolls,
                             size_t *roll_count_out) {
    rolls_out[0] = (uint8_t)mode;
    *roll_count_out = max_rolls;
    return (xorbit_err_t)g_input;
}

void ux_gen_begin(xorbit_mode_t mode) { g_input = (uint32_t)mode; }
void ux_gen_progress_cb(uint8_t step_index, xorbit_step_status_t status, void *user_ctx) {
    (void)user_ctx;
    g_input = step_index + (uint32_t)status;
}
void ux_gen_wait_continue(void) { g_input = 2U; }
void ux_present_mnemonic(const uint16_t word_indices[XORBIT_BIP39_WORD_COUNT]) {
    g_input = word_indices[0];
}
void ux_show_error(xorbit_err_t err) { g_input = (uint32_t)err; }
void display_init(void) { g_input = 3U; }
void input_init(void) { g_input = 4U; }
