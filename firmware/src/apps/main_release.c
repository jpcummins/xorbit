/*
 * xorbit-pi Production Firmware Entry Point (pico-release)
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * Lifecycle:
 *   0. Early startup (crt0.S + xorbit_early_security_init + xorbit_seed_stack_canary):
 *      clears .secret_bss and unused stack SRAM, arms Cortex-M33 fault-wipe
 *      vectors (panic_wipe.S), MSPLIM, and MPU SRAM W^X + 32-byte Stack Guard,
 *      and seeds -fstack-protector-strong __stack_chk_guard from RP2350 TRNG.
 *   1. security_init_release() (USB & JTAG held in reset, OTP_DEBUGEN locked,
 *      MPU W^X + Stack Guard, Glitch Detector armed & locked, HW SHA-256)
 *   2. Initialize ST7789 display, 5-way joystick + A/B buttons, and I2C0
 *   3. Probe for optional Microchip RNG90 at boot:
 *        - If present: show 3-Source XOR option in mode menu
 *        - If absent:  hide 3-Source XOR option from mode menu
 *   4. Run UX flow (Boot Splash -> Mode Select -> Pre-generation Gate ->
 *      Strict Mode Derivation -> 24-Word Display + 24-Word Verification Quiz)
 *   5. Wipe ST7789 GRAM + .secret_bss + stack + crypto/CPU registers + halt.
 */
#include "drivers/display.h"
#include "drivers/input.h"
#include "drivers/rng90_i2c.h"
#include "drivers/rp2350_trng.h"
#include "entropy/xorbit_entropy.h"
#include "security/harden.h"
#include "ux/ux_interface.h"

#if defined(__GNUC__) && defined(PICO_RP2350)
#define SECRET_BSS __attribute__((section(".secret_bss")))
#else
#define SECRET_BSS
#endif

static uint8_t  g_dice_rolls[UX_MAX_DICE_ROLLS] SECRET_BSS;
static uint16_t g_word_indices[XORBIT_BIP39_WORD_COUNT] SECRET_BSS;

int main(void) {
    security_init_release();

    display_init();
    input_init();
    rng90_i2c_init();

    /* Boot splash while we also detect whether the optional RNG90 board is fitted */
    bool rng90_present = rng90_probe();
    ux_show_boot_splash();

    for (;;) {
        xorbit_mode_t mode = ux_select_mode(rng90_present);
        size_t roll_count  = 0U;
        uint32_t consent   = 0U;

        if (mode == XORBIT_MODE_RNG_ONLY) {
            consent = ux_confirm_rng_only_risk();
            if (consent != XORBIT_RNG_ONLY_CONSENT_TOKEN) {
                continue; /* User cancelled back to mode select */
            }
        } else {
            xorbit_zeroize(g_dice_rolls, sizeof(g_dice_rolls));
            xorbit_err_t derr = ux_collect_dice(mode, g_dice_rolls, sizeof(g_dice_rolls), &roll_count);
            if (derr == XORBIT_ERR_CANCELLED) {
                continue; /* User returned to mode select */
            }
            if (derr != XORBIT_OK) {
                xorbit_zeroize(g_dice_rolls, sizeof(g_dice_rolls));
                ux_show_error(derr);
                xorbit_wipe_and_halt(true);
            }
        }

        /* Strict mode dispatch — zero silent fallback between modes */
        xorbit_zeroize(g_word_indices, sizeof(g_word_indices));
        ux_gen_begin(mode);
        xorbit_err_t err = XORBIT_ERR_INVALID_ARG;

        switch (mode) {
            case XORBIT_MODE_2SRC:
                err = xorbit_derive_2src(g_dice_rolls, roll_count,
                                         rp2350_trng_read_blocks,
                                         g_word_indices,
                                         ux_gen_progress_cb, NULL);
                break;

            case XORBIT_MODE_3SRC:
                /* Fail-closed: strictly requires healthy RNG90, never falls back */
                err = xorbit_derive_3src(g_dice_rolls, roll_count,
                                         rp2350_trng_read_blocks,
                                         rng90_get_random,
                                         g_word_indices,
                                         ux_gen_progress_cb, NULL);
                break;

            case XORBIT_MODE_DICE_ONLY:
                err = xorbit_derive_dice_only(g_dice_rolls, roll_count,
                                              g_word_indices,
                                              ux_gen_progress_cb, NULL);
                break;

            case XORBIT_MODE_RNG_ONLY:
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

        if (err != XORBIT_OK) {
            xorbit_zeroize(g_word_indices, sizeof(g_word_indices));
            ux_show_error(err);
            xorbit_wipe_and_halt(true);
        }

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
