/*
 * xorbit-pi Hardware-Agnostic Display HAL
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * Decouples gfx, ux_view, harden, and apps from specific LCD controllers and
 * panel geometries so new display drivers/viewports can be added without
 * touching core UX or security code.
 */
#ifndef XORBIT_DISPLAY_H
#define XORBIT_DISPLAY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Initializes display bus, controller, clears GRAM, and enables backlight. */
void display_init(void);

/* Returns display viewport dimensions in pixels. */
int display_width(void);
int display_height(void);

/* Returns human-readable board/display profile identifier (e.g. "pico-lcd-1.3"). */
const char *display_board_name(void);

/* Returns pointer to the big-endian RGB565 framebuffer (lives in .secret_bss)
 * and its total size in bytes. */
uint16_t *display_framebuffer(void);
size_t    display_framebuffer_bytes(void);

/* Flushes the full framebuffer to the display panel. */
void display_flush(void);

/* Controls panel backlight on/off and perceptual PWM brightness (0..100%). */
void    display_set_backlight(bool on);
uint8_t display_get_brightness(void);
void    display_set_brightness(uint8_t pct);

/* Runtime ST7789 contrast / VCOM / gamma profile selection for panel tuning. */
uint8_t     display_profile_count(void);
uint8_t     display_get_profile(void);
const char *display_profile_name(uint8_t profile_idx);
void        display_set_profile(uint8_t profile_idx);

/* Wipes the entire display controller internal GRAM and local framebuffer to
 * 0x0000 to eliminate display controller remanence. */
void display_wipe_gram(void);

/* Fault-safe, bounded-timeout display wipe called from panic_wipe.S after SRAM
 * and crypto registers have already been zeroized. Shuts off backlight, sweeps
 * controller GRAM with 0x0000 if SPI is active (never spinning unboundedly),
 * issues DISPOFF/SLPIN, and asserts panel hardware reset. */
void display_fault_wipe(void);

#ifdef __cplusplus
}
#endif

#endif /* XORBIT_DISPLAY_H */
