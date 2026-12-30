# xorbit Firmware

Bare-metal C firmware for the Raspberry Pi Pico 2 (RP2350) implementing an
offline, airgapped 24-word BIP-39 mnemonic generator.

## Supported Hardware & Build Targets

The CMake build (`CMakeLists.txt`) produces four RP2350 firmware images—a
production **release** build and an unlocked development **bench** build for
each supported Waveshare ST7789 display:

| Target                  | Display                           | USB / Serial                   | Purpose                        |
| ----------------------- | --------------------------------- | ------------------------------ | ------------------------------ |
| `xorbit_release_lcd114` | Waveshare Pico-LCD-1.14 (240×135) | USB held in reset (power-only) | Production offline generator   |
| `xorbit_release_lcd13`  | Waveshare Pico-LCD-1.3 (240×240)  | USB held in reset (power-only) | Production offline generator   |
| `xorbit_bench_lcd114`   | Waveshare Pico-LCD-1.14 (240×135) | USB CDC CLI enabled            | Dev bring-up & entropy capture |
| `xorbit_bench_lcd13`    | Waveshare Pico-LCD-1.3 (240×240)  | USB CDC CLI enabled            | Dev bring-up & entropy capture |

All release targets detect the optional Microchip RNG90 add-on board at boot
(I2C0 `GP4`/`GP5`, address `0x40`). Selecting 3-Source XOR mode strictly
requires a healthy RNG90 and fails closed without falling back.

## Building & Testing

### Reproducible Docker build (recommended)

The Docker builder pins the Debian base image digest, Apt snapshot and toolchain
package versions, and exact commit SHAs for `pico-sdk`, its submodules, and
`picotool`. It runs the native host unit tests under ASan + UBSan and builds all
four RP2350 targets into `firmware/dist/` with a `SHA256SUMS.txt` manifest:

```sh
./docker/build.sh                                           # Host tests + RP2350 firmware builds
./docker/build.sh --verify                                  # Build twice locally to check determinism
./docker/build.sh --compare /path/to/release/SHA256SUMS.txt # Compare local build against a published release
```

Every build also verifies which hardware RNG each release mode uses and that each
UF2 matches its verified ELF, and fails otherwise (see
[`docs/RNG_ASSURANCE.md`](docs/RNG_ASSURANCE.md)).

`--verify` checks local build determinism only; to verify a published release
binary against the source, check out the release tag and pass the release's
verified `SHA256SUMS.txt` to `--compare`.

### Native host unit tests (no Pico SDK required)

```sh
cmake -S . -B build-host -G Ninja \
    -DXORBIT_BUILD_HOST_TESTS=ON \
    -DXORBIT_ENABLE_SANITIZERS=ON \
    -DCMAKE_BUILD_TYPE=Debug
cmake --build build-host
ctest --test-dir build-host --output-on-failure
```

### Bench entropy capture (`pico-bench` hardware)

[`tests/bench/capture_entropy.py`](tests/bench/capture_entropy.py) drives the
bench build's USB CDC CLI to capture raw entropy streams for `ent`, NIST
SP 800-90B / 800-22, and PractRand analysis (see
[`docs/BENCH_TESTING.md`](docs/BENCH_TESTING.md) for a step-by-step guide and
how to interpret results, or [`PLAN.md`](PLAN.md) §5 for the validation spec).
Stdlib-only, Linux/macOS host. The Pico's CDC port is auto-detected by its
USB vendor ID (`2e8a`), skipping unrelated CDC devices; pass `--port` to
override:

```sh
python3 tests/bench/capture_entropy.py selftest        # baseline + lockdown report
python3 tests/bench/capture_entropy.py tier 1          # 1MB tiers; 2/3 for 16MB/64MB
python3 tests/bench/capture_entropy.py trng-raw 64MB   # single stream
```

Each capture is written to `captures/` with a JSON sidecar (SHA-256, duration,
rate, duplicate-block check). The bench CLI is fail-closed: a mid-stream
TRNG/RNG90 error aborts the capture, the `xorbit_err_t` code is decoded into
the report, and the partial stream is kept as `*.incomplete.bin`. If a capture
won't start at all, `capture_entropy.py diag` probes the port and hexdumps
exactly what the device sends back.

## Architecture

- [`src/entropy/`](src/entropy/) — Self-contained, pure-C auditable entropy and
  BIP-39 core with zero Pico SDK or UI dependencies (see
  [`src/entropy/README.md`](src/entropy/README.md)).
- [`src/drivers/`](src/drivers/) — Direct RP2350 TRNG (`0x400F0000`) and
  hardware SHA-256 (`0x400F8000`) drivers, Microchip RNG90 framing/I2C0 driver,
  ST7789 SPI display driver, and debounced button/joystick input.
- [`src/boards/`](src/boards/) — Compile-time pin and display geometry profiles
  for Pico-LCD-1.14 and Pico-LCD-1.3.
- [`src/ux/`](src/ux/) — Viewport-adaptive renderer, presenter, and interactive
  state machine (4 generation modes, dice entry, paged 24-word display, backup
  verification quiz, and wipe/halt confirmation).
- [`src/security/`](src/security/) & [`linker/xorbit_memmap.ld`](linker/xorbit_memmap.ld)
  — Release & fault hardening:
  - USB and JTAG controllers permanently held in hardware reset
    (`RESETS_RESET_USBCTRL_BITS | RESETS_RESET_JTAG_BITS`) and `OTP_DEBUGEN`
    cleared and locked (`OTP_DEBUGEN_LOCK`) so software cannot re-enable debug
    after OTP lockdown. *(Note: disabling SWD on a stock board still requires
    blowing the permanent OTP fuses—see [`docs/PROVISIONING.md`](docs/PROVISIONING.md).)*
  - Strict SRAM W^X + 32-byte read-only Stack Guard via Cortex-M33 PMSAv8 MPU
    (`0x20000000..0x20081FFF` marked `XN`, plus hardware `MSPLIM` trapping)
    with all executable code kept in Flash.
  - RP2350 hardware Glitch Detector sensitivity configured (`DEFAULT=0xDE`
    override at `XORBIT_GLITCH_DETECTOR_SENS`, default level 2 = `0xDE0055AA`),
    armed, and locked at boot; `POWMAN->CHIP_RESET.HAD_GLITCH_DETECT` and
    `GLITCH_DETECTOR->TRIG_STATUS` inspected on boot to surface a tamper alert
    requiring explicit user acknowledgement.
  - RP2350 Redundancy Coprocessor (CP7 / `hardware/rcp.h`) hardening across
    mode dispatch, derivation step sequence counters, dual SHA-256 comparison,
    TRNG health checks, and RNG90 CRC/status parsing (`src/entropy/xorbit_rcp.h`).
  - Per-boot `-fstack-protector-strong` stack canary (`__stack_chk_guard`)
    seeded from the RP2350 hardware TRNG with NUL low byte (eliminating newlib's
    static `0xff0a0000` `__stack_chk_init` and `_malloc_r`/`_raise_r` bloat).
  - Dual HW+SW SHA-256 cross-checking on every digest.
  - Dedicated `.secret_bss` linker section included in `__bss_start__..__bss_end__`
    (cleared by `crt0.S` and early startup preinit alongside unused stack SRAM)
    and wiped unconditionally on completion or any CPU fault/abort (`NMI`,
    `HardFault`, `MemManage`, `BusFault`, `UsageFault`, `SecureFault`,
    `__wrap_panic`, `__stack_chk_fail`, `abort`, `_exit`) by stackless assembly
    (`src/security/panic_wipe.S`), together with Core 0 stack SRAM, hardware
    `SHA-256`/`TRNG`/`I2C0` registers, ST7789 display GRAM, and CPU/FPU
    registers before halting in `WFI`.
- [`src/apps/`](src/apps/) — `main_release.c` (production) and `main_bench.c`
  (USB CDC serial `selftest`, `rng90-test`, `lockdown`, `fault-test`, and raw
  entropy streaming CLI).
- [`docs/BENCH_TESTING.md`](docs/BENCH_TESTING.md) — Plain-English guide to
  flashing `pico-bench`, running entropy captures on your own device, and
  interpreting `ent`, NIST SP 800-90B/800-22, and PractRand results.
- [`docs/RNG_ASSURANCE.md`](docs/RNG_ASSURANCE.md) — What the build proves about
  RNG provider selection in release images, its limits, and the latest results.
- [`docs/PROVISIONING.md`](docs/PROVISIONING.md) — Guide to signing firmware
  and locking down a Pico 2 with Secure Boot.
- [`tests/host/`](tests/host/) — Host unit tests covering SHA-256, dice input,
  BIP-39 vectors, RNG90 framing/CRC-16, fail-closed derivation modes, and
  viewport-adaptive UX layouts.
- [`tests/bench/capture_entropy.py`](tests/bench/capture_entropy.py) — Host
  capture driver for the `pico-bench` USB CDC CLI: streams `trng-raw`,
  `trng-restart`, `rng90-raw`, and `combined` output into files with JSON
  sidecars, fail-closed `ERR` decoding, and duplicate-read checks, and runs
  the PLAN.md §5 capture tiers with automatic RNG90 detection.
- [`tests/verifier/`](tests/verifier/) — Regression tests for the RNG provider and
  UF2 verifiers, using deliberately broken, non-flashable fixtures.
- [`scripts/`](scripts/) — Build verifiers (`verify_elf.py`, `verify_rng.py`,
  `verify_uf2.py`), maintainer GPG release signing (`sign.sh`) and
  isolated-keyring verification (`verify.sh`). See the root
  [`README.md`](../README.md#signing-and-verification) for usage.

## Roadmap

For the original design specification and remaining Phase 4 items (such as
`docs/SECURITY_MODEL.md`), see [`PLAN.md`](PLAN.md).
