/*
 * ST7789VW SPI1 Display Driver (Waveshare Pico-LCD-1.14 & Pico-LCD-1.3)
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * Implements drivers/display.h using the compile-time board profile from
 * boards/board_config.h. Framebuffer lives in .secret_bss for unconditional
 * zeroization on completion or fault.
 */
#include "boards/board_config.h"
#include "drivers/display.h"
#include "entropy/xorbit_entropy.h"
#include "security/secret_mem.h"

#include "hardware/gpio.h"
#include "hardware/pwm.h"
#include "hardware/regs/io_bank0.h"
#include "hardware/regs/pads_bank0.h"
#include "hardware/regs/resets.h"
#include "hardware/regs/spi.h"
#include "hardware/spi.h"
#include "hardware/structs/io_bank0.h"
#include "hardware/structs/pads_bank0.h"
#include "hardware/structs/resets.h"
#include "hardware/structs/sio.h"
#include "hardware/structs/spi.h"
#include "pico/time.h"
#include <string.h>

#ifndef DISPLAY_DEFAULT_BRIGHTNESS_PCT
#define DISPLAY_DEFAULT_BRIGHTNESS_PCT 50U
#endif

#ifndef DISPLAY_DEFAULT_PROFILE
#define DISPLAY_DEFAULT_PROFILE 0U
#endif

/* 25 kHz ultrasonic PWM carrier at 150 MHz clk_sys: 150 MHz / 6 / 1000 = 25 kHz */
#define BL_PWM_CLKDIV_INT 6U
#define BL_PWM_WRAP       999U

typedef struct {
    const char *name;
    uint8_t     gctrl;     /* 0xB7: Gate Control (VGH / VGL) */
    uint8_t     vcoms;     /* 0xBB: VCOM Setting */
    uint8_t     vrhs;      /* 0xC3: VRH Set (GVDD / GVCL) */
    uint8_t     vdvs;      /* 0xC4: VDV Set */
    uint8_t     pvgam[14]; /* 0xE0: Positive Voltage Gamma Control */
    uint8_t     nvgam[14]; /* 0xE1: Negative Voltage Gamma Control */
} st7789_profile_t;

/* Four calibrated ST7789 IPS voltage + gamma presets covering both late-model
 * (high-VCOM) and classic Waveshare 1.3" / 1.14" panel batches. */
static const st7789_profile_t ST7789_PROFILES[] = {
    /* 0: Late-model Waveshare 1.3" VCOM/VRH/Gate bias + calibrated sRGB Gamma 2.2 */
    {
        .name  = "PANEL V2",
        .gctrl = 0x00U, /* VGH=12.20V, VGL=-7.16V */
        .vcoms = 0x3FU, /* VCOM=1.675V */
        .vrhs  = 0x0DU, /* VAP=4.20V + (VCOM + VDV) */
        .vdvs  = 0x20U,
        .pvgam = {
            0xF0U, 0x0EU, 0x17U, 0x0BU, 0x0AU, 0x05U, 0x4AU,
            0x44U, 0x68U, 0x0EU, 0x1FU, 0x1DU, 0x3AU, 0x3BU
        },
        .nvgam = {
            0xF0U, 0x0EU, 0x17U, 0x0BU, 0x0AU, 0x05U, 0x4AU,
            0x44U, 0x68U, 0x0EU, 0x1FU, 0x1DU, 0x3AU, 0x3BU
        }
    },
    /* 1: Waveshare factory late-model 1.3" ST7789 register table */
    {
        .name  = "WS LATE",
        .gctrl = 0x00U,
        .vcoms = 0x3FU,
        .vrhs  = 0x0DU,
        .vdvs  = 0x20U,
        .pvgam = {
            0xF0U, 0x00U, 0x02U, 0x01U, 0x00U, 0x00U, 0x27U,
            0x43U, 0x3FU, 0x33U, 0x0EU, 0x0EU, 0x26U, 0x2EU
        },
        .nvgam = {
            0xF0U, 0x07U, 0x0DU, 0x0DU, 0x0BU, 0x16U, 0x26U,
            0x43U, 0x3EU, 0x3FU, 0x19U, 0x19U, 0x31U, 0x3AU
        }
    },
    /* 2: Extra-deep black clamp (tighter VRHS=4.10V, VCOM=1.475V, Gamma ~2.5) */
    {
        .name  = "DEEP-BLK",
        .gctrl = 0x14U, /* VGH=12.54V, VGL=-9.60V */
        .vcoms = 0x37U, /* VCOM=1.475V */
        .vrhs  = 0x0BU, /* VAP=4.10V + (VCOM + VDV) */
        .vdvs  = 0x20U,
        .pvgam = {
            0xF0U, 0x10U, 0x19U, 0x0DU, 0x0CU, 0x07U, 0x50U,
            0x44U, 0x6EU, 0x0FU, 0x1FU, 0x1FU, 0x3DU, 0x3FU
        },
        .nvgam = {
            0xF0U, 0x10U, 0x19U, 0x0DU, 0x0CU, 0x07U, 0x50U,
            0x44U, 0x6EU, 0x0FU, 0x1FU, 0x1FU, 0x3DU, 0x3FU
        }
    },
    /* 3: Standard/classic Waveshare VCOM bias (0.90V) + calibrated sRGB Gamma 2.2 */
    {
        .name  = "STD G2.2",
        .gctrl = 0x35U, /* VGH=13.26V, VGL=-10.43V */
        .vcoms = 0x20U, /* VCOM=0.90V */
        .vrhs  = 0x0FU, /* VAP=4.30V + (VCOM + VDV) */
        .vdvs  = 0x20U,
        .pvgam = {
            0xF0U, 0x0EU, 0x17U, 0x0BU, 0x0AU, 0x05U, 0x4AU,
            0x44U, 0x68U, 0x0EU, 0x1FU, 0x1DU, 0x3AU, 0x3BU
        },
        .nvgam = {
            0xF0U, 0x0EU, 0x17U, 0x0BU, 0x0AU, 0x05U, 0x4AU,
            0x44U, 0x68U, 0x0EU, 0x1FU, 0x1DU, 0x3AU, 0x3BU
        }
    }
};

#define ST7789_PROFILE_COUNT ((uint8_t)(sizeof(ST7789_PROFILES) / sizeof(ST7789_PROFILES[0])))

static uint16_t g_fb[DISPLAY_WIDTH * DISPLAY_HEIGHT] XORBIT_SECRET_BSS;
static uint8_t  g_brightness_pct = DISPLAY_DEFAULT_BRIGHTNESS_PCT;
static uint8_t  g_profile_idx    = DISPLAY_DEFAULT_PROFILE;
static bool     g_backlight_on   = false;

static inline void lcd_cs_low(void)  { gpio_put(DISPLAY_PIN_CS, 0); }
static inline void lcd_cs_high(void) { gpio_put(DISPLAY_PIN_CS, 1); }
static inline void lcd_dc_cmd(void)  { gpio_put(DISPLAY_PIN_DC, 0); }
static inline void lcd_dc_data(void) { gpio_put(DISPLAY_PIN_DC, 1); }

static void lcd_write_cmd(uint8_t cmd) {
    lcd_dc_cmd();
    lcd_cs_low();
    spi_write_blocking(DISPLAY_SPI_INST, &cmd, 1U);
    lcd_cs_high();
}

static void lcd_write_data(const uint8_t *data, size_t len) {
    lcd_dc_data();
    lcd_cs_low();
    spi_write_blocking(DISPLAY_SPI_INST, data, len);
    lcd_cs_high();
}

static void lcd_write_cmd_data(uint8_t cmd, const uint8_t *data, size_t len) {
    lcd_write_cmd(cmd);
    if (data != NULL && len > 0U) {
        lcd_write_data(data, len);
    }
}

static void lcd_set_window(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1) {
    uint8_t col[4] = {
        (uint8_t)(x0 >> 8), (uint8_t)(x0 & 0xFFU),
        (uint8_t)(x1 >> 8), (uint8_t)(x1 & 0xFFU)
    };
    uint8_t row[4] = {
        (uint8_t)(y0 >> 8), (uint8_t)(y0 & 0xFFU),
        (uint8_t)(y1 >> 8), (uint8_t)(y1 & 0xFFU)
    };
    lcd_write_cmd_data(0x2AU, col, 4U); /* CASET */
    lcd_write_cmd_data(0x2BU, row, 4U); /* RASET */
    lcd_write_cmd(0x2CU);               /* RAMWR */
}

static void lcd_apply_backlight(void) {
    if (!g_backlight_on || g_brightness_pct == 0U) {
        pwm_set_gpio_level(DISPLAY_PIN_BL, 0U);
        return;
    }
    uint32_t pct = (g_brightness_pct > 100U) ? 100U : (uint32_t)g_brightness_pct;
    /* Perceptual quadratic mapping (0..100% -> 0..1000 ticks):
     *   10% -> 1.0% duty, 30% -> 9.0%, 50% -> 25.0%, 70% -> 49.0%, 100% -> 100% */
    uint16_t level = (uint16_t)((pct * pct) / 10U);
    if (level == 0U) {
        level = 1U;
    }
    pwm_set_gpio_level(DISPLAY_PIN_BL, level);
}

static void lcd_apply_profile(uint8_t idx) {
    if (idx >= ST7789_PROFILE_COUNT) {
        idx = 0U;
    }
    g_profile_idx = idx;
    const st7789_profile_t *p = &ST7789_PROFILES[idx];
    uint8_t vdvvrh = 0x01U;

    lcd_write_cmd_data(0xB7U, &p->gctrl, 1U);
    lcd_write_cmd_data(0xBBU, &p->vcoms, 1U);
    lcd_write_cmd_data(0xC2U, &vdvvrh, 1U);
    lcd_write_cmd_data(0xC3U, &p->vrhs, 1U);
    lcd_write_cmd_data(0xC4U, &p->vdvs, 1U);
    lcd_write_cmd_data(0xE0U, p->pvgam, sizeof(p->pvgam));
    lcd_write_cmd_data(0xE1U, p->nvgam, sizeof(p->nvgam));
}

void display_init(void) {
    spi_init(DISPLAY_SPI_INST, DISPLAY_SPI_BAUD);
    gpio_set_function(DISPLAY_PIN_SCK, GPIO_FUNC_SPI);
    gpio_set_function(DISPLAY_PIN_MOSI, GPIO_FUNC_SPI);

    gpio_init(DISPLAY_PIN_CS);
    gpio_set_dir(DISPLAY_PIN_CS, GPIO_OUT);
    gpio_put(DISPLAY_PIN_CS, 1);

    gpio_init(DISPLAY_PIN_DC);
    gpio_set_dir(DISPLAY_PIN_DC, GPIO_OUT);
    gpio_put(DISPLAY_PIN_DC, 0);

    gpio_init(DISPLAY_PIN_RST);
    gpio_set_dir(DISPLAY_PIN_RST, GPIO_OUT);

    /* Configure 25 kHz flicker-free PWM backlight (held at 0% until DISPON) */
    uint bl_slice = pwm_gpio_to_slice_num(DISPLAY_PIN_BL);
    pwm_set_clkdiv_int_frac4(bl_slice, BL_PWM_CLKDIV_INT, 0U);
    pwm_set_wrap(bl_slice, BL_PWM_WRAP);
    pwm_set_gpio_level(DISPLAY_PIN_BL, 0U);
    gpio_set_function(DISPLAY_PIN_BL, GPIO_FUNC_PWM);
    pwm_set_enabled(bl_slice, true);
    g_backlight_on   = false;
    g_brightness_pct = DISPLAY_DEFAULT_BRIGHTNESS_PCT;

    /* Hardware reset */
    gpio_put(DISPLAY_PIN_RST, 1);
    sleep_ms(10U);
    gpio_put(DISPLAY_PIN_RST, 0);
    sleep_ms(10U);
    gpio_put(DISPLAY_PIN_RST, 1);
    sleep_ms(120U);

    /* ST7789VW initialization sequence */
    uint8_t madctl = (uint8_t)DISPLAY_MADCTL;
    uint8_t colmod = 0x55U; /* 16-bit RGB565 */
    /* RAMCTRL: EPF=00 (0xC0) so RGB565->RGB666 zero-fills R0 & B0 instead of
     * hardware default 0xF0 (EPF=11) which copies G0 into R0/B0 and lifts darks */
    static const uint8_t ramctrl[2] = {0x00U, 0xC0U};
    static const uint8_t porch[5]   = {0x0CU, 0x0CU, 0x00U, 0x33U, 0x33U};
    uint8_t lcm    = 0x2CU;
    uint8_t frctrl = 0x0FU;
    static const uint8_t pwctrl[2]  = {0xA4U, 0xA1U};

    lcd_write_cmd_data(0x36U, &madctl, 1U);
    lcd_write_cmd_data(0x3AU, &colmod, 1U);
    lcd_write_cmd_data(0xB0U, ramctrl, sizeof(ramctrl));
    lcd_write_cmd_data(0xB2U, porch, sizeof(porch));
    lcd_write_cmd_data(0xC0U, &lcm, 1U);
    lcd_write_cmd_data(0xC6U, &frctrl, 1U);
    lcd_write_cmd_data(0xD0U, pwctrl, sizeof(pwctrl));
    lcd_apply_profile((uint8_t)DISPLAY_DEFAULT_PROFILE);

    lcd_write_cmd(0x21U); /* INVON */
    lcd_write_cmd(0x11U); /* SLPOUT */
    sleep_ms(120U);

    memset(g_fb, 0, sizeof(g_fb));
    display_flush();

    lcd_write_cmd(0x29U); /* DISPON */
    display_set_backlight(true);
}

int display_width(void) {
    return (int)DISPLAY_WIDTH;
}

int display_height(void) {
    return (int)DISPLAY_HEIGHT;
}

const char *display_board_name(void) {
    return BOARD_NAME;
}

uint16_t *display_framebuffer(void) {
    return g_fb;
}

size_t display_framebuffer_bytes(void) {
    return sizeof(g_fb);
}

void display_flush(void) {
    lcd_set_window((uint16_t)DISPLAY_X_OFFSET,
                   (uint16_t)DISPLAY_Y_OFFSET,
                   (uint16_t)(DISPLAY_X_OFFSET + DISPLAY_WIDTH - 1U),
                   (uint16_t)(DISPLAY_Y_OFFSET + DISPLAY_HEIGHT - 1U));
    lcd_dc_data();
    lcd_cs_low();
    spi_write_blocking(DISPLAY_SPI_INST, (const uint8_t *)g_fb, sizeof(g_fb));
    lcd_cs_high();
}

void display_set_backlight(bool on) {
    g_backlight_on = on;
    lcd_apply_backlight();
}

uint8_t display_get_brightness(void) {
    return g_brightness_pct;
}

void display_set_brightness(uint8_t pct) {
    g_brightness_pct = (pct > 100U) ? 100U : pct;
    lcd_apply_backlight();
}

uint8_t display_profile_count(void) {
    return ST7789_PROFILE_COUNT;
}

uint8_t display_get_profile(void) {
    return g_profile_idx;
}

const char *display_profile_name(uint8_t profile_idx) {
    if (profile_idx >= ST7789_PROFILE_COUNT) {
        return "UNKNOWN";
    }
    return ST7789_PROFILES[profile_idx].name;
}

void display_set_profile(uint8_t profile_idx) {
    lcd_apply_profile(profile_idx);
}

void display_wipe_gram(void) {
    xorbit_zeroize(g_fb, sizeof(g_fb));

    /* Force MV=1 landscape addressing (0x70) so CASET(0..319) x RASET(0..239)
     * covers all 320x240 ST7789 internal GRAM cells regardless of panel size,
     * window offset, or board orientation, then restore DISPLAY_MADCTL. */
    uint8_t wipe_madctl = 0x70U;
    lcd_write_cmd_data(0x36U, &wipe_madctl, 1U);
    lcd_set_window(0U, 0U, 319U, 239U);
    static const uint8_t zeros[240 * 2] = {0};
    lcd_dc_data();
    lcd_cs_low();
    for (uint32_t row = 0U; row < 320U; row++) {
        spi_write_blocking(DISPLAY_SPI_INST, zeros, sizeof(zeros));
    }
    lcd_cs_high();

    uint8_t restore_madctl = (uint8_t)DISPLAY_MADCTL;
    lcd_write_cmd_data(0x36U, &restore_madctl, 1U);
}

#define FAULT_SPI_MAX_POLLS 4096U

#if defined(__GNUC__)
#define FAULT_NO_STACK_PROTECTOR __attribute__((no_stack_protector))
#else
#define FAULT_NO_STACK_PROTECTOR
#endif

/* Direct MMIO SIO helpers for fault-time GPIO control: avoids RP2350 CP0
 * coprocessor instructions (mcrr) so display_fault_wipe() never triggers a
 * secondary NOCP fault if CPACR.CP0 is disabled during an early/glitched trap. */
static inline FAULT_NO_STACK_PROTECTOR void fault_sio_drive_low(uint32_t pin) {
    uint32_t mask = 1UL << pin;
    sio_hw->gpio_clr    = mask;
    sio_hw->gpio_oe_set = mask;
    hw_clear_bits(&pads_bank0_hw->io[pin],
                  PADS_BANK0_GPIO0_ISO_BITS | PADS_BANK0_GPIO0_OD_BITS);
    io_bank0_hw->io[pin].ctrl = GPIO_FUNC_SIO;
    sio_hw->gpio_clr    = mask;
}

static inline FAULT_NO_STACK_PROTECTOR void fault_cs_low(void) {
    sio_hw->gpio_clr = 1UL << DISPLAY_PIN_CS;
}

static inline FAULT_NO_STACK_PROTECTOR void fault_cs_high(void) {
    sio_hw->gpio_set = 1UL << DISPLAY_PIN_CS;
}

static inline FAULT_NO_STACK_PROTECTOR void fault_dc_cmd(void) {
    sio_hw->gpio_clr = 1UL << DISPLAY_PIN_DC;
}

static inline FAULT_NO_STACK_PROTECTOR void fault_dc_data(void) {
    sio_hw->gpio_set = 1UL << DISPLAY_PIN_DC;
}

static FAULT_NO_STACK_PROTECTOR bool fault_spi_wait_idle(spi_hw_t *hw) {
    for (uint32_t p = 0U; p < FAULT_SPI_MAX_POLLS; p++) {
        while ((hw->sr & SPI_SSPSR_RNE_BITS) != 0U) {
            (void)hw->dr;
        }
        if ((hw->sr & SPI_SSPSR_BSY_BITS) == 0U) {
            return true;
        }
    }
    return false;
}

static FAULT_NO_STACK_PROTECTOR bool fault_spi_tx_byte(spi_hw_t *hw, uint8_t b) {
    for (uint32_t p = 0U; p < FAULT_SPI_MAX_POLLS; p++) {
        if ((hw->sr & SPI_SSPSR_RNE_BITS) != 0U) {
            (void)hw->dr;
        }
        if ((hw->sr & SPI_SSPSR_TNF_BITS) != 0U) {
            hw->dr = (uint32_t)b;
            return true;
        }
    }
    return false;
}

static FAULT_NO_STACK_PROTECTOR bool fault_lcd_cmd(spi_hw_t *hw, uint8_t cmd) {
    if (!fault_spi_wait_idle(hw)) {
        return false;
    }
    fault_dc_cmd();
    fault_cs_low();
    bool ok = fault_spi_tx_byte(hw, cmd) && fault_spi_wait_idle(hw);
    fault_cs_high();
    return ok;
}

static FAULT_NO_STACK_PROTECTOR bool fault_lcd_cmd_u8(spi_hw_t *hw, uint8_t cmd, uint8_t val) {
    if (!fault_lcd_cmd(hw, cmd)) {
        return false;
    }
    fault_dc_data();
    fault_cs_low();
    bool ok = fault_spi_tx_byte(hw, val) &&
              fault_spi_wait_idle(hw);
    fault_cs_high();
    return ok;
}

static FAULT_NO_STACK_PROTECTOR bool fault_lcd_cmd_u16_pair(spi_hw_t *hw, uint8_t cmd, uint16_t a, uint16_t b) {
    if (!fault_lcd_cmd(hw, cmd)) {
        return false;
    }
    fault_dc_data();
    fault_cs_low();
    bool ok = fault_spi_tx_byte(hw, (uint8_t)(a >> 8))   &&
              fault_spi_tx_byte(hw, (uint8_t)(a & 0xFFU)) &&
              fault_spi_tx_byte(hw, (uint8_t)(b >> 8))   &&
              fault_spi_tx_byte(hw, (uint8_t)(b & 0xFFU)) &&
              fault_spi_wait_idle(hw);
    fault_cs_high();
    return ok;
}

void FAULT_NO_STACK_PROTECTOR display_fault_wipe(void) {
    const uint32_t io_mask = RESETS_RESET_IO_BANK0_BITS | RESETS_RESET_PADS_BANK0_BITS;
    if ((resets_hw->reset_done & io_mask) != io_mask) {
        return;
    }

    /* 1. Immediately kill backlight via both PWM (if active) and direct MMIO SIO */
    if ((resets_hw->reset_done & RESETS_RESET_PWM_BITS) != 0U) {
        pwm_set_gpio_level(DISPLAY_PIN_BL, 0U);
    }
    fault_sio_drive_low(DISPLAY_PIN_BL);

    /* 2. If SPI1 is out of reset and enabled, sweep all 320x240 ST7789 GRAM
     *    cells to 0x0000 with strictly bounded polling so a wedged bus cannot
     *    block the final register scrub + halt. */
    if ((resets_hw->reset_done & RESETS_RESET_SPI1_BITS) != 0U) {
        spi_hw_t *hw = spi_get_hw(DISPLAY_SPI_INST);
        if ((hw->cr1 & SPI_SSPCR1_SSE_BITS) != 0U) {
            (void)fault_spi_wait_idle(hw);
            fault_cs_high();

            if (fault_lcd_cmd_u8(hw, 0x36U, 0x70U) &&
                fault_lcd_cmd_u16_pair(hw, 0x2AU, 0U, 319U) &&
                fault_lcd_cmd_u16_pair(hw, 0x2BU, 0U, 239U) &&
                fault_lcd_cmd(hw, 0x2CU)) {
                fault_dc_data();
                fault_cs_low();
                for (uint32_t i = 0U; i < (320U * 240U * 2U); i++) {
                    if (!fault_spi_tx_byte(hw, 0U)) {
                        break;
                    }
                }
                (void)fault_spi_wait_idle(hw);
                fault_cs_high();
            }

            (void)fault_lcd_cmd(hw, 0x28U); /* DISPOFF */
            (void)fault_lcd_cmd(hw, 0x10U); /* SLPIN */
        }
    }

    /* 3. Hold ST7789 /RESX (DISPLAY_PIN_RST) low until physical power-cycle */
    fault_sio_drive_low(DISPLAY_PIN_RST);
}
