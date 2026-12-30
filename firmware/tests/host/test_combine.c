/*
 * Host Unit Tests: Strict Mode Combiners (2-Src, 3-Src, Dice-Only, RNG-Only)
 *                  & Fail-Closed Fault Injection
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "entropy/xorbit_entropy.h"
#include "entropy/xorbit_rcp.h"

#include <stdio.h>
#include <string.h>

static int g_failures = 0;

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, (msg)); \
        g_failures++; \
    } \
} while (0)

/* Deterministic mock hardware sources */
static xorbit_err_t g_trng_ret = XORBIT_OK;
static int          g_trng_calls = 0;
static xorbit_err_t g_rng90_ret = XORBIT_OK;
static int          g_rng90_calls = 0;

static void fill_mock_trng_raw(uint8_t out[XORBIT_TRNG_RAW_BYTES]) {
    for (size_t i = 0U; i < XORBIT_TRNG_RAW_BYTES; i++) {
        out[i] = (uint8_t)((i * 11U + 0x5AU) & 0xFFU);
    }
}

static void fill_mock_rng90_out(uint8_t out[XORBIT_RNG90_OUT_BYTES]) {
    for (size_t i = 0U; i < XORBIT_RNG90_OUT_BYTES; i++) {
        out[i] = (uint8_t)((i * 29U + 0xC3U) & 0xFFU);
    }
}

static xorbit_err_t mock_trng_read(uint8_t ehr_out[XORBIT_TRNG_RAW_BYTES]) {
    g_trng_calls++;
    if (g_trng_ret != XORBIT_OK) {
        return g_trng_ret;
    }
    fill_mock_trng_raw(ehr_out);
    return XORBIT_OK;
}

static xorbit_err_t mock_rng90_read(uint8_t rnd_out[XORBIT_RNG90_OUT_BYTES]) {
    g_rng90_calls++;
    if (g_rng90_ret != XORBIT_OK) {
        return g_rng90_ret;
    }
    fill_mock_rng90_out(rnd_out);
    return XORBIT_OK;
}

/* Progress callback recorder */
typedef struct {
    uint8_t steps[16];
    xorbit_step_status_t statuses[16];
    size_t count;
} progress_log_t;

static void record_progress(uint8_t step_index, xorbit_step_status_t status, void *user_ctx) {
    progress_log_t *log = (progress_log_t *)user_ctx;
    if (log != NULL && log->count < 16U) {
        log->steps[log->count]    = step_index;
        log->statuses[log->count] = status;
        log->count++;
    }
}

static xorbit_err_t mock_hw_sha256_corrupt(const uint8_t *data, size_t len,
                                           uint8_t out[XORBIT_SHA256_DIGEST_SIZE]) {
    xorbit_sha256_sw_oneshot(data, len, out);
    out[31] ^= 0x01U;
    return XORBIT_OK;
}

static void test_trng_conditioning_domain_tag(void) {
    uint8_t raw[XORBIT_TRNG_RAW_BYTES];
    fill_mock_trng_raw(raw);

    /* Independent computation: SHA-256("xorbit-pi rp2350-trng v1" || raw[0..95]) */
    const char *tag = "xorbit-pi rp2350-trng v1";
    uint8_t expected_in[24 + XORBIT_TRNG_RAW_BYTES];
    memcpy(expected_in, tag, 24U);
    memcpy(expected_in + 24U, raw, XORBIT_TRNG_RAW_BYTES);
    uint8_t expected[XORBIT_SHA256_DIGEST_SIZE];
    xorbit_sha256_sw_oneshot(expected_in, sizeof(expected_in), expected);

    uint8_t actual[XORBIT_SHA256_DIGEST_SIZE];
    CHECK(xorbit_trng_condition(raw, sizeof(raw), actual) == XORBIT_OK, "trng_condition succeeds");
    CHECK(memcmp(actual, expected, sizeof(expected)) == 0, "trng_condition matches domain-tagged SHA-256");

    /* Invalid lengths & NULLs (all zeroize output when non-NULL) */
    uint8_t zeros[XORBIT_SHA256_DIGEST_SIZE] = {0};
    memset(actual, 0xAA, sizeof(actual));
    CHECK(xorbit_trng_condition(raw, XORBIT_TRNG_RAW_BYTES - 1U, actual) == XORBIT_ERR_INVALID_ARG,
          "trng_condition rejects short length");
    CHECK(memcmp(actual, zeros, sizeof(actual)) == 0, "trng_condition wipes out on short length");

    memset(actual, 0xAA, sizeof(actual));
    CHECK(xorbit_trng_condition(NULL, XORBIT_TRNG_RAW_BYTES, actual) == XORBIT_ERR_INVALID_ARG,
          "trng_condition rejects NULL input");
    CHECK(memcmp(actual, zeros, sizeof(actual)) == 0, "trng_condition wipes out on NULL input");

    CHECK(xorbit_trng_condition(raw, XORBIT_TRNG_RAW_BYTES, NULL) == XORBIT_ERR_INVALID_ARG,
          "trng_condition rejects NULL output");

    /* Degenerate constant buffers (all-0x00, all-0xFF, constant 0xA5) fail closed */
    static const uint8_t CONST_VALS[] = {0x00U, 0xFFU, 0xA5U};
    for (size_t c = 0U; c < sizeof(CONST_VALS); c++) {
        uint8_t bad_raw[XORBIT_TRNG_RAW_BYTES];
        memset(bad_raw, CONST_VALS[c], sizeof(bad_raw));
        memset(actual, 0xBB, sizeof(actual));
        CHECK(xorbit_trng_condition(bad_raw, sizeof(bad_raw), actual) == XORBIT_ERR_TRNG_FAULT,
              "trng_condition rejects constant raw TRNG buffer");
        CHECK(memcmp(actual, zeros, sizeof(actual)) == 0,
              "trng_condition wipes out on constant buffer");
    }

    /* Single constant 24-byte EHR block among 4 blocks fails closed */
    uint8_t one_const_blk[XORBIT_TRNG_RAW_BYTES];
    fill_mock_trng_raw(one_const_blk);
    memset(&one_const_blk[2U * XORBIT_TRNG_BLOCK_BYTES], 0x00U, XORBIT_TRNG_BLOCK_BYTES);
    memset(actual, 0xCC, sizeof(actual));
    CHECK(xorbit_trng_condition(one_const_blk, sizeof(one_const_blk), actual) == XORBIT_ERR_TRNG_FAULT,
          "trng_condition rejects single constant 192-bit block");
    CHECK(memcmp(actual, zeros, sizeof(actual)) == 0,
          "trng_condition wipes out on constant block");

    /* Duplicate 24-byte EHR blocks (block 0 == block 2) fail closed */
    uint8_t dup_blk[XORBIT_TRNG_RAW_BYTES];
    fill_mock_trng_raw(dup_blk);
    memcpy(&dup_blk[2U * XORBIT_TRNG_BLOCK_BYTES], &dup_blk[0], XORBIT_TRNG_BLOCK_BYTES);
    memset(actual, 0xDD, sizeof(actual));
    CHECK(xorbit_trng_condition(dup_blk, sizeof(dup_blk), actual) == XORBIT_ERR_TRNG_FAULT,
          "trng_condition rejects duplicate 192-bit EHR blocks");
    CHECK(memcmp(actual, zeros, sizeof(actual)) == 0,
          "trng_condition wipes out on duplicate blocks");
}

static void test_all_four_modes_exact_math(void) {
    uint8_t dice[100];
    memset(dice, '1', sizeof(dice));

    uint8_t dice_digest[XORBIT_SHA256_DIGEST_SIZE];
    uint8_t trng_raw[XORBIT_TRNG_RAW_BYTES];
    uint8_t trng_digest[XORBIT_SHA256_DIGEST_SIZE];
    uint8_t rng90_out[XORBIT_RNG90_OUT_BYTES];

    xorbit_sha256_sw_oneshot(dice, sizeof(dice), dice_digest);
    fill_mock_trng_raw(trng_raw);
    CHECK(xorbit_trng_condition(trng_raw, sizeof(trng_raw), trng_digest) == XORBIT_OK, "trng digest");
    fill_mock_rng90_out(rng90_out);

    uint8_t ent_2src[XORBIT_SHA256_DIGEST_SIZE];
    uint8_t ent_3src[XORBIT_SHA256_DIGEST_SIZE];
    for (size_t i = 0U; i < XORBIT_SHA256_DIGEST_SIZE; i++) {
        ent_2src[i] = (uint8_t)(dice_digest[i] ^ trng_digest[i]);
        ent_3src[i] = (uint8_t)(dice_digest[i] ^ trng_digest[i] ^ rng90_out[i]);
    }

    uint16_t exp_dice[XORBIT_BIP39_WORD_COUNT];
    uint16_t exp_2src[XORBIT_BIP39_WORD_COUNT];
    uint16_t exp_3src[XORBIT_BIP39_WORD_COUNT];
    uint16_t exp_rng[XORBIT_BIP39_WORD_COUNT];

    CHECK(xorbit_bip39_encode_indices(dice_digest, exp_dice) == XORBIT_OK, "exp dice");
    CHECK(xorbit_bip39_encode_indices(ent_2src, exp_2src) == XORBIT_OK, "exp 2src");
    CHECK(xorbit_bip39_encode_indices(ent_3src, exp_3src) == XORBIT_OK, "exp 3src");
    CHECK(xorbit_bip39_encode_indices(trng_digest, exp_rng) == XORBIT_OK, "exp rng");

    uint16_t got[XORBIT_BIP39_WORD_COUNT];
    progress_log_t plog;

    /* 1. Dice-Only */
    memset(&plog, 0, sizeof(plog));
    CHECK(xorbit_derive_dice_only(dice, sizeof(dice), got, record_progress, &plog) == XORBIT_OK,
          "derive_dice_only succeeds");
    CHECK(xorbit_host_rcp_count == XORBIT_RCP_CNT_DICE_DONE, "derive_dice_only RCP exit count");
    CHECK(memcmp(got, exp_dice, sizeof(got)) == 0, "derive_dice_only exact match");
    CHECK(plog.count == (XORBIT_DICE_STEP_COUNT * 2U), "dice_only reports 2 steps (running+ok)");

    /* 2. 2-Source XOR */
    g_trng_ret = XORBIT_OK;
    g_trng_calls = 0;
    memset(&plog, 0, sizeof(plog));
    CHECK(xorbit_derive_2src(dice, sizeof(dice), mock_trng_read, got, record_progress, &plog) == XORBIT_OK,
          "derive_2src succeeds");
    CHECK(xorbit_host_rcp_count == XORBIT_RCP_CNT_2SRC_DONE, "derive_2src RCP exit count");
    CHECK(memcmp(got, exp_2src, sizeof(got)) == 0, "derive_2src exact match");
    CHECK(g_trng_calls == 1, "derive_2src called TRNG once");
    CHECK(plog.count == 8U, "2src reports 4 steps (running+ok)");

    /* 3. 3-Source XOR */
    g_trng_ret = XORBIT_OK;
    g_rng90_ret = XORBIT_OK;
    g_trng_calls = 0;
    g_rng90_calls = 0;
    memset(&plog, 0, sizeof(plog));
    CHECK(xorbit_derive_3src(dice, sizeof(dice), mock_trng_read, mock_rng90_read,
                             got, record_progress, &plog) == XORBIT_OK,
          "derive_3src succeeds");
    CHECK(xorbit_host_rcp_count == XORBIT_RCP_CNT_3SRC_DONE, "derive_3src RCP exit count");
    CHECK(memcmp(got, exp_3src, sizeof(got)) == 0, "derive_3src exact match");
    CHECK(g_trng_calls == 1 && g_rng90_calls == 1, "derive_3src called both HW RNGs once");
    CHECK(plog.count == 10U, "3src reports 5 steps (running+ok)");

    /* Ensure 2-Source and 3-Source produce distinct outputs */
    CHECK(memcmp(exp_2src, exp_3src, sizeof(exp_2src)) != 0, "3-source output differs from 2-source");

    /* 4. RNG-Only with valid consent token */
    g_trng_ret = XORBIT_OK;
    g_trng_calls = 0;
    memset(&plog, 0, sizeof(plog));
    CHECK(xorbit_derive_rng_only(XORBIT_RNG_ONLY_CONSENT_TOKEN, mock_trng_read,
                                 got, record_progress, &plog) == XORBIT_OK,
          "derive_rng_only with consent token succeeds");
    CHECK(xorbit_host_rcp_count == XORBIT_RCP_CNT_RNG_DONE, "derive_rng_only RCP exit count");
    CHECK(memcmp(got, exp_rng, sizeof(got)) == 0, "derive_rng_only exact match");
    CHECK(g_trng_calls == 1, "derive_rng_only called TRNG once");
    CHECK(plog.count == 6U, "rng_only reports 3 steps (running+ok)");
}

static void test_fail_closed_fault_injection(void) {
    uint8_t dice[100];
    memset(dice, '6', sizeof(dice));
    uint16_t out[XORBIT_BIP39_WORD_COUNT];
    uint16_t zeros[XORBIT_BIP39_WORD_COUNT] = {0};

    /* A. 3-Source mode MUST NEVER fall back to 2-Source when RNG90 is absent or unhealthy */
    static const xorbit_err_t RNG90_FAULTS[] = {
        XORBIT_ERR_RNG90_NACK,
        XORBIT_ERR_RNG90_WAKE,
        XORBIT_ERR_RNG90_TIMEOUT,
        XORBIT_ERR_RNG90_CRC,
        XORBIT_ERR_RNG90_SELFTEST,
        XORBIT_ERR_RNG90_HEALTH
    };
    g_trng_ret = XORBIT_OK;
    for (size_t i = 0U; i < sizeof(RNG90_FAULTS) / sizeof(RNG90_FAULTS[0]); i++) {
        g_rng90_ret = RNG90_FAULTS[i];
        memset(out, 0xEE, sizeof(out));
        xorbit_err_t err = xorbit_derive_3src(dice, sizeof(dice), mock_trng_read, mock_rng90_read,
                                              out, NULL, NULL);
        CHECK(err == RNG90_FAULTS[i], "3-src fails closed on RNG90 fault (no fallback)");
        CHECK(memcmp(out, zeros, sizeof(out)) == 0, "3-src wipes output on RNG90 fault");
    }
    CHECK(xorbit_derive_3src(dice, sizeof(dice), mock_trng_read, NULL, out, NULL, NULL)
          == XORBIT_ERR_INVALID_ARG, "3-src rejects NULL rng90_fn");

    /* B. RP2350 TRNG faults abort 2-src, 3-src, and rng-only */
    static const xorbit_err_t TRNG_FAULTS[] = {
        XORBIT_ERR_TRNG_TIMEOUT,
        XORBIT_ERR_TRNG_VN,
        XORBIT_ERR_TRNG_CRNGT,
        XORBIT_ERR_TRNG_AUTOCORR,
        XORBIT_ERR_TRNG_FAULT
    };
    g_rng90_ret = XORBIT_OK;
    for (size_t i = 0U; i < sizeof(TRNG_FAULTS) / sizeof(TRNG_FAULTS[0]); i++) {
        g_trng_ret = TRNG_FAULTS[i];

        memset(out, 0xDD, sizeof(out));
        CHECK(xorbit_derive_2src(dice, sizeof(dice), mock_trng_read, out, NULL, NULL) == TRNG_FAULTS[i],
              "2-src fails closed on TRNG fault");
        CHECK(memcmp(out, zeros, sizeof(out)) == 0, "2-src wipes output on TRNG fault");

        memset(out, 0xDD, sizeof(out));
        CHECK(xorbit_derive_3src(dice, sizeof(dice), mock_trng_read, mock_rng90_read, out, NULL, NULL)
              == TRNG_FAULTS[i], "3-src fails closed on TRNG fault");
        CHECK(memcmp(out, zeros, sizeof(out)) == 0, "3-src wipes output on TRNG fault");

        memset(out, 0xDD, sizeof(out));
        CHECK(xorbit_derive_rng_only(XORBIT_RNG_ONLY_CONSENT_TOKEN, mock_trng_read, out, NULL, NULL)
              == TRNG_FAULTS[i], "rng-only fails closed on TRNG fault");
        CHECK(memcmp(out, zeros, sizeof(out)) == 0, "rng-only wipes output on TRNG fault");
    }

    /* C. Dice < 100 rolls or invalid char rejected in all dice modes without invoking HW RNGs */
    g_trng_ret = XORBIT_OK;
    g_rng90_ret = XORBIT_OK;
    g_trng_calls = 0;
    g_rng90_calls = 0;
    CHECK(xorbit_derive_2src(dice, 99U, mock_trng_read, out, NULL, NULL) == XORBIT_ERR_DICE_TOO_FEW,
          "2-src rejects 99 rolls");
    CHECK(xorbit_derive_3src(dice, 99U, mock_trng_read, mock_rng90_read, out, NULL, NULL)
          == XORBIT_ERR_DICE_TOO_FEW, "3-src rejects 99 rolls");
    CHECK(xorbit_derive_dice_only(dice, 99U, out, NULL, NULL) == XORBIT_ERR_DICE_TOO_FEW,
          "dice-only rejects 99 rolls");
    CHECK(g_trng_calls == 0 && g_rng90_calls == 0,
          "HW RNGs not called when dice count < 100");

    dice[42] = '9';
    CHECK(xorbit_derive_2src(dice, sizeof(dice), mock_trng_read, out, NULL, NULL) == XORBIT_ERR_DICE_CHAR,
          "2-src rejects invalid die char");
    CHECK(xorbit_derive_3src(dice, sizeof(dice), mock_trng_read, mock_rng90_read, out, NULL, NULL)
          == XORBIT_ERR_DICE_CHAR, "3-src rejects invalid die char");
    CHECK(xorbit_derive_dice_only(dice, sizeof(dice), out, NULL, NULL) == XORBIT_ERR_DICE_CHAR,
          "dice-only rejects invalid die char");
    CHECK(g_trng_calls == 0 && g_rng90_calls == 0,
          "HW RNGs not called when dice contains invalid char");
    dice[42] = '6';

    /* C2. Invalid NULL args wipe word_indices_out */
    memset(out, 0x99, sizeof(out));
    CHECK(xorbit_derive_2src(NULL, sizeof(dice), mock_trng_read, out, NULL, NULL) == XORBIT_ERR_INVALID_ARG,
          "2-src rejects NULL dice");
    CHECK(memcmp(out, zeros, sizeof(out)) == 0, "2-src wipes out on NULL dice");

    memset(out, 0x99, sizeof(out));
    CHECK(xorbit_derive_3src(dice, sizeof(dice), mock_trng_read, NULL, out, NULL, NULL) == XORBIT_ERR_INVALID_ARG,
          "3-src rejects NULL rng90_fn and wipes out");
    CHECK(memcmp(out, zeros, sizeof(out)) == 0, "3-src wipes out on NULL rng90_fn");

    memset(out, 0x99, sizeof(out));
    CHECK(xorbit_derive_dice_only(NULL, sizeof(dice), out, NULL, NULL) == XORBIT_ERR_INVALID_ARG,
          "dice-only rejects NULL dice");
    CHECK(memcmp(out, zeros, sizeof(out)) == 0, "dice-only wipes out on NULL dice");

    memset(out, 0x99, sizeof(out));
    CHECK(xorbit_derive_rng_only(XORBIT_RNG_ONLY_CONSENT_TOKEN, NULL, out, NULL, NULL) == XORBIT_ERR_INVALID_ARG,
          "rng-only rejects NULL trng_fn");
    CHECK(memcmp(out, zeros, sizeof(out)) == 0, "rng-only wipes out on NULL trng_fn");

    /* D. RNG-Only strictly requires exact consent token and does not touch TRNG without it */
    static const uint32_t BAD_TOKENS[] = {
        0U, 1U, 0xFFFFFFFFU, XORBIT_RNG_ONLY_CONSENT_TOKEN ^ 1U, ~XORBIT_RNG_ONLY_CONSENT_TOKEN
    };
    for (size_t i = 0U; i < sizeof(BAD_TOKENS) / sizeof(BAD_TOKENS[0]); i++) {
        g_trng_calls = 0;
        memset(out, 0xBB, sizeof(out));
        CHECK(xorbit_derive_rng_only(BAD_TOKENS[i], mock_trng_read, out, NULL, NULL)
              == XORBIT_ERR_CONSENT_REQUIRED, "rng-only rejects missing/invalid consent token");
        CHECK(g_trng_calls == 0, "rng-only does not call TRNG without valid consent");
        CHECK(memcmp(out, zeros, sizeof(out)) == 0, "rng-only wipes output on missing consent");
    }

    /* E. Dual HW+SW SHA-256 mismatch aborts every single mode */
    xorbit_sha256_set_hw_backend(mock_hw_sha256_corrupt);

    memset(out, 0xAA, sizeof(out));
    CHECK(xorbit_derive_2src(dice, sizeof(dice), mock_trng_read, out, NULL, NULL)
          == XORBIT_ERR_SHA256_MISMATCH, "2-src aborts on SHA-256 mismatch");
    CHECK(memcmp(out, zeros, sizeof(out)) == 0, "2-src wipes output on SHA-256 mismatch");

    memset(out, 0xAA, sizeof(out));
    CHECK(xorbit_derive_3src(dice, sizeof(dice), mock_trng_read, mock_rng90_read, out, NULL, NULL)
          == XORBIT_ERR_SHA256_MISMATCH, "3-src aborts on SHA-256 mismatch");
    CHECK(memcmp(out, zeros, sizeof(out)) == 0, "3-src wipes output on SHA-256 mismatch");

    memset(out, 0xAA, sizeof(out));
    CHECK(xorbit_derive_dice_only(dice, sizeof(dice), out, NULL, NULL)
          == XORBIT_ERR_SHA256_MISMATCH, "dice-only aborts on SHA-256 mismatch");
    CHECK(memcmp(out, zeros, sizeof(out)) == 0, "dice-only wipes output on SHA-256 mismatch");

    memset(out, 0xAA, sizeof(out));
    CHECK(xorbit_derive_rng_only(XORBIT_RNG_ONLY_CONSENT_TOKEN, mock_trng_read, out, NULL, NULL)
          == XORBIT_ERR_SHA256_MISMATCH, "rng-only aborts on SHA-256 mismatch");
    CHECK(memcmp(out, zeros, sizeof(out)) == 0, "rng-only wipes output on SHA-256 mismatch");

    xorbit_sha256_set_hw_backend(NULL);
}

static int g_hw_sha_call_idx  = 0;
static int g_hw_sha_fail_call = 0;

static xorbit_err_t mock_hw_sha256_corrupt_nth(const uint8_t *data, size_t len,
                                               uint8_t out[XORBIT_SHA256_DIGEST_SIZE]) {
    g_hw_sha_call_idx++;
    xorbit_sha256_sw_oneshot(data, len, out);
    if (g_hw_sha_call_idx == g_hw_sha_fail_call) {
        out[15] ^= 0x80U;
    }
    return XORBIT_OK;
}

static void test_late_stage_sha256_fault_wipes_outputs(void) {
    /* Inject a Dual SHA-256 mismatch at EVERY stage of each mode (including
     * the final BIP-39 checksum hash after final_entropy has been mixed) and
     * confirm fail-closed abort + zeroized output indices. */
    uint8_t dice[100];
    memset(dice, '3', sizeof(dice));
    uint16_t out[XORBIT_BIP39_WORD_COUNT];
    uint16_t zeros[XORBIT_BIP39_WORD_COUNT] = {0};

    g_trng_ret  = XORBIT_OK;
    g_rng90_ret = XORBIT_OK;
    xorbit_sha256_set_hw_backend(mock_hw_sha256_corrupt_nth);

    /* 2-src & 3-src perform 3 verified hashes: [1] dice, [2] trng_mix, [3] bip39 checksum */
    for (int target = 1; target <= 3; target++) {
        g_hw_sha_call_idx  = 0;
        g_hw_sha_fail_call = target;
        memset(out, 0xCC, sizeof(out));
        CHECK(xorbit_derive_2src(dice, sizeof(dice), mock_trng_read, out, NULL, NULL)
              == XORBIT_ERR_SHA256_MISMATCH, "2-src late-stage SHA-256 mismatch aborts");
        CHECK(memcmp(out, zeros, sizeof(out)) == 0, "2-src late-stage SHA-256 mismatch wipes out");

        g_hw_sha_call_idx  = 0;
        g_hw_sha_fail_call = target;
        memset(out, 0xCC, sizeof(out));
        CHECK(xorbit_derive_3src(dice, sizeof(dice), mock_trng_read, mock_rng90_read, out, NULL, NULL)
              == XORBIT_ERR_SHA256_MISMATCH, "3-src late-stage SHA-256 mismatch aborts");
        CHECK(memcmp(out, zeros, sizeof(out)) == 0, "3-src late-stage SHA-256 mismatch wipes out");
    }

    /* dice-only & rng-only perform 2 verified hashes: [1] source verify, [2] bip39 checksum */
    for (int target = 1; target <= 2; target++) {
        g_hw_sha_call_idx  = 0;
        g_hw_sha_fail_call = target;
        memset(out, 0xCC, sizeof(out));
        CHECK(xorbit_derive_dice_only(dice, sizeof(dice), out, NULL, NULL)
              == XORBIT_ERR_SHA256_MISMATCH, "dice-only late-stage SHA-256 mismatch aborts");
        CHECK(memcmp(out, zeros, sizeof(out)) == 0, "dice-only late-stage SHA-256 mismatch wipes out");

        g_hw_sha_call_idx  = 0;
        g_hw_sha_fail_call = target;
        memset(out, 0xCC, sizeof(out));
        CHECK(xorbit_derive_rng_only(XORBIT_RNG_ONLY_CONSENT_TOKEN, mock_trng_read, out, NULL, NULL)
              == XORBIT_ERR_SHA256_MISMATCH, "rng-only late-stage SHA-256 mismatch aborts");
        CHECK(memcmp(out, zeros, sizeof(out)) == 0, "rng-only late-stage SHA-256 mismatch wipes out");
    }

    xorbit_sha256_set_hw_backend(NULL);
}

static uint8_t g_const_fill_byte = 0x00U;

static xorbit_err_t mock_trng_const(uint8_t ehr_out[XORBIT_TRNG_RAW_BYTES]) {
    memset(ehr_out, g_const_fill_byte, XORBIT_TRNG_RAW_BYTES);
    return XORBIT_OK;
}

static xorbit_err_t mock_trng_dup_blocks(uint8_t ehr_out[XORBIT_TRNG_RAW_BYTES]) {
    fill_mock_trng_raw(ehr_out);
    memcpy(&ehr_out[XORBIT_TRNG_BLOCK_BYTES], &ehr_out[0], XORBIT_TRNG_BLOCK_BYTES);
    return XORBIT_OK;
}

static xorbit_err_t mock_rng90_const(uint8_t rnd_out[XORBIT_RNG90_OUT_BYTES]) {
    memset(rnd_out, g_const_fill_byte, XORBIT_RNG90_OUT_BYTES);
    return XORBIT_OK;
}

static void test_degenerate_hw_outputs_fail_closed(void) {
    uint8_t dice[100];
    memset(dice, '4', sizeof(dice));
    uint16_t out[XORBIT_BIP39_WORD_COUNT];
    uint16_t zeros[XORBIT_BIP39_WORD_COUNT] = {0};

    g_trng_ret = XORBIT_OK;
    g_rng90_ret = XORBIT_OK;

    static const uint8_t CONST_VALS[] = {0x00U, 0xFFU, 0x5AU};
    for (size_t i = 0U; i < sizeof(CONST_VALS); i++) {
        g_const_fill_byte = CONST_VALS[i];

        /* Degenerate RNG90 output must never silently degrade 3-Source to 2-Source */
        memset(out, 0xEE, sizeof(out));
        CHECK(xorbit_derive_3src(dice, sizeof(dice), mock_trng_read, mock_rng90_const, out, NULL, NULL)
              == XORBIT_ERR_RNG90_HEALTH, "3-src rejects constant RNG90 output");
        CHECK(memcmp(out, zeros, sizeof(out)) == 0, "3-src wipes out on constant RNG90 output");

        /* Degenerate TRNG output must fail closed in 2-src, 3-src, and rng-only */
        memset(out, 0xEE, sizeof(out));
        CHECK(xorbit_derive_2src(dice, sizeof(dice), mock_trng_const, out, NULL, NULL)
              == XORBIT_ERR_TRNG_FAULT, "2-src rejects constant TRNG output");
        CHECK(memcmp(out, zeros, sizeof(out)) == 0, "2-src wipes out on constant TRNG");

        memset(out, 0xEE, sizeof(out));
        CHECK(xorbit_derive_3src(dice, sizeof(dice), mock_trng_const, mock_rng90_read, out, NULL, NULL)
              == XORBIT_ERR_TRNG_FAULT, "3-src rejects constant TRNG output");
        CHECK(memcmp(out, zeros, sizeof(out)) == 0, "3-src wipes out on constant TRNG");

        memset(out, 0xEE, sizeof(out));
        CHECK(xorbit_derive_rng_only(XORBIT_RNG_ONLY_CONSENT_TOKEN, mock_trng_const, out, NULL, NULL)
              == XORBIT_ERR_TRNG_FAULT, "rng-only rejects constant TRNG output");
        CHECK(memcmp(out, zeros, sizeof(out)) == 0, "rng-only wipes out on constant TRNG");
    }

    /* Duplicate 192-bit EHR blocks fail closed */
    memset(out, 0xEE, sizeof(out));
    CHECK(xorbit_derive_2src(dice, sizeof(dice), mock_trng_dup_blocks, out, NULL, NULL)
          == XORBIT_ERR_TRNG_FAULT, "2-src rejects duplicate TRNG EHR blocks");
    CHECK(memcmp(out, zeros, sizeof(out)) == 0, "2-src wipes out on duplicate TRNG blocks");
}

/* Sources that fill their output buffer and only then report a failure. */
static xorbit_err_t mock_trng_write_then_fail(uint8_t ehr_out[XORBIT_TRNG_RAW_BYTES]) {
    g_trng_calls++;
    fill_mock_trng_raw(ehr_out);
    return XORBIT_ERR_TRNG_TIMEOUT;
}

static xorbit_err_t mock_rng90_write_then_fail(uint8_t rnd_out[XORBIT_RNG90_OUT_BYTES]) {
    g_rng90_calls++;
    fill_mock_rng90_out(rnd_out);
    return XORBIT_ERR_RNG90_CRC;
}

typedef struct {
    const char            *name;
    bool                   three_source;
    bool                   rng_only;
    xorbit_trng_read_fn_t  trng_fn;
    xorbit_rng90_read_fn_t rng90_fn;
    xorbit_err_t           expected;
    int                    trng_calls;
    int                    rng90_calls;
} source_fault_case_t;

/* Each required source is called exactly once, its error is returned
 * unchanged, no later source or step runs, and no mnemonic (in particular no
 * 2-Source mnemonic from a failed 3-Source run) is left in the output. */
static void test_source_faults_stop_generation(void) {
    static const source_fault_case_t CASES[] = {
        {"2-src TRNG fault", false, false, mock_trng_write_then_fail, NULL,
         XORBIT_ERR_TRNG_TIMEOUT, 1, 0},
        {"rng-only TRNG fault", false, true, mock_trng_write_then_fail, NULL,
         XORBIT_ERR_TRNG_TIMEOUT, 1, 0},
        {"3-src TRNG fault", true, false, mock_trng_write_then_fail, mock_rng90_read,
         XORBIT_ERR_TRNG_TIMEOUT, 1, 0},
        {"3-src RNG90 fault", true, false, mock_trng_read, mock_rng90_write_then_fail,
         XORBIT_ERR_RNG90_CRC, 1, 1},
        {"3-src both faults", true, false, mock_trng_write_then_fail, mock_rng90_write_then_fail,
         XORBIT_ERR_TRNG_TIMEOUT, 1, 0},
    };
    uint8_t dice[100];
    memset(dice, '2', sizeof(dice));
    const uint16_t zeros[XORBIT_BIP39_WORD_COUNT] = {0};
    g_trng_ret  = XORBIT_OK;
    g_rng90_ret = XORBIT_OK;

    for (size_t i = 0U; i < sizeof(CASES) / sizeof(CASES[0]); i++) {
        const source_fault_case_t *c = &CASES[i];
        uint16_t out[XORBIT_BIP39_WORD_COUNT];
        progress_log_t plog;
        memset(out, 0xEE, sizeof(out));
        memset(&plog, 0, sizeof(plog));
        g_trng_calls  = 0;
        g_rng90_calls = 0;

        xorbit_err_t err;
        if (c->three_source) {
            err = xorbit_derive_3src(dice, sizeof(dice), c->trng_fn, c->rng90_fn, out,
                                     record_progress, &plog);
        } else if (c->rng_only) {
            err = xorbit_derive_rng_only(XORBIT_RNG_ONLY_CONSENT_TOKEN, c->trng_fn, out,
                                         record_progress, &plog);
        } else {
            err = xorbit_derive_2src(dice, sizeof(dice), c->trng_fn, out, record_progress, &plog);
        }

        CHECK(err == c->expected, c->name);
        CHECK(memcmp(out, zeros, sizeof(out)) == 0, c->name);
        CHECK(g_trng_calls == c->trng_calls && g_rng90_calls == c->rng90_calls, c->name);
        CHECK(plog.count > 0U && plog.statuses[plog.count - 1U] == XORBIT_STEP_FAIL, c->name);
    }

    /* Dice-only has no provider parameters; confirm it calls neither source. */
    uint16_t out[XORBIT_BIP39_WORD_COUNT];
    g_trng_calls  = 0;
    g_rng90_calls = 0;
    CHECK(xorbit_derive_dice_only(dice, sizeof(dice), out, NULL, NULL) == XORBIT_OK,
          "dice-only succeeds");
    CHECK(g_trng_calls == 0 && g_rng90_calls == 0, "dice-only calls no hardware source");
}

int main(void) {
    test_trng_conditioning_domain_tag();
    test_all_four_modes_exact_math();
    test_fail_closed_fault_injection();
    test_late_stage_sha256_fault_wipes_outputs();
    test_degenerate_hw_outputs_fail_closed();
    test_source_faults_stop_generation();

    if (g_failures != 0) {
        fprintf(stderr, "test_combine: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("test_combine: ALL PASSED\n");
    return 0;
}
