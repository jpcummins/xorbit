/*
 * Verifier fixture: stands in for src/security/harden.c (never flashed)
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "security/harden.h"

uintptr_t __stack_chk_guard = 0x5AFEC0DEU;
static volatile uint32_t g_status;

void security_init_release(void) { g_status = 1U; }
bool security_glitch_detected_on_boot(uint32_t *trig_status_out) {
    *trig_status_out = g_status;
    return g_status != 1U;
}
void xorbit_wipe_and_halt(bool show_wiped_screen) {
    g_status = show_wiped_screen;
    for (;;) {
        __asm__ volatile("wfi");
    }
}
void __attribute__((noreturn)) __stack_chk_fail(void) {
    for (;;) {
        __asm__ volatile("wfi");
    }
}
