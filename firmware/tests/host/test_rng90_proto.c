/*
 * Host Unit Tests: Microchip RNG90 Protocol Framing & CRC-16 (DS40002499A)
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "drivers/rng90_proto.h"

#include <stdio.h>
#include <string.h>

static int g_failures = 0;

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, (msg)); \
        g_failures++; \
    } \
} while (0)

static void test_crc16_and_wake_token(void) {
    /* Microchip CryptoAuthentication standard wake packet: {0x04, 0x11, 0x33, 0x43}
     * CRC-16 over {0x04, 0x11} must be 0x4333 -> little-endian {0x33, 0x43}. */
    const uint8_t wake_body[2] = {0x04U, 0x11U};
    uint16_t crc = rng90_crc16(wake_body, sizeof(wake_body));
    CHECK(crc == 0x4333U, "CRC-16({0x04, 0x11}) == 0x4333");

    uint8_t crc_bytes[2];
    rng90_crc16_bytes(wake_body, sizeof(wake_body), crc_bytes);
    CHECK(crc_bytes[0] == 0x33U && crc_bytes[1] == 0x43U, "CRC-16 LE bytes == {0x33, 0x43}");

    const uint8_t good_wake[RNG90_WAKE_RSP_LEN] = {0x04U, 0x11U, 0x33U, 0x43U};
    CHECK(rng90_check_wake_token(good_wake), "valid wake token accepted");
    CHECK(!rng90_check_wake_token(NULL), "NULL wake token rejected");

    for (size_t i = 0U; i < RNG90_WAKE_RSP_LEN; i++) {
        uint8_t bad_wake[RNG90_WAKE_RSP_LEN];
        memcpy(bad_wake, good_wake, sizeof(bad_wake));
        bad_wake[i] ^= 0x01U;
        CHECK(!rng90_check_wake_token(bad_wake), "single-bit flipped wake token rejected");
    }
}

static void test_build_random_cmd(void) {
    uint8_t tx[RNG90_RANDOM_TX_LEN];
    memset(tx, 0xAA, sizeof(tx));
    rng90_build_random_cmd(tx);

    CHECK(tx[0] == RNG90_WORD_ADDR_COMMAND, "WordAddr == 0x03");
    CHECK(tx[1] == RNG90_RANDOM_CMD_COUNT,  "Count == 0x1B (27)");
    CHECK(tx[2] == RNG90_OPCODE_RANDOM,     "OpCode == 0x16");
    CHECK(tx[3] == 0x00U, "Param1 == 0x00");
    CHECK(tx[4] == 0x00U, "Param2 LSB == 0x00");
    CHECK(tx[5] == 0x00U, "Param2 MSB == 0x00");

    /* Verify all 20 input bytes are strictly 0x00 (preserves source independence) */
    for (size_t i = 6U; i < 26U; i++) {
        CHECK(tx[i] == 0x00U, "Random input byte is 0x00");
    }

    /* Verify trailing CRC-16 covers bytes [1..25] */
    uint8_t expected_crc[2];
    rng90_crc16_bytes(&tx[1], 25U, expected_crc);
    CHECK(tx[26] == expected_crc[0] && tx[27] == expected_crc[1], "Random cmd CRC-16 valid");
}

static void test_parse_valid_random_rsp(void) {
    uint8_t rsp[RNG90_RANDOM_RSP_LEN];
    rsp[0] = RNG90_RANDOM_RSP_LEN; /* 0x23 */
    for (size_t i = 0U; i < XORBIT_RNG90_OUT_BYTES; i++) {
        rsp[1U + i] = (uint8_t)(0x10U + i * 7U);
    }
    rng90_crc16_bytes(rsp, RNG90_RANDOM_RSP_LEN - 2U, &rsp[RNG90_RANDOM_RSP_LEN - 2U]);

    uint8_t rnd[XORBIT_RNG90_OUT_BYTES];
    memset(rnd, 0, sizeof(rnd));
    CHECK(rng90_parse_random_rsp(rsp, sizeof(rsp), rnd) == XORBIT_OK,
          "valid 35-byte Random response accepted");
    CHECK(memcmp(rnd, &rsp[1], XORBIT_RNG90_OUT_BYTES) == 0,
          "parsed 32-byte payload matches exactly");

    /* Flip 1 bit in payload -> CRC error + zeroized output */
    uint8_t bad_rsp[RNG90_RANDOM_RSP_LEN];
    uint8_t zeros[XORBIT_RNG90_OUT_BYTES] = {0};
    memcpy(bad_rsp, rsp, sizeof(rsp));
    bad_rsp[17] ^= 0x08U;
    memset(rnd, 0xFF, sizeof(rnd));
    CHECK(rng90_parse_random_rsp(bad_rsp, sizeof(bad_rsp), rnd) == XORBIT_ERR_RNG90_CRC,
          "payload bitflip triggers CRC error");
    CHECK(memcmp(rnd, zeros, sizeof(rnd)) == 0, "rnd_out zeroized on CRC failure");

    /* Flip 1 bit in CRC -> CRC error */
    memcpy(bad_rsp, rsp, sizeof(rsp));
    bad_rsp[34] ^= 0x01U;
    CHECK(rng90_parse_random_rsp(bad_rsp, sizeof(bad_rsp), rnd) == XORBIT_ERR_RNG90_CRC,
          "CRC bitflip triggers CRC error");

    /* Wrong count byte or truncated length -> LEN error */
    memcpy(bad_rsp, rsp, sizeof(rsp));
    bad_rsp[0] = 0x22U;
    CHECK(rng90_parse_random_rsp(bad_rsp, sizeof(bad_rsp), rnd) == XORBIT_ERR_RNG90_LEN,
          "wrong count byte rejected with LEN error");
    CHECK(rng90_parse_random_rsp(rsp, 34U, rnd) == XORBIT_ERR_RNG90_LEN,
          "truncated response buffer rejected with LEN error");

    /* Degenerate constant-byte payload (all-0x00, all-0xFF, constant 0x5A) even
     * with valid CRC-16 must fail closed with HEALTH error and zeroize rnd_out. */
    static const uint8_t CONST_BYTES[] = {0x00U, 0xFFU, 0x5AU};
    for (size_t i = 0U; i < sizeof(CONST_BYTES); i++) {
        uint8_t const_rsp[RNG90_RANDOM_RSP_LEN];
        const_rsp[0] = RNG90_RANDOM_RSP_LEN;
        memset(&const_rsp[1], CONST_BYTES[i], XORBIT_RNG90_OUT_BYTES);
        rng90_crc16_bytes(const_rsp, RNG90_RANDOM_RSP_LEN - 2U,
                          &const_rsp[RNG90_RANDOM_RSP_LEN - 2U]);
        memset(rnd, 0xEE, sizeof(rnd));
        CHECK(rng90_parse_random_rsp(const_rsp, sizeof(const_rsp), rnd) == XORBIT_ERR_RNG90_HEALTH,
              "constant-byte RNG90 payload rejected with HEALTH error");
        CHECK(memcmp(rnd, zeros, sizeof(rnd)) == 0,
              "rnd_out zeroized on constant-byte RNG90 payload");
    }
}

static void check_status_error_packet(uint8_t status_code, xorbit_err_t expected_err, const char *label) {
    uint8_t pkt[RNG90_ERR_RSP_LEN];
    pkt[0] = RNG90_ERR_RSP_LEN; /* 0x04 */
    pkt[1] = status_code;
    rng90_crc16_bytes(pkt, 2U, &pkt[2]);

    uint8_t rnd[XORBIT_RNG90_OUT_BYTES];
    uint8_t zeros[XORBIT_RNG90_OUT_BYTES] = {0};
    memset(rnd, 0xCC, sizeof(rnd));
    CHECK(rng90_parse_random_rsp(pkt, sizeof(pkt), rnd) == expected_err, label);
    CHECK(memcmp(rnd, zeros, sizeof(rnd)) == 0, "rnd_out zeroized on 4-byte status error");

    /* Corrupt CRC on 4-byte status packet -> must return CRC error and wipe rnd_out */
    pkt[3] ^= 0x01U;
    memset(rnd, 0xCC, sizeof(rnd));
    CHECK(rng90_parse_random_rsp(pkt, sizeof(pkt), rnd) == XORBIT_ERR_RNG90_CRC,
          "corrupted 4-byte error packet returns CRC error");
    CHECK(memcmp(rnd, zeros, sizeof(rnd)) == 0, "rnd_out zeroized on bad 4-byte CRC");
}

static void test_parse_error_status_packets(void) {
    check_status_error_packet(RNG90_STATUS_SELFTEST_ERR, XORBIT_ERR_RNG90_SELFTEST, "status 0x07 -> SELFTEST");
    check_status_error_packet(RNG90_STATUS_HEALTH_ERR,   XORBIT_ERR_RNG90_HEALTH,   "status 0x08 -> HEALTH");
    check_status_error_packet(RNG90_STATUS_CRC_ERR,      XORBIT_ERR_RNG90_CRC,      "status 0xFF -> CRC");
    check_status_error_packet(RNG90_STATUS_PARSE_ERR,    XORBIT_ERR_RNG90_EXEC,     "status 0x03 -> EXEC");
    check_status_error_packet(RNG90_STATUS_EXEC_ERR,     XORBIT_ERR_RNG90_EXEC,     "status 0x0F -> EXEC");

    /* Invalid args (zeroizes rnd_out when non-NULL) */
    uint8_t buf[4] = {0};
    uint8_t rnd[XORBIT_RNG90_OUT_BYTES];
    uint8_t zeros[XORBIT_RNG90_OUT_BYTES] = {0};
    memset(rnd, 0xAA, sizeof(rnd));
    CHECK(rng90_parse_random_rsp(NULL, 35U, rnd) == XORBIT_ERR_INVALID_ARG, "NULL rsp rejected");
    CHECK(memcmp(rnd, zeros, sizeof(rnd)) == 0, "rnd_out zeroized on NULL rsp");
    CHECK(rng90_parse_random_rsp(buf, 35U, NULL) == XORBIT_ERR_INVALID_ARG, "NULL rnd_out rejected");
    memset(rnd, 0xAA, sizeof(rnd));
    CHECK(rng90_parse_random_rsp(buf, 3U, rnd) == XORBIT_ERR_INVALID_ARG, "rsp_len < 4 rejected");
    CHECK(memcmp(rnd, zeros, sizeof(rnd)) == 0, "rnd_out zeroized on rsp_len < 4");
}

int main(void) {
    test_crc16_and_wake_token();
    test_build_random_cmd();
    test_parse_valid_random_rsp();
    test_parse_error_status_packets();

    if (g_failures != 0) {
        fprintf(stderr, "test_rng90_proto: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("test_rng90_proto: ALL PASSED\n");
    return 0;
}
