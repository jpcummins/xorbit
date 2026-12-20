/*
 * Host Unit Tests: Dice Entropy Validation, >=100 Roll Minimum & ../xorbit Parity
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

static void test_min_100_rolls_and_parity(void) {
    /* Reference vector: `printf '%0.s1' {1..100} | sha256sum`
     * Matches ../xorbit (dice/dice.go), Coldcard, and SeedSigner. */
    uint8_t rolls100[100];
    memset(rolls100, '1', sizeof(rolls100));

    uint8_t expected[XORBIT_SHA256_DIGEST_SIZE];
    hex_to_bytes("380b4863f69ebaacc794bfa1742a8a6ddc575e8cf0ded4341ab9da158881ea2d",
                 expected, sizeof(expected));

    uint8_t digest[XORBIT_SHA256_DIGEST_SIZE];
    uint8_t zeros[XORBIT_SHA256_DIGEST_SIZE] = {0};

    /* 99 rolls must fail closed (buffer API) */
    CHECK(xorbit_dice_hash_buffer(rolls100, 99U, digest) == XORBIT_ERR_DICE_TOO_FEW,
          "99 rolls rejected by hash_buffer");

    /* 99 rolls must fail closed (streaming API) and zeroize digest_out */
    xorbit_dice_ctx_t ctx;
    xorbit_dice_init(&ctx);
    CHECK(xorbit_dice_update(&ctx, rolls100, 99U) == XORBIT_OK, "99 valid chars accepted by update");
    memset(digest, 0xAA, sizeof(digest));
    CHECK(xorbit_dice_final(&ctx, digest) == XORBIT_ERR_DICE_TOO_FEW, "99 rolls rejected by final");
    CHECK(memcmp(digest, zeros, sizeof(digest)) == 0, "digest zeroized on too-few error");
    CHECK(ctx.roll_count == 0U, "dice context zeroized after final failure");

    /* 100 rolls accepted and matches exact sha256sum parity vector */
    memset(digest, 0, sizeof(digest));
    CHECK(xorbit_dice_hash_buffer(rolls100, 100U, digest) == XORBIT_OK, "100 rolls accepted by hash_buffer");
    CHECK(memcmp(digest, expected, sizeof(expected)) == 0, "100x '1' matches sha256sum parity vector");

    /* Streaming 100 rolls produces identical digest and wipes context */
    xorbit_dice_init(&ctx);
    CHECK(xorbit_dice_update(&ctx, rolls100, 100U) == XORBIT_OK, "streaming 100 rolls update");
    memset(digest, 0, sizeof(digest));
    CHECK(xorbit_dice_final(&ctx, digest) == XORBIT_OK, "streaming 100 rolls final");
    CHECK(memcmp(digest, expected, sizeof(expected)) == 0, "streaming 100x '1' matches parity vector");
    CHECK(ctx.roll_count == 0U, "dice context zeroized after final success");
}

static void test_over_100_rolls_and_face_api(void) {
    /* 250 rolls (no upper cap) cycling 1..6 */
    uint8_t rolls[250];
    xorbit_dice_ctx_t ctx;
    xorbit_dice_init(&ctx);

    for (size_t i = 0U; i < sizeof(rolls); i++) {
        uint8_t face = (uint8_t)((i % 6U) + 1U);
        rolls[i] = (uint8_t)('0' + face);
        CHECK(xorbit_dice_add_face(&ctx, face) == XORBIT_OK, "add_face 1..6 succeeds");
    }
    CHECK(ctx.roll_count == 250U, "roll_count tracks 250 rolls");

    uint8_t d_stream[XORBIT_SHA256_DIGEST_SIZE];
    uint8_t d_buf[XORBIT_SHA256_DIGEST_SIZE];
    uint8_t d_raw_sha[XORBIT_SHA256_DIGEST_SIZE];

    CHECK(xorbit_dice_final(&ctx, d_stream) == XORBIT_OK, "250-roll streaming final succeeds");
    CHECK(xorbit_dice_hash_buffer(rolls, sizeof(rolls), d_buf) == XORBIT_OK, "250-roll buffer hash succeeds");
    xorbit_sha256_sw_oneshot(rolls, sizeof(rolls), d_raw_sha);

    CHECK(memcmp(d_stream, d_raw_sha, sizeof(d_raw_sha)) == 0, "add_face matches raw ASCII SHA-256");
    CHECK(memcmp(d_buf, d_raw_sha, sizeof(d_raw_sha)) == 0, "hash_buffer matches raw ASCII SHA-256");
}

static void test_invalid_characters_and_sticky_fault(void) {
    static const char BAD_CHARS[] = {'0', '7', '8', '9', 'a', ' ', '\n', '\r', '\0', (char)0xFF};
    uint8_t buf[100];
    memset(buf, '3', sizeof(buf));
    uint8_t digest[XORBIT_SHA256_DIGEST_SIZE];

    for (size_t i = 0U; i < sizeof(BAD_CHARS); i++) {
        buf[50] = (uint8_t)BAD_CHARS[i];
        CHECK(xorbit_dice_hash_buffer(buf, sizeof(buf), digest) == XORBIT_ERR_DICE_CHAR,
              "hash_buffer rejects invalid die character");
    }

    /* Face API bounds */
    xorbit_dice_ctx_t ctx;
    xorbit_dice_init(&ctx);
    CHECK(xorbit_dice_add_face(&ctx, 0U) == XORBIT_ERR_DICE_CHAR, "add_face(0) rejected");
    CHECK(xorbit_dice_add_face(&ctx, 7U) == XORBIT_ERR_DICE_CHAR, "add_face(7) rejected");

    /* Sticky invalid_seen: even after 100 subsequent valid rolls, final() must fail closed */
    memset(buf, '4', sizeof(buf));
    CHECK(xorbit_dice_update(&ctx, buf, sizeof(buf)) == XORBIT_OK, "valid rolls after fault");
    CHECK(xorbit_dice_final(&ctx, digest) == XORBIT_ERR_DICE_CHAR,
          "final fails closed when invalid_seen was latched");

    /* NULL argument checks */
    CHECK(xorbit_dice_add_char(NULL, '1') == XORBIT_ERR_INVALID_ARG, "add_char NULL rejected");
    CHECK(xorbit_dice_update(NULL, buf, 10U) == XORBIT_ERR_INVALID_ARG, "update NULL ctx rejected");
    CHECK(xorbit_dice_final(NULL, digest) == XORBIT_ERR_INVALID_ARG, "final NULL ctx rejected");
    CHECK(xorbit_dice_hash_buffer(NULL, 100U, digest) == XORBIT_ERR_INVALID_ARG, "hash_buffer NULL buf rejected");
    CHECK(xorbit_dice_hash_buffer(buf, 100U, NULL) == XORBIT_ERR_INVALID_ARG, "hash_buffer NULL digest rejected");
}

int main(void) {
    test_min_100_rolls_and_parity();
    test_over_100_rolls_and_face_api();
    test_invalid_characters_and_sticky_fault();

    if (g_failures != 0) {
        fprintf(stderr, "test_dice: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("test_dice: ALL PASSED\n");
    return 0;
}
