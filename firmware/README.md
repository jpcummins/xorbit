# Xorbit Firmware

Bare-metal C firmware for the Raspberry Pi Pico 2 (RP2350) implementing an
offline, airgapped 24-word BIP-39 mnemonic generator.

## Supported Hardware & Build Targets

The CMake build (`CMakeLists.txt`) produces four RP2350 firmware images—a
production **release** build and an unlocked development **bench** build for
each supported Waveshare ST7789 display:

| Target | Display | USB / Serial | Purpose |
|---|---|---|---|
| `xorbit_release_lcd114` | Waveshare Pico-LCD-1.14 (240×135) | USB held in reset (power-only) | Production offline generator |
| `xorbit_release_lcd13` | Waveshare Pico-LCD-1.3 (240×240) | USB held in reset (power-only) | Production offline generator |
| `xorbit_bench_lcd114` | Waveshare Pico-LCD-1.14 (240×135) | USB CDC CLI enabled | Dev bring-up & entropy capture |
| `xorbit_bench_lcd13` | Waveshare Pico-LCD-1.3 (240×240) | USB CDC CLI enabled | Dev bring-up & entropy capture |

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
  — Release hardening:
  - USB controller permanently held in hardware reset (`RESETS_RESET_USBCTRL_BITS`).
  - Strict SRAM W^X via Cortex-M33 MPU (`0x20000000..0x20081FFF` marked `XN`)
    with all executable code kept in Flash.
  - RP2350 hardware Glitch Detector armed at boot.
  - Dual HW+SW SHA-256 cross-checking on every digest.
  - Dedicated `.secret_bss` linker section wiped alongside ST7789 display GRAM
    and hardware SHA-256 registers before halting until power-cycle.
- [`src/apps/`](src/apps/) — `main_release.c` (production) and `main_bench.c`
  (USB CDC serial selftest and raw entropy streaming CLI).
- [`tests/host/`](tests/host/) — Host unit tests covering SHA-256, dice input,
  BIP-39 vectors, RNG90 framing/CRC-16, fail-closed derivation modes, and
  viewport-adaptive UX layouts.
- [`scripts/`](scripts/) — Maintainer GPG release signing (`sign.sh`) and
  isolated-keyring verification (`verify.sh`). See the root
  [`README.md`](../README.md#signing-and-verification) for usage.

## Roadmap

For the original design specification and remaining Phase 4 hardening/provisioning
work (such as Secure Boot OTP runbooks, assembly fault-handler wiping, and
bench capture scripts), see [`PLAN.md`](PLAN.md).
