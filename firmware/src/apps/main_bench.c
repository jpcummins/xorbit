/*
 * xorbit-pi Bench & Hardware Bring-Up Firmware (pico-bench)
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * Links the exact unmodified production entropy, driver, and assembly fault-wipe
 * sources and exposes a USB CDC serial CLI for hardware bring-up, fault-path
 * verification, provisioning checks, and statistical entropy capture:
 *   selftest
 *   lockdown
 *   glitch-bench <level 0..3> [duration_ms]
 *   fault-test <warm-reset|nmi|hardfault|usagefault|memmanage|stack-guard|stack-overflow|busfault|panic|stack-canary|rcp|glitch> [reboot]
 *   trng-raw <bytes>
 *   trng-restart <N> <B>
 *   rng90-raw <bytes> [sleep|awake]
 *   combined <bytes>
 *   rng90-test
 */
#include "drivers/display.h"
#include "drivers/input.h"
#include "drivers/rng90_i2c.h"
#include "drivers/rp2350_sha256.h"
#include "drivers/rp2350_trng.h"
#include "entropy/xorbit_entropy.h"
#include "entropy/xorbit_rcp.h"
#include "security/harden.h"
#include "security/secret_mem.h"

#include "hardware/i2c.h"
#include "hardware/regs/addressmap.h"
#include "hardware/regs/glitch_detector.h"
#include "hardware/regs/m33.h"
#include "hardware/regs/resets.h"
#include "hardware/regs/sha256.h"
#include "hardware/resets.h"
#include "hardware/structs/glitch_detector.h"
#include "hardware/structs/scb.h"
#include "hardware/structs/sha256.h"
#include "hardware/sync.h"
#include "hardware/watchdog.h"
#include "pico/stdlib.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__GNUC__) && defined(PICO_RP2350)
#define UNINIT_DATA  __attribute__((section(".uninitialized_data")))
#else
#define UNINIT_DATA
#endif

#define BENCH_WARM_MARKER_MAGIC 0x5842574DU /* "XBWM" */

/* rng90-test tuning: sleep->wake cycles, consecutive keep-awake reads, an
 * I2C0 address guaranteed unoccupied on every supported stack (only the RNG90
 * at 0x40 is ever on GP4/GP5), and a matching per-transaction timeout. */
#define RNG90_TEST_SLEEP_WAKE_ITERS  8U
#define RNG90_TEST_AWAKE_READS       4U
#define RNG90_TEST_UNUSED_ADDR       0x2AU
#define RNG90_TEST_I2C_TIMEOUT_US    10000U

extern uint8_t __secret_bss_start__[];
extern uint8_t __secret_bss_end__[];

static volatile uint8_t  g_bench_secret_canary[32] XORBIT_SECRET_BSS;
static volatile uint32_t g_bench_uninit_marker     UNINIT_DATA;

static bool g_boot_secret_bss_zeroed = false;
static bool g_boot_had_warm_marker   = false;
static bool g_boot_after_fault_wdt   = false;

static void capture_boot_wipe_diagnostics(void) {
    const uint8_t *p   = &__secret_bss_start__[0];
    const uint8_t *end = &__secret_bss_end__[0];
    uint8_t acc = 0U;
    while (p < end) {
        acc |= *p++;
    }
    g_boot_secret_bss_zeroed = (acc == 0U);
    g_boot_had_warm_marker   = (g_bench_uninit_marker == BENCH_WARM_MARKER_MAGIC);
    g_boot_after_fault_wdt   = watchdog_enable_caused_reboot();
    g_bench_uninit_marker    = 0U;
}

static void print_lockdown_report(const xorbit_security_status_t *st) {
    bool prod_locked = st->otp_secure_boot &&
                       st->otp_debug_disabled &&
                       st->otp_secure_debug_disabled &&
                       st->otp_glitch_detector &&
                       !st->debugger_halting_enabled;
    printf("OTP Lockdown: %s (CRITICAL=0x%06lX KEY_VALID=0x%02lX DEBUGEN=0x%03lX LOCK=0x%03lX)\n",
           prod_locked ? "PRODUCTION_LOCKED" : "DEV_UNLOCKED",
           (unsigned long)st->otp_critical,
           (unsigned long)st->otp_key_valid,
           (unsigned long)st->otp_debugen,
           (unsigned long)st->otp_debugen_lock);
    printf("  SECURE_BOOT=%u DEBUG_DISABLE=%u SECURE_DEBUG_DISABLE=%u GLITCH_DET=%u GLITCH_SENS=%u DHCSR_DBG=%u\n",
           st->otp_secure_boot ? 1U : 0U,
           st->otp_debug_disabled ? 1U : 0U,
           st->otp_secure_debug_disabled ? 1U : 0U,
           st->otp_glitch_detector ? 1U : 0U,
           (unsigned)st->otp_glitch_sens,
           st->debugger_halting_enabled ? 1U : 0U);
    printf("Glitch Det  : armed=%u locked=%u sens=0x%08lX had_glitch=%u trig=0x%X (CHIP_RESET=0x%08lX)\n",
           st->glitch_detector_armed ? 1U : 0U,
           st->glitch_detector_locked ? 1U : 0U,
           (unsigned long)st->glitch_sensitivity,
           st->had_glitch_detect ? 1U : 0U,
           (unsigned)(st->glitch_trig_status & 0xFU),
           (unsigned long)st->powman_chip_reset);
}

static void cmd_lockdown(void) {
    xorbit_security_status_t st;
    security_read_status(&st);
    printf("=== xorbit-pi SECURITY & LOCKDOWN STATUS ===\n");
    printf("Secret BSS  : 0x%08lX..0x%08lX (%lu bytes, boot_zeroed=%s)\n",
           (unsigned long)st.secret_bss_start,
           (unsigned long)st.secret_bss_end,
           (unsigned long)(st.secret_bss_end - st.secret_bss_start),
           g_boot_secret_bss_zeroed ? "YES" : "NO");
    printf("Stack & Grd : guard=0x%08lX..0x%08lX stack=0x%08lX..0x%08lX MSPLIM=0x%08lX\n",
           (unsigned long)st.stack_guard_base,
           (unsigned long)(st.stack_bottom - 1U),
           (unsigned long)st.stack_bottom,
           (unsigned long)st.stack_top,
           (unsigned long)st.msplim);
    printf("Fault Traps : %s (SHCSR=0x%08lX CCR=0x%08lX)\n",
           st.fault_vectors_armed ? "PASS" : "FAIL",
           (unsigned long)st.shcsr,
           (unsigned long)st.ccr);
    printf("MPU W^X+Grd : %s (MPU_CTRL=0x%08lX wx=%u guard=%u)\n",
           (st.mpu_wx_armed && st.stack_guard_armed) ? "PASS" : "FAIL",
           (unsigned long)st.mpu_ctrl,
           st.mpu_wx_armed ? 1U : 0U,
           st.stack_guard_armed ? 1U : 0U);
    printf("Stack Canary: %s (RP2350 TRNG-seeded, NUL low byte)\n",
           st.stack_canary_armed ? "PASS" : "FAIL");
    printf("CP7 RCP     : %s (salted & active)\n",
           st.rcp_armed ? "PASS" : "FAIL");
    print_lockdown_report(&st);
    printf("=== STATUS DONE ===\n");
}

static void cmd_selftest(void) {
    printf("=== xorbit-pi BENCH SELFTEST ===\n");

    /* 0. Startup .secret_bss zero-init, fault vectors, and MPU W^X + Stack Guard */
    xorbit_security_status_t st;
    security_read_status(&st);
    printf("Secret BSS  : %s (%lu bytes zeroed at boot%s%s)\n",
           g_boot_secret_bss_zeroed ? "PASS" : "FAIL",
           (unsigned long)(st.secret_bss_end - st.secret_bss_start),
           g_boot_had_warm_marker ? ", warm-SRAM retention verified" : "",
           g_boot_after_fault_wdt ? ", recovered from fault-halt WDT" : "");
    printf("Fault Traps : %s (NMI/HF/MM/BF/UF/SF -> panic_wipe.S, SHCSR=0x%08lX)\n",
           st.fault_vectors_armed ? "PASS" : "FAIL",
           (unsigned long)st.shcsr);
    printf("MPU W^X+Grd : %s (SRAM XN + 32B RO guard @ 0x%08lX, MSPLIM=0x%08lX)\n",
           (st.mpu_wx_armed && st.stack_guard_armed) ? "PASS" : "FAIL",
           (unsigned long)st.stack_guard_base,
           (unsigned long)st.msplim);
    printf("Stack Canary: %s (RP2350 TRNG-seeded, NUL low byte)\n",
           st.stack_canary_armed ? "PASS" : "FAIL");
    printf("CP7 RCP     : %s (salted & active)\n",
           st.rcp_armed ? "PASS" : "FAIL");
    print_lockdown_report(&st);

    /* 1. Dual HW+SW SHA-256 test ("abc") */
    uint8_t digest[XORBIT_SHA256_DIGEST_SIZE];
    xorbit_err_t err = xorbit_sha256_verified((const uint8_t *)"abc", 3U, digest);
    printf("Dual SHA-256: %s (err=%d)\n", (err == XORBIT_OK) ? "PASS" : "FAIL", (int)err);
    xorbit_zeroize(digest, sizeof(digest));

    /* 2. RP2350 TRNG 4x192-bit block read with health checks enabled */
    uint8_t trng_raw[XORBIT_TRNG_RAW_BYTES];
    err = rp2350_trng_read_blocks(trng_raw);
    printf("RP2350 TRNG : %s (err=%d)\n", (err == XORBIT_OK) ? "PASS" : "FAIL", (int)err);

    /* 3. Optional RNG90 Random (includes the 3.2.1 wake + CRC) then probe if
     * needed. Random runs first so a cold boot exercises the wake directly;
     * `rng90-test` covers the probe->Random back-to-back path in depth. */
    uint8_t rnd[XORBIT_RNG90_OUT_BYTES];
    err = rng90_get_random(rnd);
    bool present = (err == XORBIT_OK);
    if (!present) {
        present = rng90_probe();
    }
    printf("RNG90 Probe : %s\n", present ? "PRESENT (0x40)" : "ABSENT");
    if (present) {
        if (err != XORBIT_OK) {
            err = rng90_get_random(rnd);
        }
        printf("RNG90 Random: %s (err=%d)\n", (err == XORBIT_OK) ? "PASS" : "FAIL", (int)err);
        xorbit_zeroize(rnd, sizeof(rnd));
    }

    /* 4. Display & input */
    printf("Board       : %s (%dx%d, profile=%s, bl=%u%%)\n",
           display_board_name(), display_width(), display_height(),
           display_profile_name(display_get_profile()),
           (unsigned)display_get_brightness());
    printf("Input Mask  : 0x%02X\n", (unsigned)input_read_raw_mask());
    printf("=== SELFTEST DONE ===\n");
    xorbit_zeroize(trng_raw, sizeof(trng_raw));
}

/* On-device RNG90 wake & sleep/wake compliance test against DS40002499A
 * 3.2.1 (Start -> matching device address 0x40 -> expected NACK -> Stop,
 * t_PU wait, then 4-byte wake token {0x04, 0x11, 0x33, 0x43} validation):
 *   T1 cold power-up wake (first RNG90 bus transaction of this command --
 *       power-cycle the stack and run `rng90-test` as the first command for
 *       a true cold power-up),
 *   T2 repeated sleep->wake cycles,
 *   T3 wake while already awake (address ACK -> sleep re-sync -> retry),
 *   T4 production boot path: probe immediately followed by Random,
 *   T5 consecutive keep-awake Random reads (no wake between commands),
 *   T6 NACK case: one-byte write to an unoccupied address must NACK cleanly
 *       (PICO_ERROR_GENERIC, not a timeout) and the next 0x40 wake must
 *       behave normally (no wedged controller/bus after the abort).
 * On a 2-board stack (no RNG90) every step must instead fail closed with a
 * clean RNG90_NACK, verifying the absent-device path end-to-end. */
static void cmd_rng90_test(void) {
    printf("=== RNG90 WAKE COMPLIANCE TEST (DS40002499A 3.2.1) ===\n");
    unsigned passed = 0U;
    unsigned total  = 0U;
    bool ok;

    /* T1: Cold power-up wake. */
    xorbit_err_t err = rng90_wake();
    bool present = (err == XORBIT_OK);
    ok = present || (err == XORBIT_ERR_RNG90_NACK);
    total++;
    passed += ok ? 1U : 0U;
    printf("Cold power-up wake : %s (err=%d)\n", ok ? "PASS" : "FAIL", (int)err);
    rng90_sleep();
    sleep_ms(2U);

    /* T2: Sleep -> wake cycles; every wake must return a valid token. */
    unsigned woke = 0U;
    xorbit_err_t last_wake_err = XORBIT_OK;
    for (unsigned i = 0U; i < RNG90_TEST_SLEEP_WAKE_ITERS; i++) {
        rng90_sleep();
        sleep_ms(2U);
        last_wake_err = rng90_wake();
        if (last_wake_err == XORBIT_OK) {
            woke++;
        }
    }
    ok = present ? (woke == RNG90_TEST_SLEEP_WAKE_ITERS)
                 : (woke == 0U && last_wake_err == XORBIT_ERR_RNG90_NACK);
    total++;
    passed += ok ? 1U : 0U;
    printf("Sleep->Wake x%u    : %s (%u/%u woke, last err=%d)\n",
           RNG90_TEST_SLEEP_WAKE_ITERS, ok ? "PASS" : "FAIL",
           woke, RNG90_TEST_SLEEP_WAKE_ITERS, (int)last_wake_err);

    /* T3: Wake while already awake (device is awake from T2): the address
     * ACKs, the Sleep word re-synchronizes the device, and the retried
     * transaction must produce a fresh valid wake token. */
    err = rng90_wake();
    ok = present ? (err == XORBIT_OK) : (err == XORBIT_ERR_RNG90_NACK);
    total++;
    passed += ok ? 1U : 0U;
    printf("Wake while awake   : %s (err=%d)\n", ok ? "PASS" : "FAIL", (int)err);

    /* T4: Production boot path: probe (wake + token + sleep) immediately
     * followed by Random (wake again + command + CRC-16 validation). */
    bool probed = rng90_probe();
    uint8_t rnd[XORBIT_RNG90_OUT_BYTES];
    err = rng90_get_random(rnd);
    ok = present ? (probed && (err == XORBIT_OK))
                 : (!probed && (err == XORBIT_ERR_RNG90_NACK));
    xorbit_zeroize(rnd, sizeof(rnd));
    total++;
    passed += ok ? 1U : 0U;
    printf("Probe -> Random    : %s (probe=%d err=%d)\n",
           ok ? "PASS" : "FAIL", probed ? 1 : 0, (int)err);

    /* T5: Consecutive keep-awake Random reads (already-awake data path). */
    unsigned reads = 0U;
    xorbit_err_t rnd_err = XORBIT_OK;
    for (unsigned i = 0U; i < RNG90_TEST_AWAKE_READS; i++) {
        rnd_err = rng90_get_random_ex(rnd, true);
        if (rnd_err == XORBIT_OK) {
            reads++;
        }
    }
    rng90_sleep();
    ok = present ? (reads == RNG90_TEST_AWAKE_READS)
                 : (reads == 0U && rnd_err == XORBIT_ERR_RNG90_NACK);
    xorbit_zeroize(rnd, sizeof(rnd));
    total++;
    passed += ok ? 1U : 0U;
    printf("Keep-awake reads   : %s (%u/%u)\n", ok ? "PASS" : "FAIL",
           reads, RNG90_TEST_AWAKE_READS);

    /* T6: NACK case on an unoccupied address + bus/controller recovery. */
    uint8_t byte = 0x00U;
    int wret = i2c_write_timeout_us(i2c0, RNG90_TEST_UNUSED_ADDR, &byte, 1U,
                                    false, RNG90_TEST_I2C_TIMEOUT_US);
    err = rng90_wake();
    rng90_sleep();
    ok = (wret == PICO_ERROR_GENERIC) &&
         (present ? (err == XORBIT_OK) : (err == XORBIT_ERR_RNG90_NACK));
    total++;
    passed += ok ? 1U : 0U;
    printf("NACK bus recovery  : %s (write=%d, wake err=%d)\n",
           ok ? "PASS" : "FAIL", wret, (int)err);

    printf("=== RNG90-TEST %s: %s, %u/%u steps ===\n",
           (passed == total) ? "PASS" : "FAIL",
           present ? "PRESENT (0x40)" : "ABSENT (fail-closed NACK verified)",
           passed, total);
}

static void __attribute__((noinline)) trigger_stack_canary_fault(void) {
    extern uintptr_t __stack_chk_guard;
    volatile uint8_t guarded_buf[16];
    for (size_t i = 0U; i < sizeof(guarded_buf); i++) {
        guarded_buf[i] = (uint8_t)(0x30U + i);
    }
    /* Flip upper bits of __stack_chk_guard so this function's compiler-emitted
     * -fstack-protector-strong epilogue mismatches its saved stack canary and
     * branches directly through __stack_chk_fail -> panic_wipe.S. */
    *(volatile uintptr_t *)&__stack_chk_guard ^= (uintptr_t)0xA5A5A500U;
    __asm__ __volatile__("" : : "r"(&guarded_buf[0]) : "memory");
}

static void cmd_fault_test(const char *kind, bool auto_reboot) {
    xorbit_security_status_t st;
    security_read_status(&st);

    if (strcmp(kind, "warm-reset") == 0) {
        for (size_t i = 0U; i < sizeof(g_bench_secret_canary); i++) {
            g_bench_secret_canary[i] = (uint8_t)(0xA5U ^ (uint8_t)i);
        }
        g_bench_uninit_marker = BENCH_WARM_MARKER_MAGIC;
        printf("FAULT-TEST warm-reset: seeded .secret_bss canary @ 0x%08lX and .uninitialized_data marker; rebooting...\n",
               (unsigned long)(uintptr_t)&g_bench_secret_canary[0]);
        stdio_flush();
        sleep_ms(20U);
        watchdog_reboot(0U, 0U, 10U);
        for (;;) {
            __wfi();
        }
    }

    /* Seed non-zero sentinels in .secret_bss, Core 0 stack, and HW SHA-256 */
    volatile uint32_t stack_sentinel[16];
    for (size_t i = 0U; i < sizeof(g_bench_secret_canary); i++) {
        g_bench_secret_canary[i] = (uint8_t)(0x5AU ^ (uint8_t)i);
    }
    for (size_t i = 0U; i < 16U; i++) {
        stack_sentinel[i] = 0xDEADBEEFU ^ (uint32_t)i;
    }
    unreset_block_wait(RESETS_RESET_SHA256_BITS);
    sha256_hw->csr   = SHA256_CSR_START_BITS;
    sha256_hw->wdata = 0xCAFEBABEU;

    printf("FAULT-TEST %s (reboot=%s)\n", kind, auto_reboot ? "yes" : "no");
    printf("  secret_bss : 0x%08lX..0x%08lX (canary @ 0x%08lX)\n",
           (unsigned long)st.secret_bss_start,
           (unsigned long)st.secret_bss_end,
           (unsigned long)(uintptr_t)&g_bench_secret_canary[0]);
    printf("  stack_sent : 0x%08lX (SCRATCH_Y 0x20081000..0x20082000)\n",
           (unsigned long)(uintptr_t)&stack_sentinel[0]);
    printf("  crypto_hw  : SHA256=0x%08lX TRNG=0x%08lX RESETS=0x%08lX\n",
           (unsigned long)SHA256_BASE,
           (unsigned long)TRNG_BASE,
           (unsigned long)RESETS_BASE);
    stdio_flush();
    sleep_ms(25U);

    if (auto_reboot) {
        g_bench_uninit_marker = BENCH_WARM_MARKER_MAGIC;
        watchdog_enable(250U, false);
    }

    if (strcmp(kind, "nmi") == 0) {
        scb_hw->icsr = M33_ICSR_PENDNMISET_BITS;
        __dsb();
        __isb();
    } else if (strcmp(kind, "hardfault") == 0) {
        scb_hw->shcsr &= ~M33_SHCSR_USGFAULTENA_BITS;
        __dsb();
        __isb();
        __asm__ __volatile__(".inst.n 0xde00\n" : : : "memory");
    } else if (strcmp(kind, "usagefault") == 0) {
        __asm__ __volatile__(".inst.n 0xde00\n" : : : "memory");
    } else if (strcmp(kind, "memmanage") == 0) {
        volatile uint16_t sram_stub[2] = { 0xBF00U, 0x4770U }; /* nop; bx lr */
        uintptr_t sram_fn = ((uintptr_t)&sram_stub[0]) | 1U;
        __dsb();
        __isb();
        __asm__ __volatile__("blx %0\n" : : "r"(sram_fn) : "lr", "memory");
    } else if (strcmp(kind, "stack-guard") == 0) {
        volatile uint32_t *guard_word = (volatile uint32_t *)st.stack_guard_base;
        *guard_word = 0xBAD057ACU;
        __dsb();
        __isb();
    } else if (strcmp(kind, "stack-overflow") == 0) {
        uintptr_t bad_sp = st.stack_bottom - 16U;
        __asm__ __volatile__(
            "mov sp, %0\n\t"
            "push {r0}\n"
            :
            : "r"(bad_sp)
            : "memory"
        );
    } else if (strcmp(kind, "busfault") == 0) {
        scb_hw->shcsr |= M33_SHCSR_BUSFAULTPENDED_BITS;
        __dsb();
        __isb();
    } else if (strcmp(kind, "panic") == 0) {
        panic("bench fault-test");
    } else if (strcmp(kind, "stack-canary") == 0) {
        trigger_stack_canary_fault();
    } else if (strcmp(kind, "rcp") == 0) {
        /* Intentionally feed RCP_MASK_FALSE to rcp_btrue() to verify CP7
         * fault-injection trap escalates cleanly into panic_wipe.S. */
        xorbit_rcp_btrue(xorbit_rcp_opaque_u32(XORBIT_RBOOL_FALSE));
    } else if (strcmp(kind, "glitch") == 0) {
        /* Arm the glitch detector at release sensitivity and simulate a
         * detector hit via TRIG_FORCE (resets swcore and latches
         * POWMAN->CHIP_RESET.HAD_GLITCH_DETECT for inspection after reboot). */
        security_arm_glitch_detector_unlocked(XORBIT_GLITCH_DETECTOR_SENS);
        glitch_detector_hw->trig_force = GLITCH_DETECTOR_TRIG_STATUS_DET0_BITS;
        __dsb();
        __isb();
    } else {
        if (auto_reboot) {
            watchdog_disable();
            g_bench_uninit_marker = 0U;
        }
        rp2350_sha256_hw_wipe();
        xorbit_zeroize((void *)(uintptr_t)&g_bench_secret_canary[0], sizeof(g_bench_secret_canary));
        xorbit_zeroize((void *)(uintptr_t)&stack_sentinel[0], sizeof(stack_sentinel));
        printf("Unknown fault-test mode '%s'. Expected: warm-reset | nmi | hardfault | usagefault | memmanage | stack-guard | stack-overflow | busfault | panic | stack-canary | rcp | glitch\n",
               kind);
        return;
    }

    /* Unreachable when fault trap succeeds */
    printf("FAIL: fault-test '%s' did not trap!\n", kind);
}

static void cmd_glitch_bench(uint32_t level, uint32_t duration_ms) {
    if (level > 3U) {
        printf("ERR glitch-bench: level must be 0..3\n");
        return;
    }
    if (duration_ms < 100U) {
        duration_ms = 100U;
    }
    if (duration_ms > 60000U) {
        duration_ms = 60000U;
    }

    uint32_t sens_word = security_glitch_sensitivity_word(level);
    printf("GLITCH-BENCH: arming unlocked sensitivity level=%lu (REG=0x%08lX) for %lu ms...\n",
           (unsigned long)level, (unsigned long)sens_word, (unsigned long)duration_ms);
    stdio_flush();

    glitch_detector_hw->trig_status = GLITCH_DETECTOR_TRIG_STATUS_BITS;
    security_arm_glitch_detector_unlocked(level);

    /* Exercise peak board current steps (TRNG + Dual HW/SW SHA-256 + LCD
     * backlight PWM sweeps) to verify zero false glitch resets at 150 MHz. */
    uint8_t saved_bl = display_get_brightness();
    uint8_t trng_raw[XORBIT_TRNG_RAW_BYTES];
    uint8_t digest[XORBIT_SHA256_DIGEST_SIZE];
    uint32_t iters = 0U;
    absolute_time_t end_t = make_timeout_time_ms(duration_ms);

    while (!time_reached(end_t)) {
        display_set_brightness(((iters & 1U) == 0U) ? 100U : 10U);
        xorbit_err_t err = rp2350_trng_read_blocks(trng_raw);
        if (err == XORBIT_OK) {
            err = xorbit_trng_condition(trng_raw, sizeof(trng_raw), digest);
        }
        if (err != XORBIT_OK) {
            xorbit_zeroize(trng_raw, sizeof(trng_raw));
            xorbit_zeroize(digest, sizeof(digest));
            display_set_brightness(saved_bl);
            printf("FAIL glitch-bench: crypto/TRNG error %d at iter %lu\n",
                   (int)err, (unsigned long)iters);
            return;
        }
        iters++;
    }

    display_set_brightness(saved_bl);
    xorbit_zeroize(trng_raw, sizeof(trng_raw));
    xorbit_zeroize(digest, sizeof(digest));

    uint32_t trig = glitch_detector_hw->trig_status & GLITCH_DETECTOR_TRIG_STATUS_BITS;
    printf("PASS glitch-bench: level=%lu completed %lu TRNG+SHA256+PWM cycles (SENS=0x%08lX TRIG=0x%X)\n",
           (unsigned long)level, (unsigned long)iters,
           (unsigned long)glitch_detector_hw->sensitivity,
           (unsigned)trig);
}

static void write_raw_bytes(const uint8_t *buf, size_t len) {
    fwrite(buf, 1U, len, stdout);
}

static void cmd_trng_raw(size_t total) {
    uint8_t chunk[240];
    size_t sent = 0U;
    while (sent < total) {
        size_t n = total - sent;
        if (n > sizeof(chunk)) n = sizeof(chunk);
        xorbit_err_t err = rp2350_trng_read_raw(chunk, n);
        if (err != XORBIT_OK) {
            xorbit_zeroize(chunk, sizeof(chunk));
            fprintf(stderr, "ERR trng-raw: %d\n", (int)err);
            return;
        }
        write_raw_bytes(chunk, n);
        sent += n;
    }
    xorbit_zeroize(chunk, sizeof(chunk));
    fflush(stdout);
}

static void cmd_trng_restart(size_t n_bursts, size_t bytes_per_burst) {
    uint8_t chunk[256];
    for (size_t b = 0U; b < n_bursts; b++) {
        size_t rem = bytes_per_burst;
        while (rem > 0U) {
            size_t n = (rem > sizeof(chunk)) ? sizeof(chunk) : rem;
            xorbit_err_t err = rp2350_trng_read_raw(chunk, n);
            if (err != XORBIT_OK) {
                xorbit_zeroize(chunk, sizeof(chunk));
                fprintf(stderr, "ERR trng-restart: %d\n", (int)err);
                return;
            }
            write_raw_bytes(chunk, n);
            rem -= n;
        }
    }
    xorbit_zeroize(chunk, sizeof(chunk));
    fflush(stdout);
}

static void cmd_rng90_raw(size_t total, bool keep_awake) {
    uint8_t rnd[XORBIT_RNG90_OUT_BYTES];
    size_t sent = 0U;
    while (sent < total) {
        xorbit_err_t err = rng90_get_random_ex(rnd, keep_awake);
        if (err != XORBIT_OK) {
            rng90_sleep();
            xorbit_zeroize(rnd, sizeof(rnd));
            fprintf(stderr, "ERR rng90-raw: %d\n", (int)err);
            return;
        }
        size_t n = total - sent;
        if (n > sizeof(rnd)) n = sizeof(rnd);
        write_raw_bytes(rnd, n);
        sent += n;
    }
    rng90_sleep();
    xorbit_zeroize(rnd, sizeof(rnd));
    fflush(stdout);
}

static void cmd_combined(size_t total) {
    uint8_t trng_raw[XORBIT_TRNG_RAW_BYTES];
    uint8_t trng_dig[XORBIT_SHA256_DIGEST_SIZE];
    uint8_t rng90_out[XORBIT_RNG90_OUT_BYTES];
    uint8_t comb[XORBIT_SHA256_DIGEST_SIZE];
    size_t sent = 0U;

    while (sent < total) {
        xorbit_err_t err = rp2350_trng_read_blocks(trng_raw);
        if (err == XORBIT_OK) err = xorbit_trng_condition(trng_raw, sizeof(trng_raw), trng_dig);
        if (err == XORBIT_OK) err = rng90_get_random_ex(rng90_out, true);
        if (err != XORBIT_OK) {
            rng90_sleep();
            xorbit_zeroize(trng_raw, sizeof(trng_raw));
            xorbit_zeroize(trng_dig, sizeof(trng_dig));
            xorbit_zeroize(rng90_out, sizeof(rng90_out));
            xorbit_zeroize(comb, sizeof(comb));
            fprintf(stderr, "ERR combined: %d\n", (int)err);
            return;
        }
        for (size_t i = 0U; i < XORBIT_SHA256_DIGEST_SIZE; i++) {
            comb[i] = (uint8_t)(trng_dig[i] ^ rng90_out[i]);
        }
        size_t n = total - sent;
        if (n > sizeof(comb)) n = sizeof(comb);
        write_raw_bytes(comb, n);
        sent += n;
    }
    rng90_sleep();
    xorbit_zeroize(trng_raw, sizeof(trng_raw));
    xorbit_zeroize(trng_dig, sizeof(trng_dig));
    xorbit_zeroize(rng90_out, sizeof(rng90_out));
    xorbit_zeroize(comb, sizeof(comb));
    fflush(stdout);
}

int main(void) {
    capture_boot_wipe_diagnostics();
    stdio_init_all();
    security_init_bench();
    display_init();
    input_init();
    rng90_i2c_init();

    char line[128];
    for (;;) {
        size_t pos = 0U;
        for (;;) {
            int ch = getchar_timeout_us(100000);
            if (ch == PICO_ERROR_TIMEOUT) {
                continue;
            }
            if (ch == '\r' || ch == '\n') {
                line[pos] = '\0';
                break;
            }
            if (pos + 1U < sizeof(line)) {
                line[pos++] = (char)ch;
            }
        }

        if (pos == 0U) {
            continue;
        }

        if (strcmp(line, "selftest") == 0) {
            cmd_selftest();
        } else if (strcmp(line, "lockdown") == 0) {
            cmd_lockdown();
        } else if (strncmp(line, "glitch-bench ", 13U) == 0) {
            unsigned long lvl = 0UL;
            unsigned long dur = 5000UL;
            if (sscanf(line + 13U, "%lu %lu", &lvl, &dur) >= 1) {
                cmd_glitch_bench((uint32_t)lvl, (uint32_t)dur);
            }
        } else if (strncmp(line, "fault-test ", 11U) == 0) {
            char kind[24] = {0};
            char opt[16]  = {0};
            int parsed = sscanf(line + 11U, "%23s %15s", kind, opt);
            if (parsed >= 1) {
                cmd_fault_test(kind, (parsed >= 2) && (strcmp(opt, "reboot") == 0));
            }
        } else if (strncmp(line, "trng-raw ", 9U) == 0) {
            size_t n = (size_t)strtoul(line + 9U, NULL, 10);
            cmd_trng_raw(n);
        } else if (strncmp(line, "trng-restart ", 13U) == 0) {
            unsigned long n_bursts = 0UL, b_per = 0UL;
            if (sscanf(line + 13U, "%lu %lu", &n_bursts, &b_per) == 2) {
                cmd_trng_restart((size_t)n_bursts, (size_t)b_per);
            }
        } else if (strncmp(line, "rng90-raw ", 10U) == 0) {
            unsigned long n = 0UL;
            char mode_str[16] = "sleep";
            if (sscanf(line + 10U, "%lu %15s", &n, mode_str) >= 1) {
                cmd_rng90_raw((size_t)n, strcmp(mode_str, "awake") == 0);
            }
        } else if (strncmp(line, "combined ", 9U) == 0) {
            size_t n = (size_t)strtoul(line + 9U, NULL, 10);
            cmd_combined(n);
        } else if (strcmp(line, "rng90-test") == 0) {
            cmd_rng90_test();
        } else {
            printf("Commands: selftest | lockdown | glitch-bench <0..3> [ms] | fault-test <mode> [reboot] | trng-raw <B> | trng-restart <N> <B> | rng90-raw <B> [sleep|awake] | combined <B> | rng90-test\n");
        }
    }
}
