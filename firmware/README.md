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

Runs the native host unit tests under ASan + UBSan and builds all four RP2350
targets into `firmware/dist/` with a `SHA256SUMS.txt` manifest:

```sh
./docker/build.sh            # Host tests + RP2350 firmware builds
./docker/build.sh --verify   # Run two clean builds and confirm identical SHA-256 hashes
```

### Native host unit tests (no Pico SDK required)

```sh
cmake -S . -B build-host -G Ninja \
    -DXORBIT_BUILD_HOST_TESTS=ON \
    -DXORBIT_ENABLE_SANITIZERS=ON \
    -DCMAKE_BUILD_TYPE=Debug
cmake --build build-host
ctest --test-dir build-host --output-on-failure
```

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
    cleared and locked (`OTP_DEBUGEN_LOCK`).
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
- [`docs/PROVISIONING.md`](docs/PROVISIONING.md) — Hardware fault-path testing
  (`pico-bench`), Secure Boot signing, OTP provisioning, and SWD debug lockdown
  verification runbook.
- [`tests/host/`](tests/host/) — Host unit tests covering SHA-256, dice input,
  BIP-39 vectors, RNG90 framing/CRC-16, fail-closed derivation modes, and
  viewport-adaptive UX layouts.
- [`scripts/`](scripts/) — Maintainer GPG release signing (`sign.sh`) and
  isolated-keyring verification (`verify.sh`). See the root
  [`README.md`](../README.md#signing-and-verification) for usage.

## Roadmap

For the original design specification and remaining Phase 4 items (such as
`docs/SECURITY_MODEL.md` and host bench capture scripts), see
[`PLAN.md`](PLAN.md).
