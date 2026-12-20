/*
 * Xorbit-Pi Dual HW+SW SHA-256 Cross-Check
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * When a hardware SHA-256 backend is registered (RP2350 target), every hash is
 * computed independently in both software and hardware and compared in constant
 * time. Any mismatch immediately fails closed with XORBIT_ERR_SHA256_MISMATCH.
 */
#include "xorbit_entropy.h"
#include <string.h>

static xorbit_sha256_hw_fn_t g_sha256_hw_fn = NULL;

void xorbit_sha256_set_hw_backend(xorbit_sha256_hw_fn_t fn) {
    g_sha256_hw_fn = fn;
}

xorbit_err_t xorbit_sha256_verified(const uint8_t *data, size_t len,
                                    uint8_t out[XORBIT_SHA256_DIGEST_SIZE]) {
    if (out == NULL || (data == NULL && len > 0U)) {
        return XORBIT_ERR_INVALID_ARG;
    }

    uint8_t sw_digest[XORBIT_SHA256_DIGEST_SIZE];
    xorbit_sha256_sw_oneshot(data, len, sw_digest);

    if (g_sha256_hw_fn != NULL) {
        uint8_t hw_digest[XORBIT_SHA256_DIGEST_SIZE];
        xorbit_err_t err = g_sha256_hw_fn(data, len, hw_digest);
        if (err != XORBIT_OK) {
            xorbit_zeroize(sw_digest, sizeof(sw_digest));
            xorbit_zeroize(hw_digest, sizeof(hw_digest));
            return err;
        }
        bool match = xorbit_ct_equal(sw_digest, hw_digest, XORBIT_SHA256_DIGEST_SIZE);
        xorbit_zeroize(hw_digest, sizeof(hw_digest));
        if (!match) {
            xorbit_zeroize(sw_digest, sizeof(sw_digest));
            xorbit_zeroize(out, XORBIT_SHA256_DIGEST_SIZE);
            return XORBIT_ERR_SHA256_MISMATCH;
        }
    }

    memcpy(out, sw_digest, XORBIT_SHA256_DIGEST_SIZE);
    xorbit_zeroize(sw_digest, sizeof(sw_digest));
    return XORBIT_OK;
}

xorbit_err_t xorbit_sha256_verify_digest(const uint8_t *data, size_t len,
                                         const uint8_t expected_sw[XORBIT_SHA256_DIGEST_SIZE]) {
    if (expected_sw == NULL || (data == NULL && len > 0U)) {
        return XORBIT_ERR_INVALID_ARG;
    }

    uint8_t check[XORBIT_SHA256_DIGEST_SIZE];
    xorbit_err_t err = xorbit_sha256_verified(data, len, check);
    if (err != XORBIT_OK) {
        xorbit_zeroize(check, sizeof(check));
        return err;
    }

    bool match = xorbit_ct_equal(check, expected_sw, XORBIT_SHA256_DIGEST_SIZE);
    xorbit_zeroize(check, sizeof(check));
    return match ? XORBIT_OK : XORBIT_ERR_SHA256_MISMATCH;
}
