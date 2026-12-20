/*
 * Microchip RNG90 I2C0 Transport Driver (RP2350, GP4 SDA / GP5 SCL, 0x40)
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "rng90_i2c.h"
#include "rng90_proto.h"

#include "hardware/gpio.h"
#include "hardware/i2c.h"
#include "pico/time.h"

#define RNG90_I2C_INST         i2c0
#define RNG90_PIN_SDA          4U
#define RNG90_PIN_SCL          5U
#define RNG90_WAKE_BAUD_HZ     100000U /* 100 kHz: 0x00 holds SDA low for ~80 us >= t_WLO (60 us) */
#define RNG90_DATA_BAUD_HZ     400000U
#define RNG90_I2C_TIMEOUT_US   10000U  /* 10 ms per I2C transaction */
#define RNG90_WAKE_TPU_MS      3U      /* DS40002499A: t_PU >= 2.0 ms */
#define RNG90_EXEC_FIRST_MS    58U     /* First Random after wake: 57 ms typ / 72 ms max */
#define RNG90_EXEC_POLL_MS     4U
#define RNG90_EXEC_MAX_MS      120U

static bool g_rng90_is_awake = false;

void rng90_i2c_init(void) {
    i2c_init(RNG90_I2C_INST, RNG90_DATA_BAUD_HZ);
    gpio_set_function(RNG90_PIN_SDA, GPIO_FUNC_I2C);
    gpio_set_function(RNG90_PIN_SCL, GPIO_FUNC_I2C);
    /* Internal pull-ups ensure idle-high on 2-board builds (no external 3.3k)
     * while external 3.3k pull-ups dominate on 3-board builds. */
    gpio_pull_up(RNG90_PIN_SDA);
    gpio_pull_up(RNG90_PIN_SCL);
    g_rng90_is_awake = false;
}

void rng90_sleep(void) {
    uint8_t cmd = RNG90_WORD_ADDR_SLEEP;
    (void)i2c_write_timeout_us(RNG90_I2C_INST, RNG90_I2C_ADDR, &cmd, 1U, false, RNG90_I2C_TIMEOUT_US);
    g_rng90_is_awake = false;
}

static xorbit_err_t rng90_wake(void) {
    /* Temporarily drop to 100 kHz so transmitting general-call 0x00 holds SDA
     * low for >= 80 us (exceeding DS40002499A t_WLO >= 60 us). Expected NACK. */
    i2c_set_baudrate(RNG90_I2C_INST, RNG90_WAKE_BAUD_HZ);
    uint8_t dummy = 0x00U;
    (void)i2c_write_timeout_us(RNG90_I2C_INST, 0x00U, &dummy, 1U, false, RNG90_I2C_TIMEOUT_US);
    i2c_set_baudrate(RNG90_I2C_INST, RNG90_DATA_BAUD_HZ);

    /* Wait t_PU >= 2.0 ms for RNG90 oscillator & logic wake-up */
    sleep_ms(RNG90_WAKE_TPU_MS);

    uint8_t rsp[RNG90_WAKE_RSP_LEN];
    int ret = i2c_read_timeout_us(RNG90_I2C_INST, RNG90_I2C_ADDR, rsp, sizeof(rsp),
                                  false, RNG90_I2C_TIMEOUT_US);
    if (ret != (int)sizeof(rsp)) {
        g_rng90_is_awake = false;
        return XORBIT_ERR_RNG90_NACK;
    }
    if (!rng90_check_wake_token(rsp)) {
        g_rng90_is_awake = false;
        return XORBIT_ERR_RNG90_WAKE;
    }

    g_rng90_is_awake = true;
    return XORBIT_OK;
}

bool rng90_probe(void) {
    /* Try waking up to 2 times in case the chip was mid-state on power-on */
    for (int attempt = 0; attempt < 2; attempt++) {
        if (rng90_wake() == XORBIT_OK) {
            rng90_sleep();
            return true;
        }
        /* If already awake, sending sleep and re-waking cleanly synchronizes it */
        rng90_sleep();
        sleep_ms(2U);
    }
    return false;
}

xorbit_err_t rng90_get_random_ex(uint8_t rnd_out[XORBIT_RNG90_OUT_BYTES], bool keep_awake) {
    if (rnd_out == NULL) {
        return XORBIT_ERR_INVALID_ARG;
    }

    bool first_after_wake = !g_rng90_is_awake;
    if (!g_rng90_is_awake) {
        xorbit_err_t werr = rng90_wake();
        if (werr != XORBIT_OK) {
            return werr;
        }
    }

    uint8_t tx[RNG90_RANDOM_TX_LEN];
    rng90_build_random_cmd(tx);

    int wret = i2c_write_timeout_us(RNG90_I2C_INST, RNG90_I2C_ADDR, tx, sizeof(tx),
                                    false, RNG90_I2C_TIMEOUT_US);
    if (wret != (int)sizeof(tx)) {
        rng90_sleep();
        return XORBIT_ERR_RNG90_NACK;
    }

    /* Wait for execution: first command after wake runs SHA-256 + DRBG self-tests */
    uint32_t waited_ms = first_after_wake ? RNG90_EXEC_FIRST_MS : 20U;
    sleep_ms(waited_ms);

    uint8_t rsp[RNG90_RANDOM_RSP_LEN];
    int rret = -1;
    while (waited_ms <= RNG90_EXEC_MAX_MS) {
        /* First read length byte + payload; RNG90 NACKs while busy executing */
        rret = i2c_read_timeout_us(RNG90_I2C_INST, RNG90_I2C_ADDR, rsp, sizeof(rsp),
                                   false, RNG90_I2C_TIMEOUT_US);
        if (rret == (int)sizeof(rsp)) {
            break;
        }
        sleep_ms(RNG90_EXEC_POLL_MS);
        waited_ms += RNG90_EXEC_POLL_MS;
    }

    if (!keep_awake) {
        rng90_sleep();
    }

    if (rret != (int)sizeof(rsp)) {
        xorbit_zeroize(rsp, sizeof(rsp));
        return XORBIT_ERR_RNG90_TIMEOUT;
    }

    xorbit_err_t perr = rng90_parse_random_rsp(rsp, sizeof(rsp), rnd_out);
    xorbit_zeroize(rsp, sizeof(rsp));
    return perr;
}

xorbit_err_t rng90_get_random(uint8_t rnd_out[XORBIT_RNG90_OUT_BYTES]) {
    return rng90_get_random_ex(rnd_out, false);
}
