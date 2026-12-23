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

int main(void) {
    test_min_100_rolls_and_parity();
    test_over_100_rolls();
    test_invalid_characters_and_nulls();

    if (g_failures != 0) {
        fprintf(stderr, "test_dice: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("test_dice: ALL PASSED\n");
    return 0;
}
