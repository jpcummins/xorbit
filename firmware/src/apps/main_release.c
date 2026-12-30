/*
 * xorbit-pi Production Firmware Entry Point (pico-release)
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * Lifecycle:
 *   0. Early startup (crt0.S + xorbit_early_security_init + xorbit_seed_stack_canary):
 *      clears .secret_bss and unused stack SRAM, arms Cortex-M33 fault-wipe
 *      vectors (panic_wipe.S), MSPLIM, MPU SRAM W^X + 32-byte Stack Guard,
 *      CP7 Redundancy Coprocessor (RCP), and seeds -fstack-protector-strong
 *      __stack_chk_guard from RP2350 TRNG.
 *   1. security_init_release() (RCP & canary check, POWMAN glitch-reset check,
 *      USB & JTAG held in reset, OTP_DEBUGEN locked, MPU W^X + Stack Guard,
 *      Glitch Detector sensitivity configured, armed & locked, HW SHA-256)
 *   2. Initialize ST7789 display, 5-way joystick + A/B buttons, and I2C0; if a
 *      hardware glitch reset occurred, require explicit user acknowledgement
 *      before entering the menu (or wipe & halt immediately on B)
 *   3. Probe for optional Microchip RNG90 at boot:
 *        - If present: show 3-Source XOR option in mode menu
 *        - If absent:  hide 3-Source XOR option from mode menu
 *   4. Run RCP-hardened UX flow (Boot Splash -> Mode Select -> Pre-generation
 *      Gate -> Strict Mode Derivation -> 24-Word Display + 24-Word Quiz)
 *   5. Wipe ST7789 GRAM + .secret_bss + stack + crypto/CPU registers + halt.
 */
#include "drivers/display.h"
#include "drivers/input.h"
#include "drivers/rng90_i2c.h"
#include "drivers/rp2350_trng.h"
#include "entropy/xorbit_entropy.h"
#include "entropy/xorbit_rcp.h"
#include "security/harden.h"
#include "security/secret_mem.h"
#include "ux/ux_interface.h"

#ifndef XORBIT_BETA_BUILD
#define XORBIT_BETA_BUILD 1
#endif

static uint8_t  g_dice_rolls[UX_MAX_DICE_ROLLS] XORBIT_SECRET_BSS;
static uint16_t g_word_indices[XORBIT_BIP39_WORD_COUNT] XORBIT_SECRET_BSS;

int main(void) {
    security_init_release();

    display_init();
    input_init();
    rng90_i2c_init();

    /* Alert user immediately if POWMAN->CHIP_RESET.HAD_GLITCH_DETECT or
     * GLITCH_DETECTOR->TRIG_STATUS was latched on this boot. */
    uint32_t glitch_trig = 0U;
    if (security_glitch_detected_on_boot(&glitch_trig)) {
        xorbit_rbool_t ack     = xorbit_rbool_from_bool(ux_confirm_glitch_warning(glitch_trig));
        xorbit_rbool_t ack_rcp = xorbit_rcp_opaque_u32(ack);
        if (ack != XORBIT_RBOOL_TRUE) {
            xorbit_wipe_and_halt(true);
        }
        xorbit_rcp_btrue(ack_rcp);
    }

    /* Boot splash while we also detect whether the optional RNG90 board is fitted */
    bool rng90_present = rng90_probe();
    xorbit_rbool_t rng90_present_rb = xorbit_rbool_from_bool(rng90_present);
    ux_show_boot_splash();

#if XORBIT_BETA_BUILD
    /* Require explicit acknowledgement of beta status before entering the menu */
    if (!ux_confirm_beta_warning()) {
        xorbit_wipe_and_halt(true);
    }
#endif

    uint32_t main_canary = xorbit_rcp_canary_get(0x01U);

    for (;;) {
        xorbit_rcp_count_set(XORBIT_RCP_CNT_MAIN_BASE);

        xorbit_mode_t mode     = ux_select_mode(rng90_present);
        uint32_t      mode_dup = xorbit_rcp_opaque_u32((uint32_t)mode);
        size_t        roll_count = 0U;
        uint32_t      consent    = 0U;

        if (mode == XORBIT_MODE_3SRC) {
            if (!rng90_present) {
                ux_show_error(XORBIT_ERR_RNG90_NACK);
                xorbit_wipe_and_halt(true);
            }
            xorbit_rcp_btrue(xorbit_rcp_opaque_u32(rng90_present_rb));
        }
        xorbit_rcp_count_check(0x10U);

        if (mode == XORBIT_MODE_RNG_ONLY) {
            consent = ux_confirm_rng_only_risk();
            uint32_t consent_rcp = xorbit_rcp_opaque_u32(consent);
            if (consent != XORBIT_RNG_ONLY_CONSENT_TOKEN) {
                continue; /* User cancelled back to mode select */
            }
            xorbit_rcp_iequal(consent_rcp, XORBIT_RNG_ONLY_CONSENT_TOKEN);
            xorbit_rcp_iequal(mode_dup, (uint32_t)XORBIT_MODE_RNG_ONLY);
            xorbit_rcp_count_check(0x11U);
        } else {
            xorbit_zeroize(g_dice_rolls, sizeof(g_dice_rolls));
            xorbit_err_t derr = ux_collect_dice(mode, g_dice_rolls, sizeof(g_dice_rolls), &roll_count);
            uint32_t derr_rcp = xorbit_rcp_opaque_u32((uint32_t)derr);
            if (derr == XORBIT_ERR_CANCELLED) {
                continue; /* User returned to mode select */
            }
            if (derr != XORBIT_OK) {
                xorbit_zeroize(g_dice_rolls, sizeof(g_dice_rolls));
                ux_show_error(derr);
                xorbit_wipe_and_halt(true);
            }
            xorbit_rcp_iequal(derr_rcp, (uint32_t)XORBIT_OK);

            xorbit_rbool_t rolls_ok     = xorbit_rbool_from_bool(roll_count >= XORBIT_MIN_DICE_ROLLS);
            xorbit_rbool_t rolls_ok_rcp = xorbit_rcp_opaque_u32(rolls_ok);
            if (roll_count < XORBIT_MIN_DICE_ROLLS) {
                xorbit_zeroize(g_dice_rolls, sizeof(g_dice_rolls));
                ux_show_error(XORBIT_ERR_DICE_TOO_FEW);
                xorbit_wipe_and_halt(true);
            }
            xorbit_rcp_btrue(rolls_ok_rcp);
            xorbit_rcp_btrue(xorbit_rbool_from_bool(mode_dup != (uint32_t)XORBIT_MODE_RNG_ONLY));
            xorbit_rcp_count_check(0x11U);
        }

        /* Strict RCP-hardened mode dispatch — zero silent fallback between modes */
        xorbit_rcp_iequal(xorbit_rcp_opaque_u32((uint32_t)mode), mode_dup);
        xorbit_rcp_count_check(0x12U);

        xorbit_zeroize(g_word_indices, sizeof(g_word_indices));
        ux_gen_begin(mode);
        xorbit_err_t err = XORBIT_ERR_INVALID_ARG;

        switch (mode) {
            case XORBIT_MODE_2SRC:
                xorbit_rcp_iequal(mode_dup, (uint32_t)XORBIT_MODE_2SRC);
                xorbit_rcp_count_check(0x13U);
                err = xorbit_derive_2src(g_dice_rolls, roll_count,
                                         rp2350_trng_read_blocks,
                                         g_word_indices,
                                         ux_gen_progress_cb, NULL);
                break;

            case XORBIT_MODE_3SRC:
                /* Fail-closed: strictly requires healthy RNG90, never falls back */
                xorbit_rcp_iequal(mode_dup, (uint32_t)XORBIT_MODE_3SRC);
                xorbit_rcp_btrue(xorbit_rcp_opaque_u32(rng90_present_rb));
                xorbit_rcp_count_check(0x13U);
                err = xorbit_derive_3src(g_dice_rolls, roll_count,
                                         rp2350_trng_read_blocks,
                                         rng90_get_random,
                                         g_word_indices,
                                         ux_gen_progress_cb, NULL);
                break;

            case XORBIT_MODE_DICE_ONLY:
                xorbit_rcp_iequal(mode_dup, (uint32_t)XORBIT_MODE_DICE_ONLY);
                xorbit_rcp_count_check(0x13U);
                err = xorbit_derive_dice_only(g_dice_rolls, roll_count,
                                              g_word_indices,
                                              ux_gen_progress_cb, NULL);
                break;

            case XORBIT_MODE_RNG_ONLY:
                xorbit_rcp_iequal(mode_dup, (uint32_t)XORBIT_MODE_RNG_ONLY);
                xorbit_rcp_iequal(xorbit_rcp_opaque_u32(consent), XORBIT_RNG_ONLY_CONSENT_TOKEN);
                xorbit_rcp_count_check(0x13U);
                err = xorbit_derive_rng_only(consent,
                                             rp2350_trng_read_blocks,
                                             g_word_indices,
                                             ux_gen_progress_cb, NULL);
                break;

            default:
                err = XORBIT_ERR_INVALID_ARG;
                break;
        }

        /* Immediately wipe raw dice rolls as soon as derivation completes */
        xorbit_zeroize(g_dice_rolls, sizeof(g_dice_rolls));
        consent = 0U;

        uint32_t err_rcp = xorbit_rcp_opaque_u32((uint32_t)err);
        if (err != XORBIT_OK) {
            xorbit_zeroize(g_word_indices, sizeof(g_word_indices));
            ux_show_error(err);
            xorbit_wipe_and_halt(true);
        }
        xorbit_rcp_iequal(err_rcp, (uint32_t)XORBIT_OK);

        /* Verify exact mode-specific RCP exit counter left by xorbit_derive_*()
         * so skipping derivation or glitching into the wrong mode traps in CP7. */
        switch ((xorbit_mode_t)mode_dup) {
            case XORBIT_MODE_2SRC:
                xorbit_rcp_count_check(XORBIT_RCP_CNT_2SRC_DONE);
                break;
            case XORBIT_MODE_3SRC:
                xorbit_rcp_count_check(XORBIT_RCP_CNT_3SRC_DONE);
                break;
            case XORBIT_MODE_DICE_ONLY:
                xorbit_rcp_count_check(XORBIT_RCP_CNT_DICE_DONE);
                break;
            case XORBIT_MODE_RNG_ONLY:
                xorbit_rcp_count_check(XORBIT_RCP_CNT_RNG_DONE);
                break;
            default:
                xorbit_rcp_panic();
        }
        xorbit_rcp_canary_check(0x01U, main_canary);

        /* Keep the completed generation pipeline screen up until the user
         * explicitly presses a button to continue. */
        ux_gen_wait_continue();

        /* Present 24-word mnemonic + 24-word backup verification quiz */
        ux_present_mnemonic(g_word_indices);

        /* Wipe word indices, GRAM, .secret_bss, and halt until USB power-cycle */
        xorbit_zeroize(g_word_indices, sizeof(g_word_indices));
        xorbit_wipe_and_halt(true);
    }
}
