/*
 * Microchip RNG90 I2C0 Transport Driver (RP2350, GP4 SDA / GP5 SCL, 0x40)
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "rng90_i2c.h"
#include "rng90_proto.h"
#include "entropy/xorbit_rcp.h"

#include "hardware/gpio.h"
#include "hardware/i2c.h"
#include "pico/time.h"

#define RNG90_I2C_INST         i2c0
#define RNG90_PIN_SDA          4U
#define RNG90_PIN_SCL          5U
#define RNG90_WAKE_BAUD_HZ     100000U /* 100 kHz standard-mode wake transaction (DS40002499A 3.2.1) */
#define RNG90_DATA_BAUD_HZ     400000U
#define RNG90_I2C_TIMEOUT_US   10000U  /* 10 ms per I2C transaction */
#define RNG90_WAKE_TPU_MS      3U      /* DS40002499A: t_PU >= 2.0 ms */
#define RNG90_SLEEP_SETTLE_MS  2U      /* Settle after a Sleep word before re-issuing wake */
#define RNG90_EXEC_FIRST_MS    58U     /* First Random after wake: 57 ms typ / 72 ms max */
#define RNG90_EXEC_POLL_MS     4U
#define RNG90_EXEC_MAX_MS      120U
#define RNG90_RANDOM_ATTEMPTS  3U      /* Retry transient I/O/wake faults (e.g. post-probe wake) */
#define RNG90_RETRY_DELAY_MS   5U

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

xorbit_err_t rng90_wake(void) {
    /* DS40002499A 3.2.1 wake sequence: Start -> matching device address
     * (0x40, write) -> expected NACK -> Stop. The RNG90 exits sleep only when
     * the transmitted address matches its configured address; the general-call
     * / held-SDA wake pulse used by other Microchip CryptoAuthentication parts
     * does not wake this device.
     *
     * The RP2350 DW_apb_i2c controller realizes this transaction exactly: a
     * one-byte write to 0x40 with the RNG90 asleep aborts on the address-phase
     * NACK, flushes the TX FIFO (the data byte below is never transmitted),
     * and issues the Stop automatically. That single data byte only reaches
     * the bus when the RNG90 is unexpectedly already awake and ACKs the
     * address -- so it is the Sleep word address (0x01), which harmlessly
     * re-synchronizes the device into sleep (never 0x00 Reset or 0x03
     * Command) before the wake transaction is retried once below. */
    i2c_set_baudrate(RNG90_I2C_INST, RNG90_WAKE_BAUD_HZ);

    int wret = 0;
    for (uint8_t attempt = 0U; attempt < 2U; attempt++) {
        uint8_t word = RNG90_WORD_ADDR_SLEEP;
        wret = i2c_write_timeout_us(RNG90_I2C_INST, RNG90_I2C_ADDR, &word, 1U,
                                    false, RNG90_I2C_TIMEOUT_US);
        if (wret != 1) {
            break; /* Address NACK (device asleep: wake triggered) or bus fault */
        }
        /* Address ACKed: the RNG90 was already awake and the word above just
         * put it back to sleep. Settle, then re-issue the wake transaction. */
        sleep_ms(RNG90_SLEEP_SETTLE_MS);
    }

    i2c_set_baudrate(RNG90_I2C_INST, RNG90_DATA_BAUD_HZ);

    /* The 3.2.1 wake transaction must end in the expected address NACK
     * (PICO_ERROR_GENERIC). PICO_ERROR_TIMEOUT means SDA/SCL are held low
     * (stuck bus); any other result means a foreign device occupies 0x40. */
    uint32_t wret_rcp = xorbit_rcp_opaque_u32((uint32_t)wret);
    if (wret != PICO_ERROR_GENERIC) {
        g_rng90_is_awake = false;
        return (wret == PICO_ERROR_TIMEOUT) ? XORBIT_ERR_RNG90_TIMEOUT
                                            : XORBIT_ERR_RNG90_NACK;
    }
    xorbit_rcp_iequal(wret_rcp, (uint32_t)PICO_ERROR_GENERIC);

    /* Wait t_PU >= 2.0 ms for RNG90 oscillator & logic wake-up */
    sleep_ms(RNG90_WAKE_TPU_MS);

    uint8_t rsp[RNG90_WAKE_RSP_LEN];
    int ret = i2c_read_timeout_us(RNG90_I2C_INST, RNG90_I2C_ADDR, rsp, sizeof(rsp),
                                  false, RNG90_I2C_TIMEOUT_US);
    uint32_t ret_rcp = xorbit_rcp_opaque_u32((uint32_t)ret);
    if (ret != (int)sizeof(rsp)) {
        g_rng90_is_awake = false;
        return XORBIT_ERR_RNG90_NACK;
    }
    xorbit_rcp_iequal(ret_rcp, (uint32_t)sizeof(rsp));

    xorbit_rbool_t wake_ok     = xorbit_rbool_from_bool(rng90_check_wake_token(rsp));
    xorbit_rbool_t wake_ok_rcp = xorbit_rcp_opaque_u32(wake_ok);
    if (wake_ok != XORBIT_RBOOL_TRUE) {
        g_rng90_is_awake = false;
        return XORBIT_ERR_RNG90_WAKE;
    }
    xorbit_rcp_btrue(wake_ok_rcp);

    g_rng90_is_awake = true;
    return XORBIT_OK;
}

bool rng90_probe(void) {
    /* Try the full wake sequence up to 2 times: rng90_wake() itself already
     * re-synchronizes an unexpectedly awake RNG90, so the second attempt only
     * guards against a device caught mid-transition on power-on (e.g. still
     * running its power-up self-tests and NACKing while busy). */
    for (int attempt = 0; attempt < 2; attempt++) {
        if (rng90_wake() == XORBIT_OK) {
            rng90_sleep();
            return true;
        }
        rng90_sleep();
        sleep_ms(2U);
    }
    return false;
}

static bool rng90_transient_err(xorbit_err_t err) {
    return (err == XORBIT_ERR_RNG90_NACK) ||
           (err == XORBIT_ERR_RNG90_WAKE) ||
           (err == XORBIT_ERR_RNG90_TIMEOUT) ||
           (err == XORBIT_ERR_RNG90_CRC) ||
           (err == XORBIT_ERR_RNG90_LEN);
}

xorbit_err_t rng90_get_random_ex(uint8_t rnd_out[XORBIT_RNG90_OUT_BYTES], bool keep_awake) {
    if (rnd_out == NULL) {
        return XORBIT_ERR_INVALID_ARG;
    }

    xorbit_err_t last_err = XORBIT_ERR_RNG90_NACK;

    for (uint8_t attempt = 0U; attempt < RNG90_RANDOM_ATTEMPTS; attempt++) {
        if (attempt > 0U) {
            rng90_sleep();
            sleep_ms(RNG90_RETRY_DELAY_MS);
        }

        bool first_after_wake = !g_rng90_is_awake;
        if (!g_rng90_is_awake) {
            xorbit_err_t werr = rng90_wake();
            if (werr != XORBIT_OK) {
                last_err = werr;
                continue;
            }
        }

        uint8_t tx[RNG90_RANDOM_TX_LEN];
        rng90_build_random_cmd(tx);

        int wret = i2c_write_timeout_us(RNG90_I2C_INST, RNG90_I2C_ADDR, tx, sizeof(tx),
                                        false, RNG90_I2C_TIMEOUT_US);
        if (wret != (int)sizeof(tx)) {
            rng90_sleep();
            last_err = XORBIT_ERR_RNG90_NACK;
            continue;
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

        uint32_t rret_rcp = xorbit_rcp_opaque_u32((uint32_t)rret);
        if (rret != (int)sizeof(rsp)) {
            rng90_sleep();
            xorbit_zeroize(rsp, sizeof(rsp));
            last_err = XORBIT_ERR_RNG90_TIMEOUT;
            continue;
        }
        xorbit_rcp_iequal(rret_rcp, (uint32_t)sizeof(rsp));

        xorbit_err_t perr = rng90_parse_random_rsp(rsp, sizeof(rsp), rnd_out);
        uint32_t perr_rcp = xorbit_rcp_opaque_u32((uint32_t)perr);
        xorbit_zeroize(rsp, sizeof(rsp));
        if (perr != XORBIT_OK) {
            rng90_sleep();
            xorbit_zeroize(rnd_out, XORBIT_RNG90_OUT_BYTES);
            last_err = perr;
            if (rng90_transient_err(perr)) {
                continue;
            }
            return perr;
        }
        xorbit_rcp_iequal(perr_rcp, (uint32_t)XORBIT_OK);

        if (!keep_awake) {
            rng90_sleep();
        }
        return XORBIT_OK;
    }

    rng90_sleep();
    xorbit_zeroize(rnd_out, XORBIT_RNG90_OUT_BYTES);
    return last_err;
}

xorbit_err_t rng90_get_random(uint8_t rnd_out[XORBIT_RNG90_OUT_BYTES]) {
    return rng90_get_random_ex(rnd_out, false);
}
