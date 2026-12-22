/*
 * xorbit-pi RP2350 Hardening & Wipe/Halt Routines
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "harden.h"
#include "drivers/display.h"
#include "drivers/rp2350_sha256.h"
#include "entropy/xorbit_entropy.h"
#include "ux/ux_interface.h"

#include "hardware/regs/glitch_detector.h"
#include "hardware/regs/m33.h"
#include "hardware/regs/resets.h"
#include "hardware/resets.h"
#include "hardware/structs/glitch_detector.h"
#include "hardware/structs/mpu.h"
#include "hardware/sync.h"
#include "pico/time.h"

/* Linker symbols for .secret_bss (defined by custom linker fragment or fallback) */
extern uint8_t __secret_bss_start__[] __attribute__((weak));
extern uint8_t __secret_bss_end__[]   __attribute__((weak));

static void wipe_secret_bss(void) {
    uintptr_t start = (uintptr_t)&__secret_bss_start__[0];
    uintptr_t end   = (uintptr_t)&__secret_bss_end__[0];
    if (start != 0U && end > start) {
        xorbit_zeroize((void *)start, (size_t)(end - start));
    }
}

static void arm_glitch_detector(void) {
    /* Arm RP2350 Glitch Detector with default sensitivity */
    glitch_detector_hw->arm = GLITCH_DETECTOR_ARM_VALUE_YES;
}

static void configure_mpu_wx(void) {
    /* Cortex-M33 PMSAv8 MPU: mark SRAM (0x20000000 - 0x20081FFF) as Non-Executable
     * (XN=1, RW) while keeping PRIVDEFENA=1 so Flash (RX) and peripherals remain
     * accessible. This enforces W^X for SRAM. */
    mpu_hw->ctrl = 0U;
    __dsb();
    __isb();

    /* MAIR0 attr 0: Normal memory, Outer & Inner Write-Back Non-transient */
    mpu_hw->mair[0] = 0x000000FFU;

    /* Region 0: SRAM 0x20000000..0x20081FFF, AP=RW (0x1 << 1), XN=1 (bit 0) */
    mpu_hw->rnr  = 0U;
    mpu_hw->rbar = (0x20000000U & M33_MPU_RBAR_BASE_BITS) |
                   (1U << M33_MPU_RBAR_AP_LSB) |
                   M33_MPU_RBAR_XN_BITS;
    mpu_hw->rlar = (0x20081FE0U & M33_MPU_RLAR_LIMIT_BITS) |
                   M33_MPU_RLAR_EN_BITS;

    /* Enable MPU with PRIVDEFENA (background map for Flash + peripherals) */
    mpu_hw->ctrl = M33_MPU_CTRL_ENABLE_BITS | M33_MPU_CTRL_PRIVDEFENA_BITS;
    __dsb();
    __isb();
}

void security_init_release(void) {
    /* 1. Hold USB controller permanently in hardware reset (5V power-only) */
    reset_block(RESETS_RESET_USBCTRL_BITS);

    /* 2. Configure Cortex-M33 MPU for SRAM W^X */
    configure_mpu_wx();

    /* 3. Arm RP2350 hardware Glitch Detector */
    arm_glitch_detector();

    /* 4. Register RP2350 hardware SHA-256 accelerator for Dual HW+SW check */
    xorbit_sha256_set_hw_backend(rp2350_sha256_hw_oneshot);
}

void security_init_bench(void) {
    xorbit_sha256_set_hw_backend(rp2350_sha256_hw_oneshot);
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
        /* Wipe framebuffer RAM again after pushing final static screen */
        xorbit_zeroize(display_framebuffer(), display_framebuffer_bytes());
    }

    /* 5. Disable all interrupts and halt until USB power-cycle */
    save_and_disable_interrupts();
    for (;;) {
        __wfi();
    }
}
