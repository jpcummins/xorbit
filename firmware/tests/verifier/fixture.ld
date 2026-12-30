/*
 * Verifier fixture layout: linked at 0x13000000, outside the Pico 2's 4 MB
 * flash, with no boot metadata, so the result can never be flashed or booted.
 * SPDX-License-Identifier: BSD-3-Clause
 */
MEMORY
{
    FLASH(rx) : ORIGIN = 0x13000000, LENGTH = 1024k
    RAM(rwx)  : ORIGIN = 0x20000000, LENGTH = 512k
}
ENTRY(main)
SECTIONS
{
    .text : { *(.text*) } > FLASH
    .rodata : { *(.rodata*) . = ALIGN(4); } > FLASH
    .ARM.exidx : { *(.ARM.exidx*) } > FLASH
    .data : { *(.data*) . = ALIGN(4); } > RAM AT > FLASH
    .bss (NOLOAD) : { *(.bss*) *(COMMON) *(.secret_bss*) } > RAM
}
