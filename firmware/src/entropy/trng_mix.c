/*
 * xorbit-pi RP2350 Hardware TRNG Conditioning
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * Validates and conditions 96 bytes (4 x 192-bit EHR_DATA blocks) from the
 * RP2350 Arm TrustZone TRNG peripheral with domain-separated Dual HW+SW SHA-256:
 *   rp2350_digest = SHA-256("xorbit-pi rp2350-trng v1" || ehr_bytes[0..95])
 *
 * Fail-closed sanity checks before conditioning:
 *   - Rejects any 192-bit block whose bytes are all identical (catches all-0x00,
 *     all-0xFF, and stuck/unfilled buffers).
 *   - Rejects any duplicate pair among the 4 blocks (catches stuck EHR reads).
 */
#include "xorbit_entropy.h"
#include "xorbit_rcp.h"
#include <string.h>

static const char TRNG_DOMAIN_TAG[] = "xorbit-pi rp2350-trng v1";
#define TRNG_DOMAIN_TAG_LEN (sizeof(TRNG_DOMAIN_TAG) - 1U) /* 24 bytes */

xorbit_err_t xorbit_trng_condition(const uint8_t ehr_bytes[XORBIT_TRNG_RAW_BYTES],
                                   size_t ehr_len,
                                   uint8_t digest_out[XORBIT_SHA256_DIGEST_SIZE]) {
    if (digest_out == NULL) {
        return XORBIT_ERR_INVALID_ARG;
    }
    if (ehr_bytes == NULL || ehr_len != XORBIT_TRNG_RAW_BYTES) {
        xorbit_zeroize(digest_out, XORBIT_SHA256_DIGEST_SIZE);
        return XORBIT_ERR_INVALID_ARG;
    }

    /* Verify every 192-bit EHR block is non-constant (non-zero, non-0xFF, etc.) */
    volatile size_t blocks_checked = 0U;
    for (size_t b = 0U; b < XORBIT_TRNG_BLOCKS; b++) {
        const uint8_t *blk = &ehr_bytes[b * XORBIT_TRNG_BLOCK_BYTES];
        xorbit_rbool_t ok     = xorbit_buf_non_constant_rbool(blk, XORBIT_TRNG_BLOCK_BYTES);
        xorbit_rbool_t ok_rcp = xorbit_rcp_opaque_u32(ok);
        if (ok != XORBIT_RBOOL_TRUE) {
            xorbit_zeroize(digest_out, XORBIT_SHA256_DIGEST_SIZE);
            return XORBIT_ERR_TRNG_FAULT;
        }
        xorbit_rcp_btrue(ok_rcp);
        blocks_checked++;
    }
    xorbit_rcp_iequal(xorbit_rcp_opaque_u32((uint32_t)blocks_checked), XORBIT_TRNG_BLOCKS);

    /* Verify all 4 x 192-bit EHR blocks are pairwise distinct */
    volatile size_t pairs_checked = 0U;
    for (size_t i = 0U; i < XORBIT_TRNG_BLOCKS; i++) {
        for (size_t j = i + 1U; j < XORBIT_TRNG_BLOCKS; j++) {
            xorbit_rbool_t eq = xorbit_ct_equal_rbool(
                &ehr_bytes[i * XORBIT_TRNG_BLOCK_BYTES],
                &ehr_bytes[j * XORBIT_TRNG_BLOCK_BYTES],
                XORBIT_TRNG_BLOCK_BYTES);
            xorbit_rbool_t eq_rcp = xorbit_rcp_opaque_u32(eq);
            if (eq != XORBIT_RBOOL_FALSE) {
                xorbit_zeroize(digest_out, XORBIT_SHA256_DIGEST_SIZE);
                return XORBIT_ERR_TRNG_FAULT;
            }
            xorbit_rcp_bfalse(eq_rcp);
            pairs_checked++;
        }
    }
    xorbit_rcp_iequal(xorbit_rcp_opaque_u32((uint32_t)pairs_checked), 6U);

    uint8_t buf[TRNG_DOMAIN_TAG_LEN + XORBIT_TRNG_RAW_BYTES];
    memcpy(buf, TRNG_DOMAIN_TAG, TRNG_DOMAIN_TAG_LEN);
    memcpy(buf + TRNG_DOMAIN_TAG_LEN, ehr_bytes, XORBIT_TRNG_RAW_BYTES);

    xorbit_err_t err = xorbit_sha256_verified(buf, sizeof(buf), digest_out);
    xorbit_zeroize(buf, sizeof(buf));
    if (err != XORBIT_OK) {
        xorbit_zeroize(digest_out, XORBIT_SHA256_DIGEST_SIZE);
    }
    return err;
}
