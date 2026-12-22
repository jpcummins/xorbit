/*
 * xorbit-pi BIP39 24-Word English Encoder
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * Encodes 256 bits of entropy + 8-bit SHA-256 checksum (264 bits total) into
 * 24 x 11-bit indices (0..2047) into the official BIP39 English wordlist.
 */
#include "xorbit_entropy.h"
#include "bip39_wordlist.h"
#include <string.h>

xorbit_err_t xorbit_bip39_encode_indices(const uint8_t entropy[XORBIT_SHA256_DIGEST_SIZE],
                                         uint16_t word_indices[XORBIT_BIP39_WORD_COUNT]) {
    if (entropy == NULL || word_indices == NULL) {
        return XORBIT_ERR_INVALID_ARG;
    }

    uint8_t hash[XORBIT_SHA256_DIGEST_SIZE];
    xorbit_err_t err = xorbit_sha256_verified(entropy, XORBIT_SHA256_DIGEST_SIZE, hash);
    if (err != XORBIT_OK) {
        xorbit_zeroize(hash, sizeof(hash));
        xorbit_zeroize(word_indices, XORBIT_BIP39_WORD_COUNT * sizeof(uint16_t));
        return err;
    }

    /* 32 bytes entropy + 1 byte checksum = 33 bytes = 264 bits */
    uint8_t bits[XORBIT_SHA256_DIGEST_SIZE + 1U];
    memcpy(bits, entropy, XORBIT_SHA256_DIGEST_SIZE);
    bits[XORBIT_SHA256_DIGEST_SIZE] = hash[0];
    xorbit_zeroize(hash, sizeof(hash));

    for (size_t w = 0U; w < XORBIT_BIP39_WORD_COUNT; w++) {
        size_t bit_pos = w * 11U;
        uint32_t acc = 0U;
        for (size_t b = 0U; b < 11U; b++) {
            size_t idx  = (bit_pos + b) >> 3;
            size_t sbit = 7U - ((bit_pos + b) & 7U);
            acc = (acc << 1) | ((uint32_t)(bits[idx] >> sbit) & 1U);
        }
        word_indices[w] = (uint16_t)acc;
    }

    xorbit_zeroize(bits, sizeof(bits));
    return XORBIT_OK;
}

const char *xorbit_bip39_word(uint16_t index) {
    if (index >= XORBIT_BIP39_WORDLIST_SIZE) {
        return NULL;
    }
    return BIP39_ENGLISH_WORDS[index];
}
