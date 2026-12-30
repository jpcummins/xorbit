# RNG Assurance

<!-- SPDX-License-Identifier: BSD-3-Clause -->

The release build fails unless it can prove, from the linked firmware, which
random-number generator feeds each mnemonic mode. This page covers what is
checked, what is not, and what to do when a check fails.

| Mode | Required hardware providers |
| --- | --- |
| Two-source | `rp2350_trng_read_blocks` |
| Three-source | `rp2350_trng_read_blocks` and `rng90_get_random` |
| Dice-only | none |
| RNG-only (testing) | `rp2350_trng_read_blocks`, after explicit consent |

## What the build checks

`./docker/build.sh` runs these for both release targets, in this order:

1. **Host tests** ([`test_combine.c`](../tests/host/test_combine.c)) cover the
   mixing math and failure behavior using mock sources. They say nothing about
   what the release image links.
2. **Verifier tests** ([`tests/verifier/`](../tests/verifier/)) compile the real
   application, combiners, and drivers with one deliberate fault each, and
   require the matching error. The fixtures are linked outside the Pico 2's flash
   and are never written as UF2 files.
3. **Linked image** ([`verify_rng.py`](../scripts/verify_rng.py), called by
   `verify_elf.py`):
   - Each entropy object was compiled for RP2350 Arm from its expected source,
     and nothing unapproved was linked.
   - Providers are strong symbols from their expected driver objects.
   - For each mode, `main` can reach only that mode's combiner and passes it the
     providers above. A skipped or failed derivation cannot reach the mnemonic
     screen. Three-source cannot run without an RNG90, and RNG-only cannot run
     without consent.
   - Each combiner calls its providers and stops on their errors.
   - The Pico provider cannot succeed without reading `EHR_DATA0` to `EHR_DATA5`
     (addresses come from the pinned SDK headers), and it stores those words in
     its output. Health tests are never bypassed.
   - The RNG90 provider cannot succeed without an I2C read and a checked reply.
   - No other random source is linked or reachable from the combiners. As a
     backup, known names such as `get_rand_32` and `rand` are rejected.
4. **UF2 contents** ([`verify_uf2.py`](../scripts/verify_uf2.py)): before hashing,
   every flash byte in the UF2 must match the verified ELF. Only zero padding and
   picotool's RP2350-E10 workaround block are allowed on top.

Each build writes `dist/RNG_REPORT_<target>.md` with the results. These reports
are not signed or listed in `SHA256SUMS.txt`.

## When a check fails

The error names the target, mode, and reason. If it says something cannot be
resolved after a compiler or SDK update, inspect the new disassembly first and
only then teach [`thumb_flow.py`](../scripts/thumb_flow.py) the new pattern. Do
not loosen a check just to make the build pass.

The verifier tests edit copies of the real sources, so changing those lines can
also produce a `fixture edit matches 0 times` error. Update the test's edit to
match the new code.

## What this does not prove

- **Randomness quality.** See [`BENCH_TESTING.md`](BENCH_TESTING.md). Passing
  statistical tests does not prove unpredictability either.
- **The XOR and SHA-256 steps in the linked image.** Host tests cover the math.
  The verifier follows provider data only as far as its first consumer.
- **The hardware SHA-256 hook.** It is set at startup through a function pointer
  that is not traced. Its result is only compared with the software hash.
- **RNG90 wiring details.** The I2C bus and address are not checked in the image.
- **Compiler rule-breaking.** The analysis assumes compiled functions follow the
  standard Arm calling convention.
- **Behavior on a physical board.** See below.

## Physical-device check

**Status: not tested.** This needs a dedicated, unlocked test board and an
instrumented build, because the release firmware turns off USB and debug access.
No such build exists in this repository yet. When one is made:

1. Name it so it cannot be confused with a release, and never ship it.
2. Count calls to each provider separately for boot, derivation, and quiz.
3. Run each mode with throwaway dice rolls. Expect one Pico provider call per
   derivation in two-source, three-source, and RNG-only; one RNG90 call in
   three-source only; and none in dice-only.
4. Disconnect the RNG90 after selecting three-source and confirm that no
   mnemonic appears.
5. Record only counts, status codes, board revision, firmware hash, and test
   conditions. Never log dice, RNG bytes, digests, or words.

## Results for v0.3.0

Checked on 2026-12-30 from `cdd27911f121` plus the change that added these
checks. That change does not alter the firmware: both UF2 files are identical to
the published v0.3.0 release. Toolchain: `arm-none-eabi-gcc 12.2.1 20221205`
(Debian `15:12.2.rel1-1`), Pico SDK 2.1.1.

| | `xorbit_release_lcd114` | `xorbit_release_lcd13` |
| --- | --- | --- |
| UF2 SHA-256 | `02e1a47024ac4fb798c4b32c14c683260b721e820b656bdeffd61d4813416619` | `f3228ffa4a66e74ef2d42c88b54fa59d23cfe3b2e574ebb3d566bd5abc02ef46` |
| Two-source | `rp2350_trng_read_blocks` | `rp2350_trng_read_blocks` |
| Three-source | `rp2350_trng_read_blocks`, `rng90_get_random` | `rp2350_trng_read_blocks`, `rng90_get_random` |
| Dice-only | none | none |
| RNG-only | `rp2350_trng_read_blocks` | `rp2350_trng_read_blocks` |
| Host tests | passed | passed |
| Linked image | passed | passed |
| UF2 matches ELF | passed | passed |
| Two builds identical | passed | passed |
| Physical device | **not tested** | **not tested** |
