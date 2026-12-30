#!/usr/bin/env python3
# ELF Security-Invariant Verifier for xorbit-pi RP2350 Firmware
# SPDX-License-Identifier: BSD-3-Clause
#
# Verifies on every built RP2350 target (.elf + .bin):
#   1. .secret_bss is 4-byte aligned and covered by crt0.S [__bss_start__, __bss_end__)
#      so startup deterministically clears .secret_bss on every reset.
#   2. All Cortex-M33 fault/system exception symbols and abort hooks (__wrap_panic,
#      __stack_chk_fail, hard_assertion_failure, abort, _exit, __aeabi_idiv0/ldiv0)
#      resolve to strong xorbit_fault_wipe_and_halt in XIP Flash (.text), and Flash
#      vector table slots [2..15] point to (xorbit_fault_wipe_and_halt | 1).
#   3. __stack_chk_guard is owned by xorbit (.data) while newlib's static-canary
#      __stack_chk_init (0xff0a0000) and stock Pico SDK panic() are absent, and
#      release targets exclude newlib dlmalloc/signal bloat (_malloc_r, _raise_r).
#   4. display_fault_wipe avoids CP0 coprocessor instructions (mcrr/mrrc) and
#      xorbit_seed_stack_canary runs without stack-protector self-checks.
#   5. Zero executable CODE sections reside in SRAM (0x20000000..0x20081FFF),
#      preserving strict SRAM W^X.
#   6. RP2350 Redundancy Coprocessor (CP7 / p7) instructions are emitted in all
#      critical security gates (derivation combiners, dual SHA-256 verification,
#      TRNG driver, RNG90 response parser, and release hardening/main dispatch).
#   7. On release targets, the RNG provider bound to each mnemonic mode is the
#      approved hardware driver and is actually used (see verify_rng.py). The
#      resolved bindings are written to <build_dir>/<target>.rng.json.

import json
import os
import re
import struct
import subprocess
import sys

from elf_image import ImageError
from verify_rng import RngError, verify_release_rng

REQUIRED_FAULT_SYMS = (
    "isr_nmi",
    "isr_hardfault",
    "isr_memmanage",
    "isr_busfault",
    "isr_usagefault",
    "isr_securefault",
    "isr_debugmonitor",
    "isr_invalid",
    "isr_svcall",
    "isr_pendsv",
    "isr_systick",
    "__wrap_panic",
    "hard_assertion_failure",
    "__stack_chk_fail",
    "abort",
    "_exit",
    "__aeabi_idiv0",
    "__aeabi_ldiv0",
    "panic_wipe_and_halt",
)

FORBIDDEN_ALL_SYMS = (
    "__stack_chk_init",
    "panic",
    "irq_handler_chain_slots",
    "irq_handler_chain_first_slot",
    "irq_handler_chain_remove_tail",
)

FORBIDDEN_RELEASE_SYMS = (
    "_malloc_r",
    "_free_r",
    "_realloc_r",
    "_calloc_r",
    "_raise_r",
    "raise",
    "signal",
    "_signal_r",
)

REQUIRED_RCP_FUNCS_COMMON = (
    "xorbit_ct_equal_rbool",
    "xorbit_buf_non_constant_rbool",
    "xorbit_sha256_verified",
    "xorbit_trng_condition",
    "rp2350_trng_read_blocks",
    "rng90_parse_random_rsp",
)

REQUIRED_SECRET_BSS_SYMS_RELEASE = (
    "g_dice_rolls",
    "g_word_indices",
    "g_quiz_items",
    "g_fb",
)

REQUIRED_SECRET_BSS_SYMS_BENCH = (
    "g_bench_secret_canary",
    "g_fb",
)

REQUIRED_RCP_FUNCS_RELEASE = (
    "xorbit_derive_2src",
    "xorbit_derive_3src",
    "xorbit_derive_dice_only",
    "xorbit_derive_rng_only",
    "security_init_release",
    "main",
)

REQUIRED_RCP_FUNCS_BENCH = (
    "security_init_bench",
)


def extract_func_disasm(disasm: str, func_name: str) -> str:
    m = re.search(
        rf"^[0-9a-fA-F]+ <{re.escape(func_name)}>:\n(.*?)(?:\n\n|\Z)",
        disasm,
        re.MULTILINE | re.DOTALL,
    )
    return m.group(1) if m else ""


def verify_target(build_dir: str, tgt: str) -> None:
    elf = os.path.join(build_dir, f"{tgt}.elf")
    bin_path = os.path.join(build_dir, f"{tgt}.bin")

    nm_out = subprocess.check_output(["arm-none-eabi-nm", elf], text=True)
    syms = {}
    types = {}
    for line in nm_out.splitlines():
        parts = line.split()
        if len(parts) == 3:
            addr_s, sym_t, name = parts
            syms[name] = int(addr_s, 16)
            types[name] = sym_t

    bss_start = syms["__bss_start__"]
    bss_end = syms["__bss_end__"]
    sec_start = syms["__secret_bss_start__"]
    sec_end = syms["__secret_bss_end__"]
    if not (bss_start <= sec_start < sec_end == bss_end):
        raise SystemExit(
            f"{tgt}: .secret_bss [0x{sec_start:08x}..0x{sec_end:08x}) not covered by "
            f"crt0 BSS [0x{bss_start:08x}..0x{bss_end:08x})"
        )
    if (bss_end - bss_start) % 4 != 0 or (sec_end - sec_start) % 4 != 0:
        raise SystemExit(f"{tgt}: BSS / .secret_bss not 4-byte aligned")

    req_secret_syms = (
        REQUIRED_SECRET_BSS_SYMS_RELEASE if "_release_" in tgt else REQUIRED_SECRET_BSS_SYMS_BENCH
    )
    for sym in req_secret_syms:
        if sym not in syms:
            raise SystemExit(f"{tgt}: missing required .secret_bss symbol {sym}")
        addr = syms[sym]
        if not (sec_start <= addr < sec_end):
            raise SystemExit(
                f"{tgt}: secret symbol {sym} at 0x{addr:08x} is outside "
                f".secret_bss [0x{sec_start:08x}..0x{sec_end:08x})"
            )

    stack_btm = syms["__StackBottom"]
    scratch_y_end = syms["__scratch_y_end__"]
    if stack_btm < scratch_y_end + 64 or (stack_btm % 32) != 0:
        raise SystemExit(
            f"{tgt}: invalid __StackBottom 0x{stack_btm:08x} vs __scratch_y_end__ 0x{scratch_y_end:08x}"
        )

    wipe_addr = syms["xorbit_fault_wipe_and_halt"]
    if not (0x10000000 <= wipe_addr < 0x14000000):
        raise SystemExit(f"{tgt}: xorbit_fault_wipe_and_halt not in XIP Flash (0x{wipe_addr:08x})")

    for sym in REQUIRED_FAULT_SYMS:
        if syms.get(sym) != wipe_addr or types.get(sym) != "T":
            raise SystemExit(
                f"{tgt}: {sym} resolved to {types.get(sym)} 0x{syms.get(sym, 0):08x}, "
                f"expected T 0x{wipe_addr:08x}"
            )

    for sym in FORBIDDEN_ALL_SYMS:
        if sym in syms:
            raise SystemExit(
                f"{tgt}: forbidden symbol {sym} present at 0x{syms[sym]:08x} "
                f"(type {types.get(sym)})"
            )

    if "_release_" in tgt:
        for sym in FORBIDDEN_RELEASE_SYMS:
            if sym in syms:
                raise SystemExit(
                    f"{tgt}: forbidden release bloat symbol {sym} present at 0x{syms[sym]:08x}"
                )

    if types.get("__stack_chk_guard") != "D":
        raise SystemExit(
            f"{tgt}: __stack_chk_guard has type {types.get('__stack_chk_guard')}, expected D (.data)"
        )
    if "xorbit_seed_stack_canary" not in syms:
        raise SystemExit(f"{tgt}: missing xorbit_seed_stack_canary constructor")

    disasm = subprocess.check_output(["arm-none-eabi-objdump", "-d", elf], text=True)
    fault_wipe_blocks = re.findall(
        r"^[0-9a-fA-F]+ <(display_fault_wipe|fault_[^>]+)>:\n(.*?)(?:\n\n|\Z)",
        disasm,
        re.MULTILINE | re.DOTALL,
    )
    if not any(name == "display_fault_wipe" for name, _ in fault_wipe_blocks):
        raise SystemExit(f"{tgt}: missing display_fault_wipe in disassembly")
    for fn_name, fn_body in fault_wipe_blocks:
        if re.search(r"\b(mcrr|mrrc|cdp|mcr|mrc)\b", fn_body):
            raise SystemExit(f"{tgt}: {fn_name} contains coprocessor instruction")
        if "__stack_chk_fail" in fn_body:
            raise SystemExit(f"{tgt}: {fn_name} must be no_stack_protector")

    seed_asm = extract_func_disasm(disasm, "xorbit_seed_stack_canary")
    if not seed_asm:
        raise SystemExit(f"{tgt}: missing xorbit_seed_stack_canary in disassembly")
    if "__stack_chk_fail" in seed_asm:
        raise SystemExit(f"{tgt}: xorbit_seed_stack_canary must be no_stack_protector")

    rcp_funcs = list(REQUIRED_RCP_FUNCS_COMMON)
    if "_release_" in tgt:
        rcp_funcs.extend(REQUIRED_RCP_FUNCS_RELEASE)
    else:
        rcp_funcs.extend(REQUIRED_RCP_FUNCS_BENCH)
    cp7_re = re.compile(r"\b(?:mrc|mcr|mcrr|mrrc|cdp)2?\s+(?:p7|7),")
    self_iequal_re = re.compile(r"\bmcrr2?\s+(?:p7|7),\s*7,\s*(\w+),\s*\1,\s*cr?0\b")
    rcp_instr_total = 0
    for fn_name in rcp_funcs:
        fn_asm = extract_func_disasm(disasm, fn_name)
        if not fn_asm:
            raise SystemExit(f"{tgt}: missing RCP-hardened function {fn_name} in disassembly")
        matches = cp7_re.findall(fn_asm)
        if not matches:
            raise SystemExit(
                f"{tgt}: {fn_name} contains zero CP7 (p7) RCP instructions"
            )
        if self_iequal_re.search(fn_asm):
            raise SystemExit(
                f"{tgt}: {fn_name} contains degenerate self-comparing rcp_iequal(rX, rX)"
            )
        rcp_instr_total += len(matches)

    with open(bin_path, "rb") as f:
        vec_bytes = f.read(16 * 4)
    vectors = struct.unpack("<16I", vec_bytes)
    expected_thumb = wipe_addr | 1
    for idx in range(2, 16):
        if vectors[idx] != expected_thumb:
            raise SystemExit(
                f"{tgt}: Flash vector[{idx}] = 0x{vectors[idx]:08x}, "
                f"expected 0x{expected_thumb:08x}"
            )

    sec_out = subprocess.check_output(["arm-none-eabi-objdump", "-h", elf], text=True)
    lines = sec_out.splitlines()
    for i, line in enumerate(lines):
        parts = line.split()
        if len(parts) >= 4 and parts[0].isdigit():
            vma = int(parts[3], 16)
            flags = lines[i + 1] if (i + 1) < len(lines) else ""
            if "CODE" in flags and (0x20000000 <= vma < 0x20082000):
                raise SystemExit(
                    f"{tgt}: executable CODE section {parts[1]} in SRAM (0x{vma:08x})"
                )

    # Catch executable Arm/Thumb code placed inside non-CODE SRAM sections
    # (e.g. .data trampolines like Pico SDK's irq_handler_chain.S) via ELF
    # mapping symbols ($t / $a).
    spec_out = subprocess.check_output(
        ["arm-none-eabi-nm", "--special-syms", elf], text=True
    )
    for line in spec_out.splitlines():
        parts = line.split()
        if len(parts) == 3:
            addr_s, _, name = parts
            if name in ("$t", "$a") or name.startswith(("$t.", "$a.")):
                addr = int(addr_s, 16)
                if 0x20000000 <= addr < 0x20082000:
                    raise SystemExit(
                        f"{tgt}: executable code mapping symbol {name} in SRAM (0x{addr:08x})"
                    )

    print(
        f"  [OK] {tgt}: .secret_bss=0x{sec_start:08x}..0x{sec_end:08x} (== __bss_end__), "
        f"vectors[2..15]->0x{expected_thumb:08x}, CP7 RCP={rcp_instr_total} ops, SRAM W^X clean"
    )


def verify_rng(build_dir: str, tgt: str) -> None:
    result_path = os.path.join(build_dir, f"{tgt}.rng.json")
    if os.path.exists(result_path):
        os.remove(result_path)
    try:
        result = verify_release_rng(build_dir, tgt)
    except (RngError, ImageError) as exc:
        raise SystemExit(f"RNG verification failed: {exc}") from exc
    with open(result_path, "w", encoding="utf-8") as f:
        json.dump(result, f, indent=2)
    for mode, info in result["modes"].items():
        print(f"  [OK] {tgt}: {mode} -> {info['combiner']}("
              f"{', '.join(info['providers']) or 'no hardware RNG'})")


def main() -> int:
    if len(sys.argv) < 3:
        print(f"Usage: {sys.argv[0]} <build_dir> <target> [<target>...]", file=sys.stderr)
        return 1
    build_dir = sys.argv[1]
    for tgt in sys.argv[2:]:
        verify_target(build_dir, tgt)
        if "_release_" in tgt:
            verify_rng(build_dir, tgt)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
