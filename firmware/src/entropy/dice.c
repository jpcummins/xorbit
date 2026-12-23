/*
 * xorbit-pi Dice Entropy Validation & Streaming SHA-256
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * Accepts raw ASCII characters '1'..'6' (0x31..0x36) with no prefix and no
 * trailing newline, matching `printf '...' | sha256sum`, Coldcard, SeedSigner,
 * and ../xorbit. Enforces >= 100 rolls with no upper cap.
 */
#include "xorbit_entropy.h"
#include "xorbit_rcp.h"

void xorbit_dice_init(xorbit_dice_ctx_t *ctx) {
    if (ctx == NULL) {
        return;
    }
    xorbit_sha256_sw_init(&ctx->sha);
    ctx->roll_count   = 0U;
    ctx->invalid_seen = false;
}

xorbit_err_t xorbit_dice_add_char(xorbit_dice_ctx_t *ctx, char c) {
    if (ctx == NULL) {
        return XORBIT_ERR_INVALID_ARG;
    }
    if (c < '1' || c > '6') {
        ctx->invalid_seen = true;
        return XORBIT_ERR_DICE_CHAR;
    }
    uint8_t byte = (uint8_t)c;
    xorbit_sha256_sw_update(&ctx->sha, &byte, 1U);
    if (ctx->roll_count < UINT32_MAX) {
        ctx->roll_count++;
    }
    return XORBIT_OK;
}

xorbit_err_t xorbit_dice_add_face(xorbit_dice_ctx_t *ctx, uint8_t face_1_to_6) {
    if (face_1_to_6 < 1U || face_1_to_6 > 6U) {
        if (ctx != NULL) {
            ctx->invalid_seen = true;
        }
        return XORBIT_ERR_DICE_CHAR;
    }
    return xorbit_dice_add_char(ctx, (char)('0' + face_1_to_6));
}

xorbit_err_t xorbit_dice_update(xorbit_dice_ctx_t *ctx, const uint8_t *ascii_rolls, size_t len) {
    if (ctx == NULL || (ascii_rolls == NULL && len > 0U)) {
        return XORBIT_ERR_INVALID_ARG;
    }
    for (size_t i = 0U; i < len; i++) {
        xorbit_err_t err = xorbit_dice_add_char(ctx, (char)ascii_rolls[i]);
        if (err != XORBIT_OK) {
            return err;
        }
    }
    return XORBIT_OK;
}

xorbit_err_t xorbit_dice_final(xorbit_dice_ctx_t *ctx, uint8_t digest_out[XORBIT_SHA256_DIGEST_SIZE]) {
    if (ctx == NULL || digest_out == NULL) {
        return XORBIT_ERR_INVALID_ARG;
    }
    xorbit_rbool_t valid_ok     = xorbit_rbool_from_bool(!ctx->invalid_seen);
    xorbit_rbool_t valid_ok_rcp = xorbit_rcp_opaque_u32(valid_ok);
    xorbit_rbool_t count_ok     = xorbit_rbool_from_bool(ctx->roll_count >= XORBIT_MIN_DICE_ROLLS);
    xorbit_rbool_t count_ok_rcp = xorbit_rcp_opaque_u32(count_ok);

    if (ctx->invalid_seen) {
        xorbit_zeroize(ctx, sizeof(*ctx));
        xorbit_zeroize(digest_out, XORBIT_SHA256_DIGEST_SIZE);
        return XORBIT_ERR_DICE_CHAR;
    }
    if (ctx->roll_count < XORBIT_MIN_DICE_ROLLS) {
        xorbit_zeroize(ctx, sizeof(*ctx));
        xorbit_zeroize(digest_out, XORBIT_SHA256_DIGEST_SIZE);
        return XORBIT_ERR_DICE_TOO_FEW;
    }
    xorbit_rcp_b2and(valid_ok_rcp, count_ok_rcp);
    xorbit_sha256_sw_final(&ctx->sha, digest_out);
    xorbit_zeroize(ctx, sizeof(*ctx));
    return XORBIT_OK;
}

xorbit_err_t xorbit_dice_hash_buffer(const uint8_t *ascii_rolls, size_t len,
                                     uint8_t digest_out[XORBIT_SHA256_DIGEST_SIZE]) {
    if (ascii_rolls == NULL || digest_out == NULL) {
        return XORBIT_ERR_INVALID_ARG;
    }
    xorbit_rbool_t count_ok     = xorbit_rbool_from_bool(len >= XORBIT_MIN_DICE_ROLLS);
    xorbit_rbool_t count_ok_rcp = xorbit_rcp_opaque_u32(count_ok);
    if (len < XORBIT_MIN_DICE_ROLLS) {
        return XORBIT_ERR_DICE_TOO_FEW;
    }
    xorbit_rcp_btrue(count_ok_rcp);

    volatile size_t checked = 0U;
    for (size_t i = 0U; i < len; i++) {
        if (ascii_rolls[i] < (uint8_t)'1' || ascii_rolls[i] > (uint8_t)'6') {
            return XORBIT_ERR_DICE_CHAR;
        }
        checked++;
    }
    xorbit_rcp_iequal(xorbit_rcp_opaque_u32((uint32_t)checked), (uint32_t)len);
    return xorbit_sha256_verified(ascii_rolls, len, digest_out);
}
