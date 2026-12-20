/*
 * Waveshare Pico-LCD Input Driver (5-Way Joystick + Buttons A/B)
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * Pin assignments come from boards/board_config.h.
 * On 4-button boards (Pico-LCD-1.3), buttons X and Y are intentionally unused.
 */
#include "boards/board_config.h"
#include "input.h"

#include "hardware/gpio.h"
#include "pico/time.h"

#define PIN_KEY_A     INPUT_PIN_KEY_A
#define PIN_KEY_B     INPUT_PIN_KEY_B
#define PIN_JOY_UP    INPUT_PIN_JOY_UP
#define PIN_JOY_CTRL  INPUT_PIN_JOY_CTRL
#define PIN_JOY_LEFT  INPUT_PIN_JOY_LEFT
#define PIN_JOY_DOWN  INPUT_PIN_JOY_DOWN
#define PIN_JOY_RIGHT INPUT_PIN_JOY_RIGHT

#define BIT_UP     (1U << 0)
#define BIT_DOWN   (1U << 1)
#define BIT_LEFT   (1U << 2)
#define BIT_RIGHT  (1U << 3)
#define BIT_CTRL   (1U << 4)
#define BIT_A      (1U << 5)
#define BIT_B      (1U << 6)
#define MASK_JOY   (BIT_UP | BIT_DOWN | BIT_LEFT | BIT_RIGHT | BIT_CTRL)

#define DEBOUNCE_US  25000ULL /* 25 ms */

typedef struct {
    uint8_t  raw_prev;
    uint8_t  stable;
    uint64_t last_change_us;
    bool     joy_locked_multi;
    input_event_t queue[8];
    uint8_t  q_head;
    uint8_t  q_tail;
} input_state_t;

static input_state_t g_in;

static void queue_push(input_event_t ev) {
    uint8_t next = (uint8_t)((g_in.q_head + 1U) & 7U);
    if (next != g_in.q_tail) {
        g_in.queue[g_in.q_head] = ev;
        g_in.q_head = next;
    }
}

static input_event_t queue_pop(void) {
    if (g_in.q_head == g_in.q_tail) {
        return INPUT_NONE;
    }
    input_event_t ev = g_in.queue[g_in.q_tail];
    g_in.q_tail = (uint8_t)((g_in.q_tail + 1U) & 7U);
    return ev;
}

static uint8_t popcount8(uint8_t v) {
    uint8_t c = 0U;
    while (v != 0U) {
        c = (uint8_t)(c + (v & 1U));
        v >>= 1;
    }
    return c;
}

static void init_pin(uint gpio) {
    gpio_init(gpio);
    gpio_set_dir(gpio, GPIO_IN);
    gpio_pull_up(gpio);
}

void input_init(void) {
    init_pin(PIN_KEY_A);
    init_pin(PIN_KEY_B);
    init_pin(PIN_JOY_UP);
    init_pin(PIN_JOY_CTRL);
    init_pin(PIN_JOY_LEFT);
    init_pin(PIN_JOY_DOWN);
    init_pin(PIN_JOY_RIGHT);

    g_in.raw_prev         = 0U;
    g_in.stable           = 0U;
    g_in.last_change_us   = time_us_64();
    g_in.joy_locked_multi = false;
    g_in.q_head           = 0U;
    g_in.q_tail           = 0U;
}

uint8_t input_read_raw_mask(void) {
    uint8_t m = 0U;
    /* Active-low switches */
    if (!gpio_get(PIN_JOY_UP))    m |= BIT_UP;
    if (!gpio_get(PIN_JOY_DOWN))  m |= BIT_DOWN;
    if (!gpio_get(PIN_JOY_LEFT))  m |= BIT_LEFT;
    if (!gpio_get(PIN_JOY_RIGHT)) m |= BIT_RIGHT;
    if (!gpio_get(PIN_JOY_CTRL))  m |= BIT_CTRL;
    if (!gpio_get(PIN_KEY_A))     m |= BIT_A;
    if (!gpio_get(PIN_KEY_B))     m |= BIT_B;
    return m;
}

input_event_t input_poll(void) {
    uint64_t now = time_us_64();
    uint8_t raw  = input_read_raw_mask();

    if (raw != g_in.raw_prev) {
        g_in.raw_prev       = raw;
        g_in.last_change_us = now;
    } else if ((now - g_in.last_change_us) >= DEBOUNCE_US && raw != g_in.stable) {
        uint8_t prev   = g_in.stable;
        uint8_t rising = (uint8_t)(raw & (uint8_t)(~prev));
        uint8_t falling = (uint8_t)(prev & (uint8_t)(~raw));
        g_in.stable = raw;

        /* Button A edges */
        if (rising & BIT_A)  queue_push(INPUT_A_DOWN);
        if (falling & BIT_A) queue_push(INPUT_A_UP);

        /* Button B edges */
        if (rising & BIT_B)  queue_push(INPUT_B_DOWN);
        if (falling & BIT_B) queue_push(INPUT_B_UP);

        /* 5-way joystick: reject simultaneous multi-switch closures */
        uint8_t joy_now = (uint8_t)(raw & MASK_JOY);
        if (joy_now == 0U) {
            g_in.joy_locked_multi = false;
        } else if (popcount8(joy_now) > 1U) {
            if (!g_in.joy_locked_multi) {
                g_in.joy_locked_multi = true;
                queue_push(INPUT_MULTI_REJECT);
            }
        } else if (!g_in.joy_locked_multi) {
            /* Single clean joystick switch closure */
            if (rising & BIT_UP)    queue_push(INPUT_UP);
            if (rising & BIT_DOWN)  queue_push(INPUT_DOWN);
            if (rising & BIT_LEFT)  queue_push(INPUT_LEFT);
            if (rising & BIT_RIGHT) queue_push(INPUT_RIGHT);
            if (rising & BIT_CTRL)  queue_push(INPUT_PRESS);
        }
    }

    return queue_pop();
}
