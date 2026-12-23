/*
 * xorbit-pi RP2350 Hardening, Early Fault Setup & Wipe/Halt Routines
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "harden.h"
#include "drivers/display.h"
#include "drivers/rp2350_sha256.h"
#include "drivers/rp2350_trng.h"
#include "entropy/xorbit_entropy.h"
#include "entropy/xorbit_rcp.h"
#include "ux/ux_interface.h"

#include "hardware/regs/glitch_detector.h"
#include "hardware/regs/m33.h"
#include "hardware/regs/otp.h"
#include "hardware/regs/powman.h"
#include "hardware/regs/resets.h"
#include "hardware/resets.h"
#include "hardware/structs/glitch_detector.h"
#include "hardware/structs/m33.h"
#include "hardware/structs/mpu.h"
#include "hardware/structs/otp.h"
#include "hardware/structs/powman.h"
#include "hardware/structs/scb.h"
#include "hardware/sync.h"
#include "pico/runtime_init.h"
#include "pico/time.h"
#include <string.h>

#if (XORBIT_GLITCH_DETECTOR_SENS < 1U) || (XORBIT_GLITCH_DETECTOR_SENS > 3U)
#error "XORBIT_GLITCH_DETECTOR_SENS must be 1, 2, or 3"
#endif

#define XORBIT_SRAM_BASE        0x20000000U
#define XORBIT_SRAM_LIMIT_MASK  0x20081FE0U
#define XORBIT_STACK_GUARD_SIZE 32U
#define XORBIT_SHCSR_FAULT_EN_MASK ( \
    M33_SHCSR_MEMFAULTENA_BITS  | \
    M33_SHCSR_BUSFAULTENA_BITS  | \
    M33_SHCSR_USGFAULTENA_BITS  | \
    M33_SHCSR_SECUREFAULTENA_BITS )

#if defined(__GNUC__)
#define XORBIT_NO_STACK_PROTECTOR __attribute__((no_stack_protector))
#else
#define XORBIT_NO_STACK_PROTECTOR
#endif

/* Non-zero compile-time sentinel with NUL low byte used only during early
 * clock/reset bring-up before xorbit_seed_stack_canary() replaces it with
 * 24 bits of fresh RP2350 hardware TRNG entropy + NUL terminator byte.
 * Defining __stack_chk_guard (here) and __stack_chk_fail (in panic_wipe.S)
 * directly prevents newlib's stack_protector.o (__stack_chk_init setting the
 * deterministic 0xff0a0000 constant and _malloc_r/_raise_r abort chain) from
 * ever being linked. */
#define XORBIT_STACK_CANARY_INIT_SENTINEL ((uintptr_t)0x595E9F00U)
#define XORBIT_NEWLIB_STATIC_CANARY       ((uintptr_t)0xFF0A0000U)

uintptr_t __stack_chk_guard = XORBIT_STACK_CANARY_INIT_SENTINEL;
static bool     g_stack_canary_seeded     = false;
static bool     g_boot_glitch_detected    = false;
static uint32_t g_boot_glitch_trig_status = 0U;

static xorbit_rbool_t stack_canary_is_valid(void) {
    uintptr_t g = *(const volatile uintptr_t *)&__stack_chk_guard;
    bool ok = g_stack_canary_seeded &&
              (g != 0U) &&
              ((g & 0xFFU) == 0U) &&
              (g != XORBIT_STACK_CANARY_INIT_SENTINEL) &&
              (g != XORBIT_NEWLIB_STATIC_CANARY);
    return xorbit_rbool_from_bool(ok);
}

static void configure_rcp(void) {
    /* Ensure Cortex-M33 CP7 (RP2350 Redundancy Coprocessor) is enabled.
     * On flash boot, the RP2350 mask ROM enables CP7 and salts Core 0 from
     * hardware TRNG. Re-salting an already-salted core triggers a hardware
     * fault, so verify salt status rather than re-salting. */
    m33_hw->cpacr |= M33_CPACR_CP7_BITS;
    __dsb();
    __isb();

    xorbit_rbool_t salted     = rcp_canary_status();
    xorbit_rbool_t salted_rcp = xorbit_rcp_opaque_u32(salted);
    if (salted != XORBIT_RBOOL_TRUE) {
        xorbit_fault_wipe_and_halt();
    }
    xorbit_rcp_btrue(salted_rcp);
}

static void capture_boot_glitch_status(void) {
    uint32_t chip_reset  = powman_hw->chip_reset;
    uint32_t trig_status = glitch_detector_hw->trig_status & GLITCH_DETECTOR_TRIG_STATUS_BITS;
    if (((chip_reset & POWMAN_CHIP_RESET_HAD_GLITCH_DETECT_BITS) != 0U) ||
        (trig_status != 0U)) {
        g_boot_glitch_detected     = true;
        g_boot_glitch_trig_status |= trig_status;
    }
    if (trig_status != 0U) {
        /* Clear latched write-1-clear detector trigger bits after capturing */
        glitch_detector_hw->trig_status = trig_status;
    }
}

bool security_glitch_detected_on_boot(uint32_t *trig_status_out) {
    if (trig_status_out != NULL) {
        *trig_status_out = g_boot_glitch_trig_status;
    }
    return g_boot_glitch_detected;
}

uint32_t security_glitch_sensitivity_word(uint32_t level) {
    uint32_t d   = level & 0x3U;
    uint32_t inv = (~d) & 0x3U;
    return (GLITCH_DETECTOR_SENSITIVITY_DEFAULT_VALUE_NO << GLITCH_DETECTOR_SENSITIVITY_DEFAULT_LSB) |
           (inv << GLITCH_DETECTOR_SENSITIVITY_DET3_INV_LSB) |
           (inv << GLITCH_DETECTOR_SENSITIVITY_DET2_INV_LSB) |
           (inv << GLITCH_DETECTOR_SENSITIVITY_DET1_INV_LSB) |
           (inv << GLITCH_DETECTOR_SENSITIVITY_DET0_INV_LSB) |
           (d   << GLITCH_DETECTOR_SENSITIVITY_DET3_LSB)     |
           (d   << GLITCH_DETECTOR_SENSITIVITY_DET2_LSB)     |
           (d   << GLITCH_DETECTOR_SENSITIVITY_DET1_LSB)     |
           (d   << GLITCH_DETECTOR_SENSITIVITY_DET0_LSB);
}

void security_arm_glitch_detector_unlocked(uint32_t level) {
    uint32_t sens_word = security_glitch_sensitivity_word(level);
    glitch_detector_hw->disarm      = GLITCH_DETECTOR_DISARM_VALUE_NO;
    glitch_detector_hw->sensitivity = sens_word;
    glitch_detector_hw->arm         = GLITCH_DETECTOR_ARM_VALUE_YES;
    __dsb();
    __isb();
}

/* Linker symbols defined by linker/xorbit_memmap.ld */
extern uint8_t __secret_bss_start__[] __attribute__((weak));
extern uint8_t __secret_bss_end__[]   __attribute__((weak));
extern uint8_t __scratch_x_end__[];
extern uint8_t __StackOneTop[];
extern uint8_t __scratch_y_end__[];
extern uint8_t __StackBottom[];
extern uint8_t __StackTop[];

static void wipe_secret_bss(void) {
    uintptr_t start = (uintptr_t)&__secret_bss_start__[0];
    uintptr_t end   = (uintptr_t)&__secret_bss_end__[0];
    if (start != 0U && end > start) {
        xorbit_zeroize((void *)start, (size_t)(end - start));
    }
}

static void wipe_unused_stack_on_boot(void) {
    /* Zeroize SCRATCH_X and the unused portion of SCRATCH_Y below the active
     * early-boot SP so no stack-resident intermediates survive a warm reset
     * (such as a Glitch Detector reset, watchdog reset, or RUN pin pulse). */
    uintptr_t sx_start = (uintptr_t)&__scratch_x_end__[0];
    uintptr_t sx_end   = (uintptr_t)&__StackOneTop[0];
    if (sx_end > sx_start) {
        xorbit_zeroize((void *)sx_start, (size_t)(sx_end - sx_start));
    }

    uintptr_t cur_sp = 0U;
    __asm__ __volatile__("mov %0, sp" : "=r"(cur_sp));

    uintptr_t sy_start = (uintptr_t)&__scratch_y_end__[0];
    uintptr_t sy_top   = (uintptr_t)&__StackTop[0];
    if (cur_sp > (sy_start + 128U) && cur_sp <= sy_top) {
        uintptr_t wipe_end = (cur_sp - 128U) & ~3U;
        if (wipe_end > sy_start) {
            xorbit_zeroize((void *)sy_start, (size_t)(wipe_end - sy_start));
        }
    }
}

static void configure_fault_handlers(void) {
    /* Ignore MSPLIM during HardFault/NMI (STKOFHFNMIGN=1) so stack-overflow
     * escalation into HardFault always executes panic_wipe.S rather than
     * entering Cortex-M33 Lockup during exception frame stacking. */
    scb_hw->ccr |= M33_CCR_STKOFHFNMIGN_BITS | M33_CCR_DIV_0_TRP_BITS;

    uintptr_t stack_btm = (uintptr_t)&__StackBottom[0] & ~31U;
    __asm__ __volatile__("msr msplim, %0" : : "r"(stack_btm) : "memory");

    /* Enable dedicated MemManage, BusFault, UsageFault, and SecureFault
     * exceptions (all vectored to xorbit_fault_wipe_and_halt in panic_wipe.S). */
    scb_hw->shcsr |= XORBIT_SHCSR_FAULT_EN_MASK;
    __dsb();
    __isb();
}

static void configure_mpu_wx(void) {
    /* Cortex-M33 PMSAv8 MPU requires strictly disjoint enabled regions:
     *   Region 0: 0x20000000 .. (guard_base - 1)   Privileged RW, XN=1
     *   Region 1: guard_base .. (stack_btm - 1)    Privileged RO, XN=1 (32B Stack Guard)
     *   Region 2: stack_btm  .. 0x20081FFF         Privileged RW, XN=1 (Core 0 Stack)
     * Keeping PRIVDEFENA=1 and HFNMIENA=0 preserves Flash (RX) + peripherals
     * while enforcing strict W^X across all 520 KB of SRAM and trapping stack
     * underflows via MemManage without locking up HardFault/NMI entry. */
    uintptr_t stack_btm  = (uintptr_t)&__StackBottom[0] & ~31U;
    uintptr_t guard_base = stack_btm - XORBIT_STACK_GUARD_SIZE;

    mpu_hw->ctrl = 0U;
    __dsb();
    __isb();

    /* MAIR0 attr 0: Normal memory, Outer & Inner Write-Back Non-transient */
    mpu_hw->mair[0] = 0x000000FFU;

    /* Region 0: Main SRAM + SCRATCH_X + lower SCRATCH_Y below stack guard */
    mpu_hw->rnr  = 0U;
    mpu_hw->rbar = (XORBIT_SRAM_BASE & M33_MPU_RBAR_BASE_BITS) |
                   M33_MPU_RBAR_XN_BITS;
    mpu_hw->rlar = ((uint32_t)(guard_base - 32U) & M33_MPU_RLAR_LIMIT_BITS) |
                   M33_MPU_RLAR_EN_BITS;

    /* Region 1: 32-byte Read-Only Stack Guard immediately below __StackBottom */
    mpu_hw->rnr  = 1U;
    mpu_hw->rbar = ((uint32_t)guard_base & M33_MPU_RBAR_BASE_BITS) |
                   (2U << M33_MPU_RBAR_AP_LSB) |
                   M33_MPU_RBAR_XN_BITS;
    mpu_hw->rlar = ((uint32_t)guard_base & M33_MPU_RLAR_LIMIT_BITS) |
                   M33_MPU_RLAR_EN_BITS;

    /* Region 2: Active Core 0 Stack (__StackBottom .. 0x20081FFF) */
    mpu_hw->rnr  = 2U;
    mpu_hw->rbar = ((uint32_t)stack_btm & M33_MPU_RBAR_BASE_BITS) |
                   M33_MPU_RBAR_XN_BITS;
    mpu_hw->rlar = (XORBIT_SRAM_LIMIT_MASK & M33_MPU_RLAR_LIMIT_BITS) |
                   M33_MPU_RLAR_EN_BITS;

    /* Clear unused MPU regions 3..7 */
    for (uint32_t r = 3U; r < 8U; r++) {
        mpu_hw->rnr  = r;
        mpu_hw->rlar = 0U;
        mpu_hw->rbar = 0U;
    }

    mpu_hw->ctrl = M33_MPU_CTRL_ENABLE_BITS | M33_MPU_CTRL_PRIVDEFENA_BITS;
    __dsb();
    __isb();
}

static void arm_and_lock_glitch_detector(void) {
    /* Configure RP2350 Glitch Detector sensitivity (DEFAULT=NO override with
     * matched DET0..3 + DET0_INV..3_INV at max(XORBIT_GLITCH_DETECTOR_SENS,
     * OTP CRIT1.GLITCH_DETECTOR_SENS) so firmware never downgrades an
     * OTP-provisioned higher sensitivity), arm all 4 detectors, and lock the
     * peripheral against disarming or downgrade (RP2350 Datasheet §10.9.3). */
    uint32_t otp_sens = (otp_hw->critical & OTP_CRITICAL_GLITCH_DETECTOR_SENS_BITS) >>
                        OTP_CRITICAL_GLITCH_DETECTOR_SENS_LSB;
    uint32_t level = XORBIT_GLITCH_DETECTOR_SENS;
    if (otp_sens > level && otp_sens <= 3U) {
        level = otp_sens;
    }

    uint32_t expected_sens = security_glitch_sensitivity_word(level);
    glitch_detector_hw->disarm      = GLITCH_DETECTOR_DISARM_VALUE_NO;
    glitch_detector_hw->sensitivity = expected_sens;
    glitch_detector_hw->arm         = GLITCH_DETECTOR_ARM_VALUE_YES;
    glitch_detector_hw->lock        = GLITCH_DETECTOR_LOCK_BITS;
    __dsb();
    __isb();

    /* RCP-verify sensitivity, arm, and lock register readback */
    uint32_t expected_sens_rcp = xorbit_rcp_opaque_u32(expected_sens);
    uint32_t rb_sens           = glitch_detector_hw->sensitivity;
    uint32_t rb_sens_rcp       = xorbit_rcp_opaque_u32(rb_sens);
    uint32_t rb_arm            = glitch_detector_hw->arm & GLITCH_DETECTOR_ARM_BITS;
    uint32_t rb_arm_rcp        = xorbit_rcp_opaque_u32(rb_arm);
    uint32_t rb_lock           = glitch_detector_hw->lock & GLITCH_DETECTOR_LOCK_BITS;
    xorbit_rbool_t lock_ok     = xorbit_rbool_from_bool(rb_lock != 0U);
    xorbit_rbool_t lock_ok_rcp = xorbit_rcp_opaque_u32(lock_ok);

    if (rb_sens != expected_sens ||
        rb_arm != GLITCH_DETECTOR_ARM_VALUE_YES ||
        lock_ok != XORBIT_RBOOL_TRUE) {
        xorbit_fault_wipe_and_halt();
    }
    xorbit_rcp_iequal(rb_sens_rcp, expected_sens_rcp);
    xorbit_rcp_iequal(rb_arm_rcp, GLITCH_DETECTOR_ARM_VALUE_YES);
    xorbit_rcp_btrue(lock_ok_rcp);
}

static void lock_debug_overrides_release(void) {
    /* Prevent software or fault-induced writes to OTP_DEBUGEN from overriding
     * OTP DEBUG_DISABLE / SECURE_DEBUG_DISABLE fuses, and tell the bootrom to
     * ignore scratch-register boot vectors across warm resets. */
    otp_hw->debugen      = 0U;
    otp_hw->debugen_lock = OTP_DEBUGEN_LOCK_BITS;
    otp_hw->bootdis      = OTP_BOOTDIS_NOW_BITS | OTP_BOOTDIS_NEXT_BITS;
}

/* Earliest preinit hook ("00001") executed at the very start of runtime_init()
 * before clocks, RAM vector table copy, C++ constructors, or main(). */
static void xorbit_early_security_init(void) {
    wipe_secret_bss();
    wipe_unused_stack_on_boot();
    configure_fault_handlers();
    configure_mpu_wx();
    configure_rcp();
}
PICO_RUNTIME_INIT_FUNC(xorbit_early_security_init, PICO_RUNTIME_INIT_EARLIEST);

/* Constructor hook executed at the end of runtime_init() after clocks, timers,
 * and coprocessors are up and immediately before crt0.S enters main().
 * Running here ensures zero stack-protected frames are active when
 * __stack_chk_guard is updated and that main()'s own prologue loads the fresh
 * TRNG-seeded canary. */
static void __attribute__((constructor, used)) XORBIT_NO_STACK_PROTECTOR
xorbit_seed_stack_canary(void) {
    uint32_t rnd   = 0U;
    uint32_t guard = 0U;

    for (uint32_t attempt = 0U; attempt < 8U; attempt++) {
        if (rp2350_trng_read_u32(&rnd) != XORBIT_OK) {
            xorbit_fault_wipe_and_halt();
        }
        /* Keep byte 0 == 0x00 (terminator byte at lowest stack address on
         * little-endian Cortex-M33) with 24 random non-zero upper bits. */
        guard = rnd & 0xFFFFFF00U;
        if (guard != 0U &&
            (uintptr_t)guard != XORBIT_STACK_CANARY_INIT_SENTINEL &&
            (uintptr_t)guard != XORBIT_NEWLIB_STATIC_CANARY) {
            break;
        }
        guard = 0U;
    }

    xorbit_zeroize(&rnd, sizeof(rnd));
    reset_block(RESETS_RESET_TRNG_BITS);

    if (guard == 0U) {
        xorbit_fault_wipe_and_halt();
    }

    *(volatile uintptr_t *)&__stack_chk_guard = (uintptr_t)guard;
    g_stack_canary_seeded = true;
    guard = 0U;
    __asm__ __volatile__("" : "+r"(guard) : : "memory");
    __dsb();
    __isb();
}

void security_init_release(void) {
    /* 0. Fail closed if per-boot TRNG stack canary or CP7 RCP is uninitialized */
    configure_rcp();
    xorbit_rbool_t canary_ok     = stack_canary_is_valid();
    xorbit_rbool_t canary_ok_rcp = xorbit_rcp_opaque_u32(canary_ok);
    if (canary_ok != XORBIT_RBOOL_TRUE) {
        xorbit_fault_wipe_and_halt();
    }
    xorbit_rcp_btrue(canary_ok_rcp);

    /* 1. Inspect POWMAN->CHIP_RESET.HAD_GLITCH_DETECT & GLITCH_DETECTOR->TRIG_STATUS
     *    before configuring/locking the Glitch Detector so boot UI can alert user. */
    capture_boot_glitch_status();

    /* 2. Hold USB and JTAG controllers permanently in hardware reset */
    reset_block(RESETS_RESET_USBCTRL_BITS | RESETS_RESET_JTAG_BITS);

    /* 3. Clear and lock OTP_DEBUGEN + disable warm-reset scratch boot vectors */
    lock_debug_overrides_release();

    /* 4. Re-assert fault handlers, MSPLIM, and MPU SRAM W^X + Stack Guard */
    configure_fault_handlers();
    configure_mpu_wx();

    /* 5. Configure sensitivity, arm, and lock RP2350 hardware Glitch Detector */
    arm_and_lock_glitch_detector();

    /* 6. Cleanly reset SHA-256 peripheral and register Dual HW+SW backend */
    rp2350_sha256_hw_wipe();
    xorbit_sha256_set_hw_backend(rp2350_sha256_hw_oneshot);
}

void security_init_bench(void) {
    /* Enforce identical CP7 RCP check, TRNG stack canary check, fault handlers,
     * MSPLIM, MPU SRAM W^X + Stack Guard, and Dual HW+SW SHA-256 backend on
     * bench builds while leaving USB CDC, SWD, and GLITCH_DETECTOR_LOCK open. */
    configure_rcp();
    xorbit_rbool_t canary_ok     = stack_canary_is_valid();
    xorbit_rbool_t canary_ok_rcp = xorbit_rcp_opaque_u32(canary_ok);
    if (canary_ok != XORBIT_RBOOL_TRUE) {
        xorbit_fault_wipe_and_halt();
    }
    xorbit_rcp_btrue(canary_ok_rcp);
    capture_boot_glitch_status();
    configure_fault_handlers();
    configure_mpu_wx();
    rp2350_sha256_hw_wipe();
    xorbit_sha256_set_hw_backend(rp2350_sha256_hw_oneshot);
}

void security_read_status(xorbit_security_status_t *out) {
    if (out == NULL) {
        return;
    }
    memset(out, 0, sizeof(*out));

    uintptr_t stack_btm = (uintptr_t)&__StackBottom[0] & ~31U;
    uintptr_t msplim    = 0U;
    __asm__ __volatile__("mrs %0, msplim" : "=r"(msplim));

    out->secret_bss_start = (uintptr_t)&__secret_bss_start__[0];
    out->secret_bss_end   = (uintptr_t)&__secret_bss_end__[0];
    out->stack_guard_base = stack_btm - XORBIT_STACK_GUARD_SIZE;
    out->stack_bottom     = stack_btm;
    out->stack_top        = (uintptr_t)&__StackTop[0];
    out->msplim           = msplim;
    out->mpu_ctrl         = mpu_hw->ctrl;
    out->shcsr            = scb_hw->shcsr;
    out->ccr              = scb_hw->ccr;
    out->otp_critical     = otp_hw->critical;
    out->otp_key_valid    = otp_hw->key_valid;
    out->otp_debugen      = otp_hw->debugen;
    out->otp_debugen_lock = otp_hw->debugen_lock;
    out->glitch_sensitivity = glitch_detector_hw->sensitivity;
    out->glitch_arm         = glitch_detector_hw->arm & GLITCH_DETECTOR_ARM_BITS;
    out->glitch_lock        = glitch_detector_hw->lock & GLITCH_DETECTOR_LOCK_BITS;
    out->glitch_trig_status = g_boot_glitch_trig_status |
                              (glitch_detector_hw->trig_status & GLITCH_DETECTOR_TRIG_STATUS_BITS);
    out->powman_chip_reset  = powman_hw->chip_reset;
    out->otp_glitch_sens    = (uint8_t)((out->otp_critical & OTP_CRITICAL_GLITCH_DETECTOR_SENS_BITS) >>
                                        OTP_CRITICAL_GLITCH_DETECTOR_SENS_LSB);

    /* Verify active VTOR entries 2..7 (NMI, HardFault, MemManage, BusFault,
     * UsageFault, SecureFault) all resolve to xorbit_fault_wipe_and_halt. */
    const uintptr_t *vtable = (const uintptr_t *)(uintptr_t)scb_hw->vtor;
    uintptr_t expected_fn   = (uintptr_t)&xorbit_fault_wipe_and_halt;
    bool vectors_ok = ((out->shcsr & XORBIT_SHCSR_FAULT_EN_MASK) == XORBIT_SHCSR_FAULT_EN_MASK) &&
                      ((out->ccr & M33_CCR_STKOFHFNMIGN_BITS) != 0U);
    for (size_t idx = 2U; idx <= 7U; idx++) {
        if (vtable[idx] != expected_fn) {
            vectors_ok = false;
        }
    }
    out->fault_vectors_armed = vectors_ok;

    /* Inspect MPU Regions 0, 1, 2 without disturbing active configuration */
    uint32_t saved_irq = save_and_disable_interrupts();
    mpu_hw->rnr   = 0U;
    uint32_t r0_b = mpu_hw->rbar;
    uint32_t r0_l = mpu_hw->rlar;
    mpu_hw->rnr   = 1U;
    uint32_t r1_b = mpu_hw->rbar;
    uint32_t r1_l = mpu_hw->rlar;
    mpu_hw->rnr   = 2U;
    uint32_t r2_b = mpu_hw->rbar;
    uint32_t r2_l = mpu_hw->rlar;
    restore_interrupts_from_disabled(saved_irq);

    bool mpu_en = ((out->mpu_ctrl & M33_MPU_CTRL_ENABLE_BITS) != 0U);
    out->mpu_wx_armed = mpu_en &&
                        ((r0_b & M33_MPU_RBAR_XN_BITS) != 0U) &&
                        ((r0_l & M33_MPU_RLAR_EN_BITS) != 0U) &&
                        ((r2_b & M33_MPU_RBAR_XN_BITS) != 0U) &&
                        ((r2_l & M33_MPU_RLAR_EN_BITS) != 0U);
    out->stack_guard_armed = mpu_en &&
                             (msplim == stack_btm) &&
                             ((r1_b & M33_MPU_RBAR_XN_BITS) != 0U) &&
                             (((r1_b & M33_MPU_RBAR_AP_BITS) >> M33_MPU_RBAR_AP_LSB) == 2U) &&
                             ((r1_l & M33_MPU_RLAR_EN_BITS) != 0U);
    out->stack_canary_armed = (stack_canary_is_valid() == XORBIT_RBOOL_TRUE);
    out->rcp_armed          = ((m33_hw->cpacr & M33_CPACR_CP7_BITS) == M33_CPACR_CP7_BITS) &&
                              (rcp_canary_status() == XORBIT_RBOOL_TRUE);
    out->glitch_detector_armed  = (out->glitch_arm != GLITCH_DETECTOR_ARM_VALUE_NO) ||
                                  (((out->otp_critical & OTP_CRITICAL_GLITCH_DETECTOR_ENABLE_BITS) != 0U) &&
                                   ((glitch_detector_hw->disarm & GLITCH_DETECTOR_DISARM_BITS) !=
                                    GLITCH_DETECTOR_DISARM_VALUE_YES));
    out->glitch_detector_locked = (out->glitch_lock != 0U);
    out->had_glitch_detect      = g_boot_glitch_detected ||
                                  ((out->powman_chip_reset & POWMAN_CHIP_RESET_HAD_GLITCH_DETECT_BITS) != 0U) ||
                                  (out->glitch_trig_status != 0U);

    out->debugger_halting_enabled  = ((m33_hw->dhcsr & M33_DHCSR_C_DEBUGEN_BITS) != 0U);
    out->otp_secure_boot           = ((out->otp_critical & OTP_CRITICAL_SECURE_BOOT_ENABLE_BITS) != 0U);
    out->otp_debug_disabled        = ((out->otp_critical & OTP_CRITICAL_DEBUG_DISABLE_BITS) != 0U);
    out->otp_secure_debug_disabled = ((out->otp_critical & OTP_CRITICAL_SECURE_DEBUG_DISABLE_BITS) != 0U);
    out->otp_glitch_detector       = ((out->otp_critical & OTP_CRITICAL_GLITCH_DETECTOR_ENABLE_BITS) != 0U);
}

void xorbit_wipe_and_halt(bool show_wiped_screen) {
    /* 1. Wipe external display controller internal GRAM */
    display_wipe_gram();

    /* 2. Reset RP2350 SHA-256 hardware peripheral registers */
    rp2350_sha256_hw_wipe();

    /* 3. Zeroize all sensitive buffers in .secret_bss */
    wipe_secret_bss();

    /* 4. Optionally show the clean halted screen after brief blank sweep */
    if (show_wiped_screen) {
        sleep_ms(180U);
        ux_show_wiped_halt();
    }

    /* 5. Jump to stackless assembly routine to hold SHA-256/TRNG/I2C0 in reset,
     *    zeroize .secret_bss (including framebuffer RAM), zeroize SCRATCH_X and
     *    SCRATCH_Y stack, scrub all CPU & FPU registers, and halt in WFI. */
    xorbit_sram_regs_wipe_and_halt();
}
