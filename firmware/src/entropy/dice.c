/*
 * xorbit-pi Dice Entropy Validation & Dual-Verified SHA-256
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * Accepts raw ASCII characters '1'..'6' (0x31..0x36) with no prefix and no
 * trailing newline, matching `printf '...' | sha256sum`, Coldcard, and
 * SeedSigner. Enforces >= 100 rolls in the core (interactive UI buffers up to
 * UX_MAX_DICE_ROLLS for undo and Dual HW+SW SHA-256 verification).
 */
#include "xorbit_entropy.h"
#include "xorbit_rcp.h"

xorbit_err_t xorbit_dice_hash_buffer(const uint8_t *ascii_rolls, size_t len,
                                     uint8_t digest_out[XORBIT_SHA256_DIGEST_SIZE]) {
    if (digest_out == NULL) {
        return XORBIT_ERR_INVALID_ARG;
    }
    if (ascii_rolls == NULL) {
        xorbit_zeroize(digest_out, XORBIT_SHA256_DIGEST_SIZE);
        return XORBIT_ERR_INVALID_ARG;
    }

    xorbit_rbool_t count_ok     = xorbit_rbool_from_bool(len >= XORBIT_MIN_DICE_ROLLS);
    xorbit_rbool_t count_ok_rcp = xorbit_rcp_opaque_u32(count_ok);
    if (len < XORBIT_MIN_DICE_ROLLS) {
        xorbit_zeroize(digest_out, XORBIT_SHA256_DIGEST_SIZE);
        return XORBIT_ERR_DICE_TOO_FEW;
    }
    xorbit_rcp_btrue(count_ok_rcp);

    volatile size_t checked = 0U;
    for (size_t i = 0U; i < len; i++) {
        if (ascii_rolls[i] < (uint8_t)'1' || ascii_rolls[i] > (uint8_t)'6') {
            xorbit_zeroize(digest_out, XORBIT_SHA256_DIGEST_SIZE);
            return XORBIT_ERR_DICE_CHAR;
        }
        checked++;
    }
    xorbit_rcp_iequal(xorbit_rcp_opaque_u32((uint32_t)checked),
                      xorbit_rcp_opaque_u32((uint32_t)len));

    return xorbit_sha256_verified(ascii_rolls, len, digest_out);
}

/* Integer-only Pearson chi-squared test across 6 equiprobable bins (5 df):
 *   chi^2 = (6 / N) * sum(c_i^2) - N
 * Flag if any bin is empty (for N >= 99, p < 1e-7) or chi^2 > 26 (p < 0.0001):
 *   6 * sum(c_i^2) > N * (N + 26) */
static bool counts_fail_chi2_or_missing(const uint32_t counts[6], uint64_t total) {
    uint64_t sum_sq = 0ULL;
    for (size_t i = 0U; i < 6U; i++) {
        if (counts[i] == 0U) {
            return true;
        }
        uint64_t c = (uint64_t)counts[i];
        sum_sq += c * c;
    }
    return (6ULL * sum_sq) > (total * (total + 26ULL));
}

xorbit_dice_quality_t xorbit_dice_check_quality(const uint8_t *ascii_rolls, size_t len) {
    if (ascii_rolls == NULL || len < XORBIT_MIN_DICE_ROLLS) {
        return XORBIT_DICE_QUALITY_INVALID;
    }

    uint32_t face_counts[6] = {0};
    uint32_t step_counts[6] = {0};
    uint8_t  prev_face      = 0U;
    xorbit_dice_quality_t result = XORBIT_DICE_QUALITY_OK;

    for (size_t i = 0U; i < len; i++) {
        if (ascii_rolls[i] < (uint8_t)'1' || ascii_rolls[i] > (uint8_t)'6') {
            result = XORBIT_DICE_QUALITY_INVALID;
            goto cleanup;
        }
        uint8_t face = (uint8_t)(ascii_rolls[i] - (uint8_t)'1');
        face_counts[face]++;
        if (i > 0U) {
            uint8_t step = (uint8_t)((face + 6U - prev_face) % 6U);
            step_counts[step]++;
        }
        prev_face = face;
    }

    if (counts_fail_chi2_or_missing(face_counts, (uint64_t)len)) {
        result = XORBIT_DICE_QUALITY_SKEWED;
    } else if (counts_fail_chi2_or_missing(step_counts, (uint64_t)(len - 1U))) {
        result = XORBIT_DICE_QUALITY_PATTERNED;
    }

cleanup:
    xorbit_zeroize(face_counts, sizeof(face_counts));
    xorbit_zeroize(step_counts, sizeof(step_counts));
    xorbit_zeroize(&prev_face, sizeof(prev_face));
    return result;
}
