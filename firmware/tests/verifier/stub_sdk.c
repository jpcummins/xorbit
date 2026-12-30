/*
 * Verifier fixture: stands in for the Pico SDK runtime (never flashed)
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "hardware/gpio.h"
#include "hardware/i2c.h"
#include "hardware/timer.h"
#include "pico/time.h"

static volatile uint32_t g_ticks;

i2c_inst_t i2c0_inst = {i2c0_hw, false};
uint64_t time_us_64(void) { return g_ticks; }
void busy_wait_us_32(uint32_t delay_us) { g_ticks += delay_us; }
void sleep_ms(uint32_t ms) { g_ticks += ms; }
uint i2c_init(i2c_inst_t *i2c, uint baudrate) { return i2c->restart_on_next ? baudrate : 0U; }
uint i2c_set_baudrate(i2c_inst_t *i2c, uint baudrate) { return i2c->restart_on_next ? baudrate : 0U; }
int i2c_write_blocking_until(i2c_inst_t *i2c, uint8_t addr, const uint8_t *src, size_t len,
                             bool nostop, absolute_time_t until) {
    (void)i2c, (void)nostop, (void)until;
    g_ticks = addr + src[0];
    return (int)(g_ticks + len);
}
int i2c_read_blocking_until(i2c_inst_t *i2c, uint8_t addr, uint8_t *dst, size_t len,
                            bool nostop, absolute_time_t until) {
    (void)i2c, (void)nostop, (void)until;
    dst[0] = (uint8_t)(g_ticks + addr);
    return (int)(g_ticks + len);
}
void gpio_set_function(uint gpio, gpio_function_t fn) { g_ticks = gpio + (uint)fn; }
void gpio_set_pulls(uint gpio, bool up, bool down) { g_ticks = gpio + up + down; }
