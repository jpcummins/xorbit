/*
 * Microchip RNG90 Protocol Framing & CRC-16 (Pure-C, Host-Testable)
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * Reference: Microchip RNG90 Datasheet (DS40002499A).
 */
#ifndef XORBIT_RNG90_PROTO_H
#define XORBIT_RNG90_PROTO_H

#include "entropy/xorbit_entropy.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* I2C address & word addresses (DS40002499A) */
#define RNG90_I2C_ADDR            0x40U
#define RNG90_WORD_ADDR_RESET     0x00U
#define RNG90_WORD_ADDR_SLEEP     0x01U
#define RNG90_WORD_ADDR_IDLE      0x02U
#define RNG90_WORD_ADDR_COMMAND   0x03U

/* Random command constants */
#define RNG90_OPCODE_RANDOM       0x16U
#define RNG90_RANDOM_INPUT_LEN    20U
#define RNG90_RANDOM_CMD_COUNT    0x1BU /* 1(count)+1(op)+1(p1)+2(p2)+20(in)+2(crc) = 27 */
#define RNG90_RANDOM_TX_LEN       28U   /* 1(word_addr) + 27(cmd packet) */
#define RNG90_WAKE_RSP_LEN        4U
#define RNG90_RANDOM_RSP_LEN      35U   /* 1(count=0x23) + 32(random) + 2(crc) */
#define RNG90_ERR_RSP_LEN         4U    /* 1(count=0x04) + 1(status) + 2(crc) */

/* Status codes returned in 4-byte status packets */
#define RNG90_STATUS_SUCCESS      0x00U
#define RNG90_STATUS_PARSE_ERR    0x03U
#define RNG90_STATUS_SELFTEST_ERR 0x07U
#define RNG90_STATUS_HEALTH_ERR   0x08U
#define RNG90_STATUS_EXEC_ERR     0x0FU
#define RNG90_STATUS_AFTER_WAKE   0x11U
#define RNG90_STATUS_CRC_ERR      0xFFU

/* Computes Microchip CryptoAuthentication CRC-16 (poly 0x8005, init 0x0000,
 * LSB-first per byte) and writes little-endian [crc_lo, crc_hi] to crc_out. */
uint16_t rng90_crc16(const uint8_t *data, size_t len);
void     rng90_crc16_bytes(const uint8_t *data, size_t len, uint8_t crc_out[2]);

/* Validates the 4-byte wake status packet: {0x04, 0x11, 0x33, 0x43}. */
bool rng90_check_wake_token(const uint8_t rsp[RNG90_WAKE_RSP_LEN]);

/* Builds the 28-byte I2C transmit buffer for a fresh Random command with
 * twenty 0x00 input bytes (never passing dice or TRNG data into RNG90). */
void rng90_build_random_cmd(uint8_t tx_out[RNG90_RANDOM_TX_LEN]);

/* Parses and validates a response packet read from the RNG90 after Random:
 * - Checks length byte (0x23 for 32-byte random output, or 0x04 for status error)
 * - Verifies CRC-16 over packet[0 .. count-3]
 * - Maps 4-byte status errors (0x07, 0x08, 0x03, 0x0F, etc.) to fail-closed codes
 * - Extracts 32-byte random output into rnd_out on success. */
xorbit_err_t rng90_parse_random_rsp(const uint8_t *rsp, size_t rsp_len,
                                    uint8_t rnd_out[XORBIT_RNG90_OUT_BYTES]);

#ifdef __cplusplus
}
#endif

#endif /* XORBIT_RNG90_PROTO_H */
