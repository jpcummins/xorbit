/*
 * Waveshare Pico-LCD-1.14 Input Driver (5-Way Joystick + Buttons A/B)
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * Pinout (Active-Low with Internal Pull-Ups):
 *   KEY A  = GP15
 *   KEY B  = GP17
 *   UP     = GP2
 *   CTRL   = GP3  (Joystick Center Click)
 *   LEFT   = GP16
 *   DOWN   = GP18
 *   RIGHT  = GP20
 *
 * Features:
 *   - Hardware debounce (25 ms)
 *   - Simultaneous multi-switch rejection on the 5-way joystick (prevents
 *     accidental diagonal or center clicks on miniature SMD joysticks)
 *   - Short-tap vs long-hold (>= 600 ms) tracking for Buttons A and B
 */
#ifndef XORBIT_INPUT_H
#define XORBIT_INPUT_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    INPUT_NONE = 0,
    INPUT_UP,
    INPUT_DOWN,
    INPUT_LEFT,
    INPUT_RIGHT,
    INPUT_PRESS,        /* Joystick center click */
    INPUT_A_DOWN,       /* Button A pressed down */
    INPUT_A_UP,         /* Button A released */
    INPUT_B_DOWN,       /* Button B pressed down */
    INPUT_B_UP,         /* Button B released */
    INPUT_MULTI_REJECT  /* Simultaneous multi-switch joystick closure rejected */
} input_event_t;

/* Initializes all 7 input GPIOs as active-low inputs with internal pull-ups. */
void input_init(void);

/* Polls GPIOs with debouncing and multi-switch rejection; returns next event
 * (or INPUT_NONE if no transition occurred). Call frequently from main loop. */
input_event_t input_poll(void);

/* Returns current raw pressed bitmask (for selftest / diagnostics). */
uint8_t input_read_raw_mask(void);

#ifdef __cplusplus
}
#endif

#endif /* XORBIT_INPUT_H */
