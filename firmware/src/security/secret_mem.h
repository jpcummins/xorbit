/*
 * xorbit-pi Shared Secret Memory Section Attribute
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * Centralizes placement into the linker-defined .secret_bss section so all
 * sensitive RAM buffers are deterministically zeroed by crt0.S on reset and
 * wiped unconditionally on completion or any CPU fault.
 */
#ifndef XORBIT_SECRET_MEM_H
#define XORBIT_SECRET_MEM_H

#if defined(__GNUC__) && defined(PICO_RP2350)
#define XORBIT_SECRET_BSS __attribute__((section(".secret_bss")))
#else
#define XORBIT_SECRET_BSS
#endif

#endif /* XORBIT_SECRET_MEM_H */
