# xorbit-pi Firmware Plan

> **Document status:** This file is the original architecture blueprint and
> phased roadmap. For what is currently implemented in the tree (including
> supported displays, build targets, active fault/release hardening, and
> [`docs/PROVISIONING.md`](docs/PROVISIONING.md)), see [`README.md`](README.md).
> Remaining items marked *(planned)* below—such as
> `docs/SECURITY_MODEL.md`—are tracked for Phase 4 and are not yet
> implemented.

**Target Hardware:** Raspberry Pi Pico 2 (RP2350) + Waveshare Pico-LCD-1.14 (240×135 IPS) or Pico-LCD-1.3 (240×240 IPS), with optional xorbit-pi Rev A RNG90 Pass-Through Board (3-board upgrade)  
**Hardware Reference:** `../hardware/xorbit-rng90` (`PROJECT_PLAN.md`, `HARDWARE_DESIGN.md`, `SCHEMATIC.md`)  
**Language & SDK:** Bare-metal C (`pico-sdk`), minimal abstractions  
**License:** BSD 3-Clause (see the repository root)

---

## 1. Goals & Non-Goals

### Goals
- Generate a 24-word BIP39 (English) mnemonic on an airgapped, offline Raspberry Pi Pico 2 with **no single trusted entropy source** in its standard modes.
- Ship a **single reproducible `.uf2` firmware binary** that supports both the **standard 2-board stack** (Pico 2 + Pico-LCD-1.14) and the **optional 3-board stack** (+ custom RNG90 add-on) via **four explicit, strictly separated generation modes**:
  1. **2-Source XOR Mode (`xorbit_derive_2src`)** *(Standard 2-board default)* — combines:
     - Physical six-sided dice (`>= 100` rolls, no upper cap)
     - RP2350 hardware Arm TrustZone TRNG (`0x400F0000`, hardware health checks enabled)
  2. **3-Source XOR Mode (`xorbit_derive_3src`)** *(Optional 3-board upgrade)* — combines:
     - Physical six-sided dice (`>= 100` rolls, no upper cap)
     - RP2350 hardware Arm TrustZone TRNG (`0x400F0000`, hardware health checks enabled)
     - Microchip `RNG90-SSVDA-T` hardware RNG (I2C0 `GP4`/`GP5`, address `0x40`)
  3. **Dice-Only Mode (`xorbit_derive_dice_only`)** — deterministic `dice -> SHA-256 -> 24 BIP39 words` (`>= 100` rolls), enabling pure-natural-entropy generation and independent verification against standard Bitcoin dice tools (`printf '...' | sha256sum`).
  4. **RNG-Only Mode (`xorbit_derive_rng_only`)** *(Non-production / testing only)* — generates a 24-word mnemonic directly from the conditioned RP2350 hardware TRNG with no dice input. Strictly gated behind a mandatory high-contrast warning screen stating that it **must not be used in production** and requiring the user to explicitly agree that they know what they are doing and accept the risk.
- **Fail-closed everywhere:** Zero silent fallback between modes. `xorbit_derive_3src()` **never** falls back to 2-Source if the RNG90 is absent or unhealthy. Any missing/unhealthy RNG90 (in 3-Source mode), RP2350 TRNG error, SHA-256 cross-check mismatch, or invalid input aborts unconditionally.
- **Auditable entropy core:** Isolate all entropy creation, mixing, and BIP39 encoding into a small, self-contained, heavily documented C module (`src/entropy/`) that humans and AI reviewers can audit end-to-end without wading through display, GPIO, or SDK boilerplate.
- **Reproducible, signable builds:** Pinned Docker build environment producing deterministic `.elf` and `.uf2` outputs signed with ECDSA (secp256k1) for RP2350 Secure Boot.
- **Empirical hardware validation:** A dedicated `pico-bench` debug build (linking the exact unmodified production driver/entropy `.c` files) that streams raw RP2350 TRNG, raw RNG90 (when present), and combined computational outputs over USB serial for `ent`, NIST SP 800-90B, NIST SP 800-22, and `PractRand` analysis.

### Explicit Non-Goals
- **No static OTP entropy:** No host-provisioned secret is stored in OTP; zero long-term secrets live on the device at rest.
- **No silent RNG90 fallback or boot-time auto-downgrade:** Single production `.uf2` with explicit mode selection; selecting 3-Source mode strictly requires a healthy RNG90 and aborts fail-closed if it is missing or fails.
- **No networking, no flash persistence, no logging, no 12-word mode, no BIP39 passphrase.**
- **UX:** The hardware user interface is implemented in bare-metal C under `src/ux/`. The browser-based UX simulator is not maintained or included in this repository.

---

## 2. Cryptographic & Entropy Specification

### 2.1 Dice Entropy (`src/entropy/dice.c`)
- **Input:** Stream of die faces in `'1'..'6'` (ASCII `0x31..0x36`). Any byte outside `'1'..'6'` is rejected.
- **Minimum count:** `>= 100` rolls (no upper cap; rolls are streamed directly into SHA-256 so raw rolls do not need to be buffered indefinitely).
- **Encoding:** Raw ASCII characters `'1'..'6'` in entry order, with **no prefix and no trailing newline**.
  - Matches common Bitcoin dice tools, so any user can independently verify the digest via `printf '111...1' | sha256sum`.
- **Digest:** `dice_digest = SHA-256(ascii_rolls)` (32 bytes).

### 2.2 RP2350 Hardware TRNG (`src/drivers/rp2350_trng.c` + `src/entropy/trng_mix.c`)
- Access the Arm TrustZone TRNG peripheral at `0x400F0000` (RP2350 Datasheet §12.12) **directly**—never via `pico_rand` (which sets `trng_debug_control = -1u`, bypassing health tests).
- Keep `TRNG_DEBUG_CONTROL = 0` so all three hardware health tests (**Von Neumann**, **CRNGT**, **Autocorrelation**) remain active.
- Collect **4 consecutive 192-bit `EHR_DATA[0..5]` blocks** (96 bytes = 768 bits, exceeding the 2-block / 48-byte minimum in `../hardware/xorbit-rng90/PROJECT_PLAN.md`), polling `RNG_ISR` on every block and **immediately aborting** on timeout or any `VN_ERR`, `CRNGT_ERR`, or `AUTOCORR_ERR`.
- Condition with domain-separated SHA-256:
  ```text
  rp2350_digest = SHA-256("xorbit-pi rp2350-trng v1" || ehr_bytes[0..95])
  ```

### 2.3 Microchip RNG90 (`src/drivers/rng90.c`) *(3-Source Mode Only)*
- Connected on **I2C0** (`GP4` SDA, `GP5` SCL, 7-bit address `0x40`, up to 400 kHz, 3.3 kΩ pull-ups to `+3V3`).
- Per Microchip `DS40002499A`:
  1. **Wake:** Send I2C Start + write address `0x40` (expected NACK while asleep) + Stop; wait `t_PU >= 2.0 ms`; read 4-byte wake token and verify exact match `0x04, 0x11, 0x33, 0x43`.
  2. **Random command:** Send `WordAddr=0x03`, `Count=0x1B` (27 bytes), `OpCode=0x16`, `Param1=0x00`, `Param2=0x0000`, **twenty `0x00` input bytes** (never pass dice or TRNG data into RNG90—preserves source independence), and 2-byte CRC-16.
  3. **Wait & Read:** Poll/wait for completion (`57 ms` typ / `72 ms` max on first run after wake due to automatic SHA-256 + DRBG self-tests; `20.2 ms` typ / `25.3 ms` max on subsequent awake calls). Read 35-byte response packet: verify `Count == 0x23`, verify CRC-16, and check for status errors (`0x07` self-test error, `0x08` SP 800-90B health-test error, `0x03` parse error, `0x0F` execution error).
  4. **Sleep:** Send `WordAddr=0x01` to return RNG90 to low-power sleep (`130 nA` typ).
- Output: 32-byte `rng90_output`. Any I2C NACK, timeout, length mismatch, CRC-16 mismatch, or error status triggers immediate fail-closed abort.

### 2.4 Dual SHA-256 Cross-Check (`src/entropy/sha256_verify.c`)
- On host (`host-test`): uses a small, self-contained, constant-time pure-C SHA-256 implementation (`sha256_sw.c`).
- On RP2350 target (`pico-release` / `pico-bench`): computes every SHA-256 digest using **both**:
  1. RP2350 hardware SHA-256 accelerator (`0x400F8000`), followed by immediate peripheral reset via `RESETS` to clear `SUM0..7` / `WDATA` registers.
  2. Pure-C software SHA-256 (`sha256_sw.c`).
- Compares both 32-byte outputs in constant time (RCP-hardened in release builds) and **aborts immediately** on any mismatch.

### 2.5 Entropy Combination & BIP39 Encoding (`src/entropy/combine.c`, `src/entropy/bip39.c`)
Four strictly separate entry points—never interchangeable and never invoked as fallbacks for one another:
- **2-Source XOR Entry Point (`xorbit_derive_2src`)** *(Standard 2-board mode)*:
  ```text
  final_entropy[i] = dice_digest[i] ^ rp2350_digest[i]                     (for i = 0..31)
  ```
  Requires both dice (`>= 100` rolls) and RP2350 TRNG to report `XORBIT_OK` (verified with RCP hardened booleans/counters).
- **3-Source XOR Entry Point (`xorbit_derive_3src`)** *(Optional RNG90 mode)*:
  ```text
  final_entropy[i] = dice_digest[i] ^ rp2350_digest[i] ^ rng90_output[i]   (for i = 0..31)
  ```
  Requires all three sources to report `XORBIT_OK` (verified with RCP hardened booleans/counters). Aborts fail-closed if RNG90 is absent or unhealthy.
- **Dice-Only Entry Point (`xorbit_derive_dice_only`)**:
  ```text
  final_entropy[i] = dice_digest[i]                                        (for i = 0..31)
  ```
  Requires `>= 100` valid dice rolls.
- **RNG-Only Entry Point (`xorbit_derive_rng_only`)** *(Non-production / testing only)*:
  ```text
  final_entropy[i] = rp2350_digest[i]                                      (for i = 0..31)
  ```
  Requires an explicit caller-passed risk-acceptance token (obtained only after the user confirms the non-production warning screen) and a healthy RP2350 TRNG (`XORBIT_OK`).
- **BIP39 24-Word Encoding (`bip39.c`):**
  - Computes 8-bit checksum `SHA-256(final_entropy)[0]` (via Dual SHA-256 cross-check).
  - Splits 264 bits (`256 + 8`) into 24 × 11-bit indices (`0..2047`) into the embedded BIP39 English wordlist.
  - Zeroizes `final_entropy` and all intermediate digests immediately after producing the 24 word indices.

---

## 3. Code Architecture & Auditability

The codebase is intentionally split into **four narrow layers** so that the security-critical entropy core is tiny, linear, and isolated from all UI/hardware/SDK complexity:

```text
firmware/
├── CMakeLists.txt
├── docker/
│   ├── Dockerfile                 # Pinned Debian + arm-none-eabi-gcc + cmake + ninja + pico-sdk + picotool
│   └── build.sh                   # Deterministic build script (SOURCE_DATE_EPOCH, -ffile-prefix-map, sha256sum, --sign)
├── scripts/
│   ├── sign.sh                    # Host GPG detached signing (<KEY_ID>-*.asc) for SHA256SUMS.txt and .uf2 binaries
│   └── verify.sh                  # Isolated-keyring GPG signature & SHA-256 verification pinned to CFDDDD71FE60D6AB-KEYS.asc
├── linker/
│   └── xorbit_memmap.ld           # Custom linker script enforcing SRAM W^X and dedicated .secret_bss
├── src/
│   ├── boards/                    # Compile-time board/display profiles (Pico-LCD-1.14, Pico-LCD-1.3)
│   ├── entropy/                   # ★ SMALL, SELF-CONTAINED, AUDITABLE CORE (zero SDK/UI dependencies)
│   │   ├── README.md              # Human + AI audit guide: exact spec, invariants, and dataflow
│   │   ├── xorbit_entropy.h       # Public API: xorbit_derive_{2src,3src,dice_only,rng_only}(), zeroize
│   │   ├── sha256_sw.c            # Pure-C reference SHA-256
│   │   ├── sha256_verify.c        # Dual HW+SW SHA-256 cross-check abstraction
│   │   ├── dice.c                 # Streaming ASCII '1'..'6' validation + >=100 roll enforcement
│   │   ├── trng_mix.c             # Domain-tagged SHA-256 conditioning of RP2350 EHR_DATA blocks
│   │   ├── combine.c              # Strict, separate 2-src, 3-src, dice-only, and rng-only entry points
│   │   ├── bip39.c                # 256-bit -> 24-word BIP39 English encoder
│   │   ├── bip39_wordlist.h       # Official BIP39 English wordlist
│   │   └── zeroize.c              # Volatile + compiler-barrier memory wipe primitives
│   ├── drivers/                   # ★ HARDWARE DRIVERS (RP2350 + optional RNG90 + LCD + Input)
│   │   ├── rp2350_trng.c          # Direct 0x400F0000 register driver (trng_debug_control = 0)
│   │   ├── rp2350_sha256.c        # Direct 0x400F8000 HW SHA-256 + RESETS register wipe
│   │   ├── rng90_proto.c          # Pure-C RNG90 packet framing & CRC-16 (host-testable)
│   │   ├── rng90_i2c.c            # I2C0 transport (GP4/GP5, 0x40, wake/t_PU/sleep)
│   │   ├── st7789.c               # Waveshare ST7789 SPI display driver + full GRAM wipe
│   │   └── input.c                # 2 buttons (A/B tap + hold) + 5-way joystick debounce & simultaneous multi-switch rejection
│   ├── security/                  # ★ RP2350 HARDENING
│   │   ├── harden.c               # USB/JTAG reset hold, OTP_DEBUGEN lock, MPU SRAM W^X + Stack Guard, Glitch Detector, wipe/halt
│   │   └── panic_wipe.S           # Stackless assembly NMI/HardFault/MemManage/BusFault/UsageFault/SecureFault wipe -> WFI halt
│   ├── ux/                        # ★ ABSTRACTED UX BOUNDARY for the physical device
│   │   ├── ux_interface.h         # Narrow contract: mode select, rng-only warning, dice input, mnemonic, error, wipe
│   │   ├── gfx.c / ux_view.c      # Viewport-adaptive renderer & presenter (host-tested across LCD sizes)
│   │   └── ux.c                   # Interactive state machine for physical device
│   └── apps/
│       ├── main_release.c         # Production entry point (harden -> UX -> entropy -> display -> wipe -> halt)
│       └── main_bench.c           # Unlocked dev-board bring-up + USB CDC serial entropy streaming CLI
├── tests/
│   ├── host/                      # Native C unit tests (built with -fsanitize=address,undefined)
│   │   ├── test_sha256.c          # NIST FIPS 180-4 vectors
│   │   ├── test_dice.c            # >=100 roll enforcement, streaming ASCII, dice parity vector
│   │   ├── test_bip39.c           # Official BIP39 24-word English test vectors
│   │   ├── test_rng90_proto.c     # Microchip DS40002499A packet & CRC-16 vectors + error status codes
│   │   ├── test_combine.c         # 2-source, 3-source, dice-only, rng-only, and fail-closed fault-injection tests
│   │   └── test_ux_view.c         # Viewport-adaptive UX layout tests (1.14" and 1.3")
│   └── bench/
│       └── capture_entropy.py     # Host capture driver: trng-raw / trng-restart / rng90-raw / combined streams + PLAN.md tiers
└── docs/
    ├── BENCH_TESTING.md           # Plain-English guide to bench entropy capture and statistical result interpretation
    ├── SECURITY_MODEL.md          # (planned) Threat model, guarantees, and explicit limitations per mode
    └── PROVISIONING.md            # Hardware fault-path testing, Secure Boot signing & OTP debug-lockdown runbook
```

### UX Abstraction Contract (`src/ux/ux_interface.h`)
To keep UX cleanly decoupled from crypto and drivers:
- `src/entropy/` and `src/drivers/` have **zero** knowledge of screens, fonts, or menus.
- `main_release.c` orchestrates a simple lifecycle:
  1. `security_init()` (hold USB in reset, arm MPU, arm Glitch Detector, init RCP).
  2. `ux_select_mode()` → returns explicit `XORBIT_MODE_2SRC`, `XORBIT_MODE_3SRC`, `XORBIT_MODE_DICE_ONLY`, or `XORBIT_MODE_RNG_ONLY` (or aborts).
  3. Mode-specific pre-generation gate:
     - For `XORBIT_MODE_2SRC`, `XORBIT_MODE_3SRC`, and `XORBIT_MODE_DICE_ONLY`: `ux_collect_dice(&dice_ctx)` feeds validated `'1'..'6'` rolls into `dice_ctx` until `count >= 100` and user confirms.
     - For `XORBIT_MODE_RNG_ONLY`: `ux_confirm_rng_only_risk()` displays the non-production warning and requires explicit user consent before proceeding (otherwise returns to `ux_select_mode()`).
  4. Dispatches strictly to `xorbit_derive_2src(...)`, `xorbit_derive_3src(...)`, `xorbit_derive_dice_only(...)`, or `xorbit_derive_rng_only(...)` (never interchangeable, zero fallback).
  5. On error: `ux_show_error(err)` → `st7789_wipe_gram()` → `panic_wipe_and_halt()`.
  6. On success: `ux_present_mnemonic(words, 24)` (including 24-word backup verification quiz) → upon user dismissal, `st7789_wipe_gram()` → `panic_wipe_and_halt()` (requires power-cycle for a new session).

---

## 4. RP2350 Security Hardening & Production Provisioning

### Build Targets (Strict Separation)
| Target | USB | SWD | Signed w/ Prod Key? | Purpose |
|---|---|---|---|---|
| `host-test` | N/A | N/A | No | Native C unit tests + ASan/UBSan on host |
| `pico-bench` | USB CDC enabled | Enabled | **NEVER** | Hardware bring-up & serial entropy streaming on **unlocked dev Pico 2** |
| `pico-release` | **Held in reset** (power-only) | **Disabled via OTP** *(JTAG held in reset & `OTP_DEBUGEN` locked in software; SWD requires OTP lockdown)* | **Optional / Prod** (ECDSA secp256k1 via [`PROVISIONING.md`](docs/PROVISIONING.md)) | Single production firmware for 2-board and 3-board Pico 2 units |

### Firmware-Level Hardening (`pico-release`)
1. **USB Inert:** Never initialize TinyUSB/USB stdio; assert and hold `RESETS_RESET_USBCTRL_BITS` so the USB controller stays in hardware reset (USB port supplies 5V power only).
2. **MPU (W^X + Stack Guard):** Mark SRAM non-executable (`XN`), flash code read-only + executable, and place an unmapped guard region at the bottom of the stack to trap overflows via `MemManage`.
3. **Glitch Detector:** Enable and configure all 4 RP2350 hardware glitch detector channels (plus OTP `CRIT1.GLITCH_DETECTOR_ENABLE` so it is armed by ROM before firmware runs).
4. **RCP (Redundancy Coprocessor — CP7):** Use `hardware/rcp.h` hardened booleans and step counters around every fail-closed gate (dice count `>= 100`, RNG-Only risk consent gate, TRNG health status, RNG90 CRC & health status in 3-Source mode, dual SHA-256 comparison, mode dispatch).
5. **Active Zeroization & Display GRAM Wipe:**
   - All sensitive buffers (dice SHA state, TRNG blocks, RNG90 output, final entropy, BIP39 indices, framebuffer) live in `.secret_bss`.
   - On completion, abort, or any CPU fault (`HardFault`, `MemManage`, `BusFault`, `UsageFault`, `SecureFault`):
     1. Overwrite the Waveshare `ST7789` internal GRAM with blank pixels (preventing external display controller remanence).
     2. Reset RP2350 SHA-256 peripheral (`RESETS`).
     3. Run assembly routine `panic_wipe_and_halt` to zeroize `.secret_bss`, the entire stack, and CPU registers, then enter an infinite `wfi` halt loop (requiring a physical power-cycle).

### OTP & Secure Boot Provisioning (Production Pico 2 Only)
- **Rule:** Keep one **unlocked dev Pico 2** (zero OTP fuses blown) for all development, debugging, and `pico-bench` testing. Only provision OTP on the production Pico 2 after full bench verification.
- **OTP Configuration (`docs/PROVISIONING.md`):**
  1. Generate offline ECDSA `secp256k1` signing keypair; write SHA-256 public key hash to OTP key slot 0 and lock the key rows.
  2. Enable **Secure Boot** (`BOOT_FLAGS0` / `CRIT0`) and **OTP Anti-Rollback** version counter.
  3. Keep **USB `BOOTSEL` enabled** so future *signed* firmware updates can be flashed (ROM rejects any unsigned or downgraded image).
  4. Enable **OTP Glitch Detector** (`CRIT1.GLITCH_DETECTOR_ENABLE`).
  5. Permanently disable SWD (`DEBUG_DISABLE`) as the final lock step after verifying signed boot works cleanly.

### Firmware Verification (Proving Genuine Firmware)
End users verify they are running genuine firmware through **hardware and reproducible builds—never by trusting an on-screen self-attestation**:
1. **Reproducible Build & Signed Binaries/Manifest:** Verify the release `CFDDDD71FE60D6AB-*.uf2.asc` and `CFDDDD71FE60D6AB-SHA256SUMS.txt.asc` GPG signatures against `CFDDDD71FE60D6AB-KEYS.asc` (`C87E082401B3B8977AA202FFCFDDDD71FE60D6AB`) with `./scripts/verify.sh`, clone the tagged source, run `./docker/build.sh`, and confirm the local `.uf2`/`.bin` SHA-256 matches the GPG-signed release manifest (self-builders may also sign with their own ECDSA `secp256k1` key for RP2350 Secure Boot).
2. **ROM-Enforced Secure Boot:** On every power-on, the immutable RP2350 mask ROM verifies the flash image signature against the OTP public key hash and rollback counter before executing any firmware instruction; unsigned or downgraded images refuse to boot.
3. **Anytime `BOOTSEL` Read-Back (via Immutable ROM):** Holding `BOOTSEL` boots directly into the immutable RP2350 ROM (bypassing flash so malicious firmware cannot spoof the check), allowing independent verification at any time:
   - `picotool verify <reproducible.uf2>` — confirms the exact bytes in QSPI flash match the reproducible build.
   - `picotool otp get` — confirms Secure Boot and `DEBUG_DISABLE` are active and that the OTP public key hash matches the expected genuine key.
4. **Behavioral Sanity Check (Non-Attesting):** Running `xorbit_derive_dice_only()` with a published test sequence (e.g., 100 `'1'`s) confirms the SHA-256 + BIP39 math matches independent tools, though it complements rather than replaces Secure Boot + `BOOTSEL` verification.

---

## 5. Statistical & Hardware Validation Plan (`pico-bench`)

`pico-bench` links against the **exact same unmodified `.c` files** in `src/entropy/` and `src/drivers/` as `pico-release` (zero `#ifdef DEBUG` inside crypto or drivers), exposing a framed USB CDC serial CLI for `tests/bench/capture_entropy.py`:

| Command | Stream Contents | Purpose |
|---|---|---|
| `selftest` | Human-readable pass/fail report | Verify LCD, buttons/joystick multi-switch rejection, RP2350 TRNG health checks, dual SHA-256, and (if installed) optional RNG90 wake/CRC/timing (`t_PU`) |
| `trng-raw <bytes>` | Raw unhashed RP2350 `EHR_DATA` blocks | Physical ring-oscillator entropy & bias testing (pre-SHA-256) |
| `trng-restart <N> <B>` | `N` bursts of `B` bytes with TRNG peripheral reset between bursts | NIST SP 800-90B restart independence test (`1000 × 1000` bytes) |
| `rng90-raw <bytes> [sleep\|awake]` | Raw 32-byte RNG90 `Random` outputs *(3-board only)* | Verify I2C stability, CRC/health-error rate, and absence of stuck/duplicate reads |
| `combined <bytes>` | 32-byte outputs of `SHA-256(TRNG) XOR RNG90` *(3-board only)* | End-to-end verification of the 3-board computational entropy path |

Any TRNG or RNG90 error mid-stream immediately aborts the stream and reports the exact error code (fail-closed).

### Recommended Capture Tiers
1. **Tier 1 — Bring-Up Sanity (~15 min):**
   - `1 MB` `trng-raw` + `1 MB` `trng-restart` → **NIST SP 800-90B** (`ea_non_iid` / `ea_iid`) + `ent`.
   - *(Optional 3-board)* `1 MB` `rng90-raw` (~32k calls, ~12 min awake) → `ent` + duplicate check + 0 CRC/health error check.
2. **Tier 2 — Standard Suite (~3 hrs):**
   - `16 MB` `trng-raw` (and `16 MB` each of `rng90-raw` and `combined` on 3-board) → **NIST SP 800-22** (`100 × 1M-bit` streams; canonical minimum 12.5 MB).
3. **Tier 3 — Overnight Burn-In (~12 hrs):**
   - `64 MB` `trng-raw` (and `64 MB` `rng90-raw` on 3-board) → **`PractRand`** (`RNG_test stdin -tlmax 64MB`).

---

## 6. Phased Execution Roadmap

### Phase 0 — Repository Skeleton & Reproducible Docker Build *(Can Start Now)*
- Set up directory layout, `CMakeLists.txt`, compiler warning flags (`-Wall -Wextra -Werror -Wconversion -Wshadow -fstack-protector-strong`), and `LICENSE` (BSD 3-Clause).
- Build pinned `docker/Dockerfile` (`arm-none-eabi-gcc`, `cmake`, `ninja`, `pico-sdk`, `picotool`) and `docker/build.sh` with deterministic flags (`SOURCE_DATE_EPOCH`, `-ffile-prefix-map`, fixed build paths).
- Verify two independent container builds produce bit-for-bit identical `.elf` and `.uf2` SHA-256 hashes.

### Phase 1 — Auditable Entropy Core & Host Unit Tests *(Can Start Now)*
- Implement `src/entropy/` (`sha256_sw.c`, `sha256_verify.c`, `dice.c`, `trng_mix.c`, `combine.c`, `bip39.c`, `zeroize.c`, `README.md`) and `src/drivers/rng90_proto.c`.
- Define `src/ux/ux_interface.h` and `src/ux/ux_stub.c`.
- Build and run `tests/host/` under AddressSanitizer + UndefinedBehaviorSanitizer:
  - NIST FIPS 180-4 SHA-256 vectors.
  - Official BIP39 24-word English test vectors.
  - Dice parity vector (99/100 `'1'`s matching `printf '...' | sha256sum`).
  - Microchip `DS40002499A` RNG90 command/response framing & CRC-16 vectors.
  - Fail-closed negative tests (missing RNG90 in 3-Source mode, TRNG error, `< 100` rolls, missing risk-acceptance token in RNG-Only mode, dual SHA-256 mismatch).

### Phase 2 — Hardware Drivers & Bench Bring-Up *(When Hardware Arrives)*
- Bring up the standard 2-board stack (Pico 2 + Waveshare Pico-LCD-1.14); for the optional 3-board stack, meter-check `Pico-LCD-1.14` Pin 36 isolation, `3V3` ramp, and RNG90 wake timing per `../hardware/xorbit-rng90/PROJECT_PLAN.md`.
- Implement `rp2350_trng.c`, `rp2350_sha256.c`, `rng90_i2c.c`, `st7789.c`, `input.c`, and `main_bench.c`.
- Run `pico-bench` on the unlocked dev Pico 2:
  - Verify `selftest` (display, 2 buttons A/B tap+hold, joystick simultaneous-closure rejection, TRNG health checks, dual SHA-256 match, and optional RNG90 wake/CRC/sleep).
  - Run Tier 1–3 statistical captures with `tests/bench/capture_entropy.py` and archive results.

### Phase 3 — UX Implementation & Integration
- Integrate and refine `src/ux/` against `ux_interface.h` for the physical 240×135 / 2-button device (4-mode selection, RNG-Only non-production risk gate, widescreen dice entry, generation flow, 24-word paged display, verification quiz, wipe & halt) without modifying `src/entropy/`. The browser-based simulator is intentionally excluded.

### Phase 4 — Security Hardening, Secure Boot & Production Provisioning
- Implement `src/security/harden.c`, `src/security/panic_wipe.S`, `linker/xorbit_memmap.ld`, and `src/apps/main_release.c`.
- Verify release binary properties: USB peripheral held in reset, MPU stack guard trips fault -> wipes `.secret_bss` + ST7789 GRAM -> halts, RCP gates verified.
- Write `docs/SECURITY_MODEL.md` and `docs/PROVISIONING.md`.
- Sign reproducible `pico-release` image with ECDSA `secp256k1` key, verify on dev board, then provision OTP on the production Pico 2 (Secure Boot + rollback counter + Glitch Detector + `DEBUG_DISABLE`, keeping `BOOTSEL` enabled for signed updates).
