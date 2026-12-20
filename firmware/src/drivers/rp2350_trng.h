/*
 * RP2350 Direct Hardware TRNG Driver (0x400F0000, Datasheet §12.12)
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * Accesses Arm TrustZone TRNG directly with trng_debug_control = 0 so all
 * three hardware health tests (Von Neumann, CRNGT, Autocorrelation) remain
 * active. Never uses pico_rand.
 */
#ifndef XORBIT_RP2350_TRNG_H
#define XORBIT_RP2350_TRNG_H

#include "entropy/xorbit_entropy.h"
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Resets and initializes the RP2350 TRNG with all hardware health checks enabled. */
void rp2350_trng_reset(void);

/* Collects 4 consecutive valid 192-bit EHR_DATA[0..5] blocks (96 bytes total)
 * with all hardware health checks active (trng_debug_control = 0). Per RP2350
 * Datasheet §12.12.4, discarded health-check runs are reset and re-collected up
 * to a bounded retry limit; persistent faults or timeouts fail closed. */
xorbit_err_t rp2350_trng_read_blocks(uint8_t ehr_out[XORBIT_TRNG_RAW_BYTES]);

/* Collects arbitrary number of raw bytes (for pico-bench statistical testing). */
xorbit_err_t rp2350_trng_read_raw(uint8_t *out, size_t len);

/* Collects a single 32-bit random word (for non-cryptographic UX quiz shuffling). */
xorbit_err_t rp2350_trng_read_u32(uint32_t *out);

#ifdef __cplusplus
}
#endif

#endif /* XORBIT_RP2350_TRNG_H */
