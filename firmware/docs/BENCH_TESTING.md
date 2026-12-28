# Testing Your Device's Randomness (`pico-bench`)

<!-- SPDX-License-Identifier: BSD-3-Clause -->

This guide explains what the **bench** firmware is, how to run it on your own
xorbit hardware, and how to read the results to verify that your chips are
actually producing healthy, unpredictable random numbers.

You don't need to be a cryptographer to run these checks—just a computer with
Python 3 (Linux or macOS) and a USB data cable.

---

## What is the bench firmware (and why are there two binaries)?

When you build xorbit, you get two versions of the firmware for each screen
size:

- **Release (`xorbit_release_lcd114.uf2` / `xorbit_release_lcd13.uf2`):** The
  everyday firmware for generating real seed phrases. It permanently turns off
  the Pico's USB data port so no computer can ever talk to it—USB only supplies
  power.
- **Bench (`xorbit_bench_lcd114.uf2` / `xorbit_bench_lcd13.uf2`):** A test
  version built from the **exact same random-number and crypto code** as
  release, except it leaves USB serial communication turned on so your computer
  can ask the Pico to stream raw random bytes for inspection.

> **Important safety rules:**
> - **Never use the bench firmware to generate real wallet seeds.** Switch back
>   to a verified **release** image when you're done testing.
> - **Bench firmware only runs on an unlocked Pico 2.** If you've already locked
>   a production Pico 2 with Secure Boot OTP fuses (see
>   [`PROVISIONING.md`](PROVISIONING.md)), it will refuse unsigned bench images.
>   Run your bench tests first—or keep a separate unlocked dev Pico 2 for
>   testing.

*(Note: the LCD stays blank/dark while the bench firmware is running. That's
completely normal—everything happens over USB.)*

---

## Step 1: Flash the bench firmware

1. Make sure you have built the firmware (`cd firmware && ./docker/build.sh`) or
   downloaded and verified the release `.uf2` files. Pick the file matching your
   display:
   - `firmware/dist/xorbit_bench_lcd114.uf2` for the **1.14" screen**
   - `firmware/dist/xorbit_bench_lcd13.uf2` for the **1.3" screen**
2. Hold down the white **BOOTSEL** button on the Raspberry Pi Pico 2, plug it
   into your computer with a USB **data** cable (not a charge-only cable), then
   release the button.
3. Flash the file using either method:
   - **Drag and drop (easiest, no extra software):** A USB drive named `RP2350`
     will appear on your computer. Copy the `xorbit_bench_*.uf2` file onto it.
     The drive will automatically eject and the Pico will reboot.
   - **Command line (`picotool`):**
     ```sh
     cd firmware
     picotool load -x dist/xorbit_bench_lcd13.uf2   # or lcd114
     ```
4. Wait 2–3 seconds for the Pico to reboot.

---

## Step 2: Check the connection and run the built-in self-test

The capture script (`tests/bench/capture_entropy.py`) uses only Python's built-in
standard library—nothing to `pip install`—and automatically finds your Pico by
its USB ID while ignoring unrelated USB serial devices.

```sh
cd firmware
python3 tests/bench/capture_entropy.py diag
```

A healthy stack prints:
- `VERDICT: bench CLI is ALIVE -- usage banner received`
- `PASS` on every security and hardware line (`Secret BSS`, `Fault Traps`,
  `MPU W^X+Grd`, `Stack Canary`, `CP7 RCP`, `Dual SHA-256`, `RP2350 TRNG`)
- `RNG90 Probe : PRESENT (0x40)` and `RNG90 Random: PASS` if you have the
  optional 3-board RNG90 add-on (or `ABSENT` on a standard 2-board build)

Next, save a baseline self-test report to `firmware/captures/`:

```sh
python3 tests/bench/capture_entropy.py selftest
```

### Quick troubleshooting if `diag` doesn't connect

- **No Pico serial port found:** Double-check you flashed `xorbit_bench_*` (not
  `xorbit_release_*`, which disables USB) and that your USB cable carries data.
- **Linux permission denied:** Add your user to the serial group (`dialout` on
  Debian/Ubuntu, `uucp` on Arch) and log out/in.
- **Ubuntu `brltty` conflict:** Ubuntu ships a braille-display service
  (`brltty`) that sometimes grabs Raspberry Pi Pico serial ports immediately on
  plug-in. Check `systemctl is-active brltty brltty-udev` and remove/disable it
  if active, then unplug and replug the Pico.
- **Multiple Picos plugged in:** Pass `--port /dev/ttyACM1` (Linux) or
  `--port /dev/cu.usbmodem...` (macOS) explicitly.

---

## Step 3: Capture random data

The capture script supports three testing tiers depending on how thorough you
want to be. It automatically detects whether an RNG90 add-on board is attached
and skips the RNG90 captures on a 2-board setup.

| Tier | Command | Time (2-board / 3-board) | What it captures |
| --- | --- | --- | --- |
| **Tier 1** *(start here)* | `python3 tests/bench/capture_entropy.py tier 1` | ~2 min / ~15 min | 1 MB raw RP2350 TRNG + 1,000×1,000 TRNG restarts (+ 1 MB RNG90) |
| **Tier 2** *(thorough)* | `python3 tests/bench/capture_entropy.py tier 2` | ~15 min / ~8.5 hours | 16 MB raw TRNG (+ 16 MB RNG90 + 16 MB combined XOR) |
| **Tier 3** *(overnight burn-in)* | `python3 tests/bench/capture_entropy.py tier 3` | ~55 min / ~16 hours | 64 MB raw TRNG (+ 64 MB RNG90) |

### What each capture file contains

- **`trng_raw_*`** — Raw, unprocessed output straight from the Pico 2's built-in
  hardware noise source (before xorbit's SHA-256 mixing).
- **`trng_restart_1000x1000_*`** — Stops and restarts the Pico 2's hardware
  TRNG 1,000 separate times, collecting 1,000 bytes after each reset, to prove
  the chip doesn't repeat or start predictably on power-up.
- **`rng90_raw_*`** *(3-board only)* — Raw 32-byte random chunks from the
  Microchip RNG90 chip over I2C.
- **`combined_*`** *(3-board only)* — The mixed output
  (`SHA-256(TRNG) XOR RNG90`) matching how xorbit blends hardware entropy.

All files are saved in `firmware/captures/` alongside a `.json` summary (SHA-256
checksum, capture speed, duration, and duplicate-block check). The bench
firmware is **fail-closed**: if either random chip ever fails an internal health
check mid-stream, the capture stops immediately, records the exact error code,
and saves the partial data as `*.incomplete.bin` instead of hiding the fault.

*(If you press `Ctrl-C` during a long capture, that's safe—the next run
automatically resyncs with the Pico, or you can unplug and replug it.)*

---

## Step 4: How to tell if your device is actually random

You can't prove randomness just by eyeballing hex bytes—a broken generator can
look random to a human while hiding subtle patterns. Instead, we check the
captured files with standard statistical test suites, from fastest to most
demanding.

### 1. Built-in capture checks (no extra tools needed)

Before running any external tool, check the capture script's own summary output
and `.json` sidecars:

- Every capture says **`PASS`** (`"status": "complete"`) with **exact** byte
  counts (`1,048,576` for 1 MB, `1,000,000` for `1000x1000`).
- **Zero hardware errors** (no `FAIL ... device error`).
- **Zero duplicate blocks** on `rng90_raw` (every 32-byte read is unique) and
  `trng_restart` (every 1,000-byte restart burst is unique).

If any of those fail, stop and investigate hardware/wiring before trusting the
board.

### 2. Quick sanity check with `ent` (Tier 1, ~5 seconds)

[`ent`](https://www.fourmilab.ch/random/) gives a fast overview of byte balance
and basic correlation:

```sh
ent captures/trng_raw_1MB_*.bin
ent captures/rng90_raw_1MB_*.bin    # 3-board only
```

What to look for:

- **Entropy:** Should be very close to **8.0 bits per byte** (e.g. `7.995–7.9999`).
  Anything noticeably below `7.9` is a red flag.
- **Arithmetic mean:** Average byte value (`0–255`). Ideal is **`127.5`**;
  normal on a 1 MB sample is roughly `127.2–127.8`.
- **Serial correlation:** Measures whether each byte predicts the next. Ideal is
  **`0.0`**; within roughly `±0.005` on 1 MB is healthy.
- **Chi-square:** Measures whether all 256 possible byte values (`0x00..0xFF`)
  show up equally often.
  - On **`rng90_raw`** or **`combined`**: expect a value around **`180–330`**
    with a percentage between roughly **`1%` and `99%`**.
  - **Heads up on `trng_raw`:** A *high* chi-square (a few thousand) on
    `trng_raw` is **normal and expected** on an RP2350! Raw physical
    ring-oscillator noise naturally has a tiny (~1%) tendency for adjacent bits to
    alternate (`01`/`10` slightly more often than `00`/`11`). That's the exact
    reason xorbit never uses raw TRNG bytes directly—it always mixes **768 raw
    bits down to 256 bits with SHA-256**. Use **NIST SP 800-90B** below (not
    `ent`'s chi-square) to judge the raw TRNG's actual entropy.

### 3. Real min-entropy & restart check with NIST SP 800-90B (Tier 1, ~1–2 minutes)

[NIST SP 800-90B](https://github.com/usnistgov/SP800-90B_EntropyAssessment) is
the standard tool for measuring how much *unpredictable entropy* a physical
hardware noise source actually delivers, even assuming an attacker knows every
statistical quirk in the stream:

```sh
# Measure conservative min-entropy on the 1 MB raw TRNG capture:
ea_non_iid -i -a -v captures/trng_raw_1MB_*.bin 8

# Use the H_I value printed at the bottom of the command above to check restarts:
ea_restart -n -v captures/trng_restart_1000x1000_*.bin 8 <H_I>

# (3-board only) Check RNG90 as well:
ea_non_iid -i -a -v captures/rng90_raw_1MB_*.bin 8
```

How to read it:

- Look at the bottom lines: `H_bitstring` (out of `1.0` bit per bit) and
  `min(H_original, 8 X H_bitstring)` (out of `8.0` bits per byte).
- **Don't expect `8.000`:** Because NIST's non-IID estimators are deliberately
  pessimistic on 1 MB samples, even a mathematically ideal random generator
  scores around **`~7.1–7.3 / 8`** (`H_bitstring ≈ 0.89–0.91`).
- **What "good" looks like for xorbit's RP2350 TRNG:**
  - A healthy Pico 2 typically measures around **`H_bitstring ≈ 0.88–0.91`**
    (`min ≈ 7.0–7.3 / 8`).
  - xorbit collects **768 raw TRNG bits** (4 × 192-bit blocks) and hashes them
    with SHA-256 into **256 bits**. NIST SP 800-90B recommends at least 2× as
    much input entropy as output (512 bits for a 256-bit key), which only
    requires **`H_bitstring ≥ 0.67`** (`5.33 / 8`). At `~0.89 / bit`, your Pico
    is feeding **~685 bits of min-entropy** into each 256-bit digest—a huge
    safety margin.
- **Restart test (`ea_restart`):** Confirm it reports a passing sanity/restart
  check without collapsing min-entropy. A collapse here would mean the TRNG
  starts up in a predictable or repeating state after resets.

### 4. Deep statistical battery with NIST SP 800-22 (Tier 2)

[NIST SP 800-22 (`sts-2.1.2`)](https://csrc.nist.gov/projects/random-bit-generation/documentation-and-software)
runs 15 families of randomness tests across 100 independent 1-million-bit
streams (12.5 MB minimum, covered by Tier 2's 16 MB captures):

```sh
cd /path/to/sts-2.1.2
./assess 1000000
# Choose: 0 (input file) -> full path to your 16 MB .bin -> 1 (all tests)
# -> 0 (default params) -> 100 (bitstreams) -> 1 (binary format)
```

How to read `experiments/AlgorithmTesting/finalAnalysisReport.txt`:

- Run this on **`rng90_raw_16MB`** and **`combined_16MB`** (remember that raw
  unconditioned `trng_raw` is expected to show its ~1% bit-alternation bias on
  a few IID tests like Runs).
- Each row shows a `P-VALUE` (should be `≥ 0.0001`) and a `PROPORTION` (for 100
  streams, typically **`≥ 96/100`**).
- Because the suite runs 188 sub-tests at a 1% significance level, **1–2
  borderline rows out of 188 can happen purely by chance** on a perfect
  generator. What you're watching for is *systematic* failure—multiple failed
  rows in the same test family, or the same test failing again on a fresh
  capture.

### 5. Stress testing with PractRand (Tier 3)

[PractRand (`RNG_test`)](https://pracrand.sourceforge.net/) is one of the
toughest general-purpose randomness test suites available:

```sh
cat captures/rng90_raw_64MB_*.bin | RNG_test stdin -tlmax 64MB
```

How to read it:

- You want to see **`no anomalies`** (an occasional `unusual` result is normal
  statistical noise; `FAIL` or repeated `VERY SUSPICIOUS` flags on `rng90_raw`
  or `combined` indicate a real defect).
- As with `ent`, remember that raw unhashed `trng_raw` has a known ~1% raw bit
  bias before SHA-256 conditioning, so PractRand is best applied to
  conditioned streams (`rng90_raw`, `combined`, or SHA-256-conditioned TRNG).

---

## Step 5: Flash back to the release firmware

Once your tests pass, **reflash the production release image** (`xorbit_release_lcd114.uf2`
or `xorbit_release_lcd13.uf2`) before generating any real seed phrases:

```sh
cd firmware
picotool load -x dist/xorbit_release_lcd13.uf2   # or lcd114 (in BOOTSEL mode)
```

When the Pico reboots, the LCD will light up with the xorbit UI and the USB
data port will be held in hardware reset again.

Want to go further and test hardware fault-wiping, RNG90 wake/sleep compliance
(`rng90-test`), or lock down a production Pico 2 with Secure Boot? See
[`PROVISIONING.md`](PROVISIONING.md).
