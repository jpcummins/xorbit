/*
 * xorbit-pi Dual HW+SW SHA-256 Cross-Check
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * When a hardware SHA-256 backend is registered (mandatory on RP2350 targets),
 * every hash is computed independently in both software and hardware and
 * compared in constant time with RP2350 RCP hardening. Any mismatch immediately
 * fails closed with XORBIT_ERR_SHA256_MISMATCH.
 */
#include "xorbit_entropy.h"
#include "xorbit_rcp.h"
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

    xorbit_rbool_t hw_verified = XORBIT_RBOOL_FALSE;
    xorbit_sha256_hw_fn_t hw_fn = g_sha256_hw_fn;

#if XORBIT_HAS_RCP
    if (hw_fn == NULL) {
        xorbit_zeroize(sw_digest, sizeof(sw_digest));
        xorbit_zeroize(out, XORBIT_SHA256_DIGEST_SIZE);
        return XORBIT_ERR_SHA256_MISMATCH;
    }
#endif

    if (hw_fn != NULL) {
        uint8_t hw_digest[XORBIT_SHA256_DIGEST_SIZE];
        xorbit_err_t err = hw_fn(data, len, hw_digest);
        uint32_t err_rcp = xorbit_rcp_opaque_u32((uint32_t)err);
        if (err != XORBIT_OK) {
            xorbit_zeroize(sw_digest, sizeof(sw_digest));
            xorbit_zeroize(hw_digest, sizeof(hw_digest));
            xorbit_zeroize(out, XORBIT_SHA256_DIGEST_SIZE);
            return err;
        }
        xorbit_rcp_iequal(err_rcp, (uint32_t)XORBIT_OK);

        xorbit_rbool_t match     = xorbit_ct_equal_rbool(sw_digest, hw_digest,
                                                         XORBIT_SHA256_DIGEST_SIZE);
        xorbit_rbool_t match_rcp = xorbit_rcp_opaque_u32(match);
        xorbit_zeroize(hw_digest, sizeof(hw_digest));
        if (match != XORBIT_RBOOL_TRUE) {
            xorbit_zeroize(sw_digest, sizeof(sw_digest));
            xorbit_zeroize(out, XORBIT_SHA256_DIGEST_SIZE);
            return XORBIT_ERR_SHA256_MISMATCH;
        }
        xorbit_rcp_btrue(match_rcp);
        hw_verified = match_rcp;
    }

#if XORBIT_HAS_RCP
    /* On RP2350, assert hardware cross-check actually executed and passed
     * (prevents branch-skip over the hw_fn != NULL check). */
    xorbit_rcp_btrue(hw_verified);
#else
    (void)hw_verified;
#endif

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
    uint32_t err_rcp = xorbit_rcp_opaque_u32((uint32_t)err);
    if (err != XORBIT_OK) {
        xorbit_zeroize(check, sizeof(check));
        return err;
    }
    xorbit_rcp_iequal(err_rcp, (uint32_t)XORBIT_OK);

    xorbit_rbool_t match     = xorbit_ct_equal_rbool(check, expected_sw,
                                                     XORBIT_SHA256_DIGEST_SIZE);
    xorbit_rbool_t match_rcp = xorbit_rcp_opaque_u32(match);
    xorbit_zeroize(check, sizeof(check));
    if (match != XORBIT_RBOOL_TRUE) {
        return XORBIT_ERR_SHA256_MISMATCH;
    }
    xorbit_rcp_btrue(match_rcp);
    return XORBIT_OK;
}
