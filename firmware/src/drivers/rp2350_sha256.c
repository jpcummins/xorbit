/*
 * RP2350 Hardware SHA-256 Accelerator Driver (0x400F8000) + RESETS Wipe
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "rp2350_sha256.h"

#include "hardware/regs/resets.h"
#include "hardware/regs/sha256.h"
#include "hardware/resets.h"
#include "hardware/structs/sha256.h"
#include <stdbool.h>
#include <string.h>

/* Bounded poll cap for WDATA_RDY and SUM_VLD (~57 cycles per 64-byte block on
 * RP2350; 65536 polls gives >1000x headroom while preventing unbounded hangs). */
#define RP2350_SHA256_MAX_POLLS 65536U

void rp2350_sha256_hw_wipe(void) {
    /* Assert and hold SHA-256 peripheral in hardware reset when idle so SUM0..7
     * and WDATA are wiped and inaccessible between hashes. */
    reset_block(RESETS_RESET_SHA256_BITS);
}

static bool hw_wait_csr_bits(uint32_t mask) {
    for (uint32_t poll = 0U; poll < RP2350_SHA256_MAX_POLLS; poll++) {
        if ((sha256_hw->csr & mask) != 0U) {
            return true;
        }
    }
    return false;
}

static bool hw_write_block(const uint8_t block[64]) {
    if (!hw_wait_csr_bits(SHA256_CSR_WDATA_RDY_BITS)) {
        return false;
    }
    for (size_t i = 0U; i < 16U; i++) {
        /* With BSWAP=0, write big-endian 32-bit words directly */
        uint32_t w = ((uint32_t)block[i * 4U + 0U] << 24) |
                     ((uint32_t)block[i * 4U + 1U] << 16) |
                     ((uint32_t)block[i * 4U + 2U] << 8)  |
                     ((uint32_t)block[i * 4U + 3U]);
        sha256_hw->wdata = w;
    }
    return true;
}

xorbit_err_t rp2350_sha256_hw_oneshot(const uint8_t *data, size_t len,
                                      uint8_t out[XORBIT_SHA256_DIGEST_SIZE]) {
    if (out == NULL) {
        return XORBIT_ERR_INVALID_ARG;
    }
    if (data == NULL && len > 0U) {
        xorbit_zeroize(out, XORBIT_SHA256_DIGEST_SIZE);
        return XORBIT_ERR_INVALID_ARG;
    }

    reset_block(RESETS_RESET_SHA256_BITS);
    unreset_block_wait(RESETS_RESET_SHA256_BITS);

    /* Start a fresh SHA-256 computation, BSWAP=0 (we pack big-endian words) */
    sha256_hw->csr = SHA256_CSR_START_BITS;

    uint8_t pad[64];
    xorbit_err_t err = XORBIT_OK;

    size_t offset = 0U;
    while (offset + 64U <= len) {
        if (!hw_write_block(&data[offset])) {
            err = XORBIT_ERR_SHA256_TIMEOUT;
            goto cleanup;
        }
        offset += 64U;
    }

    /* Final padding block(s) per FIPS 180-4 */
    size_t rem = len - offset;
    memset(pad, 0, sizeof(pad));
    if (rem > 0U) {
        memcpy(pad, &data[offset], rem);
    }
    pad[rem] = 0x80U;

    if (rem >= 56U) {
        if (!hw_write_block(pad)) {
            err = XORBIT_ERR_SHA256_TIMEOUT;
            goto cleanup;
        }
        memset(pad, 0, sizeof(pad));
    }

    uint64_t total_bits = (uint64_t)len * 8ULL;
    for (size_t i = 0U; i < 8U; i++) {
        pad[56U + i] = (uint8_t)(total_bits >> (56U - i * 8U));
    }
    if (!hw_write_block(pad)) {
        err = XORBIT_ERR_SHA256_TIMEOUT;
        goto cleanup;
    }

    /* Wait for final digest to become valid */
    if (!hw_wait_csr_bits(SHA256_CSR_SUM_VLD_BITS)) {
        err = XORBIT_ERR_SHA256_TIMEOUT;
        goto cleanup;
    }

    for (size_t i = 0U; i < 8U; i++) {
        uint32_t s = sha256_hw->sum[i];
        out[i * 4U + 0U] = (uint8_t)(s >> 24);
        out[i * 4U + 1U] = (uint8_t)(s >> 16);
        out[i * 4U + 2U] = (uint8_t)(s >> 8);
        out[i * 4U + 3U] = (uint8_t)(s);
    }

cleanup:
    xorbit_zeroize(pad, sizeof(pad));
    if (err != XORBIT_OK) {
        xorbit_zeroize(out, XORBIT_SHA256_DIGEST_SIZE);
    }
    /* Immediately wipe and hold hardware SUM0..7 and WDATA in reset */
    rp2350_sha256_hw_wipe();
    return err;
}
