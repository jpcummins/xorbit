/*
 * Microchip RNG90 I2C0 Transport Driver (GP4 SDA / GP5 SCL, Address 0x40)
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef XORBIT_RNG90_I2C_H
#define XORBIT_RNG90_I2C_H

#include "entropy/xorbit_entropy.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Initializes I2C0 on GP4 (SDA) and GP5 (SCL) with internal pull-ups enabled
 * (harmless alongside external 3.3k pull-ups on 3-board stack, and prevents
 * floating lines on 2-board stack without RNG90). */
void rng90_i2c_init(void);

/* Performs the DS40002499A 3.2.1 wake sequence and leaves the RNG90 awake:
 *   1. Wake transaction: Start -> matching device address 0x40 (write) ->
 *      expected NACK -> Stop at 100 kHz. The RNG90 exits sleep only when the
 *      transmitted address matches its configured address; a general-call /
 *      held-SDA wake pulse does not wake this part. If the RNG90 unexpectedly
 *      ACKs (already awake), it is first re-synchronized into sleep via word
 *      address 0x01 and the wake transaction is retried once.
 *   2. Waits the power-up interval t_PU >= 2.0 ms.
 *   3. Reads and validates the 4-byte wake token {0x04, 0x11, 0x33, 0x43}.
 * Returns XORBIT_OK with the device awake, or a negative xorbit_err_t:
 * RNG90_NACK (no clean address NACK / token read NACK), RNG90_TIMEOUT (bus
 * held low), RNG90_WAKE (wake token mismatch) -- always fail-closed.
 * Production code reaches this via rng90_probe() / rng90_get_random(); it is
 * exported for the bench `rng90-test` on-device wake-compliance test. */
xorbit_err_t rng90_wake(void);

/* Probes for the presence of the RNG90 at boot by performing the full
 * DS40002499A 3.2.1 wake sequence (Start -> 0x40 -> expected NACK -> Stop,
 * t_PU wait, then validation of the 4-byte wake token {0x04, 0x11, 0x33,
 * 0x43}) and immediately putting the RNG90 back to sleep (WordAddr=0x01) if
 * present. Returns true if a genuine RNG90 responded cleanly, false
 * otherwise. */
bool rng90_probe(void);

/* Acquires 32 fresh random bytes from the RNG90:
 *   Wake -> Verify wake token -> Random cmd (20 zero bytes) -> Poll/Read 35B
 *   -> Verify length + CRC-16 + status -> Sleep.
 * Transient wake/NACK/timeout/CRC faults are retried up to 3 times (including
 * immediately after rng90_probe() has put the device back to sleep).
 * Fail-closed: returns negative xorbit_err_t on any persistent fault. */
xorbit_err_t rng90_get_random(uint8_t rnd_out[XORBIT_RNG90_OUT_BYTES]);

/* Bench helper: acquires 32 random bytes optionally keeping device awake
 * between consecutive reads. */
xorbit_err_t rng90_get_random_ex(uint8_t rnd_out[XORBIT_RNG90_OUT_BYTES], bool keep_awake);

/* Sends Word Address 0x01 (Sleep) to put RNG90 into 130 nA low-power sleep. */
void rng90_sleep(void);

#ifdef __cplusplus
}
#endif

#endif /* XORBIT_RNG90_I2C_H */
