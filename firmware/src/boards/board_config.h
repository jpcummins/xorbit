/*
 * Xorbit-Pi Board / Display Profile Selector
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * Select the target board at compile time via CMake compile definitions:
 *   -DXORBIT_BOARD_PICO_LCD_114   (Waveshare Pico-LCD-1.14: 240x135)
 *   -DXORBIT_BOARD_PICO_LCD_13    (Waveshare Pico-LCD-1.3:  240x240)
 *
 * Defaults to Pico-LCD-1.14 if no board macro is defined.
 */
#ifndef XORBIT_BOARD_CONFIG_H
#define XORBIT_BOARD_CONFIG_H

#if defined(XORBIT_BOARD_PICO_LCD_13)
#include "boards/pico_lcd_13.h"
#elif defined(XORBIT_BOARD_PICO_LCD_114) || !defined(XORBIT_BOARD_CUSTOM)
#include "boards/pico_lcd_114.h"
#endif

#endif /* XORBIT_BOARD_CONFIG_H */
