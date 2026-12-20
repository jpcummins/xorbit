/*
 * Xorbit-Pi RP2350 Hardware TRNG Conditioning
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * Conditions 96 bytes (4 x 192-bit EHR_DATA blocks) from the RP2350 Arm
 * TrustZone TRNG peripheral with domain-separated Dual HW+SW SHA-256:
 *   rp2350_digest = SHA-256("Xorbit-Pi rp2350-trng v1" || ehr_bytes[0..95])
 */
#include "xorbit_entropy.h"
#include <string.h>

static const char TRNG_DOMAIN_TAG[] = "Xorbit-Pi rp2350-trng v1";
#define TRNG_DOMAIN_TAG_LEN (sizeof(TRNG_DOMAIN_TAG) - 1U) /* 24 bytes */

xorbit_err_t xorbit_trng_condition(const uint8_t ehr_bytes[XORBIT_TRNG_RAW_BYTES],
                                   size_t ehr_len,
                                   uint8_t digest_out[XORBIT_SHA256_DIGEST_SIZE]) {
    if (ehr_bytes == NULL || digest_out == NULL || ehr_len != XORBIT_TRNG_RAW_BYTES) {
        return XORBIT_ERR_INVALID_ARG;
    }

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
