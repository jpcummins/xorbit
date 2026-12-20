/*
 * RP2350 Hardware SHA-256 Accelerator Driver (0x400F8000) + RESETS Wipe
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef XORBIT_RP2350_SHA256_H
#define XORBIT_RP2350_SHA256_H

#include "entropy/xorbit_entropy.h"
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Computes SHA-256 using the RP2350 hardware accelerator, then immediately
 * resets the SHA256 peripheral via RESETS to clear SUM0..7 and WDATA. */
xorbit_err_t rp2350_sha256_hw_oneshot(const uint8_t *data, size_t len,
                                      uint8_t out[XORBIT_SHA256_DIGEST_SIZE]);

/* Unconditionally resets the RP2350 SHA256 peripheral to wipe internal state. */
void rp2350_sha256_hw_wipe(void);

#ifdef __cplusplus
}
#endif

#endif /* XORBIT_RP2350_SHA256_H */
