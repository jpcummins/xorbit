/*
 * Xorbit-Pi Constant-Time Comparison & Compiler-Barrier Memory Zeroization
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "xorbit_entropy.h"

void xorbit_zeroize(void *ptr, size_t len) {
    if (ptr == NULL || len == 0U) {
        return;
    }
    volatile uint8_t *p = (volatile uint8_t *)ptr;
    for (size_t i = 0U; i < len; i++) {
        p[i] = 0U;
    }
#if defined(__GNUC__) || defined(__clang__)
    __asm__ __volatile__("" : : "r"(ptr) : "memory");
#endif
}

bool xorbit_ct_equal(const uint8_t *a, const uint8_t *b, size_t len) {
    if (a == NULL || b == NULL) {
        return false;
    }
    volatile uint8_t diff = 0U;
    for (size_t i = 0U; i < len; i++) {
        diff |= (uint8_t)(a[i] ^ b[i]);
    }
    return (diff == 0U);
}
