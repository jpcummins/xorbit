#!/usr/bin/env python3
# RNG Provider Verifier for xorbit-pi RP2350 Release Firmware
# SPDX-License-Identifier: BSD-3-Clause
#
# Called by verify_elf.py for every xorbit_release_* target. Proves from the
# linked image which random-number source feeds each mnemonic mode:
#   1. Every entropy-critical object was compiled for RP2350 Arm Secure from its
#      expected source, and no unapproved object was linked.
#   2. Providers, combiners, and main are unique strong symbols defined by their
#      expected objects.
#   3. For each mode returned by ux_select_mode(), main can reach only that
#      mode's combiner, passes it exactly the approved provider functions, and
#      cannot show a mnemonic if the combiner was skipped or returned an error.
#   4. Each combiner calls the providers it was given, on the buffer it then
#      conditions, before BIP-39 encoding; provider errors stop it.
#   5. rp2350_trng_read_blocks cannot return success without reading EHR_DATA0
#      through EHR_DATA5 (addresses from the pinned SDK headers), stores those
#      words in its caller's buffer, and never enables a health-test bypass.
#      rng90_get_random cannot succeed without an I2C read and a checked reply.
#   6. No other random source is linked, and combiner code cannot reach one.
#
# Anything that cannot be resolved is an error naming the target, mode, and
# reason. If a toolchain change causes that, review the new code generation
# before teaching the verifier about it. See docs/RNG_ASSURANCE.md.

import bisect
import json
import os
import re
import shlex
import subprocess

from elf_image import SHF_ALLOC, Elf
from thumb_flow import STOP, FlowError, Program, describe, maybe_zero, only

TRNG_PROVIDER = "rp2350_trng_read_blocks"
RNG90_PROVIDER = "rng90_get_random"
CONSENT_TOKEN = 0xA5C35A3C
ERROR = frozenset((0xFFFFFFFB,))   # any non-zero xorbit_err_t
ZERO = frozenset((0,))

BOARD_MACROS = {
    "xorbit_release_lcd114": "XORBIT_BOARD_PICO_LCD_114",
    "xorbit_release_lcd13": "XORBIT_BOARD_PICO_LCD_13",
}

# Mode -> xorbit_mode_t value, combiner, and AAPCS argument positions.
MODES = {
    "2SRC": {"value": 1, "combiner": "xorbit_derive_2src",
             "providers": {2: TRNG_PROVIDER}, "words": 3, "progress": 4},
    "3SRC": {"value": 2, "combiner": "xorbit_derive_3src",
             "providers": {2: TRNG_PROVIDER, 3: RNG90_PROVIDER}, "words": 4, "progress": 5},
    "DICE_ONLY": {"value": 3, "combiner": "xorbit_derive_dice_only",
                  "providers": {}, "words": 2, "progress": 3},
    "RNG_ONLY": {"value": 4, "combiner": "xorbit_derive_rng_only",
                 "providers": {1: TRNG_PROVIDER}, "words": 2, "progress": 3},
}
INVALID_MODES = (0, 5, 0xFFFFFFFF)
ARG_NAMES = ("r0", "r1", "r2", "r3", "s0", "s4", "s8")
PROGRESS_CB = "ux_gen_progress_cb"

# First consumer of each provider's output buffer inside a combiner.
CONSUMERS = {TRNG_PROVIDER: "xorbit_trng_condition",
             RNG90_PROVIDER: "xorbit_buf_non_constant_rbool"}

NORETURN = ("xorbit_wipe_and_halt", "xorbit_sram_regs_wipe_and_halt",
            "xorbit_fault_wipe_and_halt", "__stack_chk_fail")

ENTROPY_SOURCES = ("zeroize.c", "sha256_sw.c", "sha256_verify.c", "dice.c", "trng_mix.c",
                   "bip39.c", "combine.c")
CORE_OBJECTS = {f"libxorbit_entropy.a({s}.o)" for s in ENTROPY_SOURCES + ("rng90_proto.c",)}
TARGET_SOURCES = ("src/drivers/rng90_i2c.c", "src/drivers/rp2350_trng.c",
                  "src/drivers/rp2350_sha256.c", "src/ux/gfx.c", "src/ux/ux_view.c",
                  "src/ux/ux.c", "src/security/harden.c", "src/security/panic_wipe.S",
                  "src/apps/main_release.c")
BOARD_SOURCES = ("src/drivers/st7789.c", "src/drivers/input.c")
CRITICAL_SOURCES = ("src/drivers/rng90_i2c.c", "src/drivers/rp2350_trng.c",
                    "src/apps/main_release.c")

REQUIRED_DEFINES = {"PICO_RP2350": "1", "PICO_ON_DEVICE": "1", "PICO_NO_HARDWARE": "0",
                    "PICO_BUILD": "1"}
FORBIDDEN_DEFINES = ("PICO_RP2040", "PICO_RISCV", "__riscv", "XORBIT_HAS_RCP")
REQUIRED_FLAGS = ("-mcpu=cortex-m33", "-mthumb", "-mcmse")

# Secondary name-based check; the positive checks above do not rely on it.
FORBIDDEN_RNG_SYMBOL = re.compile(
    r"(get_rand_(32|64|128)|(__wrap_|__real_|_)?s?rand(om)?(_r)?|[delmnj]rand48(_r)?|srand48(_r)?|"
    r"arc4random\w*|_?getentropy(_r)?|getrandom|esp_random|rng_128\w*|xoroshiro\w*|"
    r"(fake|mock|stub)_\w*(rand|rng|trng)\w*|\w*(trng|rng|rng90)_(fake|mock|stub)\w*)")
FORBIDDEN_LINK_PATH = re.compile(r"(/pico_rand/|/tests/|main_bench|mock)")


class RngError(Exception):
    pass


class LinkMap:
    """Load list and address -> input object lookup from a GNU ld map file."""

    _PLACED = re.compile(r"^ (?:\.\S+|COMMON)?\s+0x([0-9a-f]+)\s+0x([0-9a-f]+) (\S.*)$")

    def __init__(self, text: str):
        head, sep, body = text.partition("Linker script and memory map")
        if not sep:
            raise RngError("linker map has no memory map")
        self.loads = re.findall(r"^LOAD (.+)$", body, re.MULTILINE)
        placed = []
        for line in body.splitlines():
            m = self._PLACED.match(line)
            if m and int(m.group(1), 16) and int(m.group(2), 16):
                placed.append((int(m.group(1), 16), int(m.group(2), 16), m.group(3)))
        self._placed = sorted(placed)
        self._starts = [p[0] for p in self._placed]

    def object_at(self, addr: int):
        i = bisect.bisect_right(self._starts, addr) - 1
        # Debug sections restart at low addresses; code addresses never overlap.
        while i >= 0 and self._starts[i] <= addr:
            start, size, name = self._placed[i]
            if start <= addr < start + size:
                return name
            if addr - start > 0x100000:
                break
            i -= 1
        return None


class Verifier:
    def __init__(self, target, elf, program, link_map, compile_commands, source_dir, sdk_dir):
        self.tgt = target
        self.elf, self.p, self.map = elf, program, link_map
        self.commands = compile_commands
        self.source_dir, self.sdk_dir = source_dir.rstrip("/"), sdk_dir.rstrip("/")
        self.board = target.replace("_release_", "_board_")
        self.mode = None
        self.report = {"target": target, "modes": {}, "providers": {}}

    def fail(self, reason: str):
        raise RngError(f"{self.tgt}: mode {self.mode or 'all'}: {reason}")

    def run(self) -> dict:
        try:
            self.check_build_config()
            self.check_definitions()
            self.check_other_sources()
            self.check_noreturn()
            self.check_modes()
            self.check_combiners()
            self.check_trng_hardware()
            self.check_rng90()
        except FlowError as exc:
            self.fail(f"cannot analyse linked code: {exc}")
        return self.report

    # -- 1. compile definitions and link inputs -----------------------------

    def obj(self, source: str) -> str:
        directory = self.board if source in BOARD_SOURCES else self.tgt
        return f"CMakeFiles/{directory}.dir/{source}.o"

    def check_build_config(self):
        by_output = {}
        for entry in self.commands:
            args = shlex.split(entry["command"])
            by_output[args[args.index("-o") + 1]] = (entry["file"], args)

        own = {self.obj(s): s for s in TARGET_SOURCES + BOARD_SOURCES}
        loaded = {o for o in self.map.loads if o != "linker stubs"}
        for path in sorted(loaded):
            source = by_output.get(path, (None,))[0]
            if FORBIDDEN_LINK_PATH.search(source or path):
                self.fail(f"unapproved link input {path}")
            if path in own or path == "libxorbit_entropy.a":
                continue
            if source and source.startswith(self.sdk_dir + "/"):
                continue
            if not source and (re.match(r"/usr/lib/.*\.(o|a)$", path)
                               or re.match(r"pico-sdk/src/\w+/boot_stage2/", path)):
                continue
            self.fail(f"unapproved link input {path}")
        for source in CRITICAL_SOURCES:
            if self.obj(source) not in loaded:
                self.fail(f"expected link input {self.obj(source)} is missing")
        if "libxorbit_entropy.a" not in loaded:
            self.fail("expected link input libxorbit_entropy.a is missing")

        core = {f"CMakeFiles/xorbit_entropy.dir/src/entropy/{s}.o": f"src/entropy/{s}"
                for s in ENTROPY_SOURCES}
        core["CMakeFiles/xorbit_entropy.dir/src/drivers/rng90_proto.c.o"] = "src/drivers/rng90_proto.c"
        for path in by_output:
            if path.startswith("CMakeFiles/xorbit_entropy.dir/") and path not in core:
                self.fail(f"unapproved object {path} in libxorbit_entropy.a")

        checked = {**core, **{o: s for o, s in own.items() if o in loaded}}
        for path, source in checked.items():
            if path not in by_output:
                self.fail(f"no compile command recorded for {path}")
            actual, args = by_output[path]
            if actual != f"{self.source_dir}/{source}":
                self.fail(f"{path} was compiled from {actual}, expected {source}")
            self._check_flags(path, args)
        self.report["checked_objects"] = len(checked)

    def _check_flags(self, path, args):
        defines = {}
        for i, arg in enumerate(args):
            if arg.startswith("-D"):
                name, _, value = (arg[2:] or args[i + 1]).partition("=")
                defines[name] = value if _ else "1"
            elif arg.startswith("-U"):
                self.fail(f"{path}: unexpected {arg}")
            elif arg in ("-include", "-imacros"):
                self.fail(f"{path}: unexpected forced include")
        required = dict(REQUIRED_DEFINES)
        if path.startswith(f"CMakeFiles/{self.tgt}.dir/"):
            required["XORBIT_RELEASE_BUILD"] = "1"
        elif path.startswith(f"CMakeFiles/{self.board}.dir/"):
            required[BOARD_MACROS[self.tgt]] = "1"
        for name, value in required.items():
            if defines.get(name) != value:
                self.fail(f"{path}: compiled with {name}={defines.get(name)}, expected {value}")
        for name in FORBIDDEN_DEFINES:
            if name in defines:
                self.fail(f"{path}: forbidden definition {name}")
        for flag in REQUIRED_FLAGS:
            if flag not in args:
                self.fail(f"{path}: missing {flag}")

    # -- 2. strong definitions ----------------------------------------------

    def define(self, name: str, obj: str) -> int:
        found = [s for s in self.elf.find(name) if s.defined]
        if not found:
            self.fail(f"provider or entry point {name} is missing from the linked image")
        if len(found) != 1:
            self.fail(f"{name} has {len(found)} definitions")
        sym = found[0]
        if sym.bind != "GLOBAL" or not sym.is_func:
            self.fail(f"{name} is a {sym.bind.lower()} symbol, expected a strong global function")
        actual = self.map.object_at(sym.addr)
        if actual != obj:
            self.fail(f"{name} is defined by unexpected object {actual}, expected {obj}")
        return sym.addr

    def check_definitions(self):
        combine = "libxorbit_entropy.a(combine.c.o)"
        self.addr = {
            TRNG_PROVIDER: self.define(TRNG_PROVIDER, self.obj("src/drivers/rp2350_trng.c")),
            RNG90_PROVIDER: self.define(RNG90_PROVIDER, self.obj("src/drivers/rng90_i2c.c")),
            "main": self.define("main", self.obj("src/apps/main_release.c")),
            "xorbit_trng_condition": self.define(
                "xorbit_trng_condition", "libxorbit_entropy.a(trng_mix.c.o)"),
            "xorbit_buf_non_constant_rbool": self.define(
                "xorbit_buf_non_constant_rbool", "libxorbit_entropy.a(zeroize.c.o)"),
            "xorbit_bip39_encode_indices": self.define(
                "xorbit_bip39_encode_indices", "libxorbit_entropy.a(bip39.c.o)"),
            "rng90_parse_random_rsp": self.define(
                "rng90_parse_random_rsp", "libxorbit_entropy.a(rng90_proto.c.o)"),
        }
        for mode in MODES.values():
            self.addr[mode["combiner"]] = self.define(mode["combiner"], combine)
        for name in ("ux_select_mode", "ux_present_mnemonic", "ux_confirm_rng_only_risk",
                     PROGRESS_CB):
            self.addr[name] = self.define(name, self.obj("src/ux/ux.c"))
        self.addr["rng90_probe"] = self.define("rng90_probe", self.obj("src/drivers/rng90_i2c.c"))
        for name in (TRNG_PROVIDER, RNG90_PROVIDER):
            self.report["providers"][name] = {
                "address": f"0x{self.addr[name]:08x}", "object": self.map.object_at(self.addr[name])}

    # -- 6. other random sources --------------------------------------------

    def check_other_sources(self):
        for sym in self.elf.symbols:
            if sym.defined and FORBIDDEN_RNG_SYMBOL.fullmatch(sym.name):
                self.fail(f"unapproved random source {sym.name} is linked "
                          f"(from {self.map.object_at(sym.addr)})")
            if sym.defined and sym.name.startswith("quiz_prng_next"):
                if sym.bind != "LOCAL" or self.map.object_at(sym.addr) != self.obj("src/ux/ux.c"):
                    self.fail("quiz_prng_next is not private to src/ux/ux.c")

        # Combiner code (everything it can call directly) must stay inside the
        # entropy core, libc/libgcc, and the fault handler: entropy may enter
        # only through the provider arguments checked per mode.
        edges = {}
        for site, target in self.p.direct_branches():
            fn = self.p.containing(site)
            if fn is not None:
                edges.setdefault(fn.start, set()).add(target)
        self.edges = edges
        allowed = CORE_OBJECTS | {self.obj("src/security/panic_wipe.S")}
        fault = {s.addr for n in NORETURN for s in self.elf.find(n)}
        for mode, spec in MODES.items():
            self.mode = mode
            seen, work = set(), [self.addr[spec["combiner"]]]
            while work:
                addr = work.pop()
                if addr in seen or addr in fault:
                    continue
                seen.add(addr)
                obj = self.map.object_at(addr) or "<unknown object>"
                if obj not in allowed and not obj.startswith("/usr/lib/"):
                    self.fail(f"{spec['combiner']} can reach {self.p.function_at(addr).name} "
                              f"in {obj}, outside the entropy core")
                work.extend(edges.get(addr, ()))
        self.mode = None

    # -- 3. mode dispatch in main -------------------------------------------

    def check_noreturn(self):
        self.noreturn = {s.addr for n in NORETURN for s in self.elf.find(n) if s.defined}
        for addr in self.noreturn:
            fn = self.p.function_at(addr)
            flow = self.p.analyze(fn, lambda c: STOP if c.direct in self.noreturn else None)
            if flow.returns:
                self.fail(f"{fn.name} is expected to halt but can return")

    def analyze(self, name_or_addr, on_call=None, stop_sites=frozenset()):
        addr = self.addr.get(name_or_addr, name_or_addr)

        def hook(call):
            if call.direct in self.noreturn:
                return STOP
            return on_call(call) if on_call else None
        return self.p.analyze(self.p.function_at(addr), hook, stop_sites)

    def name_of(self, value) -> str:
        atom = only(value)
        if isinstance(atom, int):
            fn = self.p.functions.get(atom & ~1)
            return f"{fn.name} ({self.map.object_at(fn.start)})" if fn else f"0x{atom:08x}"
        return describe(value)

    def run_main(self, mode_value, **forced):
        """Analyse main with ux_select_mode() and any `forced` callee pinned."""
        results = {self.addr["ux_select_mode"]: frozenset((mode_value,))}
        for name, result in forced.items():
            results[self.addr[name]] = result
        return self.analyze("main", lambda c: results.get(c.direct))

    def check_modes(self):
        combiners = {self.addr[s["combiner"]]: s["combiner"] for s in MODES.values()}
        present = self.addr["ux_present_mnemonic"]
        self._check_combiner_references(combiners)

        verified_sites = set()
        for mode, spec in MODES.items():
            self.mode = mode
            combiner = spec["combiner"]
            flow = self.run_main(spec["value"])
            for call in flow.calls.values():
                if call.direct is None:
                    self.fail(f"unresolved indirect call at 0x{call.site:08x} in main: "
                              f"{describe(call.target)}")
            calls = [c for c in flow.calls.values() if c.direct in combiners]
            for call in calls:
                if combiners[call.direct] != combiner:
                    self.fail(f"main can reach {combiners[call.direct]}, expected only {combiner}")
                self._check_bindings(spec, call)
                verified_sites.add(call.site)
            if not calls:
                self.fail(f"main never calls {combiner}")

            shown = [c for c in flow.calls.values() if c.direct == present]
            words = {only(c.arg(spec["words"])) for c in calls}
            if not shown or {only(c.arg(0)) for c in shown} != words or None in words:
                self.fail(f"mnemonic display does not use the buffer written by {combiner}")
            for result, reason in ((STOP, "without calling"), (ERROR, "after an error from")):
                flow = self.run_main(spec["value"], **{combiner: result})
                if any(c.direct == present for c in flow.calls.values()):
                    self.fail(f"mnemonic display is reachable {reason} {combiner}")

            self.report["modes"][mode] = {
                "combiner": combiner,
                "providers": list(spec["providers"].values()),
                "call_sites": sorted(f"0x{c.site:08x}" for c in calls),
            }

        self.mode = "3SRC"
        self._require_no_generation(combiners, MODES["3SRC"]["value"], "when the RNG90 is absent",
                                    rng90_probe=ZERO)
        self.mode = "RNG_ONLY"
        self._require_no_generation(combiners, MODES["RNG_ONLY"]["value"], "without consent",
                                    ux_confirm_rng_only_risk=ZERO)
        self.mode = None
        for value in INVALID_MODES:
            self._require_no_generation(combiners, value, f"for invalid mode 0x{value:x}")
        for site, target in self.p.direct_branches():
            if target in combiners and site not in verified_sites:
                self.fail(f"unverified call to {combiners[target]} at 0x{site:08x}")

    def _require_no_generation(self, combiners, value, when, **forced):
        for call in self.run_main(value, **forced).calls.values():
            if call.direct in combiners:
                self.fail(f"main can reach {combiners[call.direct]} {when}")

    def _check_combiner_references(self, combiners):
        for site, target in self.p.direct_branches():
            if target in combiners:
                fn = self.p.containing(site)
                if fn is None or fn.start != self.addr["main"]:
                    self.fail(f"{combiners[target]} is called from "
                              f"{fn.name if fn else hex(site)}, expected only main")
        pointers = {a | 1: n for a, n in combiners.items()}
        for sec in self.elf.sections:
            if not sec.flags & SHF_ALLOC:
                continue
            for off in range(-sec.addr % 4, len(sec.data) - 3, 4):
                word = int.from_bytes(sec.data[off:off + 4], "little")
                if word in pointers:
                    self.fail(f"address of {pointers[word]} is stored at 0x{sec.addr + off:08x}; "
                              "indirect calls to a combiner cannot be verified")

    def _check_bindings(self, spec, call):
        for index, expected in spec["providers"].items():
            value = call.arg(index)
            atom = only(value)
            if not isinstance(atom, int):
                self.fail(f"cannot resolve the {expected} argument of {spec['combiner']} at "
                          f"0x{call.site:08x}: {describe(value)}")
            if atom != self.addr[expected] | 1:
                self.fail(f"{spec['combiner']} is given {self.name_of(value)}, expected {expected}")
        if only(call.arg(spec["progress"])) != self.addr[PROGRESS_CB] | 1:
            self.fail(f"{spec['combiner']} progress callback is "
                      f"{self.name_of(call.arg(spec['progress']))}, expected {PROGRESS_CB}")
        if spec["value"] == MODES["RNG_ONLY"]["value"] and only(call.arg(0)) != CONSENT_TOKEN:
            self.fail(f"consent argument is {describe(call.arg(0))}")

    # -- 4. provider use inside each combiner -------------------------------

    def check_combiners(self):
        encode = self.addr["xorbit_bip39_encode_indices"]
        for mode, spec in MODES.items():
            self.mode = mode
            combiner = spec["combiner"]
            params = {("arg", ARG_NAMES[i], 0): name for i, name in spec["providers"].items()}
            progress = ("arg", ARG_NAMES[spec["progress"]], 0)
            flow = self.analyze(combiner)

            sites = {name: [] for name in params.values()}
            for call in flow.calls.values():
                if call.direct is not None:
                    continue
                atom = only(call.target)
                if atom in params:
                    sites[params[atom]].append(call)
                elif atom != progress:
                    self.fail(f"unresolved callback at 0x{call.site:08x} in {combiner}: "
                              f"{describe(call.target)}")
            if not any(c.direct == encode for c in flow.calls.values()):
                self.fail(f"{combiner} never calls xorbit_bip39_encode_indices")
            self._require_can_succeed(combiner, flow)

            for name, calls in sites.items():
                if not calls:
                    self.fail(f"{combiner} never calls its {name} argument")
                buffers = {only(c.arg(0)) for c in calls}
                consumed = {only(c.arg(0)) for c in flow.calls.values()
                            if c.direct == self.addr[CONSUMERS[name]]}
                if None in buffers or buffers != consumed:
                    self.fail(f"{combiner} does not pass the {name} buffer to {CONSUMERS[name]}")
                provider_sites = {c.site for c in calls}
                for result, reason in ((STOP, "without calling"), (ERROR, "after an error from")):
                    partial = self.analyze(
                        combiner, lambda c: result if c.site in provider_sites else None)
                    if (any(c.direct == encode for c in partial.calls.values())
                            or any(maybe_zero(v) for v in partial.returns.values())):
                        self.fail(f"{combiner} can produce a mnemonic {reason} {name}")
        self.mode = None

    # -- 5. hardware reads --------------------------------------------------

    def _require_on_success(self, addr, what, is_site_call, load_addr=None, _active=()):
        """True if `addr` cannot return zero without a matching call or load."""
        key = (addr, what)
        if key not in self._proved:
            if addr in _active:
                return False
            base = self.analyze(addr)
            stops = frozenset(
                site for (site, _), (value, width) in base.loads.items()
                if load_addr is not None and only(value) == load_addr and width == 4)

            def hook(call):
                if call.direct is None:
                    return None
                if is_site_call(call.direct):
                    return STOP
                if call.direct in self._candidates and self._require_on_success(
                        call.direct, what, is_site_call, load_addr, _active + (addr,)):
                    return STOP
                return None
            flow = self.analyze(addr, hook, stops)
            self._proved[key] = not any(maybe_zero(v) for v in flow.returns.values())
        return self._proved[key]

    def _require_can_succeed(self, name, flow):
        # Guards the "no success without X" proofs against passing vacuously.
        if not any(maybe_zero(v) for v in flow.returns.values()):
            self.fail(f"{name} never appears to return success")

    def _driver_functions(self, provider, source):
        """Functions the provider reaches directly within its own driver object."""
        seen, work = set(), [self.addr[provider]]
        while work:
            addr = work.pop()
            if addr not in seen and self.map.object_at(addr) == self.obj(source):
                seen.add(addr)
                work.extend(self.edges.get(addr, ()))
        return seen

    def check_trng_hardware(self):
        regs = self._trng_registers()
        self._require_can_succeed(TRNG_PROVIDER, self.analyze(TRNG_PROVIDER))
        self._proved = {}
        self._candidates = self._driver_functions(TRNG_PROVIDER, "src/drivers/rp2350_trng.c")
        for i in range(6):
            name = f"EHR_DATA{i}"
            if not self._require_on_success(self.addr[TRNG_PROVIDER], name,
                                            lambda _: False, regs[name]):
                self.fail(f"{TRNG_PROVIDER} can return success without reading "
                          f"{name} (0x{regs[name]:08x})")

        flows = {a: self.analyze(a) for a in self._candidates}
        readers = [a for a, f in flows.items()
                   if any(only(v) == regs["EHR_DATA0"] for v, _ in f.loads.values())]
        if len(readers) != 1:
            self.fail(f"expected one EHR_DATA reader, found {len(readers)}")
        reader = flows[readers[0]]
        for i in range(6):
            word = frozenset((("load", regs[f"EHR_DATA{i}"]),))
            dest = frozenset((("arg", "r0", 4 * i),))
            if not any(v == word and a == dest and w == 4 for a, v, w in reader.stores.values()):
                self.fail(f"{self.p.function_at(readers[0]).name} does not store EHR_DATA{i} "
                          "in its output buffer")

        writes = [(a, v) for f in flows.values() for a, v, _ in f.stores.values()
                  if a is not None and regs["TRNG_DEBUG_CONTROL"] in a]
        if not writes or any(v != ZERO for _, v in writes):
            self.fail("TRNG_DEBUG_CONTROL is not always written as zero (health tests bypassed)")
        self.report["trng"] = {
            "reader": self.p.function_at(readers[0]).name,
            "registers": {n: f"0x{regs[n]:08x}" for n in sorted(regs)},
        }

    def _trng_registers(self) -> dict:
        base = f"{self.sdk_dir}/src/rp2350/hardware_regs/include/hardware/regs"
        text = ""
        for name in ("addressmap.h", "trng.h"):
            with open(f"{base}/{name}", encoding="utf-8") as f:
                text += f.read()
        values = {m.group(1): int(m.group(2), 16) for m in re.finditer(
            r"^#define (TRNG_\w+) _u\((0x[0-9a-f]+)\)$", text, re.MULTILINE)}
        try:
            regs = {f"EHR_DATA{i}": values["TRNG_BASE"] + values[f"TRNG_EHR_DATA{i}_OFFSET"]
                    for i in range(6)}
            regs["TRNG_DEBUG_CONTROL"] = (values["TRNG_BASE"]
                                          + values["TRNG_TRNG_DEBUG_CONTROL_OFFSET"])
        except KeyError as exc:
            self.fail(f"pinned SDK register headers do not define {exc}")
        return regs

    def check_rng90(self):
        self._require_can_succeed(RNG90_PROVIDER, self.analyze(RNG90_PROVIDER))
        self._proved = {}
        self._candidates = self._driver_functions(RNG90_PROVIDER, "src/drivers/rng90_i2c.c")
        reads = {s.addr for s in self.elf.symbols
                 if s.defined and s.is_func and s.name.startswith("i2c_read_")}
        parse = self.addr["rng90_parse_random_rsp"]
        for what, targets in (("an I2C read", reads), ("rng90_parse_random_rsp", {parse})):
            if not self._require_on_success(self.addr[RNG90_PROVIDER], what,
                                            lambda a, t=targets: a in t):
                self.fail(f"{RNG90_PROVIDER} can return success without {what}")


def verify_release_rng(build_dir: str, target: str) -> dict:
    """Verify one release target; raises RngError with target, mode, and reason."""
    with open(os.path.join(build_dir, f"{target}.elf"), "rb") as f:
        elf = Elf(f.read())
    with open(os.path.join(build_dir, f"{target}.elf.map"), encoding="utf-8") as f:
        link_map = LinkMap(f.read())
    with open(os.path.join(build_dir, "compile_commands.json"), encoding="utf-8") as f:
        commands = json.load(f)
    with open(os.path.join(build_dir, "CMakeCache.txt"), encoding="utf-8") as f:
        cache = dict(re.findall(r"^(\w+):\w+=(.*)$", f.read(), re.MULTILINE))
    if cache.get("PICO_PLATFORM") != "rp2350-arm-s":
        raise RngError(f"{target}: mode all: PICO_PLATFORM is {cache.get('PICO_PLATFORM')}, "
                       "expected rp2350-arm-s")
    try:
        program = Program.from_file(elf, os.path.join(build_dir, f"{target}.elf"))
    except FlowError as exc:
        raise RngError(f"{target}: mode all: cannot disassemble: {exc}") from exc
    report = Verifier(target, elf, program, link_map, commands,
                      cache["CMAKE_HOME_DIRECTORY"], cache["PICO_SDK_PATH"]).run()
    compiler = subprocess.check_output([cache["CMAKE_C_COMPILER"], "--version"], text=True)
    report["toolchain"] = compiler.splitlines()[0]
    return report
