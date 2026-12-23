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
