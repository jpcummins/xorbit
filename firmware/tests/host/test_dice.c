/*
 * Host Unit Tests: Dice Entropy Validation, >=100 Roll Minimum & sha256sum Parity
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "entropy/xorbit_entropy.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failures = 0;

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, (msg)); \
        g_failures++; \
    } \
} while (0)

static void hex_to_bytes(const char *hex, uint8_t *out, size_t out_len) {
    for (size_t i = 0U; i < out_len; i++) {
        unsigned int v = 0U;
        if (sscanf(hex + i * 2U, "%2x", &v) != 1) {
            fprintf(stderr, "Bad hex literal\n");
            exit(1);
        }
        out[i] = (uint8_t)v;
    }
}

static xorbit_err_t mock_hw_sha256_corrupt(const uint8_t *data, size_t len,
                                           uint8_t out[XORBIT_SHA256_DIGEST_SIZE]) {
    xorbit_sha256_sw_oneshot(data, len, out);
    out[0] ^= 0x01U;
    return XORBIT_OK;
}

static void test_min_100_rolls_and_parity(void) {
    /* Reference vector: `printf '%0.s1' {1..100} | sha256sum`
     * Matches Coldcard, SeedSigner, and standard Bitcoin dice tools. */
    uint8_t rolls100[100];
    memset(rolls100, '1', sizeof(rolls100));

    uint8_t expected[XORBIT_SHA256_DIGEST_SIZE];
    hex_to_bytes("380b4863f69ebaacc794bfa1742a8a6ddc575e8cf0ded4341ab9da158881ea2d",
                 expected, sizeof(expected));

    uint8_t digest[XORBIT_SHA256_DIGEST_SIZE];
    uint8_t zeros[XORBIT_SHA256_DIGEST_SIZE] = {0};

    /* 99 rolls must fail closed and zeroize digest_out */
    memset(digest, 0xAA, sizeof(digest));
    CHECK(xorbit_dice_hash_buffer(rolls100, 99U, digest) == XORBIT_ERR_DICE_TOO_FEW,
          "99 rolls rejected by hash_buffer");
    CHECK(memcmp(digest, zeros, sizeof(digest)) == 0,
          "digest zeroized on too-few error");

    /* 100 rolls accepted and matches exact sha256sum parity vector */
    memset(digest, 0, sizeof(digest));
    CHECK(xorbit_dice_hash_buffer(rolls100, 100U, digest) == XORBIT_OK,
          "100 rolls accepted by hash_buffer");
    CHECK(memcmp(digest, expected, sizeof(expected)) == 0,
          "100x '1' matches sha256sum parity vector");
}

static void test_over_100_rolls(void) {
    /* 250 rolls cycling 1..6 */
    uint8_t rolls[250];
    for (size_t i = 0U; i < sizeof(rolls); i++) {
        rolls[i] = (uint8_t)('1' + (i % 6U));
    }

    uint8_t d_buf[XORBIT_SHA256_DIGEST_SIZE];
    uint8_t d_raw_sha[XORBIT_SHA256_DIGEST_SIZE];

    CHECK(xorbit_dice_hash_buffer(rolls, sizeof(rolls), d_buf) == XORBIT_OK,
          "250-roll buffer hash succeeds");
    xorbit_sha256_sw_oneshot(rolls, sizeof(rolls), d_raw_sha);
    CHECK(memcmp(d_buf, d_raw_sha, sizeof(d_raw_sha)) == 0,
          "hash_buffer matches raw ASCII SHA-256");
}

static void test_invalid_characters_and_nulls(void) {
    static const char BAD_CHARS[] = {'0', '7', '8', '9', 'a', ' ', '\n', '\r', '\0', (char)0xFF};
    uint8_t buf[100];
    memset(buf, '3', sizeof(buf));
    uint8_t digest[XORBIT_SHA256_DIGEST_SIZE];
    uint8_t zeros[XORBIT_SHA256_DIGEST_SIZE] = {0};

    for (size_t i = 0U; i < sizeof(BAD_CHARS); i++) {
        buf[50] = (uint8_t)BAD_CHARS[i];
        memset(digest, 0xBB, sizeof(digest));
        CHECK(xorbit_dice_hash_buffer(buf, sizeof(buf), digest) == XORBIT_ERR_DICE_CHAR,
              "hash_buffer rejects invalid die character");
        CHECK(memcmp(digest, zeros, sizeof(digest)) == 0,
              "digest zeroized on invalid die character");
    }

    /* NULL argument checks */
    memset(digest, 0xCC, sizeof(digest));
    CHECK(xorbit_dice_hash_buffer(NULL, 100U, digest) == XORBIT_ERR_INVALID_ARG,
          "hash_buffer NULL buf rejected");
    CHECK(memcmp(digest, zeros, sizeof(digest)) == 0,
          "digest zeroized on NULL buf");
    CHECK(xorbit_dice_hash_buffer(buf, 100U, NULL) == XORBIT_ERR_INVALID_ARG,
          "hash_buffer NULL digest rejected");

    /* Dual HW+SW SHA-256 mismatch fails closed and zeroizes digest */
    buf[50] = '3';
    xorbit_sha256_set_hw_backend(mock_hw_sha256_corrupt);
    memset(digest, 0xDD, sizeof(digest));
    CHECK(xorbit_dice_hash_buffer(buf, sizeof(buf), digest) == XORBIT_ERR_SHA256_MISMATCH,
          "hash_buffer fails closed on HW+SW SHA-256 mismatch");
    CHECK(memcmp(digest, zeros, sizeof(digest)) == 0,
          "digest zeroized on SHA-256 mismatch");
    xorbit_sha256_set_hw_backend(NULL);
}

static uint64_t test_prng_next(uint64_t *state) {
    uint64_t z = (*state += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

static uint8_t test_fair_d6(uint64_t *state) {
    /* Rejection-sampled uniform 1..6 */
    const uint64_t limit = UINT64_MAX - (UINT64_MAX % 6ULL);
    for (;;) {
        uint64_t v = test_prng_next(state);
        if (v < limit) {
            return (uint8_t)('1' + (v % 6ULL));
        }
    }
}

static void test_dice_quality_advisory(void) {
    uint8_t buf[2048];
    uint8_t digest[XORBIT_SHA256_DIGEST_SIZE];

    /* Invalid inputs */
    CHECK(xorbit_dice_check_quality(NULL, 100U) == XORBIT_DICE_QUALITY_INVALID,
          "quality check rejects NULL");
    memset(buf, '1', 100U);
    CHECK(xorbit_dice_check_quality(buf, 99U) == XORBIT_DICE_QUALITY_INVALID,
          "quality check rejects < 100 rolls");
    buf[42] = '7';
    CHECK(xorbit_dice_check_quality(buf, 100U) == XORBIT_DICE_QUALITY_INVALID,
          "quality check rejects invalid character");

    /* 100x '1' (spamming A): flagged as SKEWED, yet still hashable for verification */
    memset(buf, '1', 100U);
    CHECK(xorbit_dice_check_quality(buf, 100U) == XORBIT_DICE_QUALITY_SKEWED,
          "100x '1' flagged as SKEWED");
    CHECK(xorbit_dice_hash_buffer(buf, 100U, digest) == XORBIT_OK,
          "hash_buffer still accepts 100x '1' deterministically");

    /* Alternating 1212... */
    for (size_t i = 0U; i < 100U; i++) {
        buf[i] = (uint8_t)('1' + (i & 1U));
    }
    CHECK(xorbit_dice_check_quality(buf, 100U) == XORBIT_DICE_QUALITY_SKEWED,
          "1212... flagged as SKEWED");

    /* Missing face ('6' never appears) */
    for (size_t i = 0U; i < 100U; i++) {
        buf[i] = (uint8_t)('1' + (i % 5U));
    }
    CHECK(xorbit_dice_check_quality(buf, 100U) == XORBIT_DICE_QUALITY_SKEWED,
          "missing face ('1'..'5' only) flagged as SKEWED");

    /* Heavily loaded die: 45 ones + 11 of each 2..6 */
    {
        size_t pos = 0U;
        for (size_t i = 0U; i < 45U; i++) buf[pos++] = '1';
        for (uint8_t f = '2'; f <= '6'; f++) {
            for (size_t i = 0U; i < 11U; i++) buf[pos++] = f;
        }
        CHECK(pos == 100U, "biased buffer length");
        CHECK(xorbit_dice_check_quality(buf, 100U) == XORBIT_DICE_QUALITY_SKEWED,
              "heavily biased die flagged as SKEWED");
    }

    /* Repeating 123456... (flat face counts, constant +1 step): flagged as PATTERNED */
    for (size_t i = 0U; i < 100U; i++) {
        buf[i] = (uint8_t)('1' + (i % 6U));
    }
    CHECK(xorbit_dice_check_quality(buf, 100U) == XORBIT_DICE_QUALITY_PATTERNED,
          "123456... flagged as PATTERNED");
    CHECK(xorbit_dice_hash_buffer(buf, 100U, digest) == XORBIT_OK,
          "hash_buffer still accepts 123456... deterministically");

    /* Reverse repeating 654321... */
    for (size_t i = 0U; i < 100U; i++) {
        buf[i] = (uint8_t)('6' - (i % 6U));
    }
    CHECK(xorbit_dice_check_quality(buf, 100U) == XORBIT_DICE_QUALITY_PATTERNED,
          "654321... flagged as PATTERNED");

    /* Blocked runs (uniform face counts, almost all step=0) */
    {
        static const size_t RUN_LENS[6] = {17U, 17U, 17U, 17U, 16U, 16U};
        size_t pos = 0U;
        for (size_t f = 0U; f < 6U; f++) {
            for (size_t k = 0U; k < RUN_LENS[f]; k++) {
                buf[pos++] = (uint8_t)('1' + f);
            }
        }
        CHECK(pos == 100U, "blocked runs length");
        CHECK(xorbit_dice_check_quality(buf, 100U) == XORBIT_DICE_QUALITY_PATTERNED,
              "blocked runs flagged as PATTERNED");
    }

    /* Bouncing 123456654321... */
    {
        static const char BOUNCE[] = "123456654321";
        for (size_t i = 0U; i < 100U; i++) {
            buf[i] = (uint8_t)BOUNCE[i % 12U];
        }
        CHECK(xorbit_dice_check_quality(buf, 100U) == XORBIT_DICE_QUALITY_PATTERNED,
              "bouncing 123456654321... flagged as PATTERNED");
    }

    /* Zero consecutive repeats (human-faked non-repeating sequence) */
    {
        uint64_t rng = 0x123456789ABCDEF0ULL;
        buf[0] = test_fair_d6(&rng);
        for (size_t i = 1U; i < 100U; i++) {
            uint8_t next;
            do {
                next = test_fair_d6(&rng);
            } while (next == buf[i - 1U]);
            buf[i] = next;
        }
        CHECK(xorbit_dice_check_quality(buf, 100U) == XORBIT_DICE_QUALITY_PATTERNED,
              "zero-repeat sequence flagged as PATTERNED");
    }

    /* Fair rolls followed by 100x '1' spam */
    {
        uint64_t rng = 0xCAFEBABE12345678ULL;
        for (size_t i = 0U; i < 100U; i++) {
            buf[i] = test_fair_d6(&rng);
        }
        memset(buf + 100U, '1', 100U);
        CHECK(xorbit_dice_check_quality(buf, 200U) == XORBIT_DICE_QUALITY_SKEWED,
              "100 fair rolls + 100x '1' spam flagged as SKEWED");
    }

    /* Fair simulated sessions at 100, 250, and 2048 rolls pass */
    {
        uint64_t rng = 0x0123456789ABCDEFULL;
        for (size_t i = 0U; i < 2048U; i++) {
            buf[i] = test_fair_d6(&rng);
        }
        CHECK(xorbit_dice_check_quality(buf, 100U) == XORBIT_DICE_QUALITY_OK,
              "fair 100-roll sequence passes quality check");
        CHECK(xorbit_dice_check_quality(buf, 250U) == XORBIT_DICE_QUALITY_OK,
              "fair 250-roll sequence passes quality check");
        CHECK(xorbit_dice_check_quality(buf, 2048U) == XORBIT_DICE_QUALITY_OK,
              "fair 2048-roll sequence passes quality check");
    }

    /* False-positive rate check across 1,000 simulated fair 100-roll sessions */
    {
        uint64_t rng = 0xDEADBEEF00C0FFEEULL;
        size_t flagged = 0U;
        for (size_t s = 0U; s < 1000U; s++) {
            for (size_t i = 0U; i < 100U; i++) {
                buf[i] = test_fair_d6(&rng);
            }
            if (xorbit_dice_check_quality(buf, 100U) != XORBIT_DICE_QUALITY_OK) {
                flagged++;
            }
        }
        CHECK(flagged <= 3U, "fair 100-roll false-positive rate stays below 0.3%");
    }
}

int main(void) {
    test_min_100_rolls_and_parity();
    test_over_100_rolls();
    test_invalid_characters_and_nulls();
    test_dice_quality_advisory();

    if (g_failures != 0) {
        fprintf(stderr, "test_dice: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("test_dice: ALL PASSED\n");
    return 0;
}
