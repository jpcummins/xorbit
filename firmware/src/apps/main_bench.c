/*
 * xorbit-pi Bench & Hardware Bring-Up Firmware (pico-bench)
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * Links the exact unmodified production entropy and driver .c files and
 * exposes a USB CDC serial CLI for hardware bring-up and statistical testing:
 *   selftest
 *   trng-raw <bytes>
 *   trng-restart <N> <B>
 *   rng90-raw <bytes> [sleep|awake]
 *   combined <bytes>
 */
#include "drivers/display.h"
#include "drivers/input.h"
#include "drivers/rng90_i2c.h"
#include "drivers/rp2350_sha256.h"
#include "drivers/rp2350_trng.h"
#include "entropy/xorbit_entropy.h"
#include "security/harden.h"

#include "pico/stdlib.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void cmd_selftest(void) {
    printf("=== xorbit-pi BENCH SELFTEST ===\n");

    /* 1. Dual HW+SW SHA-256 test ("abc") */
    uint8_t digest[XORBIT_SHA256_DIGEST_SIZE];
    xorbit_err_t err = xorbit_sha256_verified((const uint8_t *)"abc", 3U, digest);
    printf("Dual SHA-256: %s (err=%d)\n", (err == XORBIT_OK) ? "PASS" : "FAIL", (int)err);

    /* 2. RP2350 TRNG 4x192-bit block read with health checks enabled */
    uint8_t trng_raw[XORBIT_TRNG_RAW_BYTES];
    err = rp2350_trng_read_blocks(trng_raw);
    printf("RP2350 TRNG : %s (err=%d)\n", (err == XORBIT_OK) ? "PASS" : "FAIL", (int)err);

    /* 3. Optional RNG90 Random (includes Wake + CRC) then probe if needed.
     * Avoid rng90_probe() immediately followed by Random: probe puts the chip
     * back to sleep, and the back-to-back sleep->wake used to NACK. */
    uint8_t rnd[XORBIT_RNG90_OUT_BYTES];
    err = rng90_get_random(rnd);
    bool present = (err == XORBIT_OK);
    if (!present) {
        present = rng90_probe();
    }
    printf("RNG90 Probe : %s\n", present ? "PRESENT (0x40)" : "ABSENT");
    if (present) {
        if (err != XORBIT_OK) {
            err = rng90_get_random(rnd);
        }
        printf("RNG90 Random: %s (err=%d)\n", (err == XORBIT_OK) ? "PASS" : "FAIL", (int)err);
        xorbit_zeroize(rnd, sizeof(rnd));
    }

    /* 4. Display & input */
    printf("Board       : %s (%dx%d, profile=%s, bl=%u%%)\n",
           display_board_name(), display_width(), display_height(),
           display_profile_name(display_get_profile()),
           (unsigned)display_get_brightness());
    printf("Input Mask  : 0x%02X\n", (unsigned)input_read_raw_mask());
    printf("=== SELFTEST DONE ===\n");
    xorbit_zeroize(trng_raw, sizeof(trng_raw));
}

static void write_raw_bytes(const uint8_t *buf, size_t len) {
    fwrite(buf, 1U, len, stdout);
}

static void cmd_trng_raw(size_t total) {
    uint8_t chunk[240];
    size_t sent = 0U;
    while (sent < total) {
        size_t n = total - sent;
        if (n > sizeof(chunk)) n = sizeof(chunk);
        xorbit_err_t err = rp2350_trng_read_raw(chunk, n);
        if (err != XORBIT_OK) {
            fprintf(stderr, "ERR trng-raw: %d\n", (int)err);
            return;
        }
        write_raw_bytes(chunk, n);
        sent += n;
    }
    fflush(stdout);
}

static void cmd_trng_restart(size_t n_bursts, size_t bytes_per_burst) {
    uint8_t chunk[256];
    for (size_t b = 0U; b < n_bursts; b++) {
        size_t rem = bytes_per_burst;
        while (rem > 0U) {
            size_t n = (rem > sizeof(chunk)) ? sizeof(chunk) : rem;
            xorbit_err_t err = rp2350_trng_read_raw(chunk, n);
            if (err != XORBIT_OK) {
                fprintf(stderr, "ERR trng-restart: %d\n", (int)err);
                return;
            }
            write_raw_bytes(chunk, n);
            rem -= n;
        }
    }
    fflush(stdout);
}

static void cmd_rng90_raw(size_t total, bool keep_awake) {
    uint8_t rnd[XORBIT_RNG90_OUT_BYTES];
    size_t sent = 0U;
    while (sent < total) {
        xorbit_err_t err = rng90_get_random_ex(rnd, keep_awake);
        if (err != XORBIT_OK) {
            rng90_sleep();
            fprintf(stderr, "ERR rng90-raw: %d\n", (int)err);
            return;
        }
        size_t n = total - sent;
        if (n > sizeof(rnd)) n = sizeof(rnd);
        write_raw_bytes(rnd, n);
        sent += n;
    }
    rng90_sleep();
    fflush(stdout);
}

static void cmd_combined(size_t total) {
    uint8_t trng_raw[XORBIT_TRNG_RAW_BYTES];
    uint8_t trng_dig[XORBIT_SHA256_DIGEST_SIZE];
    uint8_t rng90_out[XORBIT_RNG90_OUT_BYTES];
    uint8_t comb[XORBIT_SHA256_DIGEST_SIZE];
    size_t sent = 0U;

    while (sent < total) {
        xorbit_err_t err = rp2350_trng_read_blocks(trng_raw);
        if (err == XORBIT_OK) err = xorbit_trng_condition(trng_raw, sizeof(trng_raw), trng_dig);
        if (err == XORBIT_OK) err = rng90_get_random_ex(rng90_out, true);
        if (err != XORBIT_OK) {
            rng90_sleep();
            fprintf(stderr, "ERR combined: %d\n", (int)err);
            return;
        }
        for (size_t i = 0U; i < XORBIT_SHA256_DIGEST_SIZE; i++) {
            comb[i] = (uint8_t)(trng_dig[i] ^ rng90_out[i]);
        }
        size_t n = total - sent;
        if (n > sizeof(comb)) n = sizeof(comb);
        write_raw_bytes(comb, n);
        sent += n;
    }
    rng90_sleep();
    fflush(stdout);
}

int main(void) {
    stdio_init_all();
    security_init_bench();
    display_init();
    input_init();
    rng90_i2c_init();

    char line[128];
    for (;;) {
        size_t pos = 0U;
        for (;;) {
            int ch = getchar_timeout_us(100000);
            if (ch == PICO_ERROR_TIMEOUT) {
                continue;
            }
            if (ch == '\r' || ch == '\n') {
                line[pos] = '\0';
                break;
            }
            if (pos + 1U < sizeof(line)) {
                line[pos++] = (char)ch;
            }
        }

        if (pos == 0U) {
            continue;
        }

        if (strcmp(line, "selftest") == 0) {
            cmd_selftest();
        } else if (strncmp(line, "trng-raw ", 9U) == 0) {
            size_t n = (size_t)strtoul(line + 9U, NULL, 10);
            cmd_trng_raw(n);
        } else if (strncmp(line, "trng-restart ", 13U) == 0) {
            unsigned long n_bursts = 0UL, b_per = 0UL;
            if (sscanf(line + 13U, "%lu %lu", &n_bursts, &b_per) == 2) {
                cmd_trng_restart((size_t)n_bursts, (size_t)b_per);
            }
        } else if (strncmp(line, "rng90-raw ", 10U) == 0) {
            unsigned long n = 0UL;
            char mode_str[16] = "sleep";
            if (sscanf(line + 10U, "%lu %15s", &n, mode_str) >= 1) {
                cmd_rng90_raw((size_t)n, strcmp(mode_str, "awake") == 0);
            }
        } else if (strncmp(line, "combined ", 9U) == 0) {
            size_t n = (size_t)strtoul(line + 9U, NULL, 10);
            cmd_combined(n);
        } else {
            printf("Commands: selftest | trng-raw <B> | trng-restart <N> <B> | rng90-raw <B> [sleep|awake] | combined <B>\n");
        }
    }
}
