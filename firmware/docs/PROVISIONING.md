# Locking Down a Pico 2 (Secure Boot)

<!-- SPDX-License-Identifier: BSD-3-Clause -->

You can run xorbit on a regular unlocked Raspberry Pi Pico 2, or you can lock
your board down so it only ever boots firmware signed by your own key. This
guide walks through that lockdown process.

Locking a board down raises the bar against physical tampering in three ways:
- **Enforces Secure Boot:** the Pico refuses to boot unsigned or modified
  firmware.
- **Disables hardware debugging:** blocks standard debug probes from attaching
  over SWD to read memory.
- **Enables the tamper detector:** resets the chip if it detects power or clock
  glitching.

> **Heads up — know the hardware limits.**
> - **Check your RP2350 chip revision first.** Earlier RP2350 steppings
>   (**A2** and **A3**) had physical fault-injection bypasses against Secure Boot
>   and OTP/debug protections that Raspberry Pi fixed in the **A4** stepping.
>   Check the laser marking on the chip package for `A4`, or run
>   `picotool info -a` in `BOOTSEL` mode (with `picotool` ≥ 2.2.0-a4, look for
>   `revision: A4` or `rom gitrev: 0xa8bfe860`).
> - **Not lab-proof.** Even on A4 silicon, lockdown is not a guarantee against a
>   well-equipped hardware lab (researchers have demonstrated laser fault
>   injection against RP2350 debug controls). Treat it as strong defense against
>   casual tampering and quick evil-maid reflashing, not as a substitute for
>   physical security.

> **Heads up — this is permanent.** The lock settings are stored in one-time
> fuses on the Pico 2 and cannot be reversed.
> - You **can** still install future firmware updates over USB (`BOOTSEL`), as
>   long as they're signed with your key and carry the same or higher rollback
>   version.
> - You **cannot** run unsigned firmware on this board anymore—including the
>   bench testing firmware. Run any hardware tests first (see
>   [`BENCH_TESTING.md`](BENCH_TESTING.md)), and keep a separate unlocked Pico 2
>   if you plan to tinker.

---

## What you need

- A Pico 2 with **RP2350 A4** silicon (see above)
- Your built release `.elf` file (`firmware/dist/xorbit_release_lcd13.elf` or
  `xorbit_release_lcd114.elf`, from `./docker/build.sh --verify`)
- `openssl` and `picotool` installed
- A USB data cable

*(The commands below use `lcd13`—swap in `lcd114` if you have the 1.14"
screen.)*

---

## Step 1: Create a signing key and sign the firmware

Do this on an offline computer if possible, and **keep your private key outside
the git repository** (for example in `~/xorbit-keys/`) so it can never be
committed or copied into a Docker build. Back up `sb_secp256k1_priv.pem`
safely—if you lose it, you won't be able to sign future firmware updates for
this board.

```sh
mkdir -p ~/xorbit-keys
chmod 700 ~/xorbit-keys

# 1. Create your private signing key (outside the repo)
openssl ecparam -name secp256k1 -genkey -noout -out ~/xorbit-keys/sb_secp256k1_priv.pem
chmod 600 ~/xorbit-keys/sb_secp256k1_priv.pem

# 2. Sign the release firmware (also tells the Pico to wipe RAM on every boot)
cd firmware
picotool seal --sign --clear \
    dist/xorbit_release_lcd13.elf \
    dist/xorbit_release_lcd13.signed.uf2 \
    ~/xorbit-keys/sb_secp256k1_priv.pem \
    ~/xorbit-keys/otp_bootkey.json \
    --major 0 --minor 1 --rollback 1
```

---

## Step 2: Flash the signed firmware and turn on Secure Boot

Hold down the white **BOOTSEL** button on the Pico 2 while plugging it into USB,
then release it and run:

```sh
# 1. Flash your signed firmware
picotool load dist/xorbit_release_lcd13.signed.uf2

# 2. Disable alternate boot methods while keeping USB BOOTSEL open for signed updates
picotool otp set -c 3 OTP_DATA_BOOT_FLAGS0 0x0029a080

# 3. Write your signing key's fingerprint AND permanently enable Secure Boot
#    (otp_bootkey.json sets CRIT1.SECURE_BOOT_ENABLE = 1 — point of no return!)
picotool otp load ~/xorbit-keys/otp_bootkey.json

# 4. Turn on the hardware tamper/glitch detector (debug stays open until Step 3)
picotool otp set -c 8 OTP_DATA_CRIT1 0x000051
```

Unplug the Pico and plug it back in normally. **Confirm it boots cleanly into
the xorbit menu screen** before moving to Step 3. (This first boot of your
`--rollback 1` image also automatically sets `BOOT_FLAGS0.ROLLBACK_REQUIRED`,
changing `0x0029a080` to `0x0029a880`.)

---

## Step 3: Permanently disable debugging

Once you've confirmed the signed image boots, plug the Pico back in while
holding **BOOTSEL** and apply the final lock:

```sh
# 1. Permanently disable hardware debugging
picotool otp set -c 8 OTP_DATA_CRIT1 0x000057

# 2. Lock Page 1 read-only for BOOTSEL while keeping Secure writes open so the
#    bootrom can advance the rollback counter on future --rollback 2+ updates
picotool otp set --raw OTP_DATA_PAGE1_LOCK1 0x141414
```

---

## Step 4: Verify the lockdown

Hold **BOOTSEL** while plugging in USB and check that your flash image and lock
settings read back as expected:

```sh
picotool verify dist/xorbit_release_lcd13.signed.uf2
picotool otp get -c 8 OTP_DATA_CRIT1
picotool otp get -c 3 OTP_DATA_BOOT_FLAGS0
```

You should see:
- `picotool verify` succeeds
- `OTP_DATA_CRIT1` = `0x000057`
- `OTP_DATA_BOOT_FLAGS0` = `0x0029a880` *(bit 11 `ROLLBACK_REQUIRED` is set
  automatically on the first boot of your `--rollback 1` image)*

**Optional sanity check:** Try flashing an *unsigned* `.uf2` (like
`dist/xorbit_release_lcd13.uf2`) in `BOOTSEL` mode and unplug/replug—the screen
should stay blank because the chip refuses unsigned code. Then flash
`dist/xorbit_release_lcd13.signed.uf2` again and confirm xorbit boots normally.
