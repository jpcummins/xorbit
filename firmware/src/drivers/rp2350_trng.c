/*
 * RP2350 Direct Hardware TRNG Driver (0x400F0000, Datasheet §12.12)
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "rp2350_trng.h"
#include "entropy/xorbit_rcp.h"

#include "hardware/regs/resets.h"
#include "hardware/regs/trng.h"
#include "hardware/resets.h"
#include "hardware/structs/trng.h"
#include "hardware/timer.h"
#include "pico/time.h"

#if !defined(PICO_RP2350) || !PICO_RP2350 || !PICO_ON_DEVICE || defined(__riscv)
#error "rp2350_trng.c requires an RP2350 Arm device build"
#endif

/* Sample counter: clk_sys ticks between consecutive ROSC samples.
 * Datasheet §12.12.2 notes low values (< 50) suffer frequent health-test
 * rejections on RP2350, and even >= 100 does not eliminate occasional
 * rejections (§12.12.4: failed runs discard the EHR and require another
 * generation run). Prime 211 avoids harmonic locking with 150 MHz clk_sys /
 * 12 MHz XOSC while completing 4 x 192-bit blocks in ~4.5 ms. */
#define RP2350_TRNG_SAMPLE_CNT          211U
#define RP2350_TRNG_SAMPLE_CNT_STEP     52U
#define RP2350_TRNG_DEFAULT_CHAIN_LEN   1U      /* Inverter chain 1 (rotates 1..3 on retry) */
#define RP2350_TRNG_MAX_VN_PER_ATTEMPT  64U     /* Max Von Neumann 32-bit run discards per block */
#define RP2350_TRNG_MAX_BLOCK_RETRIES   32U     /* Bounded retries across chains before fail-closed */
#define RP2350_TRNG_SW_RESET_MAX_POLLS  2048U
#define RP2350_TRNG_BLOCK_TIMEOUT_US    500000U /* 500 ms wall-clock cap per 192-bit block */

#define RP2350_TRNG_IMR_MASK_ALL ( \
    TRNG_RNG_IMR_VN_ERR_INT_MASK_BITS       | \
    TRNG_RNG_IMR_CRNGT_ERR_INT_MASK_BITS    | \
    TRNG_RNG_IMR_AUTOCORR_ERR_INT_MASK_BITS | \
    TRNG_RNG_IMR_EHR_VALID_INT_MASK_BITS )

#define RP2350_TRNG_ICR_CLEAR_SW ( \
    TRNG_RNG_ICR_VN_ERR_BITS    | \
    TRNG_RNG_ICR_CRNGT_ERR_BITS | \
    TRNG_RNG_ICR_EHR_VALID_BITS )

static xorbit_rbool_t trng_debug_ok(void) {
    /* Verify all three health-test bypass bits (AUTO_CORRELATE_BYPASS,
     * TRNG_CRNGT_BYPASS, VNC_BYPASS) and RNG_DEBUG_EN remain strictly 0. */
    uint32_t dbg_ctrl     = trng_hw->trng_debug_control & TRNG_TRNG_DEBUG_CONTROL_BITS;
    uint32_t dbg_ctrl_rcp = xorbit_rcp_opaque_u32(dbg_ctrl);
    uint32_t dbg_en       = trng_hw->rng_debug_en_input & TRNG_RNG_DEBUG_EN_INPUT_RNG_DEBUG_EN_BITS;
    uint32_t dbg_en_rcp   = xorbit_rcp_opaque_u32(dbg_en);
    if (dbg_ctrl == 0U && dbg_en == 0U) {
        xorbit_rcp_iequal(dbg_ctrl_rcp, 0U);
        xorbit_rcp_iequal(dbg_en_rcp, 0U);
        return XORBIT_RBOOL_TRUE;
    }
    return XORBIT_RBOOL_FALSE;
}

static void trng_stop(void) {
    trng_hw->rnd_source_enable = 0U;
    trng_hw->rst_bits_counter  = TRNG_RST_BITS_COUNTER_RST_BITS_COUNTER_BITS;
    trng_hw->rng_icr           = RP2350_TRNG_ICR_CLEAR_SW;
    /* Hold TRNG peripheral in hardware reset while idle so partial EHR state is
     * cleared and the ROSC stops running between entropy collections. */
    reset_block(RESETS_RESET_TRNG_BITS);
}

static xorbit_err_t trng_configure_and_start(uint32_t chain_sel, uint32_t sample_cnt) {
    trng_hw->rnd_source_enable = 0U;

    /* Internal TRNG soft reset (the only way to clear AUTOCORR_ERR).
     * Wait briefly for the multi-cycle reset pulse, then loop writing
     * SAMPLE_CNT1 until readback matches (Arm CryptoCell reference sequence). */
    trng_hw->trng_sw_reset = TRNG_TRNG_SW_RESET_TRNG_SW_RESET_BITS;
    busy_wait_us_32(2U);

    uint32_t polls = 0U;
    for (;;) {
        trng_hw->sample_cnt1 = sample_cnt;
        if (trng_hw->sample_cnt1 == sample_cnt) {
            break;
        }
        if (++polls >= RP2350_TRNG_SW_RESET_MAX_POLLS) {
            return XORBIT_ERR_TRNG_FAULT;
        }
    }

    /* CRITICAL SECURITY INVARIANT: Keep trng_debug_control = 0 and
     * rng_debug_en_input = 0 so Von Neumann, CRNGT, and Autocorrelation
     * hardware health tests remain strictly active! */
    trng_hw->rng_debug_en_input = 0U;
    trng_hw->trng_debug_control = 0U;
    trng_hw->rng_imr            = RP2350_TRNG_IMR_MASK_ALL;
    trng_hw->trng_config        = chain_sel & TRNG_TRNG_CONFIG_RND_SRC_SEL_BITS;
    trng_hw->sample_cnt1        = sample_cnt;
    trng_hw->rst_bits_counter   = TRNG_RST_BITS_COUNTER_RST_BITS_COUNTER_BITS;
    trng_hw->rng_icr            = RP2350_TRNG_ICR_CLEAR_SW;

    xorbit_rbool_t dbg_ok     = trng_debug_ok();
    xorbit_rbool_t dbg_ok_rcp = xorbit_rcp_opaque_u32(dbg_ok);
    uint32_t read_cnt         = trng_hw->sample_cnt1;
    uint32_t read_cnt_rcp     = xorbit_rcp_opaque_u32(read_cnt);
    uint32_t sample_cnt_rcp   = xorbit_rcp_opaque_u32(sample_cnt);
    if (dbg_ok != XORBIT_RBOOL_TRUE || read_cnt != sample_cnt) {
        return XORBIT_ERR_TRNG_FAULT;
    }
    xorbit_rcp_btrue(dbg_ok_rcp);
    xorbit_rcp_iequal(read_cnt_rcp, sample_cnt_rcp);

    trng_hw->rnd_source_enable = TRNG_RND_SOURCE_ENABLE_RND_SRC_EN_BITS;
    return XORBIT_OK;
}

static xorbit_err_t trng_hard_reset_and_start(uint32_t chain_sel) {
    reset_block(RESETS_RESET_TRNG_BITS);
    unreset_block_wait(RESETS_RESET_TRNG_BITS);
    return trng_configure_and_start(chain_sel, RP2350_TRNG_SAMPLE_CNT);
}

static xorbit_err_t trng_restart_attempt(uint32_t *chain_sel, uint32_t retries) {
    /* Rotate across inverter chains 1..3 (skipping shortest chain 0, which
     * RP2350 Datasheet §12.12.2 notes is most susceptible to harmonic locking)
     * and step sample_cnt upward every full rotation. */
    *chain_sel = (*chain_sel >= 3U) ? 1U : (*chain_sel + 1U);
    uint32_t sample_cnt = RP2350_TRNG_SAMPLE_CNT + (retries / 3U) * RP2350_TRNG_SAMPLE_CNT_STEP;
    return trng_configure_and_start(*chain_sel, sample_cnt);
}

static xorbit_err_t trng_read_one_block(uint8_t block_out[XORBIT_TRNG_BLOCK_BYTES],
                                        uint32_t *chain_sel) {
    xorbit_rbool_t dbg_ok     = trng_debug_ok();
    xorbit_rbool_t dbg_ok_rcp = xorbit_rcp_opaque_u32(dbg_ok);
    if (dbg_ok != XORBIT_RBOOL_TRUE) {
        return XORBIT_ERR_TRNG_FAULT;
    }
    xorbit_rcp_btrue(dbg_ok_rcp);

    absolute_time_t deadline = make_timeout_time_us(RP2350_TRNG_BLOCK_TIMEOUT_US);
    uint32_t retries   = 0U;
    uint32_t vn_events = 0U;

    for (;;) {
        dbg_ok     = trng_debug_ok();
        dbg_ok_rcp = xorbit_rcp_opaque_u32(dbg_ok);
        if (dbg_ok != XORBIT_RBOOL_TRUE) {
            return XORBIT_ERR_TRNG_FAULT;
        }
        xorbit_rcp_btrue(dbg_ok_rcp);

        uint32_t isr = trng_hw->rng_isr;

        /* 1. Autocorrelation or CRNGT failure: discard current run, soft-reset
         *    TRNG (required to clear AUTOCORR_ERR), rotate ROSC inverter chain,
         *    and retry up to RP2350_TRNG_MAX_BLOCK_RETRIES (Datasheet §12.12.4). */
        if ((isr & (TRNG_RNG_ISR_AUTOCORR_ERR_BITS | TRNG_RNG_ISR_CRNGT_ERR_BITS)) != 0U) {
            xorbit_err_t fail_code = ((isr & TRNG_RNG_ISR_AUTOCORR_ERR_BITS) != 0U)
                                         ? XORBIT_ERR_TRNG_AUTOCORR
                                         : XORBIT_ERR_TRNG_CRNGT;
            if (++retries > RP2350_TRNG_MAX_BLOCK_RETRIES) {
                return fail_code;
            }
            xorbit_err_t rerr = trng_restart_attempt(chain_sel, retries);
            if (rerr != XORBIT_OK) {
                return rerr;
            }
            vn_events = 0U;
            continue;
        }

        /* 2. Von Neumann 32-identical-bit input rejection: hardware VNC already
         *    discarded those 16 pairs before the EHR and continues collecting.
         *    Clear VN_ERR and allow collection to proceed unless repeated
         *    rejections indicate a stuck oscillator. */
        if ((isr & TRNG_RNG_ISR_VN_ERR_BITS) != 0U) {
            trng_hw->rng_icr = TRNG_RNG_ICR_VN_ERR_BITS;
            if (++vn_events > RP2350_TRNG_MAX_VN_PER_ATTEMPT) {
                if (++retries > RP2350_TRNG_MAX_BLOCK_RETRIES) {
                    return XORBIT_ERR_TRNG_VN;
                }
                xorbit_err_t rerr = trng_restart_attempt(chain_sel, retries);
                if (rerr != XORBIT_OK) {
                    return rerr;
                }
                vn_events = 0U;
                continue;
            }
        }

        /* 3. Poll TRNG_VALID.EHR_VALID indicating 192 valid bits are ready */
        if ((trng_hw->trng_valid & TRNG_TRNG_VALID_EHR_VALID_BITS) != 0U) {
            uint32_t post_isr   = trng_hw->rng_isr;
            uint32_t health_err = post_isr & (TRNG_RNG_ISR_AUTOCORR_ERR_BITS | TRNG_RNG_ISR_CRNGT_ERR_BITS);
            uint32_t health_rcp = xorbit_rcp_opaque_u32(health_err);
            if (health_err != 0U) {
                continue;
            }
            xorbit_rcp_iequal(health_rcp, 0U);

            dbg_ok     = trng_debug_ok();
            dbg_ok_rcp = xorbit_rcp_opaque_u32(dbg_ok);
            if (dbg_ok != XORBIT_RBOOL_TRUE) {
                return XORBIT_ERR_TRNG_FAULT;
            }
            xorbit_rcp_btrue(dbg_ok_rcp);

            /* Read all 6 EHR_DATA words in ascending order (0..5). Reading
             * ehr_data[5] clears EHR_DATA and TRNG_VALID, starting the next block. */
            uint32_t words[6];
            uint32_t non_zero = 0U;
            volatile size_t words_read = 0U;
            for (size_t i = 0U; i < 6U; i++) {
                words[i] = trng_hw->ehr_data[i];
                non_zero |= words[i];
                words_read++;
            }
            trng_hw->rng_icr = TRNG_RNG_ICR_EHR_VALID_BITS | TRNG_RNG_ICR_VN_ERR_BITS;

            /* Datasheet §12.12.3: failed/unready EHR reads all zeros. */
            xorbit_rbool_t nz_ok     = xorbit_rbool_from_bool(non_zero != 0U);
            xorbit_rbool_t nz_ok_rcp = xorbit_rcp_opaque_u32(nz_ok);
            if (non_zero == 0U) {
                xorbit_zeroize(words, sizeof(words));
                if (++retries > RP2350_TRNG_MAX_BLOCK_RETRIES) {
                    return XORBIT_ERR_TRNG_FAULT;
                }
                xorbit_err_t rerr = trng_restart_attempt(chain_sel, retries);
                if (rerr != XORBIT_OK) {
                    return rerr;
                }
                vn_events = 0U;
                continue;
            }
            xorbit_rcp_btrue(nz_ok_rcp);
            xorbit_rcp_iequal(xorbit_rcp_opaque_u32((uint32_t)words_read), 6U);

            /* Re-verify debug/bypass controls remained disabled across the EHR read */
            dbg_ok     = trng_debug_ok();
            dbg_ok_rcp = xorbit_rcp_opaque_u32(dbg_ok);
            if (dbg_ok != XORBIT_RBOOL_TRUE) {
                xorbit_zeroize(words, sizeof(words));
                return XORBIT_ERR_TRNG_FAULT;
            }
            xorbit_rcp_btrue(dbg_ok_rcp);

            for (size_t i = 0U; i < 6U; i++) {
                uint32_t w = words[i];
                block_out[i * 4U + 0U] = (uint8_t)(w & 0xFFU);
                block_out[i * 4U + 1U] = (uint8_t)((w >> 8) & 0xFFU);
                block_out[i * 4U + 2U] = (uint8_t)((w >> 16) & 0xFFU);
                block_out[i * 4U + 3U] = (uint8_t)((w >> 24) & 0xFFU);
            }
            xorbit_zeroize(words, sizeof(words));

            /* Reject constant-byte blocks (all-0xFF, all-0x00, stuck pattern) */
            xorbit_rbool_t nc_ok     = xorbit_buf_non_constant_rbool(block_out, XORBIT_TRNG_BLOCK_BYTES);
            xorbit_rbool_t nc_ok_rcp = xorbit_rcp_opaque_u32(nc_ok);
            if (nc_ok != XORBIT_RBOOL_TRUE) {
                xorbit_zeroize(block_out, XORBIT_TRNG_BLOCK_BYTES);
                if (++retries > RP2350_TRNG_MAX_BLOCK_RETRIES) {
                    return XORBIT_ERR_TRNG_FAULT;
                }
                xorbit_err_t rerr = trng_restart_attempt(chain_sel, retries);
                if (rerr != XORBIT_OK) {
                    return rerr;
                }
                vn_events = 0U;
                continue;
            }
            xorbit_rcp_btrue(nc_ok_rcp);
            return XORBIT_OK;
        }

        if (time_reached(deadline)) {
            return XORBIT_ERR_TRNG_TIMEOUT;
        }
        busy_wait_us_32(2U);
    }
}

xorbit_err_t rp2350_trng_read_blocks(uint8_t ehr_out[XORBIT_TRNG_RAW_BYTES]) {
    if (ehr_out == NULL) {
        return XORBIT_ERR_INVALID_ARG;
    }

    uint32_t rcp_canary = xorbit_rcp_canary_get(0x60U);
    uint32_t chain_sel = RP2350_TRNG_DEFAULT_CHAIN_LEN;
    xorbit_err_t err = trng_hard_reset_and_start(chain_sel);
    uint32_t err_rcp = xorbit_rcp_opaque_u32((uint32_t)err);
    if (err != XORBIT_OK) {
        xorbit_zeroize(ehr_out, XORBIT_TRNG_RAW_BYTES);
        trng_stop();
        return err;
    }
    xorbit_rcp_iequal(err_rcp, (uint32_t)XORBIT_OK);

    volatile size_t blocks_done = 0U;
    for (size_t b = 0U; b < XORBIT_TRNG_BLOCKS; b++) {
        err = trng_read_one_block(&ehr_out[b * XORBIT_TRNG_BLOCK_BYTES], &chain_sel);
        err_rcp = xorbit_rcp_opaque_u32((uint32_t)err);
        if (err != XORBIT_OK) {
            xorbit_zeroize(ehr_out, XORBIT_TRNG_RAW_BYTES);
            trng_stop();
            return err;
        }
        xorbit_rcp_iequal(err_rcp, (uint32_t)XORBIT_OK);
        blocks_done++;
    }

    xorbit_rcp_iequal(xorbit_rcp_opaque_u32((uint32_t)blocks_done), XORBIT_TRNG_BLOCKS);

    /* Reject duplicate 192-bit blocks across the 4 collected EHR runs (catches
     * stuck EHR registers or bus-read replay). */
    for (size_t i = 0U; i < XORBIT_TRNG_BLOCKS; i++) {
        for (size_t j = i + 1U; j < XORBIT_TRNG_BLOCKS; j++) {
            xorbit_rbool_t eq = xorbit_ct_equal_rbool(
                &ehr_out[i * XORBIT_TRNG_BLOCK_BYTES],
                &ehr_out[j * XORBIT_TRNG_BLOCK_BYTES],
                XORBIT_TRNG_BLOCK_BYTES);
            xorbit_rbool_t eq_rcp = xorbit_rcp_opaque_u32(eq);
            if (eq != XORBIT_RBOOL_FALSE) {
                xorbit_zeroize(ehr_out, XORBIT_TRNG_RAW_BYTES);
                trng_stop();
                return XORBIT_ERR_TRNG_FAULT;
            }
            xorbit_rcp_bfalse(eq_rcp);
        }
    }

    xorbit_rcp_canary_check(0x60U, rcp_canary);
    trng_stop();
    return XORBIT_OK;
}

xorbit_err_t rp2350_trng_read_raw(uint8_t *out, size_t len) {
    if (len == 0U) {
        return XORBIT_OK;
    }
    if (out == NULL) {
        return XORBIT_ERR_INVALID_ARG;
    }

    uint32_t chain_sel = RP2350_TRNG_DEFAULT_CHAIN_LEN;
    xorbit_err_t err = trng_hard_reset_and_start(chain_sel);
    if (err != XORBIT_OK) {
        trng_stop();
        return err;
    }

    uint8_t block[XORBIT_TRNG_BLOCK_BYTES];
    size_t offset = 0U;
    while (offset < len) {
        err = trng_read_one_block(block, &chain_sel);
        if (err != XORBIT_OK) {
            xorbit_zeroize(block, sizeof(block));
            trng_stop();
            return err;
        }
        size_t take = len - offset;
        if (take > XORBIT_TRNG_BLOCK_BYTES) {
            take = XORBIT_TRNG_BLOCK_BYTES;
        }
        for (size_t i = 0U; i < take; i++) {
            out[offset + i] = block[i];
        }
        offset += take;
    }

    xorbit_zeroize(block, sizeof(block));
    trng_stop();
    return XORBIT_OK;
}

xorbit_err_t rp2350_trng_read_u32(uint32_t *out) {
    if (out == NULL) {
        return XORBIT_ERR_INVALID_ARG;
    }
    uint8_t buf[4];
    xorbit_err_t err = rp2350_trng_read_raw(buf, sizeof(buf));
    if (err != XORBIT_OK) {
        return err;
    }
    *out = ((uint32_t)buf[0])       |
           ((uint32_t)buf[1] << 8)  |
           ((uint32_t)buf[2] << 16) |
           ((uint32_t)buf[3] << 24);
    xorbit_zeroize(buf, sizeof(buf));
    return XORBIT_OK;
}
