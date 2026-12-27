/*
 * Host Unit Tests: Cross-Project Dice -> 24-Word Mnemonic Compatibility
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * Ports the dice-roll seed vectors unit-tested by SeedSigner and documented
 * by Coldcard so that identical dice input produces an identical 24-word
 * BIP39 mnemonic on xorbit-pi:
 *
 *   - Coldcard sample "123456" from coldcard.com/docs/verifying-dice-roll-math
 *     (asserted by SeedSigner's tests/test_mnemonic_generation.py::
 *     test_verify_against_coldcard_sample)
 *   - Three 99-roll vectors from SeedSigner's tests/test_mnemonic_generation.py::
 *     test_known_dice_rolls
 *
 * Shared math, identical in all three projects:
 *   entropy = SHA-256(raw ASCII '1'..'6' roll string, no prefix, no newline)
 *   words   = BIP39 24-word encoding of the full 32-byte digest
 *
 * Every expected digest below was independently confirmed with
 * `printf '%s' "<rolls>" | sha256sum`, and every expected mnemonic was
 * reproduced by both reference implementations:
 *   - Coldcard public-domain docs/rolls.py (entropy_to_mnemonic24)
 *   - SeedSigner seedsigner.helpers.mnemonic_generation.generate_mnemonic_from_dice
 *
 * Deliberate policy difference (pinned by test_min_rolls_policy_gate below):
 * xorbit-pi requires >= XORBIT_MIN_DICE_ROLLS (100) rolls, while SeedSigner
 * uses exactly 99 rolls for a 24-word seed and Coldcard accepts any count
 * (warning below 99). The digest math itself is byte-for-byte identical for
 * the same roll string, so users can cross-verify a xorbit-pi dice-only seed
 * against either project's tooling.
 */
#include "entropy/xorbit_entropy.h"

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

static void hex_to_bytes(const char *hex, uint8_t *out, size_t out_len) {
    for (size_t i = 0U; i < out_len; i++) {
        unsigned int v = 0U;
        if (sscanf(hex + i * 2U, "%2x", &v) != 1) {
            fprintf(stderr, "Bad hex literal\n");
            exit(1);
        }
        out[i] = (uint8_t)v;
    }
}

/* Exact post-validation math used by xorbit_dice_hash_buffer() (dice.c) and
 * xorbit_derive_dice_only() (combine.c): dual-verified SHA-256 over the raw
 * ASCII rolls, then BIP39 24-word encoding.
 *
 * The roll-count policy gate is bypassed here because the published
 * reference vectors use 6 and 99 rolls, below xorbit's deliberate 100-roll
 * minimum; that policy difference is pinned separately in
 * test_min_rolls_policy_gate(). */
static xorbit_err_t dice_shared_math(const char *rolls, size_t len,
                                     uint8_t digest_out[XORBIT_SHA256_DIGEST_SIZE],
                                     uint16_t indices_out[XORBIT_BIP39_WORD_COUNT]) {
    xorbit_err_t err = xorbit_sha256_verified((const uint8_t *)rolls, len, digest_out);
    if (err != XORBIT_OK) {
        return err;
    }
    return xorbit_bip39_encode_indices(digest_out, indices_out);
}

static void check_dice_compat_vector(const char *label, const char *rolls,
                                     size_t expected_len, const char *expected_digest_hex,
                                     const char *expected_mnemonic) {
    /* Guard against transcription errors in the long roll literals */
    CHECK(strlen(rolls) == expected_len, "roll string length matches source project");

    uint8_t digest[XORBIT_SHA256_DIGEST_SIZE];
    uint8_t expected_digest[XORBIT_SHA256_DIGEST_SIZE];
    uint16_t indices[XORBIT_BIP39_WORD_COUNT];
    hex_to_bytes(expected_digest_hex, expected_digest, sizeof(expected_digest));

    CHECK(dice_shared_math(rolls, strlen(rolls), digest, indices) == XORBIT_OK,
          "shared dice math succeeds");
    CHECK(memcmp(digest, expected_digest, sizeof(digest)) == 0,
          "dice SHA-256 digest matches reference project output");

    char joined[512];
    size_t pos = 0U;
    for (size_t i = 0U; i < XORBIT_BIP39_WORD_COUNT; i++) {
        const char *w = xorbit_bip39_word(indices[i]);
        CHECK(w != NULL, "valid BIP39 word index");
        if (w == NULL) {
            return;
        }
        int written = snprintf(joined + pos, sizeof(joined) - pos, "%s%s",
                               (i == 0U) ? "" : " ", w);
        CHECK(written > 0 && (size_t)written < sizeof(joined) - pos, "buffer fits mnemonic");
        pos += (size_t)written;
    }

    if (strcmp(joined, expected_mnemonic) != 0) {
        fprintf(stderr, "FAIL [%s]:\n  got:  %s\n  want: %s\n", label, joined, expected_mnemonic);
        g_failures++;
    }
}

static void test_coldcard_documented_dice_sample(void) {
    /* Coldcard "Verifying Dice Rolls" documented sample:
     *   $ echo 123456 | python3 rolls.py
     *   8d969eef6ecad3c29a3a629280e686cf0c3f5d5a86aff3ca12020c923adc6c92
     * Also `echo -n 123456 | sha256sum`. Asserted by SeedSigner's
     * test_verify_against_coldcard_sample. Only 6 rolls, so this checks the
     * shared digest math, not xorbit's >= 100-roll entry point. */
    check_dice_compat_vector(
        "Coldcard documented dice sample",
        "123456", 6U,
        "8d969eef6ecad3c29a3a629280e686cf0c3f5d5a86aff3ca12020c923adc6c92",
        "mirror reject rookie talk pudding throw happy era "
        "myth already payment own sentence push head sting "
        "video explain letter bomb casual hotel rather garment"
    );
}

static void test_seedsigner_known_dice_rolls(void) {
    /* SeedSigner test_known_dice_rolls: 99-roll inputs (SeedSigner's exact
     * 24-word roll count) with expected mnemonics asserted in their suite. */
    check_dice_compat_vector(
        "SeedSigner known dice rolls #1",
        "522222222222222222222222222222222222222222222555555555555555555555555555555555555555555555555555555",
        99U,
        "b79c455d0926db5bd76c32a207d2948e4666609d38a2c994fd261c2de1911249",
        "resource timber firm banner horror pupil frozen main "
        "pear direct pioneer broken grid core insane begin "
        "sister pony end debate task silk empty curious"
    );

    check_dice_compat_vector(
        "SeedSigner known dice rolls #2",
        "222222222222222222222222222222222222222222222555555555555555555555555555555555555555555555555555555",
        99U,
        "5fbdda0295cdc4c682fbb5eba6d704b90f281a45f6eab283e8b7c86abab4d50f",
        "garden uphold level clog sword globe armor issue "
        "two cute scorpion improve verb artwork blind tail "
        "raw butter combine move produce foil feature wave"
    );

    check_dice_compat_vector(
        "SeedSigner known dice rolls #3",
        "222222222222222222222222222222222222222222222555555555555555555555555555555555555555555555555555556",
        99U,
        "82c39211f153aea293a41d03ea77c619170d3f552d378dd69467f6c5eea58f12",
        "lizard broken love tired depend eyebrow excess lonely "
        "advance father various cram ignore panic feed plunge "
        "miss regret boring unique galaxy fan detail fly"
    );
}

static void test_min_rolls_policy_gate(void) {
    /* xorbit-pi deliberately enforces >= XORBIT_MIN_DICE_ROLLS (100) rolls,
     * one more than SeedSigner's 99-roll 24-word standard and Coldcard's
     * 99-roll minimum recommendation. Pin that intentional policy difference:
     * the reference vectors' shorter inputs must be rejected fail-closed by
     * the production entry points even though the digest math is shared. */
    static const char ROLLS_99[] =
        "222222222222222222222222222222222222222222222555555555555555555555555555555555555555555555555555555";
    uint8_t digest[XORBIT_SHA256_DIGEST_SIZE];
    uint8_t digest_zeros[XORBIT_SHA256_DIGEST_SIZE] = {0};
    uint16_t indices[XORBIT_BIP39_WORD_COUNT];
    uint16_t indices_zeros[XORBIT_BIP39_WORD_COUNT] = {0};

    CHECK(strlen(ROLLS_99) == 99U, "99-roll vector length");

    memset(digest, 0xAA, sizeof(digest));
    CHECK(xorbit_dice_hash_buffer((const uint8_t *)ROLLS_99, strlen(ROLLS_99), digest)
              == XORBIT_ERR_DICE_TOO_FEW,
          "99 rolls (SeedSigner 24-word count) rejected by hash_buffer");
    CHECK(memcmp(digest, digest_zeros, sizeof(digest)) == 0,
          "digest zeroized on too-few rolls");

    memset(indices, 0x55, sizeof(indices));
    CHECK(xorbit_derive_dice_only((const uint8_t *)ROLLS_99, strlen(ROLLS_99), indices, NULL, NULL)
              == XORBIT_ERR_DICE_TOO_FEW,
          "99 rolls rejected by derive_dice_only");
    CHECK(memcmp(indices, indices_zeros, sizeof(indices)) == 0,
          "indices zeroized on too-few rolls");

    CHECK(xorbit_derive_dice_only((const uint8_t *)"123456", 6U, indices, NULL, NULL)
              == XORBIT_ERR_DICE_TOO_FEW,
          "6-roll Coldcard sample rejected by derive_dice_only");
}

static void test_end_to_end_100_roll_dice_only(void) {
    /* Full production pipeline (xorbit_derive_dice_only: validation +
     * dual-verified SHA-256 + BIP39) on a 100-roll input that satisfies
     * xorbit's minimum. Expected digest and mnemonic reproduced by BOTH
     * reference implementations on this exact string:
     *   - Coldcard docs/rolls.py: entropy_to_mnemonic24(sha256(rolls))
     *   - SeedSigner generate_mnemonic_from_dice(rolls) (99+ rolls -> 24 words)
     * Roll string ('123456' * 17)[:100] mirrors the construction style of
     * Coldcard's own testing/test_rolls.py. */
    static const char ROLLS_100[] =
        "12345612345612345612345612345612345612345612345612"
        "34561234561234561234561234561234561234561234561234";
    CHECK(strlen(ROLLS_100) == 100U, "100-roll vector length");

    uint8_t digest[XORBIT_SHA256_DIGEST_SIZE];
    uint8_t expected_digest[XORBIT_SHA256_DIGEST_SIZE];
    hex_to_bytes("e56403e8522ddeae1b44a1e8148b1ba4d3b4c626ccf20980056eedcc7e0c0f35",
                 expected_digest, sizeof(expected_digest));

    CHECK(xorbit_dice_hash_buffer((const uint8_t *)ROLLS_100, strlen(ROLLS_100), digest)
              == XORBIT_OK,
          "100 rolls accepted by hash_buffer");
    CHECK(memcmp(digest, expected_digest, sizeof(digest)) == 0,
          "100-roll digest matches Coldcard/SeedSigner reference output");

    uint16_t indices[XORBIT_BIP39_WORD_COUNT];
    CHECK(xorbit_derive_dice_only((const uint8_t *)ROLLS_100, strlen(ROLLS_100),
                                  indices, NULL, NULL) == XORBIT_OK,
          "derive_dice_only succeeds on 100 rolls");

    const char *expected_mnemonic =
        "tornado cactus wheel picture target finish home neither "
        "trend picture shoulder endless deputy glide open oxygen "
        "another ability forum swear side alcohol devote random";

    char joined[512];
    size_t pos = 0U;
    for (size_t i = 0U; i < XORBIT_BIP39_WORD_COUNT; i++) {
        const char *w = xorbit_bip39_word(indices[i]);
        CHECK(w != NULL, "valid BIP39 word index");
        if (w == NULL) {
            return;
        }
        int written = snprintf(joined + pos, sizeof(joined) - pos, "%s%s",
                               (i == 0U) ? "" : " ", w);
        CHECK(written > 0 && (size_t)written < sizeof(joined) - pos, "buffer fits mnemonic");
        pos += (size_t)written;
    }
    CHECK(strcmp(joined, expected_mnemonic) == 0,
          "100-roll dice-only mnemonic matches Coldcard/SeedSigner output");
}

int main(void) {
    test_coldcard_documented_dice_sample();
    test_seedsigner_known_dice_rolls();
    test_min_rolls_policy_gate();
    test_end_to_end_100_roll_dice_only();

    if (g_failures != 0) {
        fprintf(stderr, "test_dice_compat: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("test_dice_compat: ALL PASSED\n");
    return 0;
}
