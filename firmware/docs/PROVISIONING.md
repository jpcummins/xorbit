# xorbit Hardware Fault-Path Testing, Provisioning & Debug Lockdown

<!-- SPDX-License-Identifier: BSD-3-Clause -->

This runbook covers two required steps before using a Raspberry Pi Pico 2
(RP2350) in production:

1. **Hardware fault-path verification** on an **unlocked development Pico 2**
   running `xorbit_bench_lcd114.uf2` or `xorbit_bench_lcd13.uf2` (never blow OTP
   fuses on your development board).
2. **Secure Boot signing, OTP provisioning, and SWD debug lockdown
   verification** on a **dedicated production Pico 2** running a signed
   `xorbit_release_lcd114.uf2` or `xorbit_release_lcd13.uf2`.

---

## 1. Hardware Fault-Path Verification (Unlocked Dev Pico 2)

Both `xorbit_release_*` and `xorbit_bench_*` link the exact same linker script
(`linker/xorbit_memmap.ld`), early startup initializer (`src/security/harden.c`),
and stackless assembly fault-wipe routine (`src/security/panic_wipe.S`).

### 1.1 Flash `pico-bench` and run baseline `selftest`

1. Build reproducibly and flash the matching bench image (`lcd114` or `lcd13`)
   via `BOOTSEL`:
   ```sh
   cd firmware
   ./docker/build.sh --verify
   picotool load -x dist/xorbit_bench_lcd13.uf2
   ```
2. Open the USB CDC serial console (115200 baud, e.g. `tio /dev/ttyACM0` or
   `picocom /dev/ttyACM0`) and run:
   ```text
   selftest
   lockdown
   ```
3. Confirm all startup and hardening checks report `PASS`:
   - `Secret BSS  : PASS (<N> bytes zeroed at boot)`
   - `Fault Traps : PASS (NMI/HF/MM/BF/UF/SF -> panic_wipe.S, SHCSR=0x000F0000)`
   - `MPU W^X+Grd : PASS (SRAM XN + 32B RO guard @ 0x200813E0, MSPLIM=0x20081400)`
   - `Stack Canary: PASS (RP2350 TRNG-seeded, NUL low byte)`
   - `CP7 RCP     : PASS (salted & active)`
   - `OTP Lockdown: DEV_UNLOCKED` (expected on an unprovisioned dev Pico 2)
   - `Glitch Det  : armed=0 locked=0 sens=0x00000000 had_glitch=0 trig=0x0 ...` (unlocked on dev bench until `glitch-bench` or `fault-test glitch` is run)
   - `Dual SHA-256: PASS` and `RP2350 TRNG : PASS` (plus `RNG90` on 3-board units)

### 1.2 Verify RNG90 wake/sleep compliance (`rng90-test`)

On 3-board builds, verify the DS40002499A 3.2.1 wake sequence (Start ->
matching device address `0x40` -> expected NACK -> Stop, t_PU wait, then
`04 11 33 43` wake-token validation) across every wake path: cold power-up,
repeated sleep/wake cycles, wake-while-already-awake, the production
probe->Random boot path, consecutive keep-awake reads, and the NACK case
(clean address NACK on an unoccupied address plus bus recovery).

1. Power-cycle the entire stack (RP2350 + RNG90 add-on board), reconnect the
   serial console, and run `rng90-test` **as the first command** so the first
   sub-test exercises a true cold power-up wake:
   ```text
   rng90-test
   ```
2. Confirm every sub-test reports `PASS` and the summary reports
   `RNG90-TEST PASS: PRESENT (0x40), 6/6 steps`:
   ```text
   Cold power-up wake : PASS (err=0)
   Sleep->Wake x8     : PASS (8/8 woke, last err=0)
   Wake while awake   : PASS (err=0)
   Probe -> Random    : PASS (probe=1 err=0)
   Keep-awake reads   : PASS (4/4)
   NACK bus recovery  : PASS (write=-1, wake err=0)
   ```
   (`write=-1` is `PICO_ERROR_GENERIC`: the one-byte write to unoccupied
   address `0x2A` NACKed cleanly instead of timing out, and the following
   0x40 wake still behaved normally, proving the abort never wedges the
   controller or bus.)
3. On a 2-board build (no RNG90), `rng90-test` must instead verify the
   fail-closed NACK path end-to-end: every wake/probe/Random fails cleanly
   with `RNG90_NACK` (`err=-10`), nothing hangs, and the summary reports
   `RNG90-TEST PASS: ABSENT (fail-closed NACK verified), 6/6 steps`.
4. Any `FAIL` sub-test on 3-board hardware means Wake/Probe/Random is broken
   and three-source mode will be unavailable (never silently degraded to
   two-source XOR). Re-run after power-cycling before investigating wiring.

### 1.3 Verify `.secret_bss` startup clearing across a warm SRAM-retaining reset

On RP2350, SRAM retains its contents across warm resets. Verify that startup
 deterministically clears `.secret_bss` even when SRAM retains prior data:

1. In the `pico-bench` serial console, run:
   ```text
   fault-test warm-reset
   ```
   This seeds non-zero sentinel bytes (`0xA5 ^ i`) into `.secret_bss`, writes a
   control marker into `.uninitialized_data` (outside BSS), and triggers a warm
   watchdog reset.
2. Reconnect to the serial console and run `selftest`.
3. Confirm `Secret BSS` reports:
   ```text
   Secret BSS  : PASS (<N> bytes zeroed at boot, warm-SRAM retention verified)
   ```
   proving SRAM retained `.uninitialized_data` across the warm reset while
   `crt0.S` + `xorbit_early_security_init()` cleared `.secret_bss` to `0x00`.

### 1.4 Exercise every CPU fault, RCP, & glitch-reset path on hardware

`pico-bench` exposes hardware fault triggers that seed non-zero sentinels
into `.secret_bss`, the Core 0 stack (`SCRATCH_Y`), and the RP2350 hardware
SHA-256 `WDATA` register before firing the real hardware exception or trap:

| Command | Fault Exercised |
|---|---|
| `fault-test nmi` | Non-Maskable Interrupt (`ICSR.PENDNMISET` -> `isr_nmi`) |
| `fault-test hardfault` | Escalated HardFault (`udf #0` with `USGFAULTENA=0` -> `isr_hardfault`) |
| `fault-test usagefault` | Undefined instruction trap (`udf #0` -> `UsageFault`) |
| `fault-test memmanage` | SRAM W^X violation (`blx` into SRAM buffer -> `MemManage.IACCVIOL`) |
| `fault-test stack-guard` | Write into 32-byte MPU RO guard `[0x200813E0..0x200813FF]` (`MemManage.DACCVIOL`) |
| `fault-test stack-overflow` | `SP < MSPLIM` push (`UsageFault.STKOF` -> `HardFault` with `STKOFHFNMIGN=1`) |
| `fault-test busfault` | Pended BusFault (`SHCSR.BUSFAULTPENDED` -> `BusFault`) |
| `fault-test panic` | SDK `panic()` -> `__wrap_panic` -> `panic_wipe.S` |
| `fault-test stack-canary` | `-fstack-protector-strong` canary mismatch -> `__stack_chk_fail` -> `panic_wipe.S` |
| `fault-test rcp` | RP2350 CP7 Redundancy Coprocessor mismatch (`rcp_btrue(RCP_MASK_FALSE)` -> `panic_wipe.S`) |
| `fault-test glitch` | Simulated Glitch Detector hit (`GLITCH_DETECTOR->TRIG_FORCE = 1` -> immediate swcore reset & `POWMAN->CHIP_RESET.HAD_GLITCH_DETECT = 1`) |

#### Option A — USB-only functional verification (no SWD probe required)

Append `reboot` to arm a 250 ms hardware watchdog before triggering each fault:

```text
fault-test nmi reboot
fault-test hardfault reboot
fault-test usagefault reboot
fault-test memmanage reboot
fault-test stack-guard reboot
fault-test stack-overflow reboot
fault-test busfault reboot
fault-test panic reboot
fault-test stack-canary reboot
fault-test rcp reboot
fault-test glitch
```

For `fault-test glitch`, the hardware Glitch Detector immediately resets the
switched core domain (no `reboot` watchdog needed). After USB reconnects, run
`selftest` and confirm `Glitch Det` reports `had_glitch=1`. (On release
firmware, any boot with `HAD_GLITCH_DETECT=1` or non-zero `TRIG_STATUS`
displays the high-contrast `GLITCH DETECTED` tamper alert requiring explicit
acknowledgement or immediate wipe & halt.)

For every mode, verify:
1. The command never prints `FAIL: fault-test '...' did not trap!`.
2. The ST7789 backlight shuts off and the panel blanks immediately when the
   fault fires, halting inside `panic_wipe.S` until the 250 ms watchdog expires.
3. After USB reconnects, `selftest` reports:
   `Secret BSS : PASS (..., warm-SRAM retention verified, recovered from fault-halt WDT)`.

#### Option B — SWD post-halt memory & register verification (recommended)

Run each `fault-test <mode>` **without** `reboot` on the unlocked dev Pico 2 so
the core remains halted in `panic_wipe.S`'s infinite `wfi` loop. Attach an SWD
probe (e.g. Raspberry Pi Debug Probe + `openocd` + `arm-none-eabi-gdb`) using
the addresses printed by `fault-test <mode>` before USB disconnected:

```gdb
target extended-remote localhost:3333
monitor halt

# 1. Confirm PC is parked on the WFI halt loop in panic_wipe.S and GPRs are 0
info registers r0 r1 r2 r3 r4 r5 r6 r7 r8 r9 r10 r11 r12 lr pc

# 2. Confirm RESETS->RESET (0x40020000) holds SHA256 (bit 17), TRNG (bit 25),
#    and I2C0 (bit 4) in hardware reset: (val & 0x02020010) == 0x02020010
x/1wx 0x40020000

# 3. Confirm .secret_bss canary and full .secret_bss range are 0x00000000
#    (replace start/count with the addresses printed by fault-test)
x/32wx <secret_bss_canary_addr>

# 4. Confirm SCRATCH_X (0x20080000..0x20081000) and SCRATCH_Y / Core 0 stack
#    (0x20081000..0x20082000, including stack_sent) are 100% 0x00000000
x/1024wx 0x20080000
x/1024wx 0x20081000
```

Every word in `.secret_bss`, `SCRATCH_X`, and `SCRATCH_Y`, as well as `r0..r12`
and `lr`, must read `0x00000000`, and `(RESETS_RESET & 0x02020010)` must equal
`0x02020010`.

### 1.5 Benchmark Glitch Detector stability across sensitivity levels 1..3

Before provisioning `OTP_DATA_CRIT1.GLITCH_DETECTOR_SENS` on a production Pico 2
unit, benchmark detector stability at 150 MHz across sensitivity levels 1..3
using `pico-bench` on the target hardware stack (including LCD backlight PWM
steps, TRNG, Dual SHA-256, and representative USB 5V power supplies/cables):

```text
glitch-bench 1 10000
glitch-bench 2 10000
glitch-bench 3 10000
```

Each run arms all four RP2350 glitch detectors at the requested level
(`GLITCH_DETECTOR_SENSITIVITY.DEFAULT = 0xDE` with matched `DET0..3` /
`DET0_INV..3_INV`) and executes continuous TRNG + Dual SHA-256 + 10%↔100%
backlight PWM load transitions for 10 seconds:

- **Level 2 (`0xDE0055AA`, OTP `CRIT1` = `0x000057`)** is the production
  default (`XORBIT_GLITCH_DETECTOR_SENS=2`). Confirm `PASS glitch-bench: level=2 ... TRIG=0x0`
  with zero false resets across repeated power-on and load cycles.
- **Level 3 (`0xDE0000FF`, OTP `CRIT1` = `0x000077`)** is the tightest hardware
  threshold and may be selected for production units that pass `glitch-bench 3`
  cleanly across all intended 5V USB power sources (build release firmware with
  `-DXORBIT_GLITCH_DETECTOR_SENS=3` to match OTP).
- Never provision level 0 (`0x000017`) in production.

---

## 2. Production Secure Boot & OTP Provisioning (Production Pico 2 Only)

> **Warning:** OTP fuse programming is irreversible. Perform all development and
> fault-injection tests on an unlocked dev Pico 2 first, and test signed boot
> before blowing `DEBUG_DISABLE`.

### 2.1 Generate an offline ECDSA `secp256k1` signing key and seal the release binary

On an airgapped signing workstation:

```sh
# Generate a dedicated secp256k1 PEM private key (keep offline and backed up)
openssl ecparam -name secp256k1 -genkey -noout -out sb_secp256k1_priv.pem

# Sign and seal the reproducible release ELF into a signed UF2 + OTP JSON.
# Passing --clear also sets the RP2350 IMAGE_DEF flag instructing the mask ROM
# to clear all of SRAM before entering the signed image on every boot.
picotool seal --sign --clear \
    dist/xorbit_release_lcd13.elf \
    dist/xorbit_release_lcd13.signed.uf2 \
    sb_secp256k1_priv.pem \
    otp_bootkey.json \
    --major 0 --minor 1 --rollback 1
```

### 2.2 Flash the signed image and enroll the boot key + Secure Boot flags

Boot the **production Pico 2** into `BOOTSEL` mode (hold `BOOTSEL` while
plugging in USB):

```sh
# 1. Flash the signed release UF2 first
picotool load dist/xorbit_release_lcd13.signed.uf2

# 2. Program the boot key hash + key locks generated by picotool seal
picotool otp load otp_bootkey.json

# 3. Harden boot paths (disable scratch-vector & SRAM-window boot, require single
#    flash binary) while leaving USB BOOTSEL enabled for future signed updates:
#    DISABLE_SRAM_WINDOW_BOOT (bit 21) | DISABLE_BOOTSEL_UART_BOOT (bit 19) |
#    DISABLE_WATCHDOG_SCRATCH (bit 16) | DISABLE_POWER_SCRATCH (bit 15) |
#    DISABLE_OTP_BOOT (bit 13) | SINGLE_FLASH_BINARY (bit 7) = 0x0029A080
picotool otp set -c 3 OTP_DATA_BOOT_FLAGS0 0x0029a080

# 4. Enable Secure Boot and the ROM-armed Glitch Detector at sensitivity level 2
#    across all 8 redundant RBIT-8 CRIT1 rows FIRST (without DEBUG_DISABLE yet)
#    to confirm signed boot and zero false glitch resets on power-up:
#    GLITCH_DETECTOR_SENS=2 (bits [6:5] = 0x40) | GLITCH_DETECTOR_ENABLE (bit 4) |
#    SECURE_BOOT_ENABLE (bit 0) = 0x000051
#    (Use 0x000071 instead for level 3 if unit passed glitch-bench 3 cleanly.)
picotool otp set -c 8 OTP_DATA_CRIT1 0x000051
```

Power-cycle the unit and confirm it boots cleanly into the xorbit mode selection
screen.

### 2.3 Permanently disable SWD / CoreSight debug (`DEBUG_DISABLE`)

Once signed boot is confirmed working, re-enter `BOOTSEL` mode and blow both
`SECURE_DEBUG_DISABLE` (bit 1) and `DEBUG_DISABLE` (bit 2) across all 8
redundant `CRIT1` rows, then lock OTP Page 1 (`CRIT1` / `BOOT_FLAGS0`) read-only:

```sh
# CRIT1 (level 2 default):
#   GLITCH_DETECTOR_SENS=2 (0x40) | GLITCH_DETECTOR_ENABLE (0x10) |
#   DEBUG_DISABLE (0x04)          | SECURE_DEBUG_DISABLE (0x02)   |
#   SECURE_BOOT_ENABLE (0x01)     = 0x000057
# (Use 0x000077 instead for level 3 if unit passed glitch-bench 3 cleanly.)
picotool otp set -c 8 OTP_DATA_CRIT1 0x000057

# Lock OTP Page 1 (rows 0x40..0x7f) read-only for bootloader, NS, and Secure
# (LOCK_BL=0x1, LOCK_NS=0x1, LOCK_S=0x1 with 3-way majority copies = 0x151515)
picotool otp set --raw OTP_DATA_PAGE1_LOCK1 0x151515
```

In addition to the hardware OTP fuses, `security_init_release()` in
`src/security/harden.c` verifies CP7 RCP enablement/salt status, inspects
`POWMAN->CHIP_RESET.HAD_GLITCH_DETECT` and `GLITCH_DETECTOR->TRIG_STATUS`
(triggering a boot-time tamper warning requiring explicit user acknowledgement
if a glitch reset occurred), clears `OTP_DEBUGEN` to `0`, locks
`OTP_DEBUGEN_LOCK` (`0x10F`) so software cannot re-enable debug ports,
explicitly writes `GLITCH_DETECTOR_SENSITIVITY` (`DEFAULT = 0xDE` override with
matched `DET0..3` + `DET0_INV..3_INV` at `XORBIT_GLITCH_DETECTOR_SENS`, default
level 2 = `0xDE0055AA`) before locking `GLITCH_DETECTOR_LOCK`, sets
`OTP_BOOTDIS`, and holds both `USBCTRL` and `JTAG` in hardware reset.

---

## 3. Post-Provisioning Debug Lockdown Verification Checklist

Every provisioned production unit **must** pass all three checks below before
use:

1. **Immutable ROM `BOOTSEL` OTP & Flash Verification:**
   Hold `BOOTSEL` while connecting USB (executing directly from immutable RP2350
   mask ROM) and verify:
   ```sh
   picotool verify dist/xorbit_release_lcd13.signed.uf2
   picotool otp get -c 8 OTP_DATA_CRIT1
   picotool otp get -c 3 OTP_DATA_BOOT_FLAGS0
   ```
   Confirm `OTP_DATA_CRIT1` has `SECURE_BOOT_ENABLE = 1`,
   `SECURE_DEBUG_DISABLE = 1`, `DEBUG_DISABLE = 1`,
   `GLITCH_DETECTOR_ENABLE = 1`, and `GLITCH_DETECTOR_SENS = 2` (or `3`) across
   all 8 redundant rows (`0x000057` for level 2, or `0x000077` for level 3).

2. **Physical SWD Probe Rejection Check:**
   Connect an SWD debug probe to the 3-pin `DEBUG` header while the production
   firmware is running (and again after completing a session into the halted
   `MEMORY WIPED` screen) and attempt to attach OpenOCD:
   ```sh
   openocd -f interface/cmsis-dap.cfg -f target/rp2350.cfg
   ```
   **Expected result:** Core 0 and Core 1 AHB Mem-AP attachment fails / reads as
   disabled; `halt` and SRAM reads (`0x20000000..0x20081FFF`) are rejected by
   hardware.

3. **Unsigned Firmware Rejection Check:**
   In `BOOTSEL` mode, attempt to flash an **unsigned** `dist/xorbit_release_lcd13.uf2`
   (or `xorbit_bench_lcd13.uf2`). Confirm the RP2350 mask ROM refuses to execute
   the unsigned image, then re-flash `dist/xorbit_release_lcd13.signed.uf2` and
   re-run `picotool verify`.
