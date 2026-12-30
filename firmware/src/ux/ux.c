/*
 * xorbit-pi Viewport-Independent UX State Machine
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * Owns all UX state transitions, input handling, hold timers, shuffled quiz
 * preparation, error descriptions, and security gates. Delegates all pixel
 * rendering to ux_view.h so new display sizes require zero state-machine changes.
 */
#include "ux_interface.h"
#include "ux_view.h"
#include "drivers/display.h"
#include "drivers/input.h"
#include "drivers/rp2350_trng.h"
#include "entropy/xorbit_rcp.h"
#include "security/secret_mem.h"

#include "pico/time.h"
#include <stdio.h>
#include <string.h>

#define HOLD_DURATION_US      600000ULL /* 0.6 s */
#define HOLD_VISUAL_DELAY_US  160000ULL /* 0.16 s */
#define TOAST_DEFAULT_US      1100000ULL
#define TOAST_MULTI_US        1200000ULL
#define TOAST_READY_US        1500000ULL

/* =========================================================================
 * Mode Descriptor Table
 * ========================================================================= */

#ifndef XORBIT_BETA_BUILD
#define XORBIT_BETA_BUILD 1
#endif

static const ux_mode_info_t ALL_MODES[4] = {
    {
        .id          = XORBIT_MODE_2SRC,
        .short_label = "2-SRC",
        .full_label  = "2-SOURCE XOR",
        .title       = "2-Source XOR",
#if XORBIT_BETA_BUILD
        .badge       = "2-BOARD",
        .badge_style = UX_BADGE_INFO,
#else
        .badge       = "DEFAULT",
        .badge_style = UX_BADGE_GOOD,
#endif
        .sources     = "Sources: 100+ Dice " UX_CHAR_XOR " RP2350",
        .desc        = {
            "Standard 2-board Pico 2 setup.",
            "XORs 100+ dice rolls with the",
            "on-chip TRNG."
        },
        .desc_lines  = 3U,
        .warning     = false
    },
    {
        .id          = XORBIT_MODE_3SRC,
        .short_label = "3-SRC",
        .full_label  = "3-SOURCE XOR",
        .title       = "3-Source XOR",
        .badge       = "3-BOARD",
        .badge_style = UX_BADGE_INFO,
        .sources     = "Sources: Dice " UX_CHAR_XOR " RP2350 " UX_CHAR_XOR " RNG90",
        .desc        = {
            "Requires RNG90 add-on board.",
            "XORs dice + 2 independent RNG",
            "chips."
        },
        .desc_lines  = 3U,
        .warning     = false
    },
    {
        .id          = XORBIT_MODE_DICE_ONLY,
        .short_label = "DICE",
        .full_label  = "DICE-ONLY",
        .title       = "Dice Only",
        .badge       = "PURE D6",
        .badge_style = UX_BADGE_INFO,
        .sources     = "Sources: 100+ Dice -> SHA-256",
        .desc        = {
            "100% physical dice entropy.",
            "",
            ""
        },
        .desc_lines  = 1U,
        .warning     = false
    },
    {
        .id          = XORBIT_MODE_RNG_ONLY,
        .short_label = "RNG",
        .full_label  = "RNG-ONLY",
        .title       = "RNG Only",
        .badge       = "TESTING",
        .badge_style = UX_BADGE_WARN,
        .sources     = "Source: RP2350 TRNG",
        .desc        = {
            "Single hardware TRNG source.",
            "NOT FOR PRODUCTION / FUNDS!",
            "For testing & evaluation only."
        },
        .desc_lines  = 3U,
        .warning     = true
    }
};

static const ux_mode_info_t *find_mode_info(xorbit_mode_t mode) {
    for (size_t i = 0U; i < 4U; i++) {
        if (ALL_MODES[i].id == mode) {
            return &ALL_MODES[i];
        }
    }
    return &ALL_MODES[0];
}

/* =========================================================================
 * Toast Timer Helper
 * ========================================================================= */

typedef struct {
    bool             active;
    char             text[36];
    ux_toast_style_t style;
    uint64_t         expire_us;
} toast_state_t;

static void toast_set(toast_state_t *t, const char *msg,
                      ux_toast_style_t style, uint64_t duration_us) {
    t->active = true;
    snprintf(t->text, sizeof(t->text), "%s", msg);
    t->style     = style;
    t->expire_us = time_us_64() + duration_us;
}

static bool toast_tick(toast_state_t *t) {
    if (t->active && time_us_64() >= t->expire_us) {
        t->active = false;
        return true; /* Needs redraw */
    }
    return false;
}

static ux_toast_vm_t toast_to_vm(const toast_state_t *t) {
    ux_toast_vm_t vm;
    vm.active = t->active;
    vm.text   = t->text;
    vm.style  = t->style;
    return vm;
}

/* =========================================================================
 * 1. BOOT SPLASH
 * ========================================================================= */

void ux_show_boot_splash(void) {
    ux_view_boot_splash();

    uint64_t deadline = time_us_64() + 900000ULL;
    while (time_us_64() < deadline) {
        input_event_t ev = input_poll();
        if (ev == INPUT_A_DOWN || ev == INPUT_B_DOWN || ev == INPUT_PRESS ||
            ev == INPUT_LEFT || ev == INPUT_RIGHT || ev == INPUT_UP || ev == INPUT_DOWN) {
            break;
        }
        sleep_ms(5U);
    }
}

bool ux_confirm_beta_warning(void) {
    ux_view_beta_warning();

    for (;;) {
        input_event_t ev = input_poll();
        if (ev == INPUT_B_DOWN) {
            return false;
        }
        if (ev == INPUT_A_DOWN) {
            return true;
        }
        sleep_ms(5U);
    }
}

bool ux_confirm_glitch_warning(uint32_t trig_status) {
    ux_view_glitch_warning(trig_status);

    for (;;) {
        input_event_t ev = input_poll();
        if (ev == INPUT_B_DOWN) {
            return false;
        }
        if (ev == INPUT_A_DOWN) {
            return true;
        }
        sleep_ms(5U);
    }
}

/* =========================================================================
 * 2. MODE SELECT
 *    Hides 3-Source XOR when rng90_present == false.
 * ========================================================================= */

static void draw_mode_select(const ux_mode_info_t * const *modes, size_t count,
                             size_t cursor, const toast_state_t *toast) {
    ux_mode_select_vm_t vm;
    vm.modes  = modes;
    vm.count  = count;
    vm.cursor = cursor;
    vm.toast  = toast_to_vm(toast);
    ux_view_mode_select(&vm);
}

xorbit_mode_t ux_select_mode(bool rng90_present) {
    const ux_mode_info_t *visible[4];
    size_t count = 0U;

    for (size_t i = 0U; i < 4U; i++) {
        if (ALL_MODES[i].id == XORBIT_MODE_3SRC && !rng90_present) {
            continue; /* Hide 3-Source XOR when RNG90 hardware is not present */
        }
        visible[count++] = &ALL_MODES[i];
    }

    size_t cursor = 0U;
    toast_state_t toast = {0};
    draw_mode_select(visible, count, cursor, &toast);

    for (;;) {
        input_event_t ev = input_poll();
        bool dirty = toast_tick(&toast);

        if (ev == INPUT_LEFT && cursor > 0U) {
            cursor--;
            dirty = true;
        } else if (ev == INPUT_RIGHT && cursor + 1U < count) {
            cursor++;
            dirty = true;
        } else if (ev == INPUT_UP) {
            uint8_t b = display_get_brightness();
            b = (b >= 90U) ? 100U : (uint8_t)(b + 10U);
            display_set_brightness(b);
            char msg[36];
            snprintf(msg, sizeof(msg), "BRIGHTNESS: %u%% (UP/DN)", (unsigned)b);
            toast_set(&toast, msg, UX_TOAST_INFO, TOAST_DEFAULT_US);
            dirty = true;
        } else if (ev == INPUT_DOWN) {
            uint8_t b = display_get_brightness();
            b = (b <= 20U) ? 10U : (uint8_t)(b - 10U);
            display_set_brightness(b);
            char msg[36];
            snprintf(msg, sizeof(msg), "BRIGHTNESS: %u%% (UP/DN)", (unsigned)b);
            toast_set(&toast, msg, UX_TOAST_INFO, TOAST_DEFAULT_US);
            dirty = true;
        } else if (ev == INPUT_B_DOWN || ev == INPUT_PRESS) {
            uint8_t nprof = display_profile_count();
            if (nprof > 0U) {
                uint8_t next = (uint8_t)((display_get_profile() + 1U) % nprof);
                display_set_profile(next);
                char msg[36];
                snprintf(msg, sizeof(msg), "GAMMA %u/%u: %s",
                         (unsigned)(next + 1U), (unsigned)nprof,
                         display_profile_name(next));
                toast_set(&toast, msg, UX_TOAST_INFO, TOAST_READY_US);
                dirty = true;
            }
        } else if (ev == INPUT_A_DOWN) {
            return visible[cursor]->id;
        } else if (ev == INPUT_MULTI_REJECT) {
            toast_set(&toast, "MULTI-SWITCH IGNORED", UX_TOAST_WARN, TOAST_MULTI_US);
            dirty = true;
        }

        if (dirty) {
            draw_mode_select(visible, count, cursor, &toast);
        }
        sleep_ms(5U);
    }
}

/* =========================================================================
 * 3. RNG-ONLY NON-PRODUCTION WARNING SCREEN
 * ========================================================================= */

uint32_t ux_confirm_rng_only_risk(void) {
    ux_view_rng_warning();

    for (;;) {
        input_event_t ev = input_poll();
        if (ev == INPUT_A_DOWN) {
            return XORBIT_RNG_ONLY_CONSENT_TOKEN;
        }
        if (ev == INPUT_B_DOWN) {
            return 0U;
        }
        sleep_ms(5U);
    }
}

/* =========================================================================
 * 4. DICE ENTRY + CONFIRM FINISH / CONFIRM ABORT
 * ========================================================================= */

static void draw_dice_entry(const ux_mode_info_t *mode_info,
                            const uint8_t *rolls, size_t count,
                            uint8_t current_die,
                            ux_hold_btn_t hold_btn, uint64_t hold_elapsed_us,
                            const toast_state_t *toast) {
    ux_dice_entry_vm_t vm;
    vm.mode_info     = mode_info;
    vm.rolls         = rolls;
    vm.count         = count;
    vm.current_die   = current_die;
    vm.hold_btn      = hold_btn;
    vm.show_hold_bar = (hold_btn != UX_HOLD_NONE && hold_elapsed_us >= HOLD_VISUAL_DELAY_US);
    vm.hold_pct      = 0;
    if (vm.show_hold_bar) {
        vm.hold_pct = (int)(((hold_elapsed_us - HOLD_VISUAL_DELAY_US) * 100ULL) /
                            (HOLD_DURATION_US - HOLD_VISUAL_DELAY_US));
    }
    vm.toast = toast_to_vm(toast);
    ux_view_dice_entry(&vm);
}

static bool confirm_dice_finish(const ux_mode_info_t *mode_info, size_t count) {
    ux_view_confirm_dice_finish(mode_info, count);

    for (;;) {
        input_event_t ev = input_poll();
        if (ev == INPUT_A_DOWN) return true;
        if (ev == INPUT_B_DOWN) return false;
        sleep_ms(5U);
    }
}

static bool confirm_weak_dice(const ux_mode_info_t *mode_info, size_t count,
                              xorbit_dice_quality_t quality) {
    ux_view_confirm_weak_dice(mode_info, count, quality);

    for (;;) {
        input_event_t ev = input_poll();
        if (ev == INPUT_A_DOWN) return true;
        if (ev == INPUT_B_DOWN) return false;
        sleep_ms(5U);
    }
}

static bool confirm_dice_abort(size_t count) {
    ux_view_confirm_dice_abort(count);

    for (;;) {
        input_event_t ev = input_poll();
        if (ev == INPUT_A_DOWN) return true;
        if (ev == INPUT_B_DOWN) return false;
        sleep_ms(5U);
    }
}

xorbit_err_t ux_collect_dice(xorbit_mode_t mode,
                             uint8_t *rolls_out, size_t max_rolls,
                             size_t *roll_count_out) {
    if (rolls_out == NULL || roll_count_out == NULL || max_rolls < XORBIT_MIN_DICE_ROLLS) {
        return XORBIT_ERR_INVALID_ARG;
    }

    const ux_mode_info_t *mode_info = find_mode_info(mode);
    size_t        count       = 0U;
    uint8_t       current_die = 1U;
    ux_hold_btn_t hold_btn    = UX_HOLD_NONE;
    uint64_t      hold_start  = 0ULL;
    uint64_t      last_bar_us = 0ULL;
    toast_state_t toast       = {0};

    draw_dice_entry(mode_info, rolls_out, count, current_die, UX_HOLD_NONE, 0ULL, &toast);

    for (;;) {
        uint64_t now = time_us_64();
        bool dirty   = toast_tick(&toast);

        /* Check active button hold progress & trigger */
        if (hold_btn != UX_HOLD_NONE) {
            uint64_t elapsed = now - hold_start;
            if (elapsed >= HOLD_DURATION_US) {
                ux_hold_btn_t triggered = hold_btn;
                hold_btn = UX_HOLD_NONE;

                if (triggered == UX_HOLD_A) {
                    xorbit_rbool_t min_ok     = xorbit_rbool_from_bool(count >= XORBIT_MIN_DICE_ROLLS);
                    xorbit_rbool_t min_ok_rcp = xorbit_rcp_opaque_u32(min_ok);
                    if (count >= XORBIT_MIN_DICE_ROLLS) {
                        xorbit_rcp_btrue(min_ok_rcp);
                        xorbit_dice_quality_t quality = xorbit_dice_check_quality(rolls_out, count);
                        bool confirmed = (quality == XORBIT_DICE_QUALITY_OK)
                                             ? confirm_dice_finish(mode_info, count)
                                             : confirm_weak_dice(mode_info, count, quality);
                        if (confirmed) {
                            xorbit_rcp_btrue(xorbit_rbool_from_bool(count >= XORBIT_MIN_DICE_ROLLS));
                            *roll_count_out = count;
                            return XORBIT_OK;
                        }
                        dirty = true;
                    } else {
                        char msg[32];
                        snprintf(msg, sizeof(msg), "NEED %u MORE ROLLS",
                                 (unsigned)(XORBIT_MIN_DICE_ROLLS - count));
                        toast_set(&toast, msg, UX_TOAST_WARN, TOAST_DEFAULT_US);
                        dirty = true;
                    }
                } else if (triggered == UX_HOLD_B) {
                    if (confirm_dice_abort(count)) {
                        xorbit_zeroize(rolls_out, max_rolls);
                        *roll_count_out = 0U;
                        return XORBIT_ERR_CANCELLED;
                    }
                    dirty = true;
                }
            } else if (elapsed >= HOLD_VISUAL_DELAY_US && (now - last_bar_us) >= 30000ULL) {
                last_bar_us = now;
                dirty = true;
            }
        }

        input_event_t ev = input_poll();
        switch (ev) {
            case INPUT_UP:
            case INPUT_RIGHT:
                hold_btn = UX_HOLD_NONE;
                current_die = (uint8_t)((current_die % 6U) + 1U);
                dirty = true;
                break;

            case INPUT_DOWN:
            case INPUT_LEFT:
                hold_btn = UX_HOLD_NONE;
                current_die = (uint8_t)(((current_die + 4U) % 6U) + 1U);
                dirty = true;
                break;

            case INPUT_A_DOWN:
                if (hold_btn == UX_HOLD_NONE) {
                    hold_btn    = UX_HOLD_A;
                    hold_start  = now;
                    last_bar_us = now;
                }
                break;

            case INPUT_A_UP:
                if (hold_btn == UX_HOLD_A) {
                    hold_btn = UX_HOLD_NONE;
                    /* Short tap: record roll */
                    if (count < max_rolls) {
                        rolls_out[count++] = (uint8_t)('0' + current_die);
                        if (count == XORBIT_MIN_DICE_ROLLS) {
                            toast_set(&toast, "100 REACHED! HOLD A:DONE", UX_TOAST_GOOD, TOAST_READY_US);
                        }
                    } else {
                        toast_set(&toast, "MAX ROLLS! HOLD A:DONE", UX_TOAST_GOOD, TOAST_READY_US);
                    }
                    dirty = true;
                }
                break;

            case INPUT_B_DOWN:
                if (count == 0U) {
                    /* At 0 rolls, B returns immediately to mode select */
                    *roll_count_out = 0U;
                    return XORBIT_ERR_CANCELLED;
                }
                if (hold_btn == UX_HOLD_NONE) {
                    hold_btn    = UX_HOLD_B;
                    hold_start  = now;
                    last_bar_us = now;
                }
                break;

            case INPUT_B_UP:
                if (hold_btn == UX_HOLD_B) {
                    hold_btn = UX_HOLD_NONE;
                    /* Short tap: undo last roll */
                    if (count > 0U) {
                        rolls_out[--count] = 0U;
                    }
                    dirty = true;
                }
                break;

            case INPUT_MULTI_REJECT:
                toast_set(&toast, "MULTI-SWITCH IGNORED", UX_TOAST_WARN, TOAST_MULTI_US);
                dirty = true;
                break;

            case INPUT_PRESS:
            case INPUT_NONE:
            default:
                /* Center click intentionally ignored during dice entry */
                break;
        }

        if (dirty) {
            uint64_t elapsed = (hold_btn != UX_HOLD_NONE) ? (time_us_64() - hold_start) : 0ULL;
            draw_dice_entry(mode_info, rolls_out, count, current_die, hold_btn, elapsed, &toast);
        }
        sleep_ms(5U);
    }
}

/* =========================================================================
 * 5. GENERATING PIPELINE VIEW
 * ========================================================================= */

static ux_gen_vm_t g_gen_vm;

void ux_gen_begin(xorbit_mode_t mode) {
    memset(&g_gen_vm, 0, sizeof(g_gen_vm));
    g_gen_vm.mode_info = find_mode_info(mode);

    switch (mode) {
        case XORBIT_MODE_2SRC:
            g_gen_vm.labels[XORBIT_2SRC_STEP_DICE]      = "Dice Dual SHA-256";
            g_gen_vm.labels[XORBIT_2SRC_STEP_TRNG]      = "RP2350 TRNG (4x192b)";
            g_gen_vm.labels[XORBIT_2SRC_STEP_CONDITION] = "TRNG Condition SHA256";
            g_gen_vm.labels[XORBIT_2SRC_STEP_MIX_BIP39] = "2-Way XOR + BIP39";
            g_gen_vm.step_count = XORBIT_2SRC_STEP_COUNT;
            break;
        case XORBIT_MODE_3SRC:
            g_gen_vm.labels[XORBIT_3SRC_STEP_DICE]      = "Dice Dual SHA-256";
            g_gen_vm.labels[XORBIT_3SRC_STEP_TRNG]      = "RP2350 TRNG (4x192b)";
            g_gen_vm.labels[XORBIT_3SRC_STEP_RNG90]     = "RNG90 Wake + Random";
            g_gen_vm.labels[XORBIT_3SRC_STEP_CONDITION] = "TRNG Condition SHA256";
            g_gen_vm.labels[XORBIT_3SRC_STEP_MIX_BIP39] = "3-Way XOR + BIP39";
            g_gen_vm.step_count = XORBIT_3SRC_STEP_COUNT;
            break;
        case XORBIT_MODE_RNG_ONLY:
            g_gen_vm.labels[XORBIT_RNG_STEP_TRNG]      = "RP2350 TRNG (4x192b)";
            g_gen_vm.labels[XORBIT_RNG_STEP_CONDITION] = "TRNG Condition SHA256";
            g_gen_vm.labels[XORBIT_RNG_STEP_BIP39]     = "BIP39 24-Word Encode";
            g_gen_vm.step_count = XORBIT_RNG_STEP_COUNT;
            break;
        case XORBIT_MODE_DICE_ONLY:
        default:
            g_gen_vm.labels[XORBIT_DICE_STEP_HASH]  = "Dice Dual SHA-256";
            g_gen_vm.labels[XORBIT_DICE_STEP_BIP39] = "BIP39 24-Word Encode";
            g_gen_vm.step_count = XORBIT_DICE_STEP_COUNT;
            break;
    }

    ux_view_generating(&g_gen_vm);
}

void ux_gen_progress_cb(uint8_t step_index, xorbit_step_status_t status, void *user_ctx) {
    (void)user_ctx;
    if (step_index < g_gen_vm.step_count) {
        g_gen_vm.status[step_index] = (uint8_t)status;
        ux_view_generating(&g_gen_vm);
        /* Brief visual cadence so each pipeline stage is legible */
        sleep_ms((status == XORBIT_STEP_FAIL) ? 350U : 120U);
    }
}

void ux_gen_wait_continue(void) {
    /* Keep the completed generation screen visible until an explicit fresh
     * button press. Release events are ignored so a button held from the
     * previous screen cannot auto-dismiss this one. */
    for (;;) {
        input_event_t ev = input_poll();
        if (ev == INPUT_A_DOWN || ev == INPUT_B_DOWN || ev == INPUT_PRESS) {
            return;
        }
        sleep_ms(5U);
    }
}

/* =========================================================================
 * 6. MNEMONIC VIEW + 24-WORD QUIZ + WIPE CONFIRM
 * ========================================================================= */

typedef struct {
    uint8_t  word_pos;    /* 0..23 */
    uint16_t choices[4];  /* BIP39 indices */
    uint8_t  correct_idx; /* 0..3 */
} quiz_item_t;

static quiz_item_t g_quiz_items[XORBIT_BIP39_WORD_COUNT] XORBIT_SECRET_BSS;

/* Non-cryptographic xorshift64* PRNG strictly for UI quiz ordering/decoys,
 * seeded once per quiz from a single RP2350 TRNG block (avoiding ~167
 * individual TRNG hard resets during prepare_quiz). */
static uint32_t quiz_prng_next(uint64_t *state) {
    uint64_t x = *state;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    *state = x;
    return (uint32_t)((x * 0x2545F4914F6CDD1DULL) >> 32);
}

static void prepare_quiz(const uint16_t word_indices[XORBIT_BIP39_WORD_COUNT]) {
    uint8_t seed_bytes[16] = {0};
    uint64_t prng_state = 0ULL;
    if (rp2350_trng_read_raw(seed_bytes, sizeof(seed_bytes)) == XORBIT_OK) {
        uint64_t s0 = 0ULL;
        uint64_t s1 = 0ULL;
        for (size_t i = 0U; i < 8U; i++) {
            s0 |= (uint64_t)seed_bytes[i] << (i * 8U);
            s1 |= (uint64_t)seed_bytes[8U + i] << (i * 8U);
        }
        prng_state = s0 ^ s1;
    }
    xorbit_zeroize(seed_bytes, sizeof(seed_bytes));
    if (prng_state == 0ULL) {
        prng_state = time_us_64() ^ 0x9E3779B97F4A7C15ULL;
        if (prng_state == 0ULL) {
            prng_state = 1ULL;
        }
    }

    uint8_t order[XORBIT_BIP39_WORD_COUNT];
    for (uint8_t i = 0U; i < XORBIT_BIP39_WORD_COUNT; i++) {
        order[i] = i;
    }
    for (uint8_t i = XORBIT_BIP39_WORD_COUNT - 1U; i > 0U; i--) {
        uint8_t j = (uint8_t)(quiz_prng_next(&prng_state) % ((uint32_t)i + 1U));
        uint8_t tmp = order[i];
        order[i] = order[j];
        order[j] = tmp;
    }

    for (uint8_t q = 0U; q < XORBIT_BIP39_WORD_COUNT; q++) {
        uint8_t pos = order[q];
        uint16_t correct_w = word_indices[pos];

        uint16_t c[4];
        c[0] = correct_w;
        uint8_t filled = 1U;
        while (filled < 4U) {
            uint16_t cand = (uint16_t)(quiz_prng_next(&prng_state) % XORBIT_BIP39_WORDLIST_SIZE);
            bool dup = false;
            for (uint8_t k = 0U; k < filled; k++) {
                if (c[k] == cand) {
                    dup = true;
                    break;
                }
            }
            if (!dup) {
                c[filled++] = cand;
            }
        }

        /* Fisher-Yates shuffle the 4 choices */
        for (uint8_t i = 3U; i > 0U; i--) {
            uint8_t j = (uint8_t)(quiz_prng_next(&prng_state) % ((uint32_t)i + 1U));
            uint16_t tmp = c[i];
            c[i] = c[j];
            c[j] = tmp;
        }

        g_quiz_items[q].word_pos = pos;
        g_quiz_items[q].correct_idx = 0U;
        for (uint8_t i = 0U; i < 4U; i++) {
            g_quiz_items[q].choices[i] = c[i];
            if (c[i] == correct_w) {
                g_quiz_items[q].correct_idx = i;
            }
        }
        xorbit_zeroize(c, sizeof(c));
        xorbit_zeroize(&correct_w, sizeof(correct_w));
    }
    xorbit_zeroize(order, sizeof(order));
    xorbit_zeroize(&prng_state, sizeof(prng_state));
}

static void draw_quiz_question(uint8_t quiz_idx, uint8_t cursor, bool wrong_feedback) {
    ux_quiz_vm_t vm;
    vm.quiz_idx       = quiz_idx;
    vm.word_pos       = g_quiz_items[quiz_idx].word_pos;
    vm.cursor         = cursor;
    vm.wrong_feedback = wrong_feedback;
    for (uint8_t i = 0U; i < 4U; i++) {
        vm.choices[i] = g_quiz_items[quiz_idx].choices[i];
    }
    ux_view_quiz_question(&vm);
}

void ux_present_mnemonic(const uint16_t word_indices[XORBIT_BIP39_WORD_COUNT]) {
    enum {
        ST_VIEW = 0,
        ST_QUIZ_INTRO,
        ST_QUIZ_Q,
        ST_WIPE_CONFIRM
    } state = ST_VIEW;

    uint8_t words_per_page = ux_view_words_per_page();
    if (words_per_page == 0U || (XORBIT_BIP39_WORD_COUNT % words_per_page) != 0U) {
        words_per_page = 3U;
    }
    uint8_t total_pages = (uint8_t)(XORBIT_BIP39_WORD_COUNT / words_per_page);

    uint8_t page       = 0U;
    bool    quiz_ready = false;
    uint8_t quiz_idx   = 0U;
    uint8_t quiz_cur   = 0U;
    bool    wrong_fb   = false;

    ux_view_mnemonic_page(word_indices, page, words_per_page, total_pages);

    for (;;) {
        input_event_t ev = input_poll();
        if (ev == INPUT_NONE || ev == INPUT_A_UP || ev == INPUT_B_UP) {
            sleep_ms(5U);
            continue;
        }

        if (state == ST_VIEW) {
            if (ev == INPUT_RIGHT || ev == INPUT_DOWN) {
                if (page + 1U < total_pages) {
                    page++;
                    ux_view_mnemonic_page(word_indices, page, words_per_page, total_pages);
                }
            } else if (ev == INPUT_LEFT || ev == INPUT_UP || ev == INPUT_B_DOWN) {
                if (page > 0U) {
                    page--;
                    ux_view_mnemonic_page(word_indices, page, words_per_page, total_pages);
                }
            } else if (ev == INPUT_A_DOWN) {
                if (page + 1U < total_pages) {
                    page++;
                    ux_view_mnemonic_page(word_indices, page, words_per_page, total_pages);
                } else {
                    state = ST_QUIZ_INTRO;
                    ux_view_quiz_intro(quiz_ready, quiz_idx);
                }
            }
        } else if (state == ST_QUIZ_INTRO) {
            if (ev == INPUT_A_DOWN) {
                if (!quiz_ready) {
                    prepare_quiz(word_indices);
                    quiz_ready = true;
                    quiz_idx   = 0U;
                    quiz_cur   = 0U;
                    wrong_fb   = false;
                }
                state = ST_QUIZ_Q;
                draw_quiz_question(quiz_idx, quiz_cur, wrong_fb);
            } else if (ev == INPUT_B_DOWN) {
                state = ST_VIEW;
                ux_view_mnemonic_page(word_indices, page, words_per_page, total_pages);
            }
        } else if (state == ST_QUIZ_Q) {
            if (ev == INPUT_UP || ev == INPUT_DOWN) {
                quiz_cur ^= 2U;
                wrong_fb = false;
                draw_quiz_question(quiz_idx, quiz_cur, wrong_fb);
            } else if (ev == INPUT_LEFT || ev == INPUT_RIGHT) {
                quiz_cur ^= 1U;
                wrong_fb = false;
                draw_quiz_question(quiz_idx, quiz_cur, wrong_fb);
            } else if (ev == INPUT_B_DOWN) {
                /* Jump straight to the page containing the queried word */
                page     = (uint8_t)(g_quiz_items[quiz_idx].word_pos / words_per_page);
                wrong_fb = false;
                state    = ST_VIEW;
                ux_view_mnemonic_page(word_indices, page, words_per_page, total_pages);
            } else if (ev == INPUT_A_DOWN) {
                if (quiz_cur == g_quiz_items[quiz_idx].correct_idx) {
                    wrong_fb = false;
                    if (quiz_idx + 1U < XORBIT_BIP39_WORD_COUNT) {
                        quiz_idx++;
                        quiz_cur = 0U;
                        draw_quiz_question(quiz_idx, quiz_cur, wrong_fb);
                    } else {
                        state = ST_WIPE_CONFIRM;
                        ux_view_wipe_confirm();
                    }
                } else {
                    wrong_fb = true;
                    draw_quiz_question(quiz_idx, quiz_cur, wrong_fb);
                }
            }
        } else if (state == ST_WIPE_CONFIRM) {
            if (ev == INPUT_A_DOWN) {
                xorbit_zeroize(g_quiz_items, sizeof(g_quiz_items));
                return;
            } else if (ev == INPUT_B_DOWN) {
                page  = 0U;
                state = ST_VIEW;
                ux_view_mnemonic_page(word_indices, page, words_per_page, total_pages);
            }
        }
    }
}

/* =========================================================================
 * 7. ERROR HALT & WIPED HALT SCREENS
 * ========================================================================= */

static void describe_error(xorbit_err_t err, ux_error_vm_t *vm) {
    switch (err) {
        case XORBIT_ERR_RNG90_NACK:
        case XORBIT_ERR_RNG90_WAKE:
        case XORBIT_ERR_RNG90_TIMEOUT:
            vm->title = "RNG90 NOT FOUND";
            vm->code  = "ERR_RNG90_NACK";
            vm->line1 = "I2C0 0x40 wake/read failed.";
            vm->line2 = "Check RNG90 board & 3V3.";
            break;
        case XORBIT_ERR_RNG90_CRC:
        case XORBIT_ERR_RNG90_LEN:
            vm->title = "RNG90 CRC MISMATCH";
            vm->code  = "ERR_RNG90_CRC";
            vm->line1 = "Response CRC-16 check failed";
            vm->line2 = "on Random cmd. Bus fault.";
            break;
        case XORBIT_ERR_RNG90_HEALTH:
        case XORBIT_ERR_RNG90_SELFTEST:
        case XORBIT_ERR_RNG90_EXEC:
            vm->title = "RNG90 HEALTH FAULT";
            vm->code  = "ERR_RNG90_HEALTH";
            vm->line1 = "RNG90 self-test or SP 800-90B";
            vm->line2 = "health test failed.";
            break;
        case XORBIT_ERR_TRNG_AUTOCORR:
        case XORBIT_ERR_TRNG_CRNGT:
        case XORBIT_ERR_TRNG_VN:
        case XORBIT_ERR_TRNG_TIMEOUT:
        case XORBIT_ERR_TRNG_FAULT:
            vm->title = "RP2350 TRNG FAULT";
            if (err == XORBIT_ERR_TRNG_AUTOCORR) {
                vm->code = "ERR_TRNG_AUTOCORR";
            } else if (err == XORBIT_ERR_TRNG_CRNGT) {
                vm->code = "ERR_TRNG_CRNGT";
            } else if (err == XORBIT_ERR_TRNG_VN) {
                vm->code = "ERR_TRNG_VN";
            } else if (err == XORBIT_ERR_TRNG_TIMEOUT) {
                vm->code = "ERR_TRNG_TIMEOUT";
            } else {
                vm->code = "ERR_TRNG_FAULT";
            }
            vm->line1 = "RNG_ISR health/timeout error";
            vm->line2 = "during EHR block collect.";
            break;
        case XORBIT_ERR_SHA256_MISMATCH:
            vm->title = "SHA-256 MISMATCH";
            vm->code  = "ERR_SHA256_MISMATCH";
            vm->line1 = "HW vs SW SHA-256 differed.";
            vm->line2 = "Possible fault or glitch.";
            break;
        case XORBIT_ERR_SHA256_TIMEOUT:
            vm->title = "SHA-256 HW FAULT";
            vm->code  = "ERR_SHA256_TIMEOUT";
            vm->line1 = "RP2350 SHA-256 accelerator";
            vm->line2 = "timed out. Fail-closed.";
            break;
        default:
            vm->title = "HARDWARE FAULT";
            vm->code  = "ERR_FAIL_CLOSED";
            vm->line1 = "Entropy or integrity check";
            vm->line2 = "failed closed.";
            break;
    }
}

void ux_show_error(xorbit_err_t err) {
    ux_error_vm_t vm;
    describe_error(err, &vm);
    ux_view_error(&vm);

    for (;;) {
        input_event_t ev = input_poll();
        if (ev == INPUT_A_DOWN || ev == INPUT_B_DOWN || ev == INPUT_PRESS) {
            return;
        }
        sleep_ms(5U);
    }
}

void ux_show_wiped_halt(void) {
    ux_view_wiped_halt();
}
