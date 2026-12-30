/*
 * Host Unit Tests: Viewport-Adaptive UX Presenter (240x135, 240x240, 320x240)
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * Mocks drivers/display.h with a dynamically sized heap framebuffer so ASan +
 * UBSan verify zero out-of-bounds pixel writes across all screens & viewports.
 */
#include "drivers/display.h"
#include "entropy/xorbit_entropy.h"
#include "ux/gfx.h"
#include "ux/ux_view.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failures = 0;

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, (msg)); \
        g_failures++; \
    } \
} while (0)

/* =========================================================================
 * Mock Display Backend
 * ========================================================================= */

static int       g_mock_w = 0;
static int       g_mock_h = 0;
static uint16_t *g_mock_fb = NULL;
static uint32_t  g_flush_count = 0U;

static void mock_display_setup(int w, int h) {
    free(g_mock_fb);
    g_mock_w = w;
    g_mock_h = h;
    g_mock_fb = (uint16_t *)calloc((size_t)w * (size_t)h, sizeof(uint16_t));
    g_flush_count = 0U;
}

static void mock_display_teardown(void) {
    free(g_mock_fb);
    g_mock_fb = NULL;
    g_mock_w = 0;
    g_mock_h = 0;
}

void display_init(void) {}
int display_width(void) { return g_mock_w; }
int display_height(void) { return g_mock_h; }
const char *display_board_name(void) { return "mock-host"; }
uint16_t *display_framebuffer(void) { return g_mock_fb; }
size_t display_framebuffer_bytes(void) {
    return (size_t)g_mock_w * (size_t)g_mock_h * sizeof(uint16_t);
}
static uint8_t g_mock_brightness = 50U;
static uint8_t g_mock_profile    = 0U;

void display_flush(void) { g_flush_count++; }
void display_set_backlight(bool on) { (void)on; }
uint8_t display_get_brightness(void) { return g_mock_brightness; }
void display_set_brightness(uint8_t pct) { g_mock_brightness = pct; }
uint8_t display_profile_count(void) { return 4U; }
uint8_t display_get_profile(void) { return g_mock_profile; }
const char *display_profile_name(uint8_t profile_idx) {
    (void)profile_idx;
    return "MOCK-G2.2";
}
void display_set_profile(uint8_t profile_idx) { g_mock_profile = profile_idx; }
void display_wipe_gram(void) {
    if (g_mock_fb != NULL) {
        memset(g_mock_fb, 0, display_framebuffer_bytes());
    }
}
void display_fault_wipe(void) {
    display_wipe_gram();
}

static size_t count_non_bg_pixels(uint16_t bg) {
    size_t n = 0U;
    size_t total = (size_t)g_mock_w * (size_t)g_mock_h;
    for (size_t i = 0U; i < total; i++) {
        if (g_mock_fb[i] != bg) {
            n++;
        }
    }
    return n;
}

/* =========================================================================
 * Viewport Test Runner
 * ========================================================================= */

static void exercise_viewport(int w, int h, uint8_t expected_wpp) {
    mock_display_setup(w, h);
    CHECK(g_mock_fb != NULL, "mock framebuffer allocation");

    uint8_t wpp = ux_view_words_per_page();
    CHECK(wpp == expected_wpp, "words_per_page matches viewport class");
    CHECK(wpp > 0U && (XORBIT_BIP39_WORD_COUNT % wpp) == 0U,
          "words_per_page divides 24 evenly");

    /* 1. Boot splash, beta notice, & boot-time glitch/tamper alert */
    ux_view_boot_splash();
    CHECK(g_flush_count == 1U, "boot splash flushed");
    CHECK(count_non_bg_pixels(COL_BG) > 100U, "boot splash drew content");

    ux_view_beta_warning();
    CHECK(count_non_bg_pixels(COL_BG) > 200U, "beta warning drew content");

    ux_view_glitch_warning(0U);
    CHECK(count_non_bg_pixels(COL_BG) > 200U, "glitch warning (powman) drew content");
    ux_view_glitch_warning(0x05U);
    CHECK(count_non_bg_pixels(COL_BG) > 200U, "glitch warning (det mask) drew content");

    /* 2. Mode select */
    static const ux_mode_info_t mode_2src = {
        .id          = XORBIT_MODE_2SRC,
        .short_label = "2-SRC",
        .full_label  = "2-SOURCE XOR",
        .title       = "2-Source XOR",
        .badge       = "DEFAULT",
        .badge_style = UX_BADGE_GOOD,
        .sources     = "Sources: 100+ Dice " UX_CHAR_XOR " RP2350",
        .desc        = {
            "Standard 2-board Pico 2 setup.",
            "XORs 100+ dice rolls with the",
            "on-chip TRNG."
        },
        .desc_lines  = 3U,
        .warning     = false
    };
    static const ux_mode_info_t mode_rng = {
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
    };
    const ux_mode_info_t *modes[2] = {&mode_2src, &mode_rng};

    ux_mode_select_vm_t mvm;
    mvm.modes        = modes;
    mvm.count        = 2U;
    mvm.cursor       = 0U;
    mvm.toast.active = true;
    mvm.toast.text   = "MULTI-SWITCH IGNORED";
    mvm.toast.style  = UX_TOAST_WARN;
    ux_view_mode_select(&mvm);
    CHECK(count_non_bg_pixels(COL_BG) > 200U, "mode select drew content");

    mvm.cursor       = 1U;
    mvm.toast.active = false;
    ux_view_mode_select(&mvm);

    /* 3. RNG warning */
    ux_view_rng_warning();
    CHECK(count_non_bg_pixels(COL_BG) > 200U, "rng warning drew content");

    /* 4. Dice entry: empty, mid-progress, >=100 ready + hold bar + toast */
    uint8_t rolls[120];
    for (size_t i = 0U; i < sizeof(rolls); i++) {
        rolls[i] = (uint8_t)('1' + (i % 6U));
    }
    ux_dice_entry_vm_t dvm;
    memset(&dvm, 0, sizeof(dvm));
    dvm.mode_info   = &mode_2src;
    dvm.rolls       = rolls;
    dvm.count       = 0U;
    dvm.current_die = 1U;
    ux_view_dice_entry(&dvm);

    dvm.count       = 15U;
    dvm.current_die = 4U;
    ux_view_dice_entry(&dvm);

    dvm.count         = 105U;
    dvm.current_die   = 6U;
    dvm.hold_btn      = UX_HOLD_A;
    dvm.show_hold_bar = true;
    dvm.hold_pct      = 65;
    dvm.toast.active  = true;
    dvm.toast.text    = "100 REACHED! HOLD A:DONE";
    dvm.toast.style   = UX_TOAST_GOOD;
    ux_view_dice_entry(&dvm);
    CHECK(count_non_bg_pixels(COL_BG) > 200U, "dice entry drew content");

    static const ux_mode_info_t mode_dice = {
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
    };
    ux_view_confirm_dice_finish(&mode_2src, 105U);
    ux_view_confirm_weak_dice(&mode_dice, 100U, XORBIT_DICE_QUALITY_SKEWED);
    CHECK(count_non_bg_pixels(COL_BG) > 200U, "weak dice warning (dice-only skewed) drew content");
    ux_view_confirm_weak_dice(&mode_dice, 100U, XORBIT_DICE_QUALITY_PATTERNED);
    CHECK(count_non_bg_pixels(COL_BG) > 200U, "weak dice warning (dice-only patterned) drew content");
    ux_view_confirm_weak_dice(&mode_2src, 105U, XORBIT_DICE_QUALITY_SKEWED);
    CHECK(count_non_bg_pixels(COL_BG) > 200U, "weak dice warning (2-src skewed) drew content");
    ux_view_confirm_weak_dice(&mode_2src, 2048U, XORBIT_DICE_QUALITY_PATTERNED);
    CHECK(count_non_bg_pixels(COL_BG) > 200U, "weak dice warning (2-src patterned) drew content");
    ux_view_confirm_dice_abort(42U);

    /* 5. Generating pipeline (5 steps) */
    ux_gen_vm_t gvm;
    memset(&gvm, 0, sizeof(gvm));
    gvm.mode_info  = &mode_2src;
    gvm.labels[0]  = "Dice SHA-256";
    gvm.labels[1]  = "RP2350 TRNG (4x192b)";
    gvm.labels[2]  = "RNG90 Wake + Random";
    gvm.labels[3]  = "Dual SHA-256 Check";
    gvm.labels[4]  = "3-Way XOR + BIP39";
    gvm.status[0]  = (uint8_t)XORBIT_STEP_OK;
    gvm.status[1]  = (uint8_t)XORBIT_STEP_RUNNING;
    gvm.status[2]  = 0U;
    gvm.status[3]  = 0U;
    gvm.status[4]  = (uint8_t)XORBIT_STEP_FAIL;
    gvm.step_count = 5U;
    ux_view_generating(&gvm);
    CHECK(count_non_bg_pixels(COL_BG) > 100U, "generating view drew content");

    /* Completed pipeline state (shows "Press A to continue" footer) */
    for (uint8_t i = 0U; i < gvm.step_count; i++) {
        gvm.status[i] = (uint8_t)XORBIT_STEP_OK;
    }
    ux_view_generating(&gvm);
    CHECK(count_non_bg_pixels(COL_BG) > 100U, "completed generating view drew content");

    /* 2-step Dice-Only generating pipeline */
    memset(&gvm, 0, sizeof(gvm));
    gvm.mode_info  = &mode_2src;
    gvm.labels[0]  = "Dice Dual SHA-256";
    gvm.labels[1]  = "BIP39 24-Word Encode";
    gvm.status[0]  = (uint8_t)XORBIT_STEP_OK;
    gvm.status[1]  = (uint8_t)XORBIT_STEP_OK;
    gvm.step_count = XORBIT_DICE_STEP_COUNT;
    ux_view_generating(&gvm);
    CHECK(count_non_bg_pixels(COL_BG) > 100U, "2-step generating view drew content");

    /* 6. Mnemonic pages, quiz intro, quiz question, wipe confirm */
    uint16_t words[XORBIT_BIP39_WORD_COUNT];
    for (uint8_t i = 0U; i < XORBIT_BIP39_WORD_COUNT; i++) {
        words[i] = (uint16_t)(i * 73U);
    }
    uint8_t total_pages = (uint8_t)(XORBIT_BIP39_WORD_COUNT / wpp);
    for (uint8_t p = 0U; p < total_pages; p++) {
        ux_view_mnemonic_page(words, p, wpp, total_pages);
        CHECK(count_non_bg_pixels(COL_BG) > 200U, "mnemonic page drew content");
    }

    ux_view_quiz_intro(true, 7U);

    ux_quiz_vm_t qvm;
    qvm.quiz_idx       = 5U;
    qvm.word_pos       = 19U;
    qvm.choices[0]     = 0U;
    qvm.choices[1]     = 512U;
    qvm.choices[2]     = 1024U;
    qvm.choices[3]     = 2047U;
    qvm.cursor         = 2U;
    qvm.wrong_feedback = true;
    ux_view_quiz_question(&qvm);
    CHECK(count_non_bg_pixels(COL_BG) > 200U, "quiz question drew content");

    ux_view_wipe_confirm();

    /* 7. Error & wiped halt */
    ux_error_vm_t evm;
    evm.title = "RNG90 CRC MISMATCH";
    evm.code  = "ERR_RNG90_CRC";
    evm.line1 = "Response CRC-16 check failed";
    evm.line2 = "on Random cmd. Bus fault.";
    ux_view_error(&evm);
    CHECK(count_non_bg_pixels(COL_BG) > 200U, "error view drew content");

    ux_view_wiped_halt();
    CHECK(count_non_bg_pixels(COL_BLACK) > 100U, "wiped halt drew content");

    mock_display_teardown();
}

int main(void) {
    /* Waveshare Pico-LCD-1.14 (240x135) -> 3 words/page x 8 pages */
    exercise_viewport(240, 135, 3U);

    /* Waveshare Pico-LCD-1.3 (240x240) -> 6 words/page x 4 pages */
    exercise_viewport(240, 240, 6U);

    /* Future larger viewport sanity check (320x240) -> 6 words/page x 4 pages */
    exercise_viewport(320, 240, 6U);

    if (g_failures == 0) {
        printf("PASS: test_ux_view (240x135, 240x240, 320x240)\n");
        return 0;
    }
    fprintf(stderr, "FAILED: test_ux_view (%d failures)\n", g_failures);
    return 1;
}
