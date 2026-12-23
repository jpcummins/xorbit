# xorbit

![xorbit 2-board build: back showing the Raspberry Pi Pico 2 (left) and front showing the Waveshare Pico-LCD-1.3 running the 2-Source dice entry screen (right)](assets/xorbit.jpg)

xorbit is a pocket-sized, offline 24-word BIP-39 seed generator built on a
Raspberry Pi Pico 2 and a Waveshare LCD module. It mixes your physical dice
rolls with onboard hardware randomness so you never have to bet everything on a
single entropy source. If you're the fully paranoid tin-foil-hat type, there's
also an optional add-on board that drops in a Microchip RNG90 for a third
independent source.

It's designed to do one thing well: generate mnemonics completely offline. It's
not a wallet and it doesn't sign transactions.

> **Heads up — xorbit is in beta.** Please don't use it for real funds yet—even
> as one key in a multisig setup—unless you've reviewed and trust the source,
> hardware, toolchain, and build yourself. Multisig reduces single points of
> failure, not the need to trust how each key is generated.

## Hardware

The goal is to build on generic, off-the-shelf hobbyist parts available from
lots of everyday vendors, so ordering them doesn't out you as a Bitcoiner. The
Raspberry Pi Pico 2 is also a great fit out of the box: it has no radios (no
Wi-Fi or Bluetooth), hardware SHA-256 (used to double-check software results),
an onboard hardware RNG, and Secure Boot.

The standard setup needs no custom parts and no soldering—just plug a Raspberry
Pi Pico 2 (with headers) straight into a Waveshare Pico-LCD-1.14 (240×135) or
Pico-LCD-1.3 (240×240).

## Optional RNG90 Add-on board

![xorbit RNG90 Add-on Rev A board by itself (left) and sandwiched between the Raspberry Pi Pico 2 and Waveshare Pico-LCD-1.3 in the 3-board stack (right)](assets/xorbit-rng90.jpg)

For builders who want a third independent entropy source, the optional
`xorbit-pi` Rev A pass-through board sandwiches between the Pico 2 and the
display to add a dedicated Microchip **RNG90** hardware random-number generator
over I2C (`GP4`/`GP5`, `3V3`).

To be clear about what this buys you: **it doesn't strengthen the randomness**
of the generated seed—XORing another source doesn't add entropy bits or make an
already unpredictable output "more random." It only adds another independent
source for defense in depth, so in 3-Source XOR mode your physical dice rolls,
the RP2350 onboard TRNG, and the Microchip RNG90 would all have to fail or be
compromised together.

Unlike the standard 2-board build, this isn't an off-the-shelf part. You'll
need to have the board fabricated (and solder the pass-through stacking headers,
plus the 5 SMD components if you skip fab assembly) or wire up an RNG90
yourself on a breadboard or protoboard.

KiCad sources, BOMs, and fab-ready files live in
[`hardware/xorbit-rng90/`](hardware/xorbit-rng90/), and board-generation checks
are covered in
[`hardware/xorbit-rng90/tools/board-gen/README.md`](hardware/xorbit-rng90/tools/board-gen/README.md).

## Build

Builds run inside a pinned Docker container for bit-for-bit reproducible output
in `firmware/dist/`:

```sh
cd firmware
./docker/build.sh            # Run host unit tests and build RP2350 firmware
./docker/build.sh --verify   # Build twice from scratch and confirm identical SHA-256 hashes
```

## Signing and verification

Official `.uf2` binaries and `SHA256SUMS.txt` manifests come with detached GPG
signatures prefixed with the maintainer's 16-character OpenPGP key ID
(`CFDDDD71FE60D6AB-*.asc`), signed by
[`CFDDDD71FE60D6AB-KEYS.asc`](CFDDDD71FE60D6AB-KEYS.asc):

```text
C87E 0824 01B3 B897 7AA2  02FF CFDD DD71 FE60 D6AB
```

The easiest way to verify a download (or your own `dist/` folder) is with
`verify.sh`, which checks GPG signatures and SHA-256 hashes in a throwaway
keyring without touching `~/.gnupg`:

```sh
cd firmware
./scripts/verify.sh                                      # Full dist/ or release folder
./scripts/verify.sh /path/to/xorbit_release_lcd114.uf2   # Single .uf2 + CFDDDD71FE60D6AB-*.uf2.asc
./scripts/verify.sh --ignore-missing /path/to/downloads  # Partial download folder
```

Prefer plain `gpg` and `sha256sum`? Run:

```sh
gpg --import CFDDDD71FE60D6AB-KEYS.asc
gpg --verify CFDDDD71FE60D6AB-SHA256SUMS.txt.asc SHA256SUMS.txt
gpg --verify CFDDDD71FE60D6AB-xorbit_release_lcd114.uf2.asc xorbit_release_lcd114.uf2
sha256sum --ignore-missing -c SHA256SUMS.txt
```

Just make sure `gpg --verify` shows primary fingerprint
`C87E 0824 01B3 B897 7AA2  02FF CFDD DD71 FE60 D6AB`. Better yet, run
`./docker/build.sh` on the tagged commit and confirm your local hashes match!

**Maintainer release signing** runs on the host (so hardware keys work via
`gpg-agent`) and self-verifies against
[`CFDDDD71FE60D6AB-KEYS.asc`](CFDDDD71FE60D6AB-KEYS.asc):

```sh
cd firmware
./docker/build.sh --verify --sign   # Build, verify reproducibility, and sign
./scripts/sign.sh                   # Or sign an existing firmware/dist/ build
```

## What's where

- [`CFDDDD71FE60D6AB-KEYS.asc`](CFDDDD71FE60D6AB-KEYS.asc) — Maintainer GPG
  public key for verifying releases and encrypting security reports.
- [`firmware/`](firmware/) — RP2350 C firmware, host unit tests, reproducible
  Docker build, and signing/verification scripts (see
  [`firmware/README.md`](firmware/README.md)).
- [`hardware/xorbit-rng90/`](hardware/xorbit-rng90/) — KiCad schematics/PCB,
  design-verification scripts, and fabrication files (see
  [`hardware/xorbit-rng90/README.md`](hardware/xorbit-rng90/README.md)).
- [`CONTRIBUTING.md`](CONTRIBUTING.md) — Development workflow, testing, and
  contribution guidelines.

## Security & license

Found a bug or security issue? Check [`SECURITY.md`](SECURITY.md) for how to
reach out safely (and please never send real seed phrases or private keys).

Both the firmware and hardware design files in this repository are released
under the BSD 3-Clause License—see [`LICENSE`](LICENSE) for details.
