/*
 * Board Profile: Waveshare Pico-LCD-1.3 (ST7789VW, 240x240 Square)
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * Display SPI1: DC=GP8, CS=GP9, SCK=GP10, MOSI=GP11, RST=GP12, BL=GP13
 * Input:        A=GP15, B=GP17, UP=GP2, CTRL=GP3, LEFT=GP16, DOWN=GP18, RIGHT=GP20
 *               (Buttons X=GP19 and Y=GP21 are intentionally unsupported/unmapped)
 * RNG90 I2C0:   SDA=GP4, SCL=GP5 (free)
 */
#ifndef XORBIT_BOARD_PICO_LCD_13_H
#define XORBIT_BOARD_PICO_LCD_13_H

#define BOARD_NAME            "pico-lcd-1.3"

/* ST7789VW Panel Geometry & Calibration Defaults */
#define DISPLAY_WIDTH                  240U
#define DISPLAY_HEIGHT                 240U
#define DISPLAY_X_OFFSET               0U
#define DISPLAY_Y_OFFSET               0U
#define DISPLAY_MADCTL                 0x70U /* Joystick left, buttons right */
#define DISPLAY_DEFAULT_BRIGHTNESS_PCT 50U   /* 50% perceptual -> 25% PWM duty */
#define DISPLAY_DEFAULT_PROFILE        0U    /* PANEL V2 (Late Waveshare 1.3 + G2.2) */

/* ST7789VW SPI1 Pins */
#define DISPLAY_SPI_INST      spi1
#define DISPLAY_SPI_BAUD      (62500U * 1000U) /* 62.5 MHz */
#define DISPLAY_PIN_DC        8U
#define DISPLAY_PIN_CS        9U
#define DISPLAY_PIN_SCK       10U
#define DISPLAY_PIN_MOSI      11U
#define DISPLAY_PIN_RST       12U
#define DISPLAY_PIN_BL        13U

/* 5-Way Joystick + Buttons A/B (Active-Low with Internal Pull-Ups; X/Y unused) */
#define INPUT_PIN_KEY_A       15U
#define INPUT_PIN_KEY_B       17U
#define INPUT_PIN_JOY_UP      2U
#define INPUT_PIN_JOY_CTRL    3U
#define INPUT_PIN_JOY_LEFT    16U
#define INPUT_PIN_JOY_DOWN    18U
#define INPUT_PIN_JOY_RIGHT   20U

#endif /* XORBIT_BOARD_PICO_LCD_13_H */
