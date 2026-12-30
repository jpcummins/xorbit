#!/usr/bin/env python3
# UF2 <-> ELF Payload Verifier and RNG Report Writer for xorbit-pi Firmware
# SPDX-License-Identifier: BSD-3-Clause
#
# Checks that the flash payload of each staged .uf2 equals the load image of
# the ELF that verify_elf.py accepted, address by address, before hashing or
# signing. The only bytes allowed in a UF2 that are not in the ELF are zero
# padding in a partially filled 256-byte page and picotool's RP2350-E10 block.
#
# With --report-dir, also writes RNG_REPORT_<target>.md for release targets
# from the bindings verify_elf.py resolved.

import argparse
import hashlib
import json
import os

from elf_image import Elf, ImageError, check_uf2


def write_report(path: str, target: str, rng: dict, uf2: dict, uf2_hash: str, args) -> None:
    lines = [
        f"# RNG verification report: `{target}`",
        "",
        "| Item | Value |",
        "| --- | --- |",
        f"| Source revision | `{args.revision}` |",
        f"| Toolchain | `{rng['toolchain']}` |",
        f"| UF2 SHA-256 | `{uf2_hash}` |",
        "",
        "| Mode | Combiner | Hardware RNG providers |",
        "| --- | --- | --- |",
    ]
    for mode, info in rng["modes"].items():
        providers = ", ".join(f"`{p}`" for p in info["providers"]) or "none"
        lines.append(f"| {mode} | `{info['combiner']}` | {providers} |")
    lines += ["", "| Provider | Defined by |", "| --- | --- |"]
    lines += [f"| `{name}` | `{info['object']}` |" for name, info in rng["providers"].items()]
    regs = rng["trng"]["registers"]
    lines += [
        "",
        f"`{rng['trng']['reader']}` reads `EHR_DATA0`..`EHR_DATA5` at "
        f"`{regs['EHR_DATA0']}`..`{regs['EHR_DATA5']}`.",
        "",
        "| Check | Result |",
        "| --- | --- |",
        f"| Host unit tests (mock providers) | {args.host_tests} |",
        f"| RNG verifier regression tests | {args.verifier_tests} |",
        "| Linked image: provider selection and use | passed |",
        f"| UF2 payload equals verified ELF | passed ({uf2['payload_bytes']} bytes, "
        f"{uf2['padding_bytes']} padding, {uf2['e10_blocks']} RP2350-E10 block) |",
        "| Physical device: provider runs during derivation | **not tested** |",
        "",
    ]
    with open(path, "w", encoding="utf-8") as f:
        f.write("\n".join(lines))


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--elf-dir", required=True, help="build directory holding the verified ELFs")
    ap.add_argument("--uf2-dir", required=True, help="directory holding the UF2s to be shipped")
    ap.add_argument("--report-dir", help="write RNG_REPORT_<target>.md for release targets here")
    ap.add_argument("--revision", default="unknown")
    ap.add_argument("--host-tests", default="**not tested**")
    ap.add_argument("--verifier-tests", default="**not tested**")
    ap.add_argument("targets", nargs="+")
    args = ap.parse_args()

    for target in args.targets:
        try:
            with open(os.path.join(args.elf_dir, f"{target}.elf"), "rb") as f:
                elf = Elf(f.read())
            with open(os.path.join(args.uf2_dir, f"{target}.uf2"), "rb") as f:
                raw = f.read()
            result = check_uf2(raw, elf)
        except (OSError, ImageError) as exc:
            raise SystemExit(f"UF2 verification failed: {target}: {exc}") from exc
        print(f"  [OK] {target}.uf2: {result['payload_bytes']} payload bytes at "
              f"0x{result['start']:08x}..0x{result['end']:08x} match the verified ELF "
              f"({result['padding_bytes']} padding bytes, {result['e10_blocks']} E10 block)")
        if args.report_dir and "_release_" in target:
            with open(os.path.join(args.elf_dir, f"{target}.rng.json"), encoding="utf-8") as f:
                rng = json.load(f)
            write_report(os.path.join(args.report_dir, f"RNG_REPORT_{target}.md"),
                         target, rng, result, hashlib.sha256(raw).hexdigest(), args)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
