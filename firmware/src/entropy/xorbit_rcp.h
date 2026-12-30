/*
 * xorbit-pi RP2350 Redundancy Coprocessor (RCP / CP7) Hardening Wrapper
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * Provides thin inline primitives that expand to Arm Cortex-M33 CP7 hardware
 * fault-injection countermeasures (hardware/rcp.h) on RP2350 builds, and
 * equivalent invariant-checking C helpers on host builds so src/entropy/ and
 * src/drivers/rng90_proto.c remain 100% host-testable with zero Pico SDK
 * dependencies.
 *
 * IMPORTANT:
 *   - RP2350 provides a single 8-bit RCP sequence counter per core.
 *     Only top-level orchestration (main_release.c and combine.c) may call
 *     xorbit_rcp_count_set() / xorbit_rcp_count_check(). Lower-level helpers
 *     (zeroize.c, sha256_verify.c, dice.c, rp2350_trng.c, rng90_proto.c,
 *     rng90_i2c.c) must use boolean/integer/canary checks only so they never
 *     clobber an active derivation sequence counter.
 *   - Always capture values through xorbit_rcp_opaque_u32() BEFORE a branch
 *     when asserting the value on the fall-through path, preventing the
 *     compiler from constant-propagating the expected value into CP7.
 */
#ifndef XORBIT_RCP_H
#define XORBIT_RCP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#if defined(PICO_RP2350) && !defined(__riscv)
#include "hardware/rcp.h"
#define XORBIT_HAS_RCP 1
#else
#include <stdlib.h>
#define XORBIT_HAS_RCP 0
#endif

/* The entropy library is compiled separately from the firmware executables, so
 * a lost PICO_RP2350 definition would silently select the host helpers. */
#if defined(PICO_ON_DEVICE) && PICO_ON_DEVICE && !XORBIT_HAS_RCP
#error "Device builds of the entropy core require RP2350 Arm (PICO_RP2350=1)"
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* High-Hamming-distance (16-bit separation) hardened boolean type matching
 * RP2350 RCP_MASK_TRUE (0xA500A500) and RCP_MASK_FALSE (0x00C300C3). */
typedef uint32_t xorbit_rbool_t;

#if XORBIT_HAS_RCP
#define XORBIT_RBOOL_TRUE   RCP_MASK_TRUE
#define XORBIT_RBOOL_FALSE  RCP_MASK_FALSE
#else
#define XORBIT_RBOOL_TRUE   0xa500a500u
#define XORBIT_RBOOL_FALSE  0x00c300c3u
#endif

/* Non-overlapping RCP sequence counter bases & expected exit counts shared
 * between combine.c and main_release.c. */
#define XORBIT_RCP_CNT_MAIN_BASE  0x10U
#define XORBIT_RCP_CNT_2SRC_BASE  0x20U
#define XORBIT_RCP_CNT_2SRC_DONE  0x25U
#define XORBIT_RCP_CNT_3SRC_BASE  0x30U
#define XORBIT_RCP_CNT_3SRC_DONE  0x36U
#define XORBIT_RCP_CNT_DICE_BASE  0x40U
#define XORBIT_RCP_CNT_DICE_DONE  0x43U
#define XORBIT_RCP_CNT_RNG_BASE   0x50U
#define XORBIT_RCP_CNT_RNG_DONE   0x54U

/* Compiler optimization barrier: returns `v` in a register whose value the
 * optimizer cannot fold to a constant after a preceding branch check. */
static inline uint32_t xorbit_rcp_opaque_u32(uint32_t v) {
#if defined(__GNUC__) || defined(__clang__)
    __asm__ __volatile__("" : "+r"(v) : : "memory");
#endif
    return v;
}

static inline xorbit_rbool_t xorbit_rbool_from_bool(bool cond) {
    volatile xorbit_rbool_t rb = cond ? XORBIT_RBOOL_TRUE : XORBIT_RBOOL_FALSE;
    return rb;
}

#if XORBIT_HAS_RCP

static inline void xorbit_rcp_bvalid(xorbit_rbool_t b) {
    rcp_bvalid(b);
}

static inline void xorbit_rcp_btrue(xorbit_rbool_t b) {
    rcp_btrue(b);
}

static inline void xorbit_rcp_bfalse(xorbit_rbool_t b) {
    rcp_bfalse(b);
}

static inline void xorbit_rcp_b2and(xorbit_rbool_t b0, xorbit_rbool_t b1) {
    rcp_b2and(b0, b1);
}

static inline void xorbit_rcp_iequal_fn(uint32_t a, uint32_t b) {
    rcp_iequal(a, b);
}

/* When `b` is a compile-time constant, materialize it via an asm immediate/
 * literal load so GCC cannot alias `b` to the register already holding `a`
 * after a preceding `if (a != b)` branch (which would otherwise compare `a`
 * against itself if the branch were glitched). For runtime `b`, callers must
 * capture `b` through xorbit_rcp_opaque_u32() before the branch. */
#define xorbit_rcp_iequal(a, b) do { \
    uint32_t __rcp_a = (uint32_t)(a); \
    if (__builtin_constant_p(b)) { \
        uint32_t __rcp_b; \
        __asm__ __volatile__("ldr %0, =%c1\n" : "=r"(__rcp_b) : "i"((uint32_t)(b))); \
        xorbit_rcp_iequal_fn(__rcp_a, __rcp_b); \
    } else { \
        xorbit_rcp_iequal_fn(__rcp_a, (uint32_t)(b)); \
    } \
} while (0)

static inline void xorbit_rcp_panic(void) {
    rcp_panic();
}

#define xorbit_rcp_count_set(cnt)         do { rcp_count_set(cnt) } while (0)
#define xorbit_rcp_count_check(cnt)       do { rcp_count_check(cnt) } while (0)
#define xorbit_rcp_canary_get(tag)        rcp_canary_get(tag)
#define xorbit_rcp_canary_check(tag, val) do { rcp_canary_check((tag), (val)); } while (0)

#else /* Host build: enforce exact same invariants so unit tests verify RCP logic */

extern uint8_t xorbit_host_rcp_count;

static inline void xorbit_rcp_bvalid(xorbit_rbool_t b) {
    if (b != XORBIT_RBOOL_TRUE && b != XORBIT_RBOOL_FALSE) {
        abort();
    }
}

static inline void xorbit_rcp_btrue(xorbit_rbool_t b) {
    if (b != XORBIT_RBOOL_TRUE) {
        abort();
    }
}

static inline void xorbit_rcp_bfalse(xorbit_rbool_t b) {
    if (b != XORBIT_RBOOL_FALSE) {
        abort();
    }
}

static inline void xorbit_rcp_b2and(xorbit_rbool_t b0, xorbit_rbool_t b1) {
    if (b0 != XORBIT_RBOOL_TRUE || b1 != XORBIT_RBOOL_TRUE) {
        abort();
    }
}

static inline void xorbit_rcp_iequal(uint32_t a, uint32_t b) {
    if (a != b) {
        abort();
    }
}

static inline void xorbit_rcp_panic(void) {
    abort();
}

static inline void xorbit_host_rcp_count_set_fn(uint8_t cnt) {
    xorbit_host_rcp_count = cnt;
}

static inline void xorbit_host_rcp_count_check_fn(uint8_t cnt) {
    if (xorbit_host_rcp_count != cnt) {
        abort();
    }
    xorbit_host_rcp_count = (uint8_t)(xorbit_host_rcp_count + 1U);
}

static inline uint32_t xorbit_host_rcp_canary_get_fn(uint8_t tag) {
    return 0x5A3C0000u ^ (uint32_t)tag;
}

static inline void xorbit_host_rcp_canary_check_fn(uint8_t tag, uint32_t val) {
    if (val != (0x5A3C0000u ^ (uint32_t)tag)) {
        abort();
    }
}

#define xorbit_rcp_count_set(cnt)         xorbit_host_rcp_count_set_fn((uint8_t)(cnt))
#define xorbit_rcp_count_check(cnt)       xorbit_host_rcp_count_check_fn((uint8_t)(cnt))
#define xorbit_rcp_canary_get(tag)        xorbit_host_rcp_canary_get_fn((uint8_t)(tag))
#define xorbit_rcp_canary_check(tag, val) xorbit_host_rcp_canary_check_fn((uint8_t)(tag), (uint32_t)(val))

#endif /* XORBIT_HAS_RCP */

/* Constant-time buffer equality returning a hardened RCP boolean and
 * verifying both zero difference and full loop completion via RCP. */
xorbit_rbool_t xorbit_ct_equal_rbool(const uint8_t *a, const uint8_t *b, size_t len);

/* Constant-time check that buf[0..len-1] is non-constant (at least two bytes
 * differ; catches all-0x00, all-0xFF, and stuck constant-byte outputs),
 * returning a hardened RCP boolean with loop completion verified via RCP. */
xorbit_rbool_t xorbit_buf_non_constant_rbool(const uint8_t *buf, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* XORBIT_RCP_H */
