# xorbit

xorbit is an offline 24-word BIP-39 seed generator built on a
Raspberry Pi Pico 2 and a Waveshare LCD module.

![xorbit 2-board build: back showing the Raspberry Pi Pico 2 (left) and front showing the Waveshare Pico-LCD-1.3 running the 2-Source dice entry screen (right)](assets/xorbit.jpg)

xorbit mixes your physical dice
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

Out of the box, a stock Pico 2 is unlocked: anyone who gets their hands on it
for a minute can reflash it over USB or hook up a debug probe to read memory
while it's running. Just flashing xorbit doesn't lock that down—if you want to
permanently turn on Secure Boot and disable debugging, follow
[`firmware/docs/PROVISIONING.md`](firmware/docs/PROVISIONING.md).

## Optional RNG90 Add-on board

![xorbit RNG90 Add-on Rev A board by itself (left) and sandwiched between the Raspberry Pi Pico 2 and Waveshare Pico-LCD-1.3 in the 3-board stack (right)](assets/xorbit-rng90.jpg)

For builders who want a third independent entropy source, the optional
`xorbit-pi` Rev A pass-through board sandwiches between the Pico 2 and the
display to add a dedicated Microchip **RNG90** hardware random-number generator
over I2C (`GP4`/`GP5`, `3V3`).

To be clear about what this buys you: **it doesn't strengthen the randomness**
of the generated seed—XORing another source doesn't add entropy bits or make an
already unpredictable output "more random." It only protects against bad
entropy sources, so your physical dice rolls, the RP2350 TRNG, and the RNG90
would all have to fail together.

That only covers the entropy sources, though. The **firmware and the RP2350
chip are still a single point of failure**—bad firmware or a compromised chip
can defeat all three sources at once. And in the XOR modes, there's no way to
independently check that your dice were actually used; only Dice-Only seeds can
be recomputed elsewhere.

Unlike the standard 2-board build, this isn't an off-the-shelf part. You'll
need to have the board fabricated (and solder the pass-through stacking headers,
plus the 5 SMD components if you skip fab assembly) or wire up an RNG90
yourself on a breadboard or protoboard.

KiCad sources, BOMs, and fab-ready files live in
[`hardware/xorbit-rng90/`](hardware/xorbit-rng90/), and board-generation checks
are covered in
[`hardware/xorbit-rng90/tools/board-gen/README.md`](hardware/xorbit-rng90/tools/board-gen/README.md).

## Build

Builds run inside a locked-down Docker container with pinned compiler packages,
Pico SDK, and `picotool` versions so anyone can rebuild the same binaries:

```sh
cd firmware
./docker/build.sh                                           # Run tests and build the firmware
./docker/build.sh --verify                                  # Build twice locally to make sure hashes match
./docker/build.sh --compare /path/to/release/SHA256SUMS.txt # Check that your build matches a published release
```

`--verify` just checks that your own machine gets the same result twice. To
confirm a published release matches the source code, check out that release's
tag and pass its verified `SHA256SUMS.txt` to `--compare`.

## Testing your hardware

You can check your Pico 2 (and optional RNG90 add-on) for broken, biased, or
miswired hardware using the bench firmware and standard test suites (`ent`,
NIST SP 800-90B/800-22, and PractRand). See
[`firmware/docs/BENCH_TESTING.md`](firmware/docs/BENCH_TESTING.md) for a
step-by-step guide—and a quick note on what randomness tests can and can't prove.

## Signing and verification

Official `.uf2` binaries and `SHA256SUMS.txt` manifests come with detached GPG
signatures prefixed with my ([github.com/jpcummins](https://github.com/jpcummins)) GPG key
(`CFDDDD71FE60D6AB-*.asc`), signed by
[`CFDDDD71FE60D6AB-KEYS.asc`](CFDDDD71FE60D6AB-KEYS.asc):

```text
C87E 0824 01B3 B897 7AA2  02FF CFDD DD71 FE60 D6AB
```

> **Double-check the fingerprint somewhere else:** The key file, the fingerprint
> above, and `verify.sh` all live in this same GitHub repo—so if my GitHub
> account were ever hijacked, someone could swap all three along with the
> downloads. Check the fingerprint on an independent site first (it's also
> listed at [jpc.fyi](https://jpc.fyi)), or pass it directly with
> `./scripts/verify.sh --key <FINGERPRINT>`.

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

## Security & license

Found a bug or security issue? Check [`SECURITY.md`](SECURITY.md) for how to
reach out safely (and please never send real seed phrases or private keys).

Both the firmware and hardware design files in this repository are released
under the BSD 3-Clause License—see [`LICENSE`](LICENSE) for details.
