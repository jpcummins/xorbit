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

/* Default production RP2350 Glitch Detector sensitivity level (1..3).
 * Level 2 (0b10) provides strong voltage/clock glitch detection at 150 MHz
 * while preserving margin against benign USB 5V supply transients; override
 * via -DXORBIT_GLITCH_DETECTOR_SENS=<1|2|3> after bench verification. */
#ifndef XORBIT_GLITCH_DETECTOR_SENS
#define XORBIT_GLITCH_DETECTOR_SENS 2U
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
    uint32_t  glitch_sensitivity;
    uint32_t  glitch_arm;
    uint32_t  glitch_lock;
    uint32_t  glitch_trig_status;
    uint32_t  powman_chip_reset;
    uint8_t   otp_glitch_sens;
    bool      fault_vectors_armed;
    bool      mpu_wx_armed;
    bool      stack_guard_armed;
    bool      stack_canary_armed;
    bool      rcp_armed;
    bool      glitch_detector_armed;
    bool      glitch_detector_locked;
    bool      had_glitch_detect;
    bool      debugger_halting_enabled;
    bool      otp_secure_boot;
    bool      otp_debug_disabled;
    bool      otp_secure_debug_disabled;
    bool      otp_glitch_detector;
} xorbit_security_status_t;

/* Initializes RP2350 release hardening:
 *   - Verifies per-boot TRNG stack canary and CP7 RCP enablement/salt status
 *   - Captures POWMAN_CHIP_RESET.HAD_GLITCH_DETECT & GLITCH_DETECTOR_TRIG_STATUS
 *   - Holds USB and JTAG controllers in hardware reset (5V power-only USB)
 *   - Clears and locks OTP_DEBUGEN and disables scratch boot vectors
 *   - Verifies Cortex-M33 MPU (SRAM W^X + 32-byte Stack Guard) & fault enables
 *   - Configures Glitch Detector sensitivity (XORBIT_GLITCH_DETECTOR_SENS),
 *     arms all 4 detectors, and locks GLITCH_DETECTOR_LOCK
 *   - Resets SHA-256 peripheral and registers Dual HW+SW SHA-256 backend */
void security_init_release(void);

/* Configures RCP, MPU W^X + Stack Guard, fault enables, boot glitch status
 * capture, and Dual HW+SW SHA-256 backend for bench builds (leaves USB CDC,
 * SWD, and GLITCH_DETECTOR_LOCK unlocked for dev testing & sensitivity sweeps). */
void security_init_bench(void);

/* Returns true if POWMAN_CHIP_RESET.HAD_GLITCH_DETECT or any
 * GLITCH_DETECTOR_TRIG_STATUS bit was latched at boot. */
bool security_glitch_detected_on_boot(uint32_t *trig_status_out);

/* Encodes GLITCH_DETECTOR_SENSITIVITY register word (DEFAULT=NO + matched
 * DET0..3 and DET0_INV..3_INV) for sensitivity level 0..3. */
uint32_t security_glitch_sensitivity_word(uint32_t level);

/* Configures and arms all 4 RP2350 glitch detectors at `level` (0..3) without
 * locking GLITCH_DETECTOR_LOCK (used by pico-bench stability benchmarking). */
void security_arm_glitch_detector_unlocked(uint32_t level);

/* Populates runtime fault-handler, MPU, RCP, glitch-detector, and OTP status. */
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
