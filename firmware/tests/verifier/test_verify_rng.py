#!/usr/bin/env python3
# Regression tests for the RNG provider and UF2 payload verifiers
# SPDX-License-Identifier: BSD-3-Clause
"""Runs verify_rng.py against small linked fixtures.

Each fixture compiles copies of the real main_release.c, combiners, and RNG
drivers with stub UX/SDK code, applies one deliberate fault, and requires the
matching diagnostic. Needs arm-none-eabi-gcc and PICO_SDK_PATH (both are in the
Docker builder). Fixtures live in a temporary directory, are linked outside the
Pico 2's flash, and are never written as .uf2 files.
"""
import glob
import hashlib
import json
import os
import shlex
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
FIRMWARE = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(FIRMWARE, "scripts"))

from elf_image import (E10_BLOCK_ADDR, E10_EXTENSION_TAG, UF2_FAMILY_ABSOLUTE,  # noqa: E402
                       UF2_FAMILY_RP2350_ARM_S, UF2_MAGIC, Elf, ImageError, check_uf2)
from thumb_flow import FlowError, Program, only  # noqa: E402
from verify_rng import CORE_OBJECTS, RngError, verify_release_rng  # noqa: E402

GCC = "arm-none-eabi-gcc"
TARGET = "xorbit_release_lcd114"
FIXTURE_FLASH = (0x13000000, 0x13100000)

MAIN = "src/apps/main_release.c"
TRNG = "src/drivers/rp2350_trng.c"
RNG90 = "src/drivers/rng90_i2c.c"
COMBINE = "src/entropy/combine.c"
UX = "src/ux/ux.c"
MAIN_ANCHOR = "int main(void) {"

FAKE_RNG = """static xorbit_err_t software_rng(uint8_t out[XORBIT_TRNG_RAW_BYTES]) {
    for (size_t i = 0U; i < XORBIT_TRNG_RAW_BYTES; i++) { out[i] = (uint8_t)(i * 7U); }
    return XORBIT_OK;
}
"""
ARG_2SRC = ("rp2350_trng_read_blocks,\n                                         g_word_indices,",
            "software_rng,\n                                         g_word_indices,")
CALL_2SRC = "xorbit_derive_2src(g_dice_rolls, roll_count, rp2350_trng_read_blocks, " \
            "g_word_indices, ux_gen_progress_cb, NULL)"
AFTER_DISPATCH = "        /* Immediately wipe raw dice rolls as soon as derivation completes */"


class Fixture:
    """Builds fixture images, reusing objects whose source did not change."""

    def __init__(self, root: str):
        self.root = root
        self.objects = {}
        self.builds = 0
        sdk = os.environ["PICO_SDK_PATH"]
        self.sdk = os.path.join(root, "sdk")
        os.mkdir(self.sdk)
        os.symlink(os.path.join(sdk, "src"), os.path.join(self.sdk, "src"))
        shutil.copy(os.path.join(HERE, "stub_sdk.c"), self.sdk)

        self.tree = os.path.join(root, "tree")
        shutil.copytree(os.path.join(FIRMWARE, "src"), os.path.join(self.tree, "src"))
        shutil.copy(os.path.join(HERE, "stub_ux.c"), os.path.join(self.tree, UX))
        shutil.copy(os.path.join(HERE, "stub_harden.c"),
                    os.path.join(self.tree, "src/security/harden.c"))

        generated = os.path.join(root, "generated", "pico")
        os.makedirs(generated)
        with open(os.path.join(generated, "config_autogen.h"), "w", encoding="utf-8") as f:
            f.write('#include "boards/pico2.h"\n')
        with open(os.path.join(generated, "version.h"), "w", encoding="utf-8") as f:
            f.write("")
        includes = [os.path.dirname(generated)]
        for part in ("boards", "common/*", "rp2_common/*", "rp2350/*"):
            includes += sorted(glob.glob(f"{self.sdk}/src/{part}/include"))
        self.flags = shlex.split(
            "-mcpu=cortex-m33 -mthumb -march=armv8-m.main+fp+dsp -mfloat-abi=softfp -mcmse -O3 "
            "-DNDEBUG -std=gnu11 -ffunction-sections -fdata-sections -fstack-protector-strong "
            "-DPICO_RP2350=1 -DPICO_ON_DEVICE=1 -DPICO_NO_HARDWARE=0 -DPICO_BUILD=1 -DPICO_32BIT=1 "
            '-DPICO_BOARD=\\"pico2\\"')
        for path in includes:
            self.flags += ["-isystem", path]

    def compile(self, build: str, tree: str, obj: str, source: str, extra=()) -> dict:
        path = source if os.path.isabs(source) else os.path.join(tree, source)
        args = [GCC, *self.flags, *extra, f"-I{tree}/src", "-o", obj, "-c", path]
        with open(path, "rb") as f:
            key = (obj, tuple(extra), hashlib.sha256(f.read()).hexdigest())
        out = os.path.join(build, obj)
        os.makedirs(os.path.dirname(out), exist_ok=True)
        if key not in self.objects:
            subprocess.run(args, cwd=build, check=True, capture_output=True, text=True)
            self.objects[key] = os.path.join(self.root, f"obj{len(self.objects)}.o")
            shutil.copy(out, self.objects[key])
        shutil.copy(self.objects[key], out)
        return {"directory": build, "file": path, "command": shlex.join(args)}

    def build(self, edits=None, extra_sources=None, link_flags=()) -> str:
        self.builds += 1
        tree = os.path.join(self.root, f"tree{self.builds}")
        build = os.path.join(self.root, f"build{self.builds}")
        shutil.copytree(self.tree, tree)
        os.mkdir(build)
        for source, pairs in (edits or {}).items():
            path = os.path.join(tree, source)
            with open(path, encoding="utf-8") as f:
                text = f.read()
            for old, new in pairs:
                if text.count(old) != 1:
                    raise AssertionError(f"fixture edit matches {text.count(old)} times in {source}: {old!r}")
                text = text.replace(old, new)
            with open(path, "w", encoding="utf-8") as f:
                f.write(text)

        commands, objects = [], []
        for source in (RNG90, TRNG, UX, "src/security/harden.c", MAIN):
            obj = f"CMakeFiles/{TARGET}.dir/{source}.o"
            commands.append(self.compile(build, tree, obj, source, ["-DXORBIT_RELEASE_BUILD=1"]))
            objects.append(obj)
        for source, text in (extra_sources or {}).items():
            os.makedirs(os.path.dirname(os.path.join(tree, source)), exist_ok=True)
            with open(os.path.join(tree, source), "w", encoding="utf-8") as f:
                f.write(text)
            obj = f"CMakeFiles/{TARGET}.dir/{source}.o"
            commands.append(self.compile(build, tree, obj, source))
            objects.append(obj)
        obj = f"CMakeFiles/{TARGET}.dir/sdk/stub_sdk.c.o"
        commands.append(self.compile(build, tree, obj, os.path.join(self.sdk, "stub_sdk.c")))
        objects.append(obj)

        core = []
        for member in sorted(CORE_OBJECTS):
            name = member[member.index("(") + 1:-3]
            source = f"src/{'drivers' if name.startswith('rng90') else 'entropy'}/{name}"
            obj = f"CMakeFiles/xorbit_entropy.dir/{source}.o"
            commands.append(self.compile(build, tree, obj, source))
            core.append(obj)
        subprocess.run(["arm-none-eabi-ar", "qc", "libxorbit_entropy.a", *core], cwd=build, check=True)
        subprocess.run(
            [GCC, "-mcpu=cortex-m33", "-mthumb", "-march=armv8-m.main+fp+dsp", "-mfloat-abi=softfp",
             "-nostartfiles", "--specs=nosys.specs", "-T", os.path.join(HERE, "fixture.ld"),
             "-Wl,--gc-sections", "-Wl,--no-warn-rwx-segments", f"-Wl,-Map={TARGET}.elf.map",
             *link_flags, *objects, "libxorbit_entropy.a", "-o", f"{TARGET}.elf"],
            cwd=build, check=True, capture_output=True, text=True)

        with open(os.path.join(build, "compile_commands.json"), "w", encoding="utf-8") as f:
            json.dump(commands, f)
        with open(os.path.join(build, "CMakeCache.txt"), "w", encoding="utf-8") as f:
            f.write(f"CMAKE_HOME_DIRECTORY:INTERNAL={tree}\nPICO_SDK_PATH:PATH={self.sdk}\n"
                    f"PICO_PLATFORM:STRING=rp2350-arm-s\nCMAKE_C_COMPILER:STRING={GCC}\n")
        return build


class FixtureTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls._tmp = tempfile.TemporaryDirectory(prefix="xorbit-verifier-")
        cls.addClassCleanup(cls._tmp.cleanup)
        cls.fixture = Fixture(cls._tmp.name)
        cls.good = cls.fixture.build()

    def assert_rejected(self, reason: str, edits=None, **kwargs):
        build = self.fixture.build(edits, **kwargs)
        with self.assertRaisesRegex(RngError, reason) as caught:
            verify_release_rng(build, TARGET)
        self.assertRegex(str(caught.exception), rf"^{TARGET}: mode \w+: ")


class TestProviderSelection(FixtureTest):
    def test_correct_build_is_accepted(self):
        report = verify_release_rng(self.good, TARGET)
        self.assertEqual({m: i["providers"] for m, i in report["modes"].items()}, {
            "2SRC": ["rp2350_trng_read_blocks"],
            "3SRC": ["rp2350_trng_read_blocks", "rng90_get_random"],
            "DICE_ONLY": [],
            "RNG_ONLY": ["rp2350_trng_read_blocks"]})
        self.assertEqual(report["trng"]["registers"]["EHR_DATA0"], "0x400f0114")
        self.assertEqual(report["trng"]["registers"]["EHR_DATA5"], "0x400f0128")

    def test_missing_provider(self):
        self.assert_rejected(
            "rp2350_trng_read_blocks is missing",
            {TRNG: [("xorbit_err_t rp2350_trng_read_blocks(", "xorbit_err_t renamed_read_blocks(")]},
            link_flags=["-Wl,--unresolved-symbols=ignore-all"])

    def test_weak_provider(self):
        self.assert_rejected(
            "rp2350_trng_read_blocks is a weak symbol",
            {TRNG: [("xorbit_err_t rp2350_trng_read_blocks(",
                     "__attribute__((weak)) xorbit_err_t rp2350_trng_read_blocks(")]})

    def test_provider_from_unexpected_object(self):
        self.assert_rejected(
            r"rp2350_trng_read_blocks is defined by unexpected object .*src/ux/ux\.c\.o",
            {TRNG: [("xorbit_err_t rp2350_trng_read_blocks(", "xorbit_err_t renamed_read_blocks(")],
             UX: [("static volatile uint32_t g_input;",
                   "static volatile uint32_t g_input;\n"
                   "xorbit_err_t rp2350_trng_read_blocks(uint8_t *o) "
                   "{ o[0] = (uint8_t)g_input; return XORBIT_OK; }")]})

    def test_unresolved_callback(self):
        self.assert_rejected(
            "2SRC: cannot resolve the rp2350_trng_read_blocks argument",
            {MAIN: [(MAIN_ANCHOR, "static volatile xorbit_trng_read_fn_t g_provider = "
                                  "rp2350_trng_read_blocks;\n" + MAIN_ANCHOR),
                    (ARG_2SRC[0], ARG_2SRC[1].replace("software_rng", "g_provider"))]})

    def test_hardware_driver_present_but_not_selected(self):
        build = self.fixture.build({MAIN: [(MAIN_ANCHOR, FAKE_RNG + MAIN_ANCHOR), ARG_2SRC]})
        with open(os.path.join(build, f"{TARGET}.elf"), "rb") as f:
            self.assertTrue(Elf(f.read()).find("rp2350_trng_read_blocks")[0].defined)
        with self.assertRaisesRegex(
                RngError, r"2SRC: xorbit_derive_2src is given software_rng .*"
                          "expected rp2350_trng_read_blocks"):
            verify_release_rng(build, TARGET)

    def test_unselected_driver_in_one_mode_only(self):
        self.assert_rejected(
            "RNG_ONLY: xorbit_derive_rng_only is given software_rng",
            {MAIN: [(MAIN_ANCHOR, FAKE_RNG + MAIN_ANCHOR),
                    ("xorbit_derive_rng_only(consent,\n"
                     "                                             rp2350_trng_read_blocks,",
                     "xorbit_derive_rng_only(consent, software_rng,")]})

    def test_combiner_address_escapes(self):
        self.assert_rejected(
            "address of xorbit_derive_dice_only is stored",
            {MAIN: [(MAIN_ANCHOR, "__attribute__((used)) void *volatile g_escape;\n" + MAIN_ANCHOR),
                    ("    security_init_release();\n",
                     "    security_init_release();\n    g_escape = (void *)xorbit_derive_dice_only;\n")]})


class TestModeSeparation(FixtureTest):
    def test_silent_downgrade_to_two_source(self):
        self.assert_rejected(
            "3SRC: main can reach xorbit_derive_2src, expected only xorbit_derive_3src",
            {MAIN: [(AFTER_DISPATCH,
                     "        if (mode == XORBIT_MODE_3SRC && err != XORBIT_OK) {\n"
                     f"            err = {CALL_2SRC};\n        }}\n" + AFTER_DISPATCH)]})

    def test_dice_only_with_hardware_contribution(self):
        self.assert_rejected(
            "DICE_ONLY: main can reach xorbit_derive_2src",
            {MAIN: [("err = xorbit_derive_dice_only(",
                     f"err = roll_count > 500U ? {CALL_2SRC} : xorbit_derive_dice_only(")]})

    def test_generation_without_consent(self):
        self.assert_rejected(
            "RNG_ONLY: main can reach xorbit_derive_rng_only without consent",
            {MAIN: [("consent = ux_confirm_rng_only_risk();",
                     "(void)ux_confirm_rng_only_risk(); consent = XORBIT_RNG_ONLY_CONSENT_TOKEN;")]})

    def test_three_source_without_rng90(self):
        self.assert_rejected(
            "3SRC: main can reach xorbit_derive_3src when the RNG90 is absent",
            {MAIN: [("bool rng90_present = rng90_probe();",
                     "(void)rng90_probe(); bool rng90_present = true;")]})

    def test_mnemonic_shown_after_error(self):
        self.assert_rejected(
            "2SRC: mnemonic display is reachable after an error from xorbit_derive_2src",
            {MAIN: [("        if (err != XORBIT_OK) {", "        if (false) {")]})


class TestProviderUse(FixtureTest):
    STEP = "XORBIT_CHECK_STEP(XORBIT_2SRC_STEP_TRNG, trng_fn(trng_raw));"

    def edit_step(self, expr):
        return {COMBINE: [(self.STEP, f"XORBIT_CHECK_STEP(XORBIT_2SRC_STEP_TRNG, {expr});")]}

    def test_combiner_ignores_provider(self):
        self.assert_rejected("2SRC: xorbit_derive_2src never calls its rp2350_trng_read_blocks",
                             self.edit_step("(memset(trng_raw, 7, 40), XORBIT_OK)"))

    def test_combiner_skips_provider_on_one_path(self):
        self.assert_rejected("2SRC: .* can produce a mnemonic without calling rp2350_trng_read_blocks",
                             self.edit_step("dice_len > 200U ? XORBIT_OK : trng_fn(trng_raw)"))

    def test_combiner_ignores_provider_error(self):
        self.assert_rejected("2SRC: .* can produce a mnemonic after an error from rp2350_trng_read_blocks",
                             self.edit_step("((void)trng_fn(trng_raw), XORBIT_OK)"))

    def test_combiner_uses_other_source(self):
        self.assert_rejected(
            r"2SRC: xorbit_derive_2src can reach clock_seed in .*src/ux/ux\.c\.o, outside",
            {UX: [("static volatile uint32_t g_input;",
                   "static volatile uint32_t g_input;\n"
                   "uint32_t clock_seed(void);\nuint32_t clock_seed(void) { return g_input; }")],
             COMBINE: [(self.STEP, self.STEP + "\n    trng_raw[0] ^= (uint8_t)clock_seed();"),
                       ("static void report_step(", "uint32_t clock_seed(void);\nstatic void report_step(")]})

    def test_driver_uses_software_values(self):
        self.assert_rejected(
            r"can return success without reading EHR_DATA0 \(0x400f0114\)",
            {TRNG: [("words[i] = trng_hw->ehr_data[i];", "words[i] = time_us_32() * (i + 3U);")]})

    def test_driver_skips_one_register(self):
        self.assert_rejected(
            r"can return success without reading EHR_DATA5 \(0x400f0128\)",
            {TRNG: [("words[i] = trng_hw->ehr_data[i];", "words[i] = trng_hw->ehr_data[i % 5U];")]})

    def test_driver_discards_hardware_values(self):
        self.assert_rejected(
            "does not store EHR_DATA0 in its output buffer",
            {TRNG: [("words[i] = trng_hw->ehr_data[i];",
                     "(void)trng_hw->ehr_data[i]; words[i] = time_us_32() * (i + 3U);")]})

    def test_health_tests_bypassed(self):
        self.assert_rejected(
            "TRNG_DEBUG_CONTROL is not always written as zero",
            {TRNG: [("trng_hw->trng_debug_control = 0U;", "trng_hw->trng_debug_control = 0xEU;")]})

    def test_rng90_reply_not_checked(self):
        self.assert_rejected(
            "rng90_get_random can return success without rng90_parse_random_rsp",
            {RNG90: [("perr = rng90_parse_random_rsp(",
                      "perr = rsp[0] == 0U ? XORBIT_OK : rng90_parse_random_rsp(")]})


class TestBuildInputs(FixtureTest):
    def test_host_mock_linked(self):
        self.assert_rejected("unapproved link input .*mock_trng", extra_sources={
            "tests/host/mock_trng.c": "int fixture_mock;\n"})

    def test_extra_own_source_linked(self):
        self.assert_rejected("unapproved link input .*src/drivers/other_rng", extra_sources={
            "src/drivers/other_rng.c": "int fixture_other;\n"})

    def test_unapproved_random_functions(self):
        for name in ("get_rand_32", "rand", "random", "mock_trng_read"):
            with self.subTest(name=name):
                self.assert_rejected(
                    f"unapproved random source {name} is linked",
                    {UX: [("static volatile uint32_t g_input;",
                           f"static volatile uint32_t g_input;\n__attribute__((noinline)) int {name}(void);\n"
                           f"int {name}(void) {{ return (int)g_input; }}"),
                          ("{ g_input = 1U; }", f"{{ g_input = (uint32_t){name}(); }}")]})

    def test_quiz_prng_exported(self):
        self.assert_rejected(
            "quiz_prng_next is not private",
            {UX: [("static volatile uint32_t g_input;",
                   "static volatile uint32_t g_input;\n"
                   "__attribute__((noinline)) uint32_t quiz_prng_next(void);\n"
                   "uint32_t quiz_prng_next(void) { return g_input; }"),
                  ("{ g_input = 1U; }", "{ g_input = quiz_prng_next(); }")]})

    def _with_commands(self, source, change):
        build = os.path.join(self.fixture.root, f"config{self.id()}")
        shutil.copytree(self.good, build)
        path = os.path.join(build, "compile_commands.json")
        with open(path, encoding="utf-8") as f:
            commands = json.load(f)
        for entry in commands:
            if entry["file"].endswith(source):
                change(entry)
        with open(path, "w", encoding="utf-8") as f:
            json.dump(commands, f)
        return build

    def test_entropy_library_built_without_rp2350(self):
        def change(entry):
            entry["command"] = entry["command"].replace("-DPICO_RP2350=1", "-DPICO_RP2350=0")
        with self.assertRaisesRegex(RngError, r"combine\.c\.o: compiled with PICO_RP2350=0"):
            verify_release_rng(self._with_commands(COMBINE, change), TARGET)

    def test_object_from_unexpected_source(self):
        def change(entry):
            entry["file"] = "/elsewhere/rp2350_trng.c"
        with self.assertRaisesRegex(RngError, "unapproved|was compiled from /elsewhere"):
            verify_release_rng(self._with_commands(TRNG, change), TARGET)

    def test_source_guards_reject_non_rp2350_device_builds(self):
        build = os.path.join(self.fixture.root, "guard")
        os.makedirs(build, exist_ok=True)
        flags = [f for f in self.fixture.flags if f != "-DPICO_RP2350=1"]
        for source, text in ((COMBINE, "require RP2350 Arm"), (TRNG, "RP2350 Arm device build")):
            with self.subTest(source=source):
                result = subprocess.run(
                    [GCC, *flags, f"-I{self.fixture.tree}/src", "-fsyntax-only",
                     os.path.join(self.fixture.tree, source)],
                    cwd=build, capture_output=True, text=True, check=False)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn(text, result.stderr)


def make_uf2(image: dict) -> bytearray:
    """Same layout as `picotool uf2 convert --abs-block`, kept in memory only."""
    def block(flags, addr, payload, number, total, family):
        head = struct.pack("<8I", UF2_MAGIC[0], UF2_MAGIC[1], flags, addr, 256, number, total, family)
        return head + payload.ljust(476, b"\0") + struct.pack("<I", UF2_MAGIC[2])
    pages = sorted({a & ~0xFF for a in image})
    out = bytearray(block(0xA000, E10_BLOCK_ADDR, b"\xEF" * 256 + struct.pack("<I", E10_EXTENSION_TAG),
                          0, 2, UF2_FAMILY_ABSOLUTE))
    for i, page in enumerate(pages):
        payload = bytes(image.get(page + j, 0) for j in range(256))
        out += block(0x2000, page, payload, i, len(pages), UF2_FAMILY_RP2350_ARM_S)
    return out


class TestUf2(FixtureTest):
    @classmethod
    def setUpClass(cls):
        super().setUpClass()
        with open(os.path.join(cls.good, f"{TARGET}.elf"), "rb") as f:
            cls.elf = Elf(f.read())
        cls.image = cls.elf.load_image()
        cls.uf2 = make_uf2(cls.image)

    def reject(self, uf2, reason):
        with self.assertRaisesRegex(ImageError, reason):
            check_uf2(bytes(uf2), self.elf, FIXTURE_FLASH)

    def patched(self, offset, data):
        uf2 = bytearray(self.uf2)
        uf2[offset:offset + len(data)] = data
        return uf2

    def test_matching_payload(self):
        result = check_uf2(bytes(self.uf2), self.elf, FIXTURE_FLASH)
        self.assertEqual(result["payload_bytes"], len(self.image))
        self.assertEqual(result["e10_blocks"], 1)

    def test_fixture_cannot_target_pico2_flash(self):
        with self.assertRaisesRegex(ImageError, "outside flash"):
            check_uf2(bytes(self.uf2), self.elf)

    def test_changed_payload_byte(self):
        offset = 3 * 512 + 32 + 17
        self.reject(self.patched(offset, bytes([self.uf2[offset] ^ 1])),
                    "payload mismatch at 0x13000211")

    def test_missing_block(self):
        self.reject(self.uf2[:-512], "missing or reordered")
        image = dict(self.image)
        last = max(image) & ~0xFF
        self.reject(make_uf2({a: b for a, b in image.items() if a < last}), "missing the payload")

    def test_conflicting_block(self):
        self.reject(self.patched(2 * 512 + 12, self.uf2[512 + 12:512 + 16]), "conflicting second payload")

    def test_extra_payload(self):
        self.reject(make_uf2({**self.image, FIXTURE_FLASH[1] - 256: 0}), "not in the verified ELF")

    def test_nonzero_padding(self):
        self.assertNotEqual(max(self.image) & 0xFF, 0xFF)
        self.reject(self.patched(len(self.uf2) - 512 + 32 + 255, b"\x01"), "non-zero padding")

    def test_data_after_payload(self):
        self.reject(self.patched(512 + 32 + 300, b"\x01"), "after the payload")

    def test_wrong_family(self):
        self.reject(self.patched(512 + 28, struct.pack("<I", 0xE48BFF5A)), "unexpected family")

    def test_modified_e10_block(self):
        self.reject(self.patched(12, struct.pack("<I", 0x10000000)), "not the documented RP2350-E10")
        self.reject(self.patched(32, b"\x00"), "not the documented RP2350-E10")

    def test_truncated_and_empty(self):
        self.reject(self.uf2[:-1], "multiple of 512")
        self.reject(b"", "multiple of 512")


class TestFlowAnalysis(unittest.TestCase):
    class FakeElf:
        def __init__(self, symbols):
            self.symbols = symbols

        def read_const(self, addr, size):
            return None

    def analyze(self, *lines):
        from elf_image import Symbol
        elf = self.FakeElf([Symbol("f", 0x101, 0x40, "GLOBAL", True, True)])
        text, addr = [], 0x100
        for raw, asm in lines:
            text.append(f"{addr:8x}:\t{raw}      \t{asm}")
            addr += len(raw.replace(" ", "")) // 2
        program = Program(elf, "\n".join(text))
        return program.analyze(program.function_at(0x100))

    def test_constant_reaches_call(self):
        flow = self.analyze(("2505", "movs\tr5, #5"), ("47a8", "blx\tr5"), ("4770", "bx\tlr"))
        self.assertEqual(only(flow.calls[0x102].target), 5)

    def test_unknown_instruction_discards_values(self):
        flow = self.analyze(("2505", "movs\tr5, #5"), ("fa00 f000", "mystery\tr0, r1"),
                            ("47a8", "blx\tr5"), ("4770", "bx\tlr"))
        self.assertIsNone(flow.calls[0x106].target)

    def test_conflicting_paths_are_not_resolved(self):
        flow = self.analyze(("2505", "movs\tr5, #5"), ("b100", "cbz\tr0, 106"),
                            ("2507", "movs\tr5, #7"), ("47a8", "blx\tr5"), ("4770", "bx\tlr"))
        self.assertIsNone(only(flow.calls[0x106].target))

    def test_call_clobbers_address_taken_stack_slot(self):
        flow = self.analyze(
            ("b082", "sub\tsp, #8"), ("2505", "movs\tr5, #5"), ("9501", "str\tr5, [sp, #4]"),
            ("a801", "add\tr0, sp, #4"), ("4780", "blx\tr0"), ("9d01", "ldr\tr5, [sp, #4]"),
            ("47a8", "blx\tr5"), ("4770", "bx\tlr"))
        self.assertIsNone(flow.calls[0x10C].target)

    def test_jump_into_data_is_an_error(self):
        with self.assertRaisesRegex(FlowError, "non-code"):
            self.analyze(("2505", "movs\tr5, #5"))


if __name__ == "__main__":
    unittest.main()
