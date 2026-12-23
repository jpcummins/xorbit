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
   - `OTP Lockdown: DEV_UNLOCKED` (expected on an unprovisioned dev Pico 2)
   - `Dual SHA-256: PASS` and `RP2350 TRNG : PASS` (plus `RNG90` on 3-board units)

### 1.2 Verify `.secret_bss` startup clearing across a warm SRAM-retaining reset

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

### 1.3 Exercise every CPU fault & abort path on hardware

`pico-bench` exposes nine hardware fault triggers that seed non-zero sentinels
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
```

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

# 4. Enable Secure Boot and the ROM-armed Glitch Detector across all 8 redundant
#    RBIT-8 CRIT1 rows FIRST (without DEBUG_DISABLE yet) to confirm signed boot:
#    GLITCH_DETECTOR_ENABLE (bit 4) | SECURE_BOOT_ENABLE (bit 0) = 0x000011
picotool otp set -c 8 OTP_DATA_CRIT1 0x000011
```

Power-cycle the unit and confirm it boots cleanly into the xorbit mode selection
screen.

### 2.3 Permanently disable SWD / CoreSight debug (`DEBUG_DISABLE`)

Once signed boot is confirmed working, re-enter `BOOTSEL` mode and blow both
`SECURE_DEBUG_DISABLE` (bit 1) and `DEBUG_DISABLE` (bit 2) across all 8
redundant `CRIT1` rows, then lock OTP Page 1 (`CRIT1` / `BOOT_FLAGS0`) read-only:

```sh
# CRIT1 = GLITCH_DETECTOR_ENABLE (0x10) | DEBUG_DISABLE (0x04) |
#         SECURE_DEBUG_DISABLE (0x02)   | SECURE_BOOT_ENABLE (0x01) = 0x000017
picotool otp set -c 8 OTP_DATA_CRIT1 0x000017

# Lock OTP Page 1 (rows 0x40..0x7f) read-only for bootloader, NS, and Secure
# (LOCK_BL=0x1, LOCK_NS=0x1, LOCK_S=0x1 with 3-way majority copies = 0x151515)
picotool otp set --raw OTP_DATA_PAGE1_LOCK1 0x151515
```

In addition to the hardware OTP fuses, `security_init_release()` in
`src/security/harden.c` clears `OTP_DEBUGEN` to `0`, locks `OTP_DEBUGEN_LOCK`
(`0x10F`) so software cannot re-enable debug ports, locks `GLITCH_DETECTOR_LOCK`,
sets `OTP_BOOTDIS`, and holds both `USBCTRL` and `JTAG` in hardware reset.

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
   `SECURE_DEBUG_DISABLE = 1`, `DEBUG_DISABLE = 1`, and
   `GLITCH_DETECTOR_ENABLE = 1` across all 8 redundant rows (`0x000017`).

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
