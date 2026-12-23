/*
 * Host Unit Tests: Pure-C SHA-256 (NIST FIPS 180-4) & Dual HW+SW Verification
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "entropy/xorbit_entropy.h"
#include "entropy/xorbit_rcp.h"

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

static void check_sha256_vector(const char *label, const uint8_t *msg, size_t len,
                                const char *expected_hex) {
    uint8_t expected[XORBIT_SHA256_DIGEST_SIZE];
    uint8_t actual[XORBIT_SHA256_DIGEST_SIZE];
    hex_to_bytes(expected_hex, expected, sizeof(expected));

    xorbit_sha256_sw_oneshot(msg, len, actual);
    CHECK(memcmp(actual, expected, sizeof(expected)) == 0, label);

    /* Also check verified path without HW backend */
    memset(actual, 0xAA, sizeof(actual));
    xorbit_err_t err = xorbit_sha256_verified(msg, len, actual);
    CHECK(err == XORBIT_OK, label);
    CHECK(memcmp(actual, expected, sizeof(expected)) == 0, label);
}

static void test_nist_vectors(void) {
    /* 1. Empty string */
    check_sha256_vector(
        "FIPS 180-4 empty",
        (const uint8_t *)"", 0U,
        "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"
    );

    /* 2. "abc" */
    check_sha256_vector(
        "FIPS 180-4 abc",
        (const uint8_t *)"abc", 3U,
        "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"
    );

    /* 3. 56-byte message (boundary forcing a 2nd padding block) */
    const char *v56 = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    check_sha256_vector(
        "FIPS 180-4 56B boundary",
        (const uint8_t *)v56, strlen(v56),
        "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"
    );

    /* 4. 112-byte multi-block message */
    const char *v112 =
        "abcdefghbcdefghicdefghijdefghijkefghijklfghijklmghijklmnhijklmno"
        "ijklmnopjklmnopqklmnopqrlmnopqrsmnopqrstnopqrstu";
    check_sha256_vector(
        "FIPS 180-4 112B multi-block",
        (const uint8_t *)v112, strlen(v112),
        "cf5b16a778af8380036ce59e7b0492370b249b11e8f07a51afac45037afee9d1"
    );

    /* 5. One million 'a's (streaming) */
    uint8_t chunk[1000];
    memset(chunk, 'a', sizeof(chunk));
    xorbit_sha256_ctx_t ctx;
    xorbit_sha256_sw_init(&ctx);
    for (size_t i = 0U; i < 1000U; i++) {
        xorbit_sha256_sw_update(&ctx, chunk, sizeof(chunk));
    }
    uint8_t digest[XORBIT_SHA256_DIGEST_SIZE];
    uint8_t expected[XORBIT_SHA256_DIGEST_SIZE];
    xorbit_sha256_sw_final(&ctx, digest);
    hex_to_bytes("cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0",
                 expected, sizeof(expected));
    CHECK(memcmp(digest, expected, sizeof(expected)) == 0, "FIPS 180-4 1M 'a's");
}

static void test_incremental_chunking(void) {
    uint8_t msg[300];
    for (size_t i = 0U; i < sizeof(msg); i++) {
        msg[i] = (uint8_t)((i * 37U + 13U) & 0xFFU);
    }

    uint8_t oneshot[XORBIT_SHA256_DIGEST_SIZE];
    xorbit_sha256_sw_oneshot(msg, sizeof(msg), oneshot);

    static const size_t CHUNK_SIZES[] = {1U, 3U, 7U, 16U, 63U, 64U, 65U, 129U};
    for (size_t c = 0U; c < sizeof(CHUNK_SIZES) / sizeof(CHUNK_SIZES[0]); c++) {
        size_t step = CHUNK_SIZES[c];
        xorbit_sha256_ctx_t ctx;
        xorbit_sha256_sw_init(&ctx);
        for (size_t off = 0U; off < sizeof(msg); off += step) {
            size_t n = sizeof(msg) - off;
            if (n > step) n = step;
            xorbit_sha256_sw_update(&ctx, msg + off, n);
        }
        uint8_t streamed[XORBIT_SHA256_DIGEST_SIZE];
        xorbit_sha256_sw_final(&ctx, streamed);
        CHECK(memcmp(streamed, oneshot, sizeof(oneshot)) == 0, "incremental chunk matches oneshot");
    }
}

static void test_ct_equal_and_zeroize(void) {
    uint8_t a[32];
    uint8_t b[32];
    for (size_t i = 0U; i < sizeof(a); i++) {
        a[i] = (uint8_t)(0xA5U ^ i);
        b[i] = a[i];
    }
    CHECK(xorbit_ct_equal(a, b, sizeof(a)), "ct_equal identical");
    CHECK(xorbit_ct_equal_rbool(a, b, sizeof(a)) == XORBIT_RBOOL_TRUE, "ct_equal_rbool identical");
    b[31] ^= 0x01U;
    CHECK(!xorbit_ct_equal(a, b, sizeof(a)), "ct_equal single-bit diff at end");
    CHECK(xorbit_ct_equal_rbool(a, b, sizeof(a)) == XORBIT_RBOOL_FALSE, "ct_equal_rbool diff at end");
    b[31] = a[31];
    b[0] ^= 0x80U;
    CHECK(!xorbit_ct_equal(a, b, sizeof(a)), "ct_equal single-bit diff at start");
    CHECK(xorbit_ct_equal_rbool(a, b, sizeof(a)) == XORBIT_RBOOL_FALSE, "ct_equal_rbool diff at start");
    CHECK(!xorbit_ct_equal(NULL, b, sizeof(a)), "ct_equal NULL rejected");
    CHECK(xorbit_ct_equal_rbool(NULL, b, sizeof(a)) == XORBIT_RBOOL_FALSE, "ct_equal_rbool NULL rejected");

    xorbit_zeroize(a, sizeof(a));
    uint8_t zeros[32] = {0};
    CHECK(memcmp(a, zeros, sizeof(a)) == 0, "zeroize clears buffer");

    /* Constant-buffer detector (catches all-0x00, all-0xFF, constant byte, NULL, len<2) */
    CHECK(xorbit_buf_is_constant(zeros, sizeof(zeros)), "all-0x00 detected as constant");
    CHECK(xorbit_buf_non_constant_rbool(zeros, sizeof(zeros)) == XORBIT_RBOOL_FALSE,
          "all-0x00 rbool false");
    uint8_t ff[32];
    memset(ff, 0xFF, sizeof(ff));
    CHECK(xorbit_buf_is_constant(ff, sizeof(ff)), "all-0xFF detected as constant");
    uint8_t aa[32];
    memset(aa, 0xAA, sizeof(aa));
    CHECK(xorbit_buf_is_constant(aa, sizeof(aa)), "all-0xAA detected as constant");
    CHECK(xorbit_buf_is_constant(NULL, 32U), "NULL detected as constant");
    CHECK(xorbit_buf_is_constant(aa, 0U), "len=0 detected as constant");
    CHECK(xorbit_buf_is_constant(aa, 1U), "len=1 detected as constant");

    aa[31] = 0xABU;
    CHECK(!xorbit_buf_is_constant(aa, sizeof(aa)), "single diff byte at end is non-constant");
    CHECK(xorbit_buf_non_constant_rbool(aa, sizeof(aa)) == XORBIT_RBOOL_TRUE,
          "non-constant rbool true");
    aa[31] = 0xAAU;
    aa[0] = 0xABU;
    CHECK(!xorbit_buf_is_constant(aa, sizeof(aa)), "single diff byte at start is non-constant");
}

/* Mock hardware SHA-256 backends for dual verification tests */
static xorbit_err_t mock_hw_sha256_ok(const uint8_t *data, size_t len,
                                      uint8_t out[XORBIT_SHA256_DIGEST_SIZE]) {
    xorbit_sha256_sw_oneshot(data, len, out);
    return XORBIT_OK;
}

static xorbit_err_t mock_hw_sha256_bitflip(const uint8_t *data, size_t len,
                                           uint8_t out[XORBIT_SHA256_DIGEST_SIZE]) {
    xorbit_sha256_sw_oneshot(data, len, out);
    out[15] ^= 0x04U; /* Inject 1-bit fault */
    return XORBIT_OK;
}

static xorbit_err_t mock_hw_sha256_err(const uint8_t *data, size_t len,
                                       uint8_t out[XORBIT_SHA256_DIGEST_SIZE]) {
    (void)data;
    (void)len;
    (void)out;
    return XORBIT_ERR_SOURCE_FAILED;
}

static void test_dual_sha256_crosscheck(void) {
    const uint8_t msg[] = "dual-check-payload";
    uint8_t expected[XORBIT_SHA256_DIGEST_SIZE];
    uint8_t out[XORBIT_SHA256_DIGEST_SIZE];
    uint8_t zeros[XORBIT_SHA256_DIGEST_SIZE] = {0};

    xorbit_sha256_sw_oneshot(msg, sizeof(msg) - 1U, expected);

    /* Matching HW backend succeeds */
    xorbit_sha256_set_hw_backend(mock_hw_sha256_ok);
    memset(out, 0xCC, sizeof(out));
    CHECK(xorbit_sha256_verified(msg, sizeof(msg) - 1U, out) == XORBIT_OK,
          "dual verified match succeeds");
    CHECK(memcmp(out, expected, sizeof(expected)) == 0,
          "dual verified output matches expected");
    CHECK(xorbit_sha256_verify_digest(msg, sizeof(msg) - 1U, expected) == XORBIT_OK,
          "verify_digest matches expected");

    /* Wrong expected_sw rejected */
    uint8_t bad_expected[XORBIT_SHA256_DIGEST_SIZE];
    memcpy(bad_expected, expected, sizeof(expected));
    bad_expected[0] ^= 0x01U;
    CHECK(xorbit_sha256_verify_digest(msg, sizeof(msg) - 1U, bad_expected) == XORBIT_ERR_SHA256_MISMATCH,
          "verify_digest rejects mismatched SW digest");

    /* 1-bit flipped HW backend fails closed and zeroizes out */
    xorbit_sha256_set_hw_backend(mock_hw_sha256_bitflip);
    memset(out, 0xFF, sizeof(out));
    CHECK(xorbit_sha256_verified(msg, sizeof(msg) - 1U, out) == XORBIT_ERR_SHA256_MISMATCH,
          "dual verified detects 1-bit HW fault");
    CHECK(memcmp(out, zeros, sizeof(out)) == 0,
          "dual verified zeroizes out on mismatch");
    CHECK(xorbit_sha256_verify_digest(msg, sizeof(msg) - 1U, expected) == XORBIT_ERR_SHA256_MISMATCH,
          "verify_digest detects 1-bit HW fault");

    /* Failing HW backend propagates error */
    xorbit_sha256_set_hw_backend(mock_hw_sha256_err);
    CHECK(xorbit_sha256_verified(msg, sizeof(msg) - 1U, out) == XORBIT_ERR_SOURCE_FAILED,
          "dual verified propagates HW error");

    /* Invalid arguments */
    xorbit_sha256_set_hw_backend(NULL);
    CHECK(xorbit_sha256_verified(NULL, 5U, out) == XORBIT_ERR_INVALID_ARG,
          "verified rejects NULL data with len > 0");
    CHECK(xorbit_sha256_verified(msg, 5U, NULL) == XORBIT_ERR_INVALID_ARG,
          "verified rejects NULL out");
    CHECK(xorbit_sha256_verify_digest(msg, 5U, NULL) == XORBIT_ERR_INVALID_ARG,
          "verify_digest rejects NULL expected_sw");
}

int main(void) {
    test_nist_vectors();
    test_incremental_chunking();
    test_ct_equal_and_zeroize();
    test_dual_sha256_crosscheck();

    if (g_failures != 0) {
        fprintf(stderr, "test_sha256: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("test_sha256: ALL PASSED\n");
    return 0;
}
