/*
 * Microchip RNG90 Protocol Framing & CRC-16 (Pure-C, Host-Testable)
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "rng90_proto.h"
#include "entropy/xorbit_rcp.h"
#include <string.h>

uint16_t rng90_crc16(const uint8_t *data, size_t len) {
    uint16_t crc = 0x0000U;
    if (data == NULL) {
        return crc;
    }

    for (size_t i = 0U; i < len; i++) {
        uint8_t byte = data[i];
        for (uint8_t bit = 0U; bit < 8U; bit++) {
            uint8_t data_bit = (uint8_t)(((unsigned int)byte >> bit) & 1U);
            uint8_t crc_bit  = (uint8_t)(((unsigned int)crc >> 15) & 1U);
            crc = (uint16_t)(crc << 1);
            if (data_bit != crc_bit) {
                crc ^= 0x8005U;
            }
        }
    }
    return crc;
}

void rng90_crc16_bytes(const uint8_t *data, size_t len, uint8_t crc_out[2]) {
    uint16_t crc = rng90_crc16(data, len);
    crc_out[0] = (uint8_t)(crc & 0xFFU);
    crc_out[1] = (uint8_t)((crc >> 8) & 0xFFU);
}

bool rng90_check_wake_token(const uint8_t rsp[RNG90_WAKE_RSP_LEN]) {
    if (rsp == NULL) {
        return false;
    }
    /* Standard Microchip wake response: Count=0x04, Status=0x11, CRC16=0x33,0x43 */
    static const uint8_t EXPECTED[RNG90_WAKE_RSP_LEN] = {
        0x04U, RNG90_STATUS_AFTER_WAKE, 0x33U, 0x43U
    };
    xorbit_rbool_t ok = xorbit_ct_equal_rbool(rsp, EXPECTED, RNG90_WAKE_RSP_LEN);
    return (ok == XORBIT_RBOOL_TRUE);
}

void rng90_build_random_cmd(uint8_t tx_out[RNG90_RANDOM_TX_LEN]) {
    if (tx_out == NULL) {
        return;
    }
    memset(tx_out, 0, RNG90_RANDOM_TX_LEN);

    tx_out[0] = RNG90_WORD_ADDR_COMMAND; /* 0x03 */
    tx_out[1] = RNG90_RANDOM_CMD_COUNT;  /* 0x1B (27 bytes) */
    tx_out[2] = RNG90_OPCODE_RANDOM;     /* 0x16 */
    tx_out[3] = 0x00U;                   /* Param1 */
    tx_out[4] = 0x00U;                   /* Param2 LSB */
    tx_out[5] = 0x00U;                   /* Param2 MSB */
    /* tx_out[6..25] = twenty 0x00 input bytes (already zeroed) */

    /* CRC-16 is computed over Count..Data (bytes 1..25, length 25) */
    rng90_crc16_bytes(&tx_out[1], 25U, &tx_out[26]);
}

xorbit_err_t rng90_parse_random_rsp(const uint8_t *rsp, size_t rsp_len,
                                    uint8_t rnd_out[XORBIT_RNG90_OUT_BYTES]) {
    if (rnd_out == NULL) {
        return XORBIT_ERR_INVALID_ARG;
    }
    if (rsp == NULL || rsp_len < RNG90_ERR_RSP_LEN) {
        xorbit_zeroize(rnd_out, XORBIT_RNG90_OUT_BYTES);
        return XORBIT_ERR_INVALID_ARG;
    }

    uint8_t count      = rsp[0];
    uint32_t count_rcp = xorbit_rcp_opaque_u32((uint32_t)count);

    /* 4-byte error/status packet from RNG90 */
    if (count == RNG90_ERR_RSP_LEN) {
        xorbit_zeroize(rnd_out, XORBIT_RNG90_OUT_BYTES);
        uint8_t expected_crc[2];
        rng90_crc16_bytes(rsp, 2U, expected_crc);
        xorbit_rbool_t err_crc = xorbit_ct_equal_rbool(&rsp[2], expected_crc, 2U);
        if (err_crc != XORBIT_RBOOL_TRUE) {
            return XORBIT_ERR_RNG90_CRC;
        }
        uint8_t status = rsp[1];
        switch (status) {
            case RNG90_STATUS_SELFTEST_ERR:
                return XORBIT_ERR_RNG90_SELFTEST;
            case RNG90_STATUS_HEALTH_ERR:
                return XORBIT_ERR_RNG90_HEALTH;
            case RNG90_STATUS_CRC_ERR:
                return XORBIT_ERR_RNG90_CRC;
            case RNG90_STATUS_PARSE_ERR:
            case RNG90_STATUS_EXEC_ERR:
            default:
                return XORBIT_ERR_RNG90_EXEC;
        }
    }

    /* Valid 35-byte Random response packet */
    xorbit_rbool_t len_ok     = xorbit_rbool_from_bool(rsp_len >= RNG90_RANDOM_RSP_LEN);
    xorbit_rbool_t len_ok_rcp = xorbit_rcp_opaque_u32(len_ok);
    if (count != RNG90_RANDOM_RSP_LEN || rsp_len < RNG90_RANDOM_RSP_LEN) {
        xorbit_zeroize(rnd_out, XORBIT_RNG90_OUT_BYTES);
        return XORBIT_ERR_RNG90_LEN;
    }
    xorbit_rcp_iequal(count_rcp, (uint32_t)RNG90_RANDOM_RSP_LEN);
    xorbit_rcp_btrue(len_ok_rcp);

    uint8_t expected_crc[2];
    rng90_crc16_bytes(rsp, RNG90_RANDOM_RSP_LEN - 2U, expected_crc);
    xorbit_rbool_t crc_ok     = xorbit_ct_equal_rbool(&rsp[RNG90_RANDOM_RSP_LEN - 2U],
                                                      expected_crc, 2U);
    xorbit_rbool_t crc_ok_rcp = xorbit_rcp_opaque_u32(crc_ok);
    if (crc_ok != XORBIT_RBOOL_TRUE) {
        xorbit_zeroize(rnd_out, XORBIT_RNG90_OUT_BYTES);
        return XORBIT_ERR_RNG90_CRC;
    }
    xorbit_rcp_btrue(crc_ok_rcp);
    xorbit_rcp_iequal(count_rcp, (uint32_t)RNG90_RANDOM_RSP_LEN);

    /* Reject degenerate constant-byte payloads (all-0x00, all-0xFF, etc.) so a
     * stuck or faulty RNG90 can never silently degrade 3-Source XOR to 2-Source. */
    xorbit_rbool_t nc_ok     = xorbit_buf_non_constant_rbool(&rsp[1], XORBIT_RNG90_OUT_BYTES);
    xorbit_rbool_t nc_ok_rcp = xorbit_rcp_opaque_u32(nc_ok);
    if (nc_ok != XORBIT_RBOOL_TRUE) {
        xorbit_zeroize(rnd_out, XORBIT_RNG90_OUT_BYTES);
        return XORBIT_ERR_RNG90_HEALTH;
    }
    xorbit_rcp_btrue(nc_ok_rcp);

    memcpy(rnd_out, &rsp[1], XORBIT_RNG90_OUT_BYTES);
    return XORBIT_OK;
}
