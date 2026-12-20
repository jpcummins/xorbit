/*
 * RP2350 Hardware SHA-256 Accelerator Driver (0x400F8000) + RESETS Wipe
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "rp2350_sha256.h"

#include "hardware/regs/resets.h"
#include "hardware/regs/sha256.h"
#include "hardware/resets.h"
#include "hardware/structs/sha256.h"
#include <string.h>

void rp2350_sha256_hw_wipe(void) {
    reset_block(RESETS_RESET_SHA256_BITS);
    unreset_block_wait(RESETS_RESET_SHA256_BITS);
}

static void hw_write_block(const uint8_t block[64]) {
    while ((sha256_hw->csr & SHA256_CSR_WDATA_RDY_BITS) == 0U) {
        /* Wait for peripheral to be ready for next 64-byte block */
    }
    for (size_t i = 0U; i < 16U; i++) {
        /* With BSWAP=0, write big-endian 32-bit words directly */
        uint32_t w = ((uint32_t)block[i * 4U + 0U] << 24) |
                     ((uint32_t)block[i * 4U + 1U] << 16) |
                     ((uint32_t)block[i * 4U + 2U] << 8)  |
                     ((uint32_t)block[i * 4U + 3U]);
        sha256_hw->wdata = w;
    }
}

xorbit_err_t rp2350_sha256_hw_oneshot(const uint8_t *data, size_t len,
                                      uint8_t out[XORBIT_SHA256_DIGEST_SIZE]) {
    if (out == NULL || (data == NULL && len > 0U)) {
        return XORBIT_ERR_INVALID_ARG;
    }

    rp2350_sha256_hw_wipe();

    /* Start a fresh SHA-256 computation, BSWAP=0 (we pack big-endian words) */
    sha256_hw->csr = SHA256_CSR_START_BITS;

    size_t offset = 0U;
    while (offset + 64U <= len) {
        hw_write_block(&data[offset]);
        offset += 64U;
    }

    /* Final padding block(s) per FIPS 180-4 */
    uint8_t pad[64];
    size_t rem = len - offset;
    memset(pad, 0, sizeof(pad));
    if (rem > 0U) {
        memcpy(pad, &data[offset], rem);
    }
    pad[rem] = 0x80U;

    if (rem >= 56U) {
        hw_write_block(pad);
        memset(pad, 0, sizeof(pad));
    }

    uint64_t total_bits = (uint64_t)len * 8ULL;
    for (size_t i = 0U; i < 8U; i++) {
        pad[56U + i] = (uint8_t)(total_bits >> (56U - i * 8U));
    }
    hw_write_block(pad);
    xorbit_zeroize(pad, sizeof(pad));

    /* Wait for final digest to become valid */
    while ((sha256_hw->csr & SHA256_CSR_SUM_VLD_BITS) == 0U) {
    }

    for (size_t i = 0U; i < 8U; i++) {
        uint32_t s = sha256_hw->sum[i];
        out[i * 4U + 0U] = (uint8_t)(s >> 24);
        out[i * 4U + 1U] = (uint8_t)(s >> 16);
        out[i * 4U + 2U] = (uint8_t)(s >> 8);
        out[i * 4U + 3U] = (uint8_t)(s);
    }

    /* Immediately wipe hardware SUM0..7 and WDATA registers */
    rp2350_sha256_hw_wipe();
    return XORBIT_OK;
}
