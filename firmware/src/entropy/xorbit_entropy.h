/*
 * xorbit-pi Auditable Entropy Core Public API
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * Self-contained, zero-SDK, zero-UI cryptographic and entropy core.
 * Four strictly separated derivation entry points with zero silent fallback.
 */
#ifndef XORBIT_ENTROPY_H
#define XORBIT_ENTROPY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* =========================================================================
 * Constants & Limits
 * ========================================================================= */

#define XORBIT_SHA256_DIGEST_SIZE   32U
#define XORBIT_SHA256_BLOCK_SIZE    64U
#define XORBIT_MIN_DICE_ROLLS       100U
#define XORBIT_TRNG_BLOCKS          4U
#define XORBIT_TRNG_BLOCK_BYTES     24U  /* 192 bits per RP2350 EHR_DATA[0..5] */
#define XORBIT_TRNG_RAW_BYTES       (XORBIT_TRNG_BLOCKS * XORBIT_TRNG_BLOCK_BYTES) /* 96 bytes */
#define XORBIT_RNG90_OUT_BYTES      32U
#define XORBIT_BIP39_WORD_COUNT     24U
#define XORBIT_BIP39_WORDLIST_SIZE  2048U

/* Non-trivial 32-bit token required by xorbit_derive_rng_only() to ensure the
 * caller explicitly passed through the non-production risk consent screen. */
#define XORBIT_RNG_ONLY_CONSENT_TOKEN  0xA5C35A3CU

/* =========================================================================
 * Error / Status Codes (Fail-Closed)
 * ========================================================================= */

typedef enum {
    XORBIT_OK                    = 0,
    XORBIT_ERR_INVALID_ARG       = -1,
    XORBIT_ERR_DICE_CHAR         = -2,
    XORBIT_ERR_DICE_TOO_FEW      = -3,
    XORBIT_ERR_SHA256_MISMATCH   = -4,
    XORBIT_ERR_TRNG_TIMEOUT      = -5,
    XORBIT_ERR_TRNG_VN           = -6,
    XORBIT_ERR_TRNG_CRNGT        = -7,
    XORBIT_ERR_TRNG_AUTOCORR     = -8,
    XORBIT_ERR_TRNG_FAULT        = -9,
    XORBIT_ERR_RNG90_NACK        = -10,
    XORBIT_ERR_RNG90_WAKE        = -11,
    XORBIT_ERR_RNG90_TIMEOUT     = -12,
    XORBIT_ERR_RNG90_LEN         = -13,
    XORBIT_ERR_RNG90_CRC         = -14,
    XORBIT_ERR_RNG90_SELFTEST    = -15,
    XORBIT_ERR_RNG90_HEALTH      = -16,
    XORBIT_ERR_RNG90_EXEC        = -17,
    XORBIT_ERR_CONSENT_REQUIRED  = -18,
    XORBIT_ERR_SOURCE_FAILED     = -19,
    XORBIT_ERR_CANCELLED         = -20,
    XORBIT_ERR_SHA256_TIMEOUT    = -21
} xorbit_err_t;

/* Explicit generation modes (never interchangeable, zero silent fallback). */
typedef enum {
    XORBIT_MODE_NONE      = 0,
    XORBIT_MODE_2SRC      = 1, /* 100+ Dice XOR RP2350 TRNG (Standard 2-board default) */
    XORBIT_MODE_3SRC      = 2, /* 100+ Dice XOR RP2350 TRNG XOR RNG90 (Optional 3-board) */
    XORBIT_MODE_DICE_ONLY = 3, /* 100+ Dice -> SHA-256 (Deterministic / verifiable) */
    XORBIT_MODE_RNG_ONLY  = 4  /* RP2350 TRNG only (Non-production / testing only) */
} xorbit_mode_t;

/* =========================================================================
 * Memory Zeroization (src/entropy/zeroize.c)
 * ========================================================================= */

void xorbit_zeroize(void *ptr, size_t len);
bool xorbit_ct_equal(const uint8_t *a, const uint8_t *b, size_t len);
/* Returns true if buf is NULL, len < 2, or every byte in buf[0..len-1] is
 * identical (catches all-0x00, all-0xFF, and stuck constant-byte hardware reads). */
bool xorbit_buf_is_constant(const uint8_t *buf, size_t len);

/* =========================================================================
 * Software SHA-256 (src/entropy/sha256_sw.c)
 * ========================================================================= */

typedef struct {
    uint32_t state[8];
    uint64_t total_bits;
    uint8_t  buf[XORBIT_SHA256_BLOCK_SIZE];
    size_t   buf_len;
} xorbit_sha256_ctx_t;

void xorbit_sha256_sw_init(xorbit_sha256_ctx_t *ctx);
void xorbit_sha256_sw_update(xorbit_sha256_ctx_t *ctx, const uint8_t *data, size_t len);
void xorbit_sha256_sw_final(xorbit_sha256_ctx_t *ctx, uint8_t out[XORBIT_SHA256_DIGEST_SIZE]);
void xorbit_sha256_sw_oneshot(const uint8_t *data, size_t len, uint8_t out[XORBIT_SHA256_DIGEST_SIZE]);

/* =========================================================================
 * Dual HW+SW Verified SHA-256 (src/entropy/sha256_verify.c)
 * ========================================================================= */

/* Optional hardware SHA-256 backend hook (registered on RP2350 target). */
typedef xorbit_err_t (*xorbit_sha256_hw_fn_t)(const uint8_t *data, size_t len,
                                              uint8_t out[XORBIT_SHA256_DIGEST_SIZE]);

void xorbit_sha256_set_hw_backend(xorbit_sha256_hw_fn_t fn);

/* Computes SHA-256 with SW (and HW when backend is registered), compares both
 * digests in constant time, and returns XORBIT_ERR_SHA256_MISMATCH on error. */
xorbit_err_t xorbit_sha256_verified(const uint8_t *data, size_t len,
                                    uint8_t out[XORBIT_SHA256_DIGEST_SIZE]);

/* Dual-checks an already-computed SW digest against a freshly computed HW
 * digest over (data, len) when HW backend is active; verifies SW match too. */
xorbit_err_t xorbit_sha256_verify_digest(const uint8_t *data, size_t len,
                                         const uint8_t expected_sw[XORBIT_SHA256_DIGEST_SIZE]);

/* =========================================================================
 * Dice Entropy Validation & Dual-Verified SHA-256 (src/entropy/dice.c)
 * ========================================================================= */

/* Advisory statistical quality result for user-entered dice rolls.
 * Strictly advisory for UX warnings: xorbit_dice_hash_buffer() remains
 * deterministic for all valid >=100 '1'..'6' inputs so on-device math
 * verification with known test vectors continues to work. */
typedef enum {
    XORBIT_DICE_QUALITY_OK        = 0,
    XORBIT_DICE_QUALITY_INVALID   = 1, /* NULL, < XORBIT_MIN_DICE_ROLLS, or non-'1'..'6' */
    XORBIT_DICE_QUALITY_SKEWED    = 2, /* Missing face or face-frequency chi^2 > 26 */
    XORBIT_DICE_QUALITY_PATTERNED = 3  /* Missing step delta or adjacent-step chi^2 > 26 */
} xorbit_dice_quality_t;

/* Validates >= 100 raw ASCII '1'..'6' rolls and computes Dual HW+SW SHA-256. */
xorbit_err_t xorbit_dice_hash_buffer(const uint8_t *ascii_rolls, size_t len,
                                     uint8_t digest_out[XORBIT_SHA256_DIGEST_SIZE]);

/* Advisory check for obviously skewed or patterned dice rolls (integer-only
 * chi^2 > 26 on face counts and adjacent modular step deltas, p < 0.0001 each). */
xorbit_dice_quality_t xorbit_dice_check_quality(const uint8_t *ascii_rolls, size_t len);

/* =========================================================================
 * RP2350 TRNG Conditioning (src/entropy/trng_mix.c)
 * ========================================================================= */

/* Conditions 96 bytes (4 x 192-bit EHR_DATA blocks) with domain-tagged SHA-256:
 *   SHA-256("xorbit-pi rp2350-trng v1" || ehr_bytes[0..95]) */
xorbit_err_t xorbit_trng_condition(const uint8_t ehr_bytes[XORBIT_TRNG_RAW_BYTES],
                                   size_t ehr_len,
                                   uint8_t digest_out[XORBIT_SHA256_DIGEST_SIZE]);

/* =========================================================================
 * BIP39 24-Word English Encoding (src/entropy/bip39.c)
 * ========================================================================= */

xorbit_err_t xorbit_bip39_encode_indices(const uint8_t entropy[XORBIT_SHA256_DIGEST_SIZE],
                                         uint16_t word_indices[XORBIT_BIP39_WORD_COUNT]);

const char *xorbit_bip39_word(uint16_t index);

/* =========================================================================
 * Entropy Source Provider Callbacks & Strict Mode Entry Points (combine.c)
 * ========================================================================= */

typedef xorbit_err_t (*xorbit_trng_read_fn_t)(uint8_t ehr_out[XORBIT_TRNG_RAW_BYTES]);
typedef xorbit_err_t (*xorbit_rng90_read_fn_t)(uint8_t rnd_out[XORBIT_RNG90_OUT_BYTES]);

/* Optional step progress callback for UX pipeline screen. */
typedef enum {
    XORBIT_STEP_RUNNING = 1,
    XORBIT_STEP_OK      = 2,
    XORBIT_STEP_FAIL    = 3
} xorbit_step_status_t;

/* Named pipeline step indices shared by combine.c and ux.c. */
typedef enum {
    XORBIT_2SRC_STEP_DICE      = 0,
    XORBIT_2SRC_STEP_TRNG      = 1,
    XORBIT_2SRC_STEP_CONDITION = 2,
    XORBIT_2SRC_STEP_MIX_BIP39 = 3,
    XORBIT_2SRC_STEP_COUNT     = 4
} xorbit_step_2src_t;

typedef enum {
    XORBIT_3SRC_STEP_DICE      = 0,
    XORBIT_3SRC_STEP_TRNG      = 1,
    XORBIT_3SRC_STEP_RNG90     = 2,
    XORBIT_3SRC_STEP_CONDITION = 3,
    XORBIT_3SRC_STEP_MIX_BIP39 = 4,
    XORBIT_3SRC_STEP_COUNT     = 5
} xorbit_step_3src_t;

typedef enum {
    XORBIT_DICE_STEP_HASH  = 0,
    XORBIT_DICE_STEP_BIP39 = 1,
    XORBIT_DICE_STEP_COUNT = 2
} xorbit_step_dice_t;

typedef enum {
    XORBIT_RNG_STEP_TRNG      = 0,
    XORBIT_RNG_STEP_CONDITION = 1,
    XORBIT_RNG_STEP_BIP39     = 2,
    XORBIT_RNG_STEP_COUNT     = 3
} xorbit_step_rng_t;

typedef void (*xorbit_progress_cb_t)(uint8_t step_index, xorbit_step_status_t status, void *user_ctx);

/* 1. 2-Source XOR Mode: dice_digest XOR rp2350_digest */
xorbit_err_t xorbit_derive_2src(const uint8_t *dice_ascii, size_t dice_len,
                                xorbit_trng_read_fn_t trng_fn,
                                uint16_t word_indices_out[XORBIT_BIP39_WORD_COUNT],
                                xorbit_progress_cb_t progress_cb, void *user_ctx);

/* 2. 3-Source XOR Mode: dice_digest XOR rp2350_digest XOR rng90_output
 *    Strictly requires a healthy RNG90; never falls back to 2-Source. */
xorbit_err_t xorbit_derive_3src(const uint8_t *dice_ascii, size_t dice_len,
                                xorbit_trng_read_fn_t trng_fn,
                                xorbit_rng90_read_fn_t rng90_fn,
                                uint16_t word_indices_out[XORBIT_BIP39_WORD_COUNT],
                                xorbit_progress_cb_t progress_cb, void *user_ctx);

/* 3. Dice-Only Mode: deterministic dice_digest -> BIP39 */
xorbit_err_t xorbit_derive_dice_only(const uint8_t *dice_ascii, size_t dice_len,
                                     uint16_t word_indices_out[XORBIT_BIP39_WORD_COUNT],
                                     xorbit_progress_cb_t progress_cb, void *user_ctx);

/* 4. RNG-Only Mode (Non-production): rp2350_digest -> BIP39
 *    Requires consent_token == XORBIT_RNG_ONLY_CONSENT_TOKEN. */
xorbit_err_t xorbit_derive_rng_only(uint32_t consent_token,
                                    xorbit_trng_read_fn_t trng_fn,
                                    uint16_t word_indices_out[XORBIT_BIP39_WORD_COUNT],
                                    xorbit_progress_cb_t progress_cb, void *user_ctx);

#ifdef __cplusplus
}
#endif

#endif /* XORBIT_ENTROPY_H */
