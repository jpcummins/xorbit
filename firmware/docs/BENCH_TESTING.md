# Testing Your Device's Randomness

<!-- SPDX-License-Identifier: BSD-3-Clause -->

You can test your own xorbit hardware to make sure its random-number chips are
healthy—not broken, miswired, biased, or stuck in a repeating state. All you
need is a Linux or macOS computer with Python 3 and a USB data cable.

> **What these tests can (and can't) prove:** Statistical test suites only
> catch *accidental* hardware failures and wiring bugs. They **cannot** prove a
> generator is truly unpredictable or unbackdoored—a rigged cipher with a known
> key would pass every test here—and they run on the separate bench firmware
> rather than the release firmware. That's why xorbit's standard modes mix
> hardware RNG output with your physical dice rolls instead of trusting any
> chip on its own.

---

## Release vs. bench firmware

Every xorbit build produces two versions of the firmware for each screen size:

- **Release (`xorbit_release_lcd114.uf2` / `xorbit_release_lcd13.uf2`):** The
  real firmware for generating seed phrases. It disables USB data completely so
  no computer can talk to it.
- **Bench (`xorbit_bench_lcd114.uf2` / `xorbit_bench_lcd13.uf2`):** A test
  version built from the exact same random-number and crypto code as release,
  except USB stays on so your computer can record raw random bytes.

> **Keep in mind:**
> - **Never generate real wallet seeds with the bench firmware.** Flash back to
>   the release firmware when you're done.
> - **Bench only runs on an unlocked Pico 2.** If you've already locked your
>   board with Secure Boot (see [`PROVISIONING.md`](PROVISIONING.md)), it will
>   refuse unsigned bench images. Run your tests first, or keep a spare unlocked
>   Pico 2 for testing.
> - **A blank screen is normal** while bench firmware is running—everything
>   happens over USB.

---

## Step 1: Flash the bench firmware

1. Build the firmware (`cd firmware && ./docker/build.sh`) or download and
   verify a release. Pick the file for your screen (`lcd114` for 1.14", `lcd13`
   for 1.3").
2. Hold down the white **BOOTSEL** button on the Pico 2, plug it into USB, and
   release the button.
3. Flash it either way:
   - **Drag and drop:** Copy `xorbit_bench_lcd13.uf2` (or `lcd114`) onto the
     `RP2350` USB drive that appears. It will eject and reboot automatically.
   - **Command line (`picotool`):**
     ```sh
     cd firmware
     picotool load -x dist/xorbit_bench_lcd13.uf2   # or lcd114
     ```

---

## Step 2: Check the connection

The capture script needs no extra Python packages and automatically finds your
Pico while ignoring other USB devices:

```sh
cd firmware
python3 tests/bench/capture_entropy.py diag
```

A healthy board prints `VERDICT: bench CLI is ALIVE` and `PASS` on every check
(plus `RNG90 Probe : PRESENT (0x40)` if you have the 3-board add-on, or
`ABSENT` on a 2-board setup).

Save a baseline self-test report to `firmware/captures/`:

```sh
python3 tests/bench/capture_entropy.py selftest
```

**If `diag` can't find the Pico:**
- Make sure you flashed `xorbit_bench_*` (not `xorbit_release_*`) and are using
  a USB data cable, not a charge-only cable.
- On Linux, make sure your user is in the serial group (`dialout` on
  Debian/Ubuntu, `uucp` on Arch).
- On Ubuntu, the `brltty` service sometimes hijacks Pico USB ports—check
  `systemctl is-active brltty brltty-udev` and disable/remove it if active.

---

## Step 3: Capture random data

Pick how deep you want to test. The script automatically detects whether an
RNG90 board is attached and skips RNG90 captures on 2-board setups.

| Tier | Command | Time (2-board / 3-board) | Captures |
| --- | --- | --- | --- |
| **Tier 1** *(start here)* | `python3 tests/bench/capture_entropy.py tier 1` | ~2 min / ~15 min | 1 MB raw Pico RNG + 1,000 restarts (+ 1 MB RNG90) |
| **Tier 2** *(thorough)* | `python3 tests/bench/capture_entropy.py tier 2` | ~15 min / ~8.5 hrs | 16 MB raw Pico RNG (+ 16 MB RNG90 + 16 MB combined) |
| **Tier 3** *(burn-in)* | `python3 tests/bench/capture_entropy.py tier 3` | ~55 min / ~16 hrs | 64 MB raw Pico RNG (+ 64 MB RNG90) |

What each file in `firmware/captures/` is:
- **`trng_raw_*`** — Raw output straight from the Pico 2's built-in hardware
  RNG before xorbit mixes it with SHA-256.
- **`trng_restart_1000x1000_*`** — Resets the Pico 2's RNG 1,000 times and
  reads 1,000 bytes each time to verify it never starts in a repeating state.
- **`rng90_raw_*`** *(3-board)* — Raw output from the Microchip RNG90 chip.
- **`combined_*`** *(3-board)* — Both chips mixed together (`SHA-256(TRNG) XOR RNG90`).

Each file gets a `.json` summary alongside it. If either chip ever reports a
hardware error mid-capture, the script stops immediately instead of hiding bad
data. Pressing `Ctrl-C` is safe—the next run automatically resyncs.

---

## Step 4: Reading the test results

### 1. Check the script's own summary first (no extra tools)
- Every capture says **`PASS`** with exact byte counts (`1,048,576` for 1 MB,
  `1,000,000` for `1000x1000`).
- **0 hardware errors** and **0 duplicate blocks** on `rng90_raw` and
  `trng_restart`.

### 2. Quick check with `ent` (Tier 1, ~5 seconds)
```sh
ent captures/trng_raw_1MB_*.bin
ent captures/rng90_raw_1MB_*.bin   # 3-board only
```
- **Entropy:** should be very close to **8.0** bits/byte (`7.995–7.9999`).
- **Mean:** close to **127.5** (roughly `127.2–127.8` on 1 MB).
- **Serial correlation:** close to **0.0** (within about `±0.005`).
- **Chi-square:** roughly **180–330** (`1%–99%`) on `rng90_raw` and `combined`.
  *Note:* A high chi-square (a few thousand) on raw **`trng_raw`** is normal—raw
  hardware noise has a tiny (~1%) tendency for adjacent bits to alternate.
  That's why xorbit always mixes 768 raw bits through SHA-256 to make 256 output
  bits. Use NIST SP 800-90B below to judge `trng_raw`.

### 3. Min-entropy & restart check with NIST SP 800-90B (Tier 1)
```sh
ea_non_iid -i -a -v captures/trng_raw_1MB_*.bin 8
ea_restart -n -v captures/trng_restart_1000x1000_*.bin 8 <H_I_from_above>
ea_non_iid -i -a -v captures/rng90_raw_1MB_*.bin 8   # 3-board only
```
- Look at the final `min(H_original, 8 X H_bitstring)` line. Even ideal random
  data scores around **`7.0–7.3 / 8`** on a 1 MB sample because NIST's checks
  are intentionally strict.
- A healthy Pico 2 scores around **`7.0–7.3 / 8`** (`~0.88–0.91` per bit),
  which feeds **~670+ bits** of real randomness into every 256-bit SHA-256
  output—well above NIST's 2× safety margin (512 bits).
- `ea_restart` should print **`Restart Sanity Check Passed`** and
  **`Validation Test Passed`**.

### 4. Deep check with NIST SP 800-22 (Tier 2)
Run [`assess`](https://csrc.nist.gov/projects/random-bit-generation/documentation-and-software)
(`100` bitstreams of `1,000,000` bits, binary format) on **`rng90_raw_16MB`**
and **`combined_16MB`**, then check `finalAnalysisReport.txt`:
- Almost all of the 188 rows should pass (`P-VALUE >= 0.0001`, proportion
  typically `>= 96/100`).
- Seeing 1–3 borderline rows out of 188 happens by chance even on ideal
  randomness. Watch for clusters of failures or the same test failing across
  re-runs.

### 5. Stress test with PractRand (Tier 3)
```sh
cat captures/rng90_raw_64MB_*.bin | RNG_test stdin -tlmax 64MB
```
- Look for **`no anomalies`** (an occasional `unusual` is normal noise; `FAIL`
  or repeated `VERY SUSPICIOUS` means something is wrong).
- PractRand is meant for conditioned outputs (`rng90_raw` or `combined`), not
  raw unhashed `trng_raw`.

---

## Step 5: Flash back to release

When you're done testing, reflash the release firmware in `BOOTSEL` mode before
generating any real seeds:

```sh
cd firmware
picotool load -x dist/xorbit_release_lcd13.uf2   # or lcd114
```

When it reboots, the xorbit screen will come back and USB data will be off
again. To lock a Pico 2 down with Secure Boot, see
[`PROVISIONING.md`](PROVISIONING.md).
