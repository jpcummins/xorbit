# xorbit-pi Project Plan

**Status:** Two-board baseline + optional Rev A RNG90 add-on (Rev A PCB frozen)  
**Last updated:** 2026-12-17

## Goal

Build an offline, open-source, reproducible mnemonic generator based on the Raspberry Pi Pico 2 / RP2350. The device produces a 24-word BIP39 mnemonic from a 256-bit value using readily available off-the-shelf hardware, with an optional custom hardware RNG add-on for builders who want a second independent electronic entropy source.

The hardware architecture supports two stack configurations powered via the Pico 2's USB port:

1. **Standard 2-board build (off-the-shelf, no soldering):** A **Raspberry Pi Pico 2** (e.g., Pico 2 H with pre-soldered headers) plugged directly into a **Waveshare Pico-LCD-1.14** display/input module. Combines physical dice rolls with the RP2350 hardware TRNG.
2. **Optional 3-board build (advanced / custom PCB):** Inserts the open-source **xorbit-pi Rev A RNG90 pass-through board** between the Pico 2 and the Pico-LCD-1.14, adding a dedicated Microchip RNG90 hardware RNG as a third independent entropy source.

## Current design direction

- Use the **Pico 2 / RP2350** as the main controller, powered directly through its onboard USB port.
- Use the **Waveshare Pico-LCD-1.14** for display and input: a 1.14-inch 240×135 IPS display (landscape), five-way joystick, and two right-side buttons (`A`, `B`) on a 52 × 25 mm Pico add-on. Waveshare documents Pico 2 support. The widescreen 240×135 display is compact, so the UX pages through the 24 words (3 words per page across 8 pages) at readable scale-2 bitmap text.
- Dice-entry mapping (2-button + 5-way joystick): joystick Up/Right increment the selected die face (`1`–`6`, with rollover) and Down/Left decrement it (`6`–`1`, with rollover); tap Button A to accept/record the roll; tap Button B to undo the last roll (or return to mode select when 0 rolls are entered); hold Button A (`>= 0.6 s`, enabled at `>= 100` rolls) to finish (routed through a dedicated confirmation screen); and hold Button B (`>= 0.6 s`) to cancel the session (routed through a dedicated confirmation screen). Because miniature 5-way SMD joysticks are prone to accidental diagonal or center clicks during repeated presses, firmware must reject simultaneous multi-switch closures on the joystick, ignore center clicks during dice entry, and require dedicated confirmation screens for finishing or cancelling.
- Provide an **optional** custom **RNG90 pass-through add-on board** that sits between the Pico 2 and display using two `1×20` pass-through stacking headers (`J1`, `J2`). The custom board exposes the RNG90's functionality to the Pico 2 on a two-layer, hand-assemblable 51 × 21 mm PCB, passing all 40 header pins straight through between the Pico 2 and the display. Full hardware details: `HARDWARE_DESIGN.md` and `SCHEMATIC.md`.
- For the optional 3-board build, use **Microchip RNG90**, targeting the hand-assemblable **RNG90-SSVDA-T** SOIC-8 package (`U1`). Its fixed 7-bit I2C address is `0x40`; the verified conflict-free RP2350 connection is I2C0 on GP4/GP5 (`J1` pins 6/7) with 3.3 kΩ pull-ups (`R1`, `R2`), powered from `3V3` (Pin 36, `J2` pin 16) with local 100 nF (`C1`) + 1 µF (`C2`) decoupling.
- Use the **RP2350 hardware Arm TrustZone TRNG peripheral (`0x400F0000`, Datasheet Section 12.12) directly** rather than the Pico SDK's high-level `pico_rand` API (which sets `trng_debug_control = -1u`, disabling the hardware health checks and Von Neumann balancer in favor of raw samples fed into `xoroshiro128**`). Keep `trng_debug_control = 0` so all three hardware health tests (Von Neumann, CRNGT, and Autocorrelation) remain active, collect multiple 192-bit `EHR_DATA[0..5]` blocks, and condition them with SHA-256.
- Ship a **single reproducible firmware binary** with **four explicit, strictly separated generation modes** (zero silent fallback between modes):
  1. **2-Source XOR (Standard 2-board default):** At least **100 physical six-sided-die rolls** XORed with the conditioned **RP2350 hardware TRNG** output.
  2. **3-Source XOR (Optional 3-board upgrade):** At least **100 physical six-sided-die rolls** XORed with the conditioned **RP2350 hardware TRNG** output and a fresh **Microchip RNG90** `Random` command response. Strictly requires the RNG90 add-on board and fails closed if it is missing or unhealthy.
  3. **Dice-Only:** Deterministic `>= 100` physical d6 rolls hashed with SHA-256 (`printf '...' | sha256sum` compatible) for pure natural entropy and independent verification.
  4. **RNG-Only (Non-production / testing only):** Conditioned **RP2350 hardware TRNG** only (no physical dice). Must display an explicit non-production risk warning and require the user to agree that they know what they are doing and accept the risk before proceeding.
- Keep the device offline. Do not add network functionality.

## Candidate generation flow

For each generation session, the user explicitly selects one mode (no automatic or silent fallback):

1. **Dice collection** *(2-Source XOR, 3-Source XOR, and Dice-Only modes)*: Collect and validate at least 100 dice results, each in the range `'1'`–`'6'`. Stream the raw ASCII digits directly into SHA-256 (matching standard Bitcoin dice tools such as `printf '...' | sha256sum`) to produce a 32-byte `dice_digest`.
2. **RP2350 hardware TRNG** *(2-Source XOR, 3-Source XOR, and RNG-Only modes)*: With hardware health checks enabled (`trng_debug_control = 0`), collect at least two 192-bit (24-byte) `EHR_DATA` blocks (firmware targets 4 blocks / 96 bytes), checking `RNG_ISR` on each block and aborting on timeout or `VN_ERR`, `CRNGT_ERR`, or `AUTOCORR_ERR`, then condition with domain-tagged SHA-256:
   ```text
   rp2350_digest = SHA-256("xorbit-pi rp2350-trng v1" || ehr_bytes)
   ```
3. **Microchip RNG90** *(3-Source XOR mode only)*: Wake the RNG90, verify the wake status token (`0x04, 0x11, 0x33, 0x43`), and issue a fresh `Random` command (`OpCode 0x16, Param1 0x00, Param2 0x0000`, plus twenty `0x00` data bytes). Verify the 35-byte response packet length (`0x23`) and CRC-16, ensure no self-test (`0x07`) or SP 800-90B health-test (`0x08`) error occurred, extract the 32-byte `rng90_output`, and put the RNG90 back to sleep (`Word Address 0x01`).
4. **Combine according to the explicitly selected mode:**
   ```text
   2-Source XOR:  entropy_input = dice_digest XOR rp2350_digest
   3-Source XOR:  entropy_input = dice_digest XOR rp2350_digest XOR rng90_output
   Dice-Only:     entropy_input = dice_digest
   RNG-Only:      entropy_input = rp2350_digest   (gated by explicit non-production warning)
   ```
5. Use the resulting 32-byte value as the 256-bit BIP39 entropy input and display the corresponding 24-word mnemonic.
6. Do not emit a mnemonic if any required source, input, or health check fails. Do not log or persist intermediate random values or the mnemonic.

## Security claims and limits

- The output is **256 bits wide**. That does not establish 256 bits of min-entropy.
- **2-Source XOR (Standard 2-board build):** Combines two independent domains—physical dice (`>= 100` rolls) and the RP2350 Arm TrustZone hardware TRNG (`0x400F0000` with hardware Von Neumann, CRNGT, and autocorrelation checks active). Neither source alone needs to be trusted as long as at least one is unpredictable and independent.
- **3-Source XOR (Optional RNG90 build):** Adds a second independent hardware RNG (Microchip RNG90). The RNG90 datasheet specifies a 256-bit output and **128-bit security strength** per Random command. The conservative hardware-RNG claim for the 3-board stack is therefore **128-bit computational security, conditional on a genuine, healthy RNG90, correct integration, and a correct independent-source XOR mix**.
- **Dice-Only:** One hundred perfectly fair, independent d6 rolls have about **258.5 bits of ideal entropy**. Real dice, rolling technique, and recording can reduce this; 100 rolls provide little margin. Do not claim that the dice process guarantees 256 bits of min-entropy without substantiating its assumptions and conditioning.
- **RNG-Only (Non-production):** Relies solely on the RP2350 hardware TRNG with no physical dice defense-in-depth. Intended only for testing, demos, or users who explicitly acknowledge and accept the single-source risk; must never be recommended for production funds.
- The RP2350 hardware TRNG (`0x400F0000`, Arm TrustZone TRNG IP) must be accessed directly with `trng_debug_control = 0` rather than through the Pico SDK `pico_rand` wrapper (which disables its hardware health checks).
- XOR does not add the sources’ strengths together. It is useful as a combiner when inputs are independent and acquired so that a compromised source cannot adapt its value after seeing another source. Never pass dice or TRNG data into the RNG90 `Random` command's 20-byte input parameter (always pass twenty `0x00` bytes).
- A validation or certification associated with the RNG90 component does not certify the complete custom device.

## Fail-closed behavior

Abort generation and display an error if:

- In **3-Source XOR** mode: RNG90 is absent, NACKs after wake, fails CRC-16 validation, or returns a self-test (`0x07`), health-test (`0x08`), or execution error.
- In any mode using the RP2350 TRNG (**2-Source XOR**, **3-Source XOR**, **RNG-Only**): the TRNG times out or asserts `VN_ERR`, `CRNGT_ERR`, or `AUTOCORR_ERR` in `RNG_ISR`.
- In any dice mode (**2-Source XOR**, **3-Source XOR**, **Dice-Only**): dice entry is incomplete (`< 100` rolls), invalid, or cancelled.
- Any required input or Dual HW+SW SHA-256 cross-check fails.

The implementation must **never** silently skip a source or downgrade a selected mode (for example, **3-Source XOR** must never fall back to **2-Source XOR** if the RNG90 is missing or fails).

## Next steps for prototype testing

- **Standard 2-board build:** Assemble a Pico 2 H + Waveshare Pico-LCD-1.14 and test 100-roll entry ergonomics (including joystick multi-switch rejection and Button A/B short-vs-hold timing), RP2350 TRNG health checks, and mnemonic legibility on the 240×135 display.
- **Optional Rev A RNG90 add-on:** Schematic and two-layer PCB are captured and verified in `kicad/` per `HARDWARE_DESIGN.md` and `SCHEMATIC.md` (`U1` = `RNG90-SSVDA-T` on GP4/GP5 with 3.3 kΩ pull-ups `R1`/`R2` and 100 nF + 1 µF decoupling `C1`/`C2`; `J1`/`J2` = 1×20 pass-through stacking headers; ERC 0 errors/0 warnings, DRC 0 errors/0 warnings, netlist and pad-net checks PASS). Fabrication outputs are in `fab/`.
- Before assembling the optional 3-board stack, meter-verify the received Pico-LCD-1.14 module's connections (`R14` unpopulated so Pin 36 `3V3` is isolated from the display LDO, and the display LDO fed from Pin 39 `VSYS`).
- Bench-verify on the 3-board prototype: the `3V3` ramp at USB power-on and RNG90 wake/command timing ($V_{\text{RISE}}$, $t_{\text{PU}}$).

## References

- [Microchip RNG90 product page](https://www.microchip.com/en-us/product/rng90)
- [RNG90 datasheet](https://ww1.microchip.com/downloads/aemDocuments/documents/SCBU/ProductDocuments/DataSheets/RNG90-CryptoAuthentication-Data-Sheet-DS40002499A.pdf)
- [Rev A optional RNG90 add-on hardware design](HARDWARE_DESIGN.md)
- [Rev A schematic capture](SCHEMATIC.md) (ERC-clean, netlist-verified)
- [RP2350 datasheet](https://pip-assets.raspberrypi.com/categories/1214-rp2350/documents/RP-008373-DS-3-rp2350-datasheet.pdf) and [Pico 2 datasheet](https://pip-assets.raspberrypi.com/categories/1005-raspberry-pi-pico-2/documents/RP-008299-DS-3-pico-2-datasheet.pdf)
- [Waveshare Pico-LCD-1.14 product page](https://www.waveshare.com/pico-lcd-1.14.htm), [Pico 2-compatible documentation](https://www.waveshare.com/wiki/Pico-LCD-1.14), and [schematic (V2 with joystick)](https://files.waveshare.com/wiki/Pico-LCD-1.14/Pico-LCD-1.14-SchDoc.pdf)
- [BIP39 specification](https://github.com/bitcoin/bips/blob/master/bip-0039.mediawiki)
