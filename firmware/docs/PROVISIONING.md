# Locking Down a Pico 2 (Secure Boot)

<!-- SPDX-License-Identifier: BSD-3-Clause -->

You can run xorbit on a regular unlocked Raspberry Pi Pico 2, or you can lock
your board down so it only ever boots firmware signed by your own key. This
guide walks through that lockdown process.

Locking a board down does three things:
- **Enforces Secure Boot:** the Pico refuses to run unsigned or modified
  firmware.
- **Disables hardware debugging:** blocks anyone from attaching a debug probe
  to read memory.
- **Enables the tamper detector:** resets the chip if someone tries to glitch
  its power or clock.

> **Heads up — this is permanent.** The lock settings are stored in one-time
> fuses on the Pico 2 and cannot be reversed.
> - You **can** still install future firmware updates over USB (`BOOTSEL`), as
>   long as they're signed with your key.
> - You **cannot** run unsigned firmware on this board anymore—including the
>   bench testing firmware. Run any hardware tests first (see
>   [`BENCH_TESTING.md`](BENCH_TESTING.md)), and keep a separate unlocked Pico 2
>   if you plan to tinker.

---

## What you need

- Your built release `.elf` file (`firmware/dist/xorbit_release_lcd13.elf` or
  `xorbit_release_lcd114.elf`, from `./docker/build.sh --verify`)
- `openssl` and `picotool` installed
- A USB data cable

*(The commands below use `lcd13`—swap in `lcd114` if you have the 1.14"
screen.)*

---

## Step 1: Create a signing key and sign the firmware

Do this on an offline computer if possible, and keep `sb_secp256k1_priv.pem`
backed up safely—if you lose it, you won't be able to sign future firmware
updates for this board.

```sh
cd firmware

# 1. Create your private signing key
openssl ecparam -name secp256k1 -genkey -noout -out sb_secp256k1_priv.pem

# 2. Sign the release firmware (also tells the Pico to wipe RAM on every boot)
picotool seal --sign --clear \
    dist/xorbit_release_lcd13.elf \
    dist/xorbit_release_lcd13.signed.uf2 \
    sb_secp256k1_priv.pem \
    otp_bootkey.json \
    --major 0 --minor 1 --rollback 1
```

---

## Step 2: Flash the signed firmware and turn on Secure Boot

Hold down the white **BOOTSEL** button on the Pico 2 while plugging it into USB,
then release it and run:

```sh
# 1. Flash your signed firmware
picotool load dist/xorbit_release_lcd13.signed.uf2

# 2. Save your signing key's fingerprint onto the chip
picotool otp load otp_bootkey.json

# 3. Disable alternate boot methods while keeping USB BOOTSEL open for signed updates
picotool otp set -c 3 OTP_DATA_BOOT_FLAGS0 0x0029a080

# 4. Turn on Secure Boot and the tamper detector (debug stays open until Step 3)
picotool otp set -c 8 OTP_DATA_CRIT1 0x000051
```

Unplug the Pico and plug it back in normally. **Confirm it boots cleanly into
the xorbit menu screen** before moving to Step 3.

---

## Step 3: Permanently disable debugging

Once you've confirmed the signed image boots, plug the Pico back in while
holding **BOOTSEL** and apply the final lock:

```sh
# 1. Permanently disable hardware debugging
picotool otp set -c 8 OTP_DATA_CRIT1 0x000057

# 2. Lock these chip settings read-only
picotool otp set --raw OTP_DATA_PAGE1_LOCK1 0x151515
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
- `OTP_DATA_BOOT_FLAGS0` = `0x0029a080`

**Optional sanity check:** Try flashing an *unsigned* `.uf2` (like
`dist/xorbit_release_lcd13.uf2`) in `BOOTSEL` mode and unplug/replug—the screen
should stay blank because the chip refuses unsigned code. Then flash
`dist/xorbit_release_lcd13.signed.uf2` again and confirm xorbit boots normally.
