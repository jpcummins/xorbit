/*
 * xorbit-pi Strict, Separated Entropy Combiners
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * Four strictly separated entry points — zero silent fallback between modes:
 *   - xorbit_derive_2src():      dice_digest XOR rp2350_digest
 *   - xorbit_derive_3src():      dice_digest XOR rp2350_digest XOR rng90_output
 *   - xorbit_derive_dice_only(): dice_digest
 *   - xorbit_derive_rng_only():  rp2350_digest (requires explicit consent token)
 *
 * All intermediate secrets are unconditionally zeroized before returning.
 */
#include "xorbit_entropy.h"
#include <string.h>

static void report_step(xorbit_progress_cb_t cb, uint8_t step,
                        xorbit_step_status_t status, void *user_ctx) {
    if (cb != NULL) {
        cb(step, status, user_ctx);
    }
}

/* -------------------------------------------------------------------------
 * 1. 2-Source XOR Mode (Standard 2-board default)
 *    Steps: [0] Dice SHA-256, [1] RP2350 TRNG, [2] Dual SHA-256 Check,
 *           [3] 2-Way XOR + BIP39
 * ------------------------------------------------------------------------- */
xorbit_err_t xorbit_derive_2src(const uint8_t *dice_ascii, size_t dice_len,
                                xorbit_trng_read_fn_t trng_fn,
                                uint16_t word_indices_out[XORBIT_BIP39_WORD_COUNT],
                                xorbit_progress_cb_t progress_cb, void *user_ctx) {
    if (dice_ascii == NULL || trng_fn == NULL || word_indices_out == NULL) {
        return XORBIT_ERR_INVALID_ARG;
    }

    uint8_t dice_digest[XORBIT_SHA256_DIGEST_SIZE];
    uint8_t trng_raw[XORBIT_TRNG_RAW_BYTES];
    uint8_t trng_digest[XORBIT_SHA256_DIGEST_SIZE];
    uint8_t final_entropy[XORBIT_SHA256_DIGEST_SIZE];
    xorbit_err_t err = XORBIT_ERR_SOURCE_FAILED;

    /* Step 0: Dice validation + SHA-256 */
    report_step(progress_cb, 0U, XORBIT_STEP_RUNNING, user_ctx);
    err = xorbit_dice_hash_buffer(dice_ascii, dice_len, dice_digest);
    if (err != XORBIT_OK) {
        report_step(progress_cb, 0U, XORBIT_STEP_FAIL, user_ctx);
        goto cleanup;
    }
    report_step(progress_cb, 0U, XORBIT_STEP_OK, user_ctx);

    /* Step 1: RP2350 TRNG (4 x 192-bit EHR blocks) */
    report_step(progress_cb, 1U, XORBIT_STEP_RUNNING, user_ctx);
    err = trng_fn(trng_raw);
    if (err != XORBIT_OK) {
        report_step(progress_cb, 1U, XORBIT_STEP_FAIL, user_ctx);
        goto cleanup;
    }
    report_step(progress_cb, 1U, XORBIT_STEP_OK, user_ctx);

    /* Step 2: Dual SHA-256 conditioning & verification */
    report_step(progress_cb, 2U, XORBIT_STEP_RUNNING, user_ctx);
    err = xorbit_trng_condition(trng_raw, sizeof(trng_raw), trng_digest);
    xorbit_zeroize(trng_raw, sizeof(trng_raw));
    if (err != XORBIT_OK) {
        report_step(progress_cb, 2U, XORBIT_STEP_FAIL, user_ctx);
        goto cleanup;
    }
    report_step(progress_cb, 2U, XORBIT_STEP_OK, user_ctx);

    /* Step 3: 2-Way XOR + BIP39 24-word encoding */
    report_step(progress_cb, 3U, XORBIT_STEP_RUNNING, user_ctx);
    for (size_t i = 0U; i < XORBIT_SHA256_DIGEST_SIZE; i++) {
        final_entropy[i] = (uint8_t)(dice_digest[i] ^ trng_digest[i]);
    }
    xorbit_zeroize(dice_digest, sizeof(dice_digest));
    xorbit_zeroize(trng_digest, sizeof(trng_digest));

    err = xorbit_bip39_encode_indices(final_entropy, word_indices_out);
    xorbit_zeroize(final_entropy, sizeof(final_entropy));
    if (err != XORBIT_OK) {
        report_step(progress_cb, 3U, XORBIT_STEP_FAIL, user_ctx);
        goto cleanup;
    }
    report_step(progress_cb, 3U, XORBIT_STEP_OK, user_ctx);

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
 *    Strictly fails closed if RNG90 is missing or unhealthy. Zero fallback.
 *    Steps: [0] Dice SHA-256, [1] RP2350 TRNG, [2] RNG90 Wake + Random,
 *           [3] Dual SHA-256 Check, [4] 3-Way XOR + BIP39
 * ------------------------------------------------------------------------- */
xorbit_err_t xorbit_derive_3src(const uint8_t *dice_ascii, size_t dice_len,
                                xorbit_trng_read_fn_t trng_fn,
                                xorbit_rng90_read_fn_t rng90_fn,
                                uint16_t word_indices_out[XORBIT_BIP39_WORD_COUNT],
                                xorbit_progress_cb_t progress_cb, void *user_ctx) {
    if (dice_ascii == NULL || trng_fn == NULL || rng90_fn == NULL || word_indices_out == NULL) {
        return XORBIT_ERR_INVALID_ARG;
    }

    uint8_t dice_digest[XORBIT_SHA256_DIGEST_SIZE];
    uint8_t trng_raw[XORBIT_TRNG_RAW_BYTES];
    uint8_t trng_digest[XORBIT_SHA256_DIGEST_SIZE];
    uint8_t rng90_out[XORBIT_RNG90_OUT_BYTES];
    uint8_t final_entropy[XORBIT_SHA256_DIGEST_SIZE];
    xorbit_err_t err = XORBIT_ERR_SOURCE_FAILED;

    /* Step 0: Dice validation + SHA-256 */
    report_step(progress_cb, 0U, XORBIT_STEP_RUNNING, user_ctx);
    err = xorbit_dice_hash_buffer(dice_ascii, dice_len, dice_digest);
    if (err != XORBIT_OK) {
        report_step(progress_cb, 0U, XORBIT_STEP_FAIL, user_ctx);
        goto cleanup;
    }
    report_step(progress_cb, 0U, XORBIT_STEP_OK, user_ctx);

    /* Step 1: RP2350 TRNG (4 x 192-bit EHR blocks) */
    report_step(progress_cb, 1U, XORBIT_STEP_RUNNING, user_ctx);
    err = trng_fn(trng_raw);
    if (err != XORBIT_OK) {
        report_step(progress_cb, 1U, XORBIT_STEP_FAIL, user_ctx);
        goto cleanup;
    }
    report_step(progress_cb, 1U, XORBIT_STEP_OK, user_ctx);

    /* Step 2: Microchip RNG90 Wake + Random + CRC + Sleep */
    report_step(progress_cb, 2U, XORBIT_STEP_RUNNING, user_ctx);
    err = rng90_fn(rng90_out);
    if (err != XORBIT_OK) {
        report_step(progress_cb, 2U, XORBIT_STEP_FAIL, user_ctx);
        goto cleanup;
    }
    report_step(progress_cb, 2U, XORBIT_STEP_OK, user_ctx);

    /* Step 3: Dual SHA-256 conditioning & verification */
    report_step(progress_cb, 3U, XORBIT_STEP_RUNNING, user_ctx);
    err = xorbit_trng_condition(trng_raw, sizeof(trng_raw), trng_digest);
    xorbit_zeroize(trng_raw, sizeof(trng_raw));
    if (err != XORBIT_OK) {
        report_step(progress_cb, 3U, XORBIT_STEP_FAIL, user_ctx);
        goto cleanup;
    }
    report_step(progress_cb, 3U, XORBIT_STEP_OK, user_ctx);

    /* Step 4: 3-Way XOR + BIP39 24-word encoding */
    report_step(progress_cb, 4U, XORBIT_STEP_RUNNING, user_ctx);
    for (size_t i = 0U; i < XORBIT_SHA256_DIGEST_SIZE; i++) {
        final_entropy[i] = (uint8_t)(dice_digest[i] ^ trng_digest[i] ^ rng90_out[i]);
    }
    xorbit_zeroize(dice_digest, sizeof(dice_digest));
    xorbit_zeroize(trng_digest, sizeof(trng_digest));
    xorbit_zeroize(rng90_out, sizeof(rng90_out));

    err = xorbit_bip39_encode_indices(final_entropy, word_indices_out);
    xorbit_zeroize(final_entropy, sizeof(final_entropy));
    if (err != XORBIT_OK) {
        report_step(progress_cb, 4U, XORBIT_STEP_FAIL, user_ctx);
        goto cleanup;
    }
    report_step(progress_cb, 4U, XORBIT_STEP_OK, user_ctx);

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
 *    Steps: [0] Dice SHA-256, [1] Dual SHA-256 Check, [2] BIP39 24-Word Encode
 * ------------------------------------------------------------------------- */
xorbit_err_t xorbit_derive_dice_only(const uint8_t *dice_ascii, size_t dice_len,
                                     uint16_t word_indices_out[XORBIT_BIP39_WORD_COUNT],
                                     xorbit_progress_cb_t progress_cb, void *user_ctx) {
    if (dice_ascii == NULL || word_indices_out == NULL) {
        return XORBIT_ERR_INVALID_ARG;
    }

    uint8_t dice_digest[XORBIT_SHA256_DIGEST_SIZE];
    xorbit_err_t err = XORBIT_ERR_SOURCE_FAILED;

    /* Step 0: Dice validation + streaming SW SHA-256 */
    report_step(progress_cb, 0U, XORBIT_STEP_RUNNING, user_ctx);
    xorbit_dice_ctx_t dctx;
    xorbit_dice_init(&dctx);
    err = xorbit_dice_update(&dctx, dice_ascii, dice_len);
    if (err == XORBIT_OK) {
        err = xorbit_dice_final(&dctx, dice_digest);
    }
    xorbit_zeroize(&dctx, sizeof(dctx));
    if (err != XORBIT_OK) {
        report_step(progress_cb, 0U, XORBIT_STEP_FAIL, user_ctx);
        goto cleanup;
    }
    report_step(progress_cb, 0U, XORBIT_STEP_OK, user_ctx);

    /* Step 1: Dual HW+SW SHA-256 cross-check */
    report_step(progress_cb, 1U, XORBIT_STEP_RUNNING, user_ctx);
    err = xorbit_sha256_verify_digest(dice_ascii, dice_len, dice_digest);
    if (err != XORBIT_OK) {
        report_step(progress_cb, 1U, XORBIT_STEP_FAIL, user_ctx);
        goto cleanup;
    }
    report_step(progress_cb, 1U, XORBIT_STEP_OK, user_ctx);

    /* Step 2: BIP39 24-Word Encode */
    report_step(progress_cb, 2U, XORBIT_STEP_RUNNING, user_ctx);
    err = xorbit_bip39_encode_indices(dice_digest, word_indices_out);
    xorbit_zeroize(dice_digest, sizeof(dice_digest));
    if (err != XORBIT_OK) {
        report_step(progress_cb, 2U, XORBIT_STEP_FAIL, user_ctx);
        goto cleanup;
    }
    report_step(progress_cb, 2U, XORBIT_STEP_OK, user_ctx);

cleanup:
    xorbit_zeroize(dice_digest, sizeof(dice_digest));
    if (err != XORBIT_OK) {
        xorbit_zeroize(word_indices_out, XORBIT_BIP39_WORD_COUNT * sizeof(uint16_t));
    }
    return err;
}

/* -------------------------------------------------------------------------
 * 4. RNG-Only Mode (Non-production / testing only)
 *    Requires explicit consent_token == XORBIT_RNG_ONLY_CONSENT_TOKEN.
 *    Steps: [0] RP2350 TRNG, [1] Dual SHA-256 Check, [2] BIP39 24-Word Encode
 * ------------------------------------------------------------------------- */
xorbit_err_t xorbit_derive_rng_only(uint32_t consent_token,
                                    xorbit_trng_read_fn_t trng_fn,
                                    uint16_t word_indices_out[XORBIT_BIP39_WORD_COUNT],
                                    xorbit_progress_cb_t progress_cb, void *user_ctx) {
    if (trng_fn == NULL || word_indices_out == NULL) {
        return XORBIT_ERR_INVALID_ARG;
    }
    if (consent_token != XORBIT_RNG_ONLY_CONSENT_TOKEN) {
        xorbit_zeroize(word_indices_out, XORBIT_BIP39_WORD_COUNT * sizeof(uint16_t));
        return XORBIT_ERR_CONSENT_REQUIRED;
    }

    uint8_t trng_raw[XORBIT_TRNG_RAW_BYTES];
    uint8_t trng_digest[XORBIT_SHA256_DIGEST_SIZE];
    xorbit_err_t err = XORBIT_ERR_SOURCE_FAILED;

    /* Step 0: RP2350 TRNG */
    report_step(progress_cb, 0U, XORBIT_STEP_RUNNING, user_ctx);
    err = trng_fn(trng_raw);
    if (err != XORBIT_OK) {
        report_step(progress_cb, 0U, XORBIT_STEP_FAIL, user_ctx);
        goto cleanup;
    }
    report_step(progress_cb, 0U, XORBIT_STEP_OK, user_ctx);

    /* Step 1: Dual SHA-256 conditioning & verification */
    report_step(progress_cb, 1U, XORBIT_STEP_RUNNING, user_ctx);
    err = xorbit_trng_condition(trng_raw, sizeof(trng_raw), trng_digest);
    xorbit_zeroize(trng_raw, sizeof(trng_raw));
    if (err != XORBIT_OK) {
        report_step(progress_cb, 1U, XORBIT_STEP_FAIL, user_ctx);
        goto cleanup;
    }
    report_step(progress_cb, 1U, XORBIT_STEP_OK, user_ctx);

    /* Step 2: BIP39 24-Word Encode */
    report_step(progress_cb, 2U, XORBIT_STEP_RUNNING, user_ctx);
    err = xorbit_bip39_encode_indices(trng_digest, word_indices_out);
    xorbit_zeroize(trng_digest, sizeof(trng_digest));
    if (err != XORBIT_OK) {
        report_step(progress_cb, 2U, XORBIT_STEP_FAIL, user_ctx);
        goto cleanup;
    }
    report_step(progress_cb, 2U, XORBIT_STEP_OK, user_ctx);

cleanup:
    xorbit_zeroize(trng_raw, sizeof(trng_raw));
    xorbit_zeroize(trng_digest, sizeof(trng_digest));
    if (err != XORBIT_OK) {
        xorbit_zeroize(word_indices_out, XORBIT_BIP39_WORD_COUNT * sizeof(uint16_t));
    }
    return err;
}
