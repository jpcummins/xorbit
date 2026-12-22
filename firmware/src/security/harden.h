/*
 * xorbit-pi RP2350 Hardening & Wipe/Halt Routines
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef XORBIT_HARDEN_H
#define XORBIT_HARDEN_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Initializes RP2350 release hardening:
 *   - Holds USB controller in hardware reset (power-only USB)
 *   - Configures Cortex-M33 MPU (SRAM non-executable W^X)
 *   - Arms RP2350 Glitch Detector
 *   - Registers RP2350 hardware SHA-256 backend for Dual HW+SW verification */
void security_init_release(void);

/* Registers hardware SHA-256 backend for bench builds (leaves USB enabled). */
void security_init_bench(void);

/* Wipes ST7789 GRAM, resets RP2350 SHA-256 peripheral, shows final halted
 * screen, zeroizes .secret_bss, disables interrupts, and halts in WFI loop
 * until physical USB power-cycle. */
void xorbit_wipe_and_halt(bool show_wiped_screen) __attribute__((noreturn));

#ifdef __cplusplus
}
#endif

#endif /* XORBIT_HARDEN_H */
