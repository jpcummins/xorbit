/*
 * xorbit-pi Early Fault & Panic Secret-Wipe Handler (RP2350 Arm Cortex-M33)
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * Stackless Thumb-2 assembly fault and halt handler residing in XIP Flash (.text).
 * Replaces Pico SDK's weak `bkpt #0` stubs (isr_nmi, isr_hardfault, isr_invalid
 * covering MemManage/BusFault/UsageFault/SecureFault/DebugMonitor, isr_svcall,
 * isr_pendsv, isr_systick, hard_assertion_failure, _exit) as well as __wrap_panic,
 * __stack_chk_fail, abort, and software divide-by-zero (__aeabi_idiv0/__aeabi_ldiv0).
 *
 * Sequence on any fault or panic:
 *   1. Mask all interrupts/faults (PRIMASK=1, FAULTMASK=1), capture fault MSP,
 *      clear MSPLIM/PSPLIM, and reset MSP to __StackTop.
 *   2. Remove the MPU stack-guard region while keeping all SRAM marked XN
 *      (strict W^X preserved throughout wipe and halt).
 *   3. Assert hardware reset on RP2350 SHA-256, TRNG, and I2C0 peripherals via
 *      RESETS atomic SET alias (clearing SUM0..7, WDATA, EHR_DATA[0..5], FIFOs).
 *   4. Zeroize .secret_bss, SCRATCH_X, SCRATCH_Y (entire Core 0 stack + fault
 *      frame), and any hardware-stacked frame if fault MSP pointed into RAM.
 *   5. Cancel any pending lazy FPU save (FPCCR.LSPACT=0, FPCAR=0) and zeroize
 *      s0..s31 + fpscr when CP10 is enabled.
 *   6. On fault paths, invoke bounded display_fault_wipe() to kill backlight
 *      and zero-sweep ST7789 GRAM.
 *   7. Sweep full SRAM:
 *        - Release builds: restore VTOR to immutable XIP Flash __vectors and
 *          zeroize 100% of RP2350 SRAM [0x20000000..0x20082000) (520 KB).
 *        - Bench builds: zeroize [__data_start__..0x20082000) (all .data,
 *          .bss, .secret_bss, heap, SCRATCH_X, SCRATCH_Y) while preserving
 *          .uninitialized_data for warm-SRAM retention fault tests.
 *   8. Scrub r0..r12, lr, psp, and apsr to zero, then halt forever in WFI.
 */

#include "pico.h"
#include "pico/asm_helper.S"
#include "hardware/regs/addressmap.h"
#include "hardware/regs/m33.h"
#include "hardware/regs/resets.h"

pico_default_asm_setup

.section .text.panic_wipe, "ax", %progbits
.p2align 2

/* Strong overrides for all Cortex-M33 fault/system vectors and abort hooks */
regular_func isr_nmi
regular_func isr_hardfault
regular_func isr_memmanage
regular_func isr_busfault
regular_func isr_usagefault
regular_func isr_securefault
regular_func isr_debugmonitor
regular_func isr_invalid
regular_func isr_svcall
regular_func isr_pendsv
regular_func isr_systick
regular_func __wrap_panic
regular_func hard_assertion_failure
regular_func __stack_chk_fail
regular_func abort
regular_func _exit
regular_func __aeabi_idiv0
regular_func __aeabi_ldiv0
regular_func panic_wipe_and_halt
regular_func xorbit_fault_wipe_and_halt
    cpsid   if
    movs    r4, #1
    b       .Lwipe_common

/* Normal completion/error tail called after display_wipe_gram() (and optional
 * static halted screen) has already been pushed to the display controller. */
regular_func xorbit_sram_regs_wipe_and_halt
    cpsid   if
    movs    r4, #0

.Lwipe_common:
    /* 1. Capture pre-fault MSP, disable stack-limit traps, reset MSP */
    mrs     r3, msp
    movs    r0, #0
    msr     msplim, r0
    msr     psplim, r0
    ldr     r1, =__StackTop
    msr     msp, r1

    /* 2. Collapse MPU stack-guard subregions into a single full-SRAM RW+XN
     *    Region 0 (0x20000000..0x20081FFF) so every SRAM address can be wiped
     *    without relaxing Execute-Never (W^X). */
    ldr     r1, =(PPB_BASE + M33_MPU_CTRL_OFFSET)
    ldr     r2, [r1]
    cbz     r2, .Lmpu_ready
    ldr     r1, =(PPB_BASE + M33_MPU_RNR_OFFSET)
    movs    r2, #1
    str     r2, [r1]
    str     r0, [r1, #(M33_MPU_RLAR_OFFSET - M33_MPU_RNR_OFFSET)]
    movs    r2, #2
    str     r2, [r1]
    str     r0, [r1, #(M33_MPU_RLAR_OFFSET - M33_MPU_RNR_OFFSET)]
    movs    r2, #0
    str     r2, [r1]
    ldr     r2, =(0x20081FE0 | M33_MPU_RLAR_EN_BITS)
    str     r2, [r1, #(M33_MPU_RLAR_OFFSET - M33_MPU_RNR_OFFSET)]
    dsb     sy
    isb
.Lmpu_ready:

    /* 3. Immediately assert hardware reset on crypto & entropy peripherals:
     *    SHA-256 (0x400F8000), TRNG (0x400F0000), and I2C0 (RNG90 FIFO). */
    ldr     r1, =(RESETS_BASE + REG_ALIAS_SET_BITS + RESETS_RESET_OFFSET)
    ldr     r2, =(RESETS_RESET_SHA256_BITS | RESETS_RESET_TRNG_BITS | RESETS_RESET_I2C0_BITS)
    str     r2, [r1]

    /* 4. If fault MSP pointed into main RAM [0x20000000, 0x20080000 - 128],
     *    wipe up to 128 bytes there to clear any hardware-pushed fault frame. */
    bic     r3, r3, #3
    ldr     r1, =SRAM_BASE
    cmp     r3, r1
    blo     .Lskip_ram_frame_wipe
    ldr     r2, =(SRAM_STRIPED_END - 128)
    cmp     r3, r2
    bhi     .Lskip_ram_frame_wipe
    adds    r2, r3, #128
.Lwipe_ram_frame_loop:
    stmia   r3!, {r0}
    cmp     r3, r2
    blo     .Lwipe_ram_frame_loop
.Lskip_ram_frame_wipe:

    /* 5. Zeroize .secret_bss ([__secret_bss_start__, __secret_bss_end__)) */
    ldr     r1, =__secret_bss_start__
    ldr     r2, =__secret_bss_end__
.Lwipe_secret_bss_loop:
    cmp     r1, r2
    bhs     .Lwipe_secret_bss_done
    stmia   r1!, {r0}
    b       .Lwipe_secret_bss_loop
.Lwipe_secret_bss_done:

    /* 6. Zeroize SCRATCH_X ([__scratch_x_end__, __StackOneTop)) */
    ldr     r1, =__scratch_x_end__
    ldr     r2, =__StackOneTop
.Lwipe_scratch_x_loop:
    cmp     r1, r2
    bhs     .Lwipe_scratch_x_done
    stmia   r1!, {r0}
    b       .Lwipe_scratch_x_loop
.Lwipe_scratch_x_done:

    /* 7. Zeroize SCRATCH_Y / Core 0 stack ([__scratch_y_end__, __StackTop)) */
    ldr     r1, =__scratch_y_end__
    ldr     r2, =__StackTop
.Lwipe_scratch_y_loop:
    cmp     r1, r2
    bhs     .Lwipe_scratch_y_done
    stmia   r1!, {r0}
    b       .Lwipe_scratch_y_loop
.Lwipe_scratch_y_done:

    /* 8. Cancel any deferred lazy FPU context save and scrub s0..s31 + fpscr */
    ldr     r1, =(PPB_BASE + M33_FPCCR_OFFSET)
    ldr     r2, [r1]
    bic     r2, r2, #M33_FPCCR_LSPACT_BITS
    str     r2, [r1]
    str     r0, [r1, #(M33_FPCAR_OFFSET - M33_FPCCR_OFFSET)]
    ldr     r1, =(PPB_BASE + M33_CPACR_OFFSET)
    ldr     r2, [r1]
    tst     r2, #M33_CPACR_CP10_BITS
    beq     .Lskip_fpu_wipe
    dsb     sy
    isb
    vmov    s0, r0
    vmov    s1, r0
    vmov    s2, r0
    vmov    s3, r0
    vmov    s4, r0
    vmov    s5, r0
    vmov    s6, r0
    vmov    s7, r0
    vmov    s8, r0
    vmov    s9, r0
    vmov    s10, r0
    vmov    s11, r0
    vmov    s12, r0
    vmov    s13, r0
    vmov    s14, r0
    vmov    s15, r0
    vmov    s16, r0
    vmov    s17, r0
    vmov    s18, r0
    vmov    s19, r0
    vmov    s20, r0
    vmov    s21, r0
    vmov    s22, r0
    vmov    s23, r0
    vmov    s24, r0
    vmov    s25, r0
    vmov    s26, r0
    vmov    s27, r0
    vmov    s28, r0
    vmov    s29, r0
    vmov    s30, r0
    vmov    s31, r0
    vmsr    fpscr, r0
.Lskip_fpu_wipe:
    dsb     sy

    /* 9. On fault paths (r4 != 0), shut off LCD backlight and bounded-sweep
     *    ST7789 GRAM (uses only Flash constants & MMIO, zero SRAM globals). */
    cbz     r4, .Lfull_sram_wipe
    bl      display_fault_wipe

.Lfull_sram_wipe:
    /* 10. Full SRAM sweep before halting:
     *     - Release builds restore SCB->VTOR to the immutable XIP Flash vector
     *       table (__vectors) so an NMI during WFI stays valid, then wipe 100%
     *       of RP2350 SRAM [0x20000000..0x20082000) (520 KB).
     *     - Bench builds wipe [__data_start__..0x20082000), clearing all .data,
     *       .bss, .secret_bss, heap, SCRATCH_X, SCRATCH_Y, and __stack_chk_guard
     *       while preserving .uninitialized_data for warm-retention bench tests. */
    movs    r0, #0
    ldr     r1, =__StackTop
    msr     msp, r1
#if defined(XORBIT_RELEASE_BUILD)
    ldr     r1, =(PPB_BASE + M33_VTOR_OFFSET)
    ldr     r2, =__vectors
    str     r2, [r1]
    dsb     sy
    isb
    ldr     r1, =SRAM_BASE
#else
    ldr     r1, =__data_start__
#endif
    ldr     r2, =__StackTop
.Lwipe_all_sram_loop:
    cmp     r1, r2
    bhs     .Lfinal_reg_scrub
    stmia   r1!, {r0}
    b       .Lwipe_all_sram_loop

.Lfinal_reg_scrub:
    /* 11. Scrub all CPU general-purpose, link, PSP, and APSR registers, then
     *     halt in an infinite WFI loop until physical power-cycle. */
    movs    r0, #0
    msr     psp, r0
    msr     apsr_nzcvq, r0
    mov     r1, r0
    mov     r2, r0
    mov     r3, r0
    mov     r4, r0
    mov     r5, r0
    mov     r6, r0
    mov     r7, r0
    mov     r8, r0
    mov     r9, r0
    mov     r10, r0
    mov     r11, r0
    mov     r12, r0
    mov     lr, r0
    dsb     sy
    isb
.Lhalt_loop:
    wfi
    b       .Lhalt_loop
