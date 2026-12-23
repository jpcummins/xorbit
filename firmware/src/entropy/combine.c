/*
 * xorbit-pi Strict, Separated Entropy Combiners
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * Four strictly separated entry points — zero silent fallback between modes:
 *
 *   Mode          | Formula (32-byte final_entropy -> 24 BIP-39 words)
 *   --------------|-------------------------------------------------------------
 *   2-Source XOR  | dice_digest ^ trng_digest
 *   3-Source XOR  | dice_digest ^ trng_digest ^ rng90_out
 *   Dice-Only     | dice_digest
 *   RNG-Only      | trng_digest              (requires explicit consent token)
 *
 * Where:
 *   dice_digest   = DualSHA256(ascii_rolls[0..N-1])              (N >= 100, '1'..'6')
 *   trng_digest   = DualSHA256("xorbit-pi rp2350-trng v1" || ehr[0..95])  (4 x 192b)
 *   rng90_out     = RNG90 Random(20 x 0x00)                      (32 bytes, CRC-16)
 *   BIP39         = 256-bit final_entropy || DualSHA256(final_entropy)[0] -> 24 x 11b
 *
 * All critical gates and derivation step sequences are hardened with the
 * RP2350 Redundancy Coprocessor (xorbit_rcp.h) on target builds, and all
 * intermediate secrets are unconditionally zeroized before returning.
 */
#include "xorbit_entropy.h"
#include "xorbit_rcp.h"
#include <string.h>

static void report_step(xorbit_progress_cb_t cb, uint8_t step,
                        xorbit_step_status_t status, void *user_ctx) {
    if (cb != NULL) {
        cb(step, status, user_ctx);
    }
}

/* Evaluates `expr`, captures the status opaquely for CP7 RCP verification,
 * fails closed via `goto cleanup` on any non-OK status, and asserts
 * `err_rcp == XORBIT_OK` on the fall-through path. */
#define XORBIT_CHECK_STEP(step_idx, expr) do { \
    err = (expr); \
    uint32_t _err_rcp = xorbit_rcp_opaque_u32((uint32_t)err); \
    if (err != XORBIT_OK) { \
        report_step(progress_cb, (uint8_t)(step_idx), XORBIT_STEP_FAIL, user_ctx); \
        goto cleanup; \
    } \
    xorbit_rcp_iequal(_err_rcp, (uint32_t)XORBIT_OK); \
} while (0)

/* -------------------------------------------------------------------------
 * 1. 2-Source XOR Mode (Standard 2-board default)
 *    final_entropy[i] = dice_digest[i] ^ trng_digest[i]
 * ------------------------------------------------------------------------- */
xorbit_err_t xorbit_derive_2src(const uint8_t *dice_ascii, size_t dice_len,
                                xorbit_trng_read_fn_t trng_fn,
                                uint16_t word_indices_out[XORBIT_BIP39_WORD_COUNT],
                                xorbit_progress_cb_t progress_cb, void *user_ctx) {
    if (word_indices_out == NULL) {
        return XORBIT_ERR_INVALID_ARG;
    }
    if (dice_ascii == NULL || trng_fn == NULL) {
        xorbit_zeroize(word_indices_out, XORBIT_BIP39_WORD_COUNT * sizeof(uint16_t));
        return XORBIT_ERR_INVALID_ARG;
    }

    uint8_t dice_digest[XORBIT_SHA256_DIGEST_SIZE]   = {0};
    uint8_t trng_raw[XORBIT_TRNG_RAW_BYTES]          = {0};
    uint8_t trng_digest[XORBIT_SHA256_DIGEST_SIZE]   = {0};
    uint8_t final_entropy[XORBIT_SHA256_DIGEST_SIZE] = {0};
    xorbit_err_t err = XORBIT_ERR_SOURCE_FAILED;

    uint32_t rcp_canary = xorbit_rcp_canary_get(0x20U);
    xorbit_rcp_count_set(XORBIT_RCP_CNT_2SRC_BASE);

    /* Step 0: Dice validation (>= 100 rolls, '1'..'6') + Dual HW+SW SHA-256 */
    report_step(progress_cb, XORBIT_2SRC_STEP_DICE, XORBIT_STEP_RUNNING, user_ctx);
    xorbit_rbool_t dice_len_ok = xorbit_rcp_opaque_u32(
        xorbit_rbool_from_bool(dice_len >= XORBIT_MIN_DICE_ROLLS));
    XORBIT_CHECK_STEP(XORBIT_2SRC_STEP_DICE,
                      xorbit_dice_hash_buffer(dice_ascii, dice_len, dice_digest));
    xorbit_rcp_btrue(dice_len_ok);
    xorbit_rcp_count_check(0x20U);
    report_step(progress_cb, XORBIT_2SRC_STEP_DICE, XORBIT_STEP_OK, user_ctx);

    /* Step 1: RP2350 TRNG (4 x 192-bit EHR blocks) */
    report_step(progress_cb, XORBIT_2SRC_STEP_TRNG, XORBIT_STEP_RUNNING, user_ctx);
    XORBIT_CHECK_STEP(XORBIT_2SRC_STEP_TRNG, trng_fn(trng_raw));
    xorbit_rcp_count_check(0x21U);
    report_step(progress_cb, XORBIT_2SRC_STEP_TRNG, XORBIT_STEP_OK, user_ctx);

    /* Step 2: TRNG sanity checks + domain-tagged Dual HW+SW SHA-256 */
    report_step(progress_cb, XORBIT_2SRC_STEP_CONDITION, XORBIT_STEP_RUNNING, user_ctx);
    err = xorbit_trng_condition(trng_raw, sizeof(trng_raw), trng_digest);
    xorbit_zeroize(trng_raw, sizeof(trng_raw));
    XORBIT_CHECK_STEP(XORBIT_2SRC_STEP_CONDITION, err);
    xorbit_rcp_count_check(0x22U);
    report_step(progress_cb, XORBIT_2SRC_STEP_CONDITION, XORBIT_STEP_OK, user_ctx);

    /* Step 3: 2-Way XOR + BIP-39 24-word encoding */
    report_step(progress_cb, XORBIT_2SRC_STEP_MIX_BIP39, XORBIT_STEP_RUNNING, user_ctx);
    xorbit_rcp_count_check(0x23U);
    volatile size_t xored = 0U;
    for (size_t i = 0U; i < XORBIT_SHA256_DIGEST_SIZE; i++) {
        final_entropy[i] = (uint8_t)(dice_digest[i] ^ trng_digest[i]);
        xored++;
    }
    xorbit_rcp_iequal(xorbit_rcp_opaque_u32((uint32_t)xored), XORBIT_SHA256_DIGEST_SIZE);
    xorbit_zeroize(dice_digest, sizeof(dice_digest));
    xorbit_zeroize(trng_digest, sizeof(trng_digest));

    err = xorbit_bip39_encode_indices(final_entropy, word_indices_out);
    xorbit_zeroize(final_entropy, sizeof(final_entropy));
    XORBIT_CHECK_STEP(XORBIT_2SRC_STEP_MIX_BIP39, err);
    xorbit_rcp_count_check(0x24U);
    xorbit_rcp_canary_check(0x20U, rcp_canary);
    report_step(progress_cb, XORBIT_2SRC_STEP_MIX_BIP39, XORBIT_STEP_OK, user_ctx);

cleanup:
    xorbit_zeroize(dice_digest, sizeof(dice_digest));
    xorbit_zeroize(trng_raw, sizeof(trng_raw));
    xorbit_zeroize(trng_digest, sizeof(trng_digest));
    xorbit_zeroize(final_entropy, sizeof(final_entropy));
    if (err != XORBIT_OK) {
        xorbit_zeroize(word_indices_out, XORBIT_BIP39_WORD_COUNT * sizeof(uint16_t));
    }
    return err;
}

/* -------------------------------------------------------------------------
 * 2. 3-Source XOR Mode (Optional RNG90 3-board upgrade)
 *    final_entropy[i] = dice_digest[i] ^ trng_digest[i] ^ rng90_out[i]
 *    Strictly fails closed if RNG90 is missing or unhealthy. Zero fallback.
 * ------------------------------------------------------------------------- */
xorbit_err_t xorbit_derive_3src(const uint8_t *dice_ascii, size_t dice_len,
                                xorbit_trng_read_fn_t trng_fn,
                                xorbit_rng90_read_fn_t rng90_fn,
                                uint16_t word_indices_out[XORBIT_BIP39_WORD_COUNT],
                                xorbit_progress_cb_t progress_cb, void *user_ctx) {
    if (word_indices_out == NULL) {
        return XORBIT_ERR_INVALID_ARG;
    }
    if (dice_ascii == NULL || trng_fn == NULL || rng90_fn == NULL) {
        xorbit_zeroize(word_indices_out, XORBIT_BIP39_WORD_COUNT * sizeof(uint16_t));
        return XORBIT_ERR_INVALID_ARG;
    }

    uint8_t dice_digest[XORBIT_SHA256_DIGEST_SIZE]   = {0};
    uint8_t trng_raw[XORBIT_TRNG_RAW_BYTES]          = {0};
    uint8_t trng_digest[XORBIT_SHA256_DIGEST_SIZE]   = {0};
    uint8_t rng90_out[XORBIT_RNG90_OUT_BYTES]        = {0};
    uint8_t final_entropy[XORBIT_SHA256_DIGEST_SIZE] = {0};
    xorbit_err_t err = XORBIT_ERR_SOURCE_FAILED;

    uint32_t rcp_canary = xorbit_rcp_canary_get(0x30U);
    xorbit_rcp_count_set(XORBIT_RCP_CNT_3SRC_BASE);

    /* Step 0: Dice validation (>= 100 rolls, '1'..'6') + Dual HW+SW SHA-256 */
    report_step(progress_cb, XORBIT_3SRC_STEP_DICE, XORBIT_STEP_RUNNING, user_ctx);
    xorbit_rbool_t dice_len_ok = xorbit_rcp_opaque_u32(
        xorbit_rbool_from_bool(dice_len >= XORBIT_MIN_DICE_ROLLS));
    XORBIT_CHECK_STEP(XORBIT_3SRC_STEP_DICE,
                      xorbit_dice_hash_buffer(dice_ascii, dice_len, dice_digest));
    xorbit_rcp_btrue(dice_len_ok);
    xorbit_rcp_count_check(0x30U);
    report_step(progress_cb, XORBIT_3SRC_STEP_DICE, XORBIT_STEP_OK, user_ctx);

    /* Step 1: RP2350 TRNG (4 x 192-bit EHR blocks) */
    report_step(progress_cb, XORBIT_3SRC_STEP_TRNG, XORBIT_STEP_RUNNING, user_ctx);
    XORBIT_CHECK_STEP(XORBIT_3SRC_STEP_TRNG, trng_fn(trng_raw));
    xorbit_rcp_count_check(0x31U);
    report_step(progress_cb, XORBIT_3SRC_STEP_TRNG, XORBIT_STEP_OK, user_ctx);

    /* Step 2: Microchip RNG90 Wake + Random + CRC + non-constant sanity check */
    report_step(progress_cb, XORBIT_3SRC_STEP_RNG90, XORBIT_STEP_RUNNING, user_ctx);
    XORBIT_CHECK_STEP(XORBIT_3SRC_STEP_RNG90, rng90_fn(rng90_out));
    xorbit_rbool_t rng90_ok     = xorbit_buf_non_constant_rbool(rng90_out, sizeof(rng90_out));
    xorbit_rbool_t rng90_ok_rcp = xorbit_rcp_opaque_u32(rng90_ok);
    if (rng90_ok != XORBIT_RBOOL_TRUE) {
        err = XORBIT_ERR_RNG90_HEALTH;
        report_step(progress_cb, XORBIT_3SRC_STEP_RNG90, XORBIT_STEP_FAIL, user_ctx);
        goto cleanup;
    }
    xorbit_rcp_btrue(rng90_ok_rcp);
    xorbit_rcp_count_check(0x32U);
    report_step(progress_cb, XORBIT_3SRC_STEP_RNG90, XORBIT_STEP_OK, user_ctx);

    /* Step 3: TRNG sanity checks + domain-tagged Dual HW+SW SHA-256 */
    report_step(progress_cb, XORBIT_3SRC_STEP_CONDITION, XORBIT_STEP_RUNNING, user_ctx);
    err = xorbit_trng_condition(trng_raw, sizeof(trng_raw), trng_digest);
    xorbit_zeroize(trng_raw, sizeof(trng_raw));
    XORBIT_CHECK_STEP(XORBIT_3SRC_STEP_CONDITION, err);
    xorbit_rcp_count_check(0x33U);
    report_step(progress_cb, XORBIT_3SRC_STEP_CONDITION, XORBIT_STEP_OK, user_ctx);

    /* Step 4: 3-Way XOR + BIP-39 24-word encoding */
    report_step(progress_cb, XORBIT_3SRC_STEP_MIX_BIP39, XORBIT_STEP_RUNNING, user_ctx);
    xorbit_rcp_count_check(0x34U);
    volatile size_t xored = 0U;
    for (size_t i = 0U; i < XORBIT_SHA256_DIGEST_SIZE; i++) {
        final_entropy[i] = (uint8_t)(dice_digest[i] ^ trng_digest[i] ^ rng90_out[i]);
        xored++;
    }
    xorbit_rcp_iequal(xorbit_rcp_opaque_u32((uint32_t)xored), XORBIT_SHA256_DIGEST_SIZE);
    xorbit_zeroize(dice_digest, sizeof(dice_digest));
    xorbit_zeroize(trng_digest, sizeof(trng_digest));
    xorbit_zeroize(rng90_out, sizeof(rng90_out));

    err = xorbit_bip39_encode_indices(final_entropy, word_indices_out);
    xorbit_zeroize(final_entropy, sizeof(final_entropy));
    XORBIT_CHECK_STEP(XORBIT_3SRC_STEP_MIX_BIP39, err);
    xorbit_rcp_count_check(0x35U);
    xorbit_rcp_canary_check(0x30U, rcp_canary);
    report_step(progress_cb, XORBIT_3SRC_STEP_MIX_BIP39, XORBIT_STEP_OK, user_ctx);

cleanup:
    xorbit_zeroize(dice_digest, sizeof(dice_digest));
    xorbit_zeroize(trng_raw, sizeof(trng_raw));
    xorbit_zeroize(trng_digest, sizeof(trng_digest));
    xorbit_zeroize(rng90_out, sizeof(rng90_out));
    xorbit_zeroize(final_entropy, sizeof(final_entropy));
    if (err != XORBIT_OK) {
        xorbit_zeroize(word_indices_out, XORBIT_BIP39_WORD_COUNT * sizeof(uint16_t));
    }
    return err;
}

/* -------------------------------------------------------------------------
 * 3. Dice-Only Mode (Deterministic / independently verifiable)
 *    final_entropy[i] = dice_digest[i]
 * ------------------------------------------------------------------------- */
xorbit_err_t xorbit_derive_dice_only(const uint8_t *dice_ascii, size_t dice_len,
                                     uint16_t word_indices_out[XORBIT_BIP39_WORD_COUNT],
                                     xorbit_progress_cb_t progress_cb, void *user_ctx) {
    if (word_indices_out == NULL) {
        return XORBIT_ERR_INVALID_ARG;
    }
    if (dice_ascii == NULL) {
        xorbit_zeroize(word_indices_out, XORBIT_BIP39_WORD_COUNT * sizeof(uint16_t));
        return XORBIT_ERR_INVALID_ARG;
    }

    uint8_t dice_digest[XORBIT_SHA256_DIGEST_SIZE] = {0};
    xorbit_err_t err = XORBIT_ERR_SOURCE_FAILED;

    uint32_t rcp_canary = xorbit_rcp_canary_get(0x40U);
    xorbit_rcp_count_set(XORBIT_RCP_CNT_DICE_BASE);

    /* Step 0: Dice validation (>= 100 rolls, '1'..'6') + Dual HW+SW SHA-256 */
    report_step(progress_cb, XORBIT_DICE_STEP_HASH, XORBIT_STEP_RUNNING, user_ctx);
    xorbit_rbool_t dice_len_ok = xorbit_rcp_opaque_u32(
        xorbit_rbool_from_bool(dice_len >= XORBIT_MIN_DICE_ROLLS));
    XORBIT_CHECK_STEP(XORBIT_DICE_STEP_HASH,
                      xorbit_dice_hash_buffer(dice_ascii, dice_len, dice_digest));
    xorbit_rcp_btrue(dice_len_ok);
    xorbit_rcp_count_check(0x40U);
    report_step(progress_cb, XORBIT_DICE_STEP_HASH, XORBIT_STEP_OK, user_ctx);

    /* Step 1: BIP-39 24-word encoding */
    report_step(progress_cb, XORBIT_DICE_STEP_BIP39, XORBIT_STEP_RUNNING, user_ctx);
    xorbit_rcp_count_check(0x41U);
    err = xorbit_bip39_encode_indices(dice_digest, word_indices_out);
    xorbit_zeroize(dice_digest, sizeof(dice_digest));
    XORBIT_CHECK_STEP(XORBIT_DICE_STEP_BIP39, err);
    xorbit_rcp_count_check(0x42U);
    xorbit_rcp_canary_check(0x40U, rcp_canary);
    report_step(progress_cb, XORBIT_DICE_STEP_BIP39, XORBIT_STEP_OK, user_ctx);

cleanup:
    xorbit_zeroize(dice_digest, sizeof(dice_digest));
    if (err != XORBIT_OK) {
        xorbit_zeroize(word_indices_out, XORBIT_BIP39_WORD_COUNT * sizeof(uint16_t));
    }
    return err;
}

/* -------------------------------------------------------------------------
 * 4. RNG-Only Mode (Non-production / testing only)
 *    final_entropy[i] = trng_digest[i]
 *    Requires explicit consent_token == XORBIT_RNG_ONLY_CONSENT_TOKEN.
 * ------------------------------------------------------------------------- */
xorbit_err_t xorbit_derive_rng_only(uint32_t consent_token,
                                    xorbit_trng_read_fn_t trng_fn,
                                    uint16_t word_indices_out[XORBIT_BIP39_WORD_COUNT],
                                    xorbit_progress_cb_t progress_cb, void *user_ctx) {
    if (word_indices_out == NULL) {
        return XORBIT_ERR_INVALID_ARG;
    }
    if (trng_fn == NULL) {
        xorbit_zeroize(word_indices_out, XORBIT_BIP39_WORD_COUNT * sizeof(uint16_t));
        return XORBIT_ERR_INVALID_ARG;
    }
    uint32_t consent_rcp = xorbit_rcp_opaque_u32(consent_token);
    if (consent_token != XORBIT_RNG_ONLY_CONSENT_TOKEN) {
        xorbit_zeroize(word_indices_out, XORBIT_BIP39_WORD_COUNT * sizeof(uint16_t));
        return XORBIT_ERR_CONSENT_REQUIRED;
    }
    xorbit_rcp_iequal(consent_rcp, XORBIT_RNG_ONLY_CONSENT_TOKEN);

    uint8_t trng_raw[XORBIT_TRNG_RAW_BYTES]        = {0};
    uint8_t trng_digest[XORBIT_SHA256_DIGEST_SIZE] = {0};
    xorbit_err_t err = XORBIT_ERR_SOURCE_FAILED;

    uint32_t rcp_canary = xorbit_rcp_canary_get(0x50U);
    xorbit_rcp_count_set(XORBIT_RCP_CNT_RNG_BASE);

    /* Step 0: RP2350 TRNG (4 x 192-bit EHR blocks) */
    report_step(progress_cb, XORBIT_RNG_STEP_TRNG, XORBIT_STEP_RUNNING, user_ctx);
    XORBIT_CHECK_STEP(XORBIT_RNG_STEP_TRNG, trng_fn(trng_raw));
    xorbit_rcp_iequal(consent_rcp, XORBIT_RNG_ONLY_CONSENT_TOKEN);
    xorbit_rcp_count_check(0x50U);
    report_step(progress_cb, XORBIT_RNG_STEP_TRNG, XORBIT_STEP_OK, user_ctx);

    /* Step 1: TRNG sanity checks + domain-tagged Dual HW+SW SHA-256 */
    report_step(progress_cb, XORBIT_RNG_STEP_CONDITION, XORBIT_STEP_RUNNING, user_ctx);
    err = xorbit_trng_condition(trng_raw, sizeof(trng_raw), trng_digest);
    xorbit_zeroize(trng_raw, sizeof(trng_raw));
    XORBIT_CHECK_STEP(XORBIT_RNG_STEP_CONDITION, err);
    xorbit_rcp_count_check(0x51U);
    report_step(progress_cb, XORBIT_RNG_STEP_CONDITION, XORBIT_STEP_OK, user_ctx);

    /* Step 2: BIP-39 24-word encoding */
    report_step(progress_cb, XORBIT_RNG_STEP_BIP39, XORBIT_STEP_RUNNING, user_ctx);
    xorbit_rcp_iequal(consent_rcp, XORBIT_RNG_ONLY_CONSENT_TOKEN);
    xorbit_rcp_count_check(0x52U);
    err = xorbit_bip39_encode_indices(trng_digest, word_indices_out);
    xorbit_zeroize(trng_digest, sizeof(trng_digest));
    XORBIT_CHECK_STEP(XORBIT_RNG_STEP_BIP39, err);
    xorbit_rcp_count_check(0x53U);
    xorbit_rcp_canary_check(0x50U, rcp_canary);
    report_step(progress_cb, XORBIT_RNG_STEP_BIP39, XORBIT_STEP_OK, user_ctx);

cleanup:
    xorbit_zeroize(trng_raw, sizeof(trng_raw));
    xorbit_zeroize(trng_digest, sizeof(trng_digest));
    if (err != XORBIT_OK) {
        xorbit_zeroize(word_indices_out, XORBIT_BIP39_WORD_COUNT * sizeof(uint16_t));
    }
    return err;
}
