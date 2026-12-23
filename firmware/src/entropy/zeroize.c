/*
 * xorbit-pi Constant-Time Comparison & Compiler-Barrier Memory Zeroization
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "xorbit_entropy.h"
#include "xorbit_rcp.h"

#if !XORBIT_HAS_RCP
uint8_t xorbit_host_rcp_count = 0U;
#endif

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

xorbit_rbool_t xorbit_ct_equal_rbool(const uint8_t *a, const uint8_t *b, size_t len) {
    if (a == NULL || b == NULL) {
        return XORBIT_RBOOL_FALSE;
    }
    volatile uint32_t diff = 0U;
    volatile size_t checked = 0U;
    for (size_t i = 0U; i < len; i++) {
        diff |= (uint32_t)(a[i] ^ b[i]);
        checked++;
    }
    uint32_t final_diff_raw = diff;
    uint32_t final_diff_rcp = xorbit_rcp_opaque_u32(final_diff_raw);
    uint32_t checked_raw    = (uint32_t)checked;
    uint32_t checked_rcp    = xorbit_rcp_opaque_u32(checked_raw);
    uint32_t expected_len   = (uint32_t)len;
    uint32_t expected_rcp   = xorbit_rcp_opaque_u32(expected_len);

    if (final_diff_raw == 0U && checked_raw == expected_len) {
        xorbit_rcp_iequal(final_diff_rcp, 0U);
        xorbit_rcp_iequal(checked_rcp, expected_rcp);
        return XORBIT_RBOOL_TRUE;
    }
    return XORBIT_RBOOL_FALSE;
}

bool xorbit_ct_equal(const uint8_t *a, const uint8_t *b, size_t len) {
    return (xorbit_ct_equal_rbool(a, b, len) == XORBIT_RBOOL_TRUE);
}

xorbit_rbool_t xorbit_buf_non_constant_rbool(const uint8_t *buf, size_t len) {
    if (buf == NULL || len < 2U) {
        return XORBIT_RBOOL_FALSE;
    }
    uint8_t first = buf[0];
    volatile uint32_t diff = 0U;
    volatile size_t checked = 0U;
    for (size_t i = 1U; i < len; i++) {
        diff |= (uint32_t)(buf[i] ^ first);
        checked++;
    }
    uint32_t diff_raw     = diff;
    uint32_t checked_raw  = (uint32_t)checked;
    uint32_t checked_rcp  = xorbit_rcp_opaque_u32(checked_raw);
    uint32_t expected_len = (uint32_t)(len - 1U);
    uint32_t expected_rcp = xorbit_rcp_opaque_u32(expected_len);
    xorbit_rbool_t diff_ok     = xorbit_rbool_from_bool(diff_raw != 0U);
    xorbit_rbool_t diff_ok_rcp = xorbit_rcp_opaque_u32(diff_ok);

    if (diff_raw != 0U && checked_raw == expected_len) {
        xorbit_rcp_btrue(diff_ok_rcp);
        xorbit_rcp_iequal(checked_rcp, expected_rcp);
        return XORBIT_RBOOL_TRUE;
    }
    return XORBIT_RBOOL_FALSE;
}

bool xorbit_buf_is_constant(const uint8_t *buf, size_t len) {
    return (xorbit_buf_non_constant_rbool(buf, len) != XORBIT_RBOOL_TRUE);
}
