/*
 * xorbit-pi RP2350 Hardening, Early Fault Setup & Wipe/Halt Routines
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef XORBIT_HARDEN_H
#define XORBIT_HARDEN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Snapshot of runtime fault-hardening and OTP/debug lockdown registers used
 * by pico-bench selftest and post-provisioning hardware verification. */
typedef struct {
    uintptr_t secret_bss_start;
    uintptr_t secret_bss_end;
    uintptr_t stack_guard_base;
    uintptr_t stack_bottom;
    uintptr_t stack_top;
    uintptr_t msplim;
    uint32_t  mpu_ctrl;
    uint32_t  shcsr;
    uint32_t  ccr;
    uint32_t  otp_critical;
    uint32_t  otp_key_valid;
    uint32_t  otp_debugen;
    uint32_t  otp_debugen_lock;
    bool      fault_vectors_armed;
    bool      mpu_wx_armed;
    bool      stack_guard_armed;
    bool      stack_canary_armed;
    bool      debugger_halting_enabled;
    bool      otp_secure_boot;
    bool      otp_debug_disabled;
    bool      otp_secure_debug_disabled;
    bool      otp_glitch_detector;
} xorbit_security_status_t;

/* Initializes RP2350 release hardening:
 *   - Holds USB and JTAG controllers in hardware reset (5V power-only USB)
 *   - Clears and locks OTP_DEBUGEN and disables scratch boot vectors
 *   - Verifies Cortex-M33 MPU (SRAM W^X + 32-byte Stack Guard) & fault enables
 *   - Arms and locks RP2350 Glitch Detector
 *   - Resets SHA-256 peripheral and registers Dual HW+SW SHA-256 backend */
void security_init_release(void);

/* Configures MPU W^X + Stack Guard, fault enables, and Dual HW+SW SHA-256
 * backend for bench builds (leaves USB CDC and SWD unlocked for dev testing). */
void security_init_bench(void);

/* Populates runtime fault-handler, MPU, and OTP debug-lockdown status. */
void security_read_status(xorbit_security_status_t *out);

/* Wipes ST7789 GRAM, resets RP2350 SHA-256/TRNG/I2C0 peripherals, optionally
 * pushes final static halted screen, then runs stackless assembly routine to
 * zeroize .secret_bss, SCRATCH_X/SCRATCH_Y stack, and CPU/FPU registers before
 * halting permanently in WFI until physical USB power-cycle. */
void xorbit_wipe_and_halt(bool show_wiped_screen) __attribute__((noreturn));

/* Stackless assembly fault-wipe entry points (implemented in panic_wipe.S). */
void xorbit_fault_wipe_and_halt(void) __attribute__((noreturn));
void xorbit_sram_regs_wipe_and_halt(void) __attribute__((noreturn));

#ifdef __cplusplus
}
#endif

#endif /* XORBIT_HARDEN_H */
