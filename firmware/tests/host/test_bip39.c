/*
 * Host Unit Tests: BIP39 24-Word English Encoding (Official Test Vectors)
 * SPDX-License-Identifier: BSD-3-Clause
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

static void check_bip39_vector(const char *label, const char *entropy_hex,
                               const char *expected_mnemonic) {
    uint8_t entropy[XORBIT_SHA256_DIGEST_SIZE];
    uint16_t indices[XORBIT_BIP39_WORD_COUNT];
    hex_to_bytes(entropy_hex, entropy, sizeof(entropy));

    xorbit_err_t err = xorbit_bip39_encode_indices(entropy, indices);
    CHECK(err == XORBIT_OK, label);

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

static void test_official_vectors(void) {
    /* Official BIP39 English 256-bit (24-word) test vectors from trezor/python-mnemonic */
    check_bip39_vector(
        "BIP39 all-zeros",
        "0000000000000000000000000000000000000000000000000000000000000000",
        "abandon abandon abandon abandon abandon abandon abandon abandon "
        "abandon abandon abandon abandon abandon abandon abandon abandon "
        "abandon abandon abandon abandon abandon abandon abandon art"
    );

    check_bip39_vector(
        "BIP39 all-0x7f",
        "7f7f7f7f7f7f7f7f7f7f7f7f7f7f7f7f7f7f7f7f7f7f7f7f7f7f7f7f7f7f7f7f",
        "legal winner thank year wave sausage worth useful "
        "legal winner thank year wave sausage worth useful "
        "legal winner thank year wave sausage worth title"
    );

    check_bip39_vector(
        "BIP39 all-0x80",
        "8080808080808080808080808080808080808080808080808080808080808080",
        "letter advice cage absurd amount doctor acoustic avoid "
        "letter advice cage absurd amount doctor acoustic avoid "
        "letter advice cage absurd amount doctor acoustic bless"
    );

    check_bip39_vector(
        "BIP39 all-0xff",
        "ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff",
        "zoo zoo zoo zoo zoo zoo zoo zoo "
        "zoo zoo zoo zoo zoo zoo zoo zoo "
        "zoo zoo zoo zoo zoo zoo zoo vote"
    );

    check_bip39_vector(
        "BIP39 trezor vector #5",
        "68a79eaca2324873eacc50cb9c6eca8cc68ea5d936f98787c60c7ebc74e6ce7c",
        "hamster diagram private dutch cause delay private meat "
        "slide toddler razor book happy fancy gospel tennis "
        "maple dilemma loan word shrug inflict delay length"
    );

    check_bip39_vector(
        "BIP39 trezor vector #6",
        "f585c11aec520db57dd353c69554b21a89b20fb0650966fa0a9d6f74fd989d8f",
        "void come effort suffer camp survey warrior heavy "
        "shoot primary clutch crush open amazing screen patrol "
        "group space point ten exist slush involve unfold"
    );
}

static void test_wordlist_invariants(void) {
    const char *first = xorbit_bip39_word(0U);
    const char *last  = xorbit_bip39_word(2047U);
    CHECK(first != NULL && strcmp(first, "abandon") == 0, "word[0] == abandon");
    CHECK(last != NULL && strcmp(last, "zoo") == 0, "word[2047] == zoo");
    CHECK(xorbit_bip39_word(2048U) == NULL, "word[2048] == NULL");
    CHECK(xorbit_bip39_word(65535U) == NULL, "word[65535] == NULL");

    /* Verify all 2048 words exist and are strictly sorted lexicographically */
    const char *prev = first;
    for (uint16_t i = 1U; i < XORBIT_BIP39_WORDLIST_SIZE; i++) {
        const char *cur = xorbit_bip39_word(i);
        CHECK(cur != NULL && strlen(cur) >= 3U && strlen(cur) <= 8U, "word length 3..8");
        if (cur != NULL && prev != NULL) {
            CHECK(strcmp(prev, cur) < 0, "wordlist strictly sorted");
        }
        prev = cur;
    }
}

static xorbit_err_t mock_hw_sha256_fault(const uint8_t *data, size_t len,
                                         uint8_t out[XORBIT_SHA256_DIGEST_SIZE]) {
    xorbit_sha256_sw_oneshot(data, len, out);
    out[0] ^= 0x80U;
    return XORBIT_OK;
}

static void test_fail_closed_and_nulls(void) {
    uint8_t entropy[XORBIT_SHA256_DIGEST_SIZE] = {0};
    uint16_t indices[XORBIT_BIP39_WORD_COUNT];
    uint16_t zeros[XORBIT_BIP39_WORD_COUNT] = {0};

    CHECK(xorbit_bip39_encode_indices(NULL, indices) == XORBIT_ERR_INVALID_ARG,
          "NULL entropy rejected");
    CHECK(xorbit_bip39_encode_indices(entropy, NULL) == XORBIT_ERR_INVALID_ARG,
          "NULL indices rejected");

    /* Dual SHA-256 mismatch during checksum calculation must fail closed & wipe indices */
    xorbit_sha256_set_hw_backend(mock_hw_sha256_fault);
    memset(indices, 0x55, sizeof(indices));
    CHECK(xorbit_bip39_encode_indices(entropy, indices) == XORBIT_ERR_SHA256_MISMATCH,
          "checksum SHA-256 fault fails closed");
    CHECK(memcmp(indices, zeros, sizeof(indices)) == 0,
          "indices zeroized on checksum fault");
    xorbit_sha256_set_hw_backend(NULL);
}

int main(void) {
    test_official_vectors();
    test_wordlist_invariants();
    test_fail_closed_and_nulls();

    if (g_failures != 0) {
        fprintf(stderr, "test_bip39: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("test_bip39: ALL PASSED\n");
    return 0;
}
