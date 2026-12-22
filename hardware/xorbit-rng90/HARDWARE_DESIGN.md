# xorbit-pi Rev A Optional RNG90 Add-on Board

**Status:** Optional add-on board; schematic captured 2026-11-24 — see `SCHEMATIC.md` and the KiCad project in `kicad/` (ERC-clean with 0 errors and 0 warnings, netlist-verified). PCB laid out, routed, and **frozen 2026-11-24**: DRC clean (0 errors, 0 warnings, 0 unconnected), matches the schematic (parity check), every pad's net verified against the design intent. The KiCad files in `kicad/` are the source of truth. Fabrication outputs are in `fab/`. See "PCB layout (Rev A)" below.

## Purpose

The standard xorbit-pi build requires only two off-the-shelf boards—a **Raspberry Pi Pico 2** and a **Waveshare Pico-LCD-1.14** display/input module—plugged directly together.

This document specifies the **optional** custom Pico add-on board for builders who want to add a dedicated **Microchip RNG90** hardware random-number generator as a third independent entropy source. When installed, it sits between the Pico 2 and the Waveshare Pico-LCD-1.14 as a pass-through stacking board, while the unit remains powered through the Pico 2's USB port.

```text
Standard 2-board stack:                Optional 3-board stack (+ RNG90):
Front:  Waveshare Pico-LCD-1.14        Front:  Waveshare Pico-LCD-1.14
        Raspberry Pi Pico 2 (USB)              Custom RNG90 pass-through board (optional)
                                               Raspberry Pi Pico 2 (USB)
```

## Rev A design assumptions

- Preserve the three-board stack using **two `1×20` (2.54 mm pitch) pass-through stacking headers** (`J1`, `J2`) spaced 17.78 mm (0.7") apart. Because through-hole stacking header pins are continuous from bottom (Pico 2) to top (Pico-LCD-1.14):
  - Power the complete stack via the **Raspberry Pi Pico 2's onboard USB port**. The Pico 2's onboard `VBUS -> VSYS` Schottky diode feeds `VSYS` (Pin 39), which passes straight through `J2` pin 19 to power the Pico-LCD-1.14 display's onboard 3.3 V LDO (`RT9193-33`).
  - Tap **Pin 36 (`3V3`)** from the Pico 2's onboard buck-boost SMPS (`RT6150`) to power the RNG90 and its I2C pull-up resistors (Pin 36 is isolated on the Pico-LCD-1.14 because `R14` is unpopulated).
  - Tie the Pico 2's digital ground pins (`J1` pins 3, 8, 13, 18 and `J2` pins 3, 8, 18) into the add-on board's top and bottom ground planes.
- Keep the add-on board minimal: carry only the RNG90 (`U1`), its two I2C pull-up resistors (`R1`, `R2`), its two local decoupling capacitors (`C1`, `C2`), and the two pass-through headers (`J1`, `J2`).
- Target a two-layer, hand-assemblable PCB matching the Pico 2's 51 × 21 mm footprint.

## RNG90 interface

Target **RNG90-SSVDA-T**, the 8-lead SOIC package (1.27 mm pitch), for Rev A hand assembly. The UDFN option is smaller but less convenient to hand-solder.

| SOIC pin | Signal | Rev A connection |
|---:|---|---|
| 1–3, 7 | NC | Leave unconnected |
| 4 | GND | Ground (`GND`) |
| 5 | SDA | Pico 2 I2C0 SDA, GP4 (Pin 6 / `J1` pin 6), 3.3 kΩ pull-up `R1` to `+3V3` |
| 6 | SCL | Pico 2 I2C0 SCL, GP5 (Pin 7 / `J1` pin 7), 3.3 kΩ pull-up `R2` to `+3V3` |
| 8 | VCC | Pico 2 3V3 (Pin 36 / `J2` pin 16), decoupled by `C1` (100 nF) + `C2` (1 µF) |

Datasheet (`DS40002499A`) and integration requirements for the board and firmware:

- Fixed 7-bit I2C address `0x40` (`0x80` write / `0x81` read); bus rate up to 400 kHz.
- VCC operating range is 1.65–5.5 V. Powering it from the Pico's 3.3 V rail keeps its I2C levels compatible with the RP2350.
- Neither the Pico 2 nor the Pico-LCD-1.14 populates pull-ups on GP4/GP5. Populate **3.3 kΩ** (2.2–4.7 kΩ range) pull-up resistors (`R1`, `R2`) to `3V3` on both SDA and SCL on the custom board.
- Place local VCC decoupling (**100 nF + 1 µF X7R ceramic capacitors**, `C1` and `C2`) directly adjacent to Pin 8 (`VCC`).
- Ensure the `3V3` supply ramp rate stays within the datasheet limit ($V_{\text{RISE}} \le 0.1\text{ V}/\mu\text{s}$) and wait at least $t_{\text{PU}} \ge 2.0\text{ ms}$ (datasheet minimum is 1.0–1.8 ms depending on clock divider) after power-up or wake before issuing commands.
- **Wake and command protocol**:
  - Wake from sleep by sending an I2C Start condition, the write address (`0x40`, which RNG90 NACKs while asleep), and a Stop condition, waiting $\ge 2.0\text{ ms}$ ($t_{\text{PU}}$), and reading the 4-byte wake status response (`0x04, 0x11, 0x33, 0x43`).
  - The `Random` command (`OpCode 0x16, Param1 0x00, Param2 0x0000`) requires a mandatory **20-byte input data field** (send twenty `0x00` bytes; omitting this field causes Parse Error `0x03`).
  - The first `Random` command after power-up or wake automatically runs the internal SHA-256 and DRBG self-tests (`57 ms` typ, `72 ms` max; subsequent runs take `20.2 ms` typ, `25.3 ms` max) alongside continuous SP 800-90B health tests.
- Typical current is 60 µA while waiting for I/O, up to 0.75 mA during command execution, and 130 nA typical in sleep.

Verified against `Pico-LCD-1.14-SchDoc.pdf` (V2, with joystick + 2 buttons A/B): the display module uses GP2–3 (joystick Up/Center), GP8–13 (ST7789 SPI1 + RST/BL), GP15/GP17 (Buttons A/B), and GP16/GP18/GP20 (joystick Left/Down/Right), with GP14 optional/NC on `R15`, leaving GP4/GP5 (as well as GP19/GP21) completely unused.

## Mechanical and assembly requirements

- Use **two `1×20` (2.54 mm pitch) pass-through/stacking headers** (`J1`, `J2`) spaced 17.78 mm (0.7") apart, mating with the Pico 2's male headers below and the Pico-LCD-1.14's pre-soldered female socket headers above.
- A Pico 2 with pins soldered underside-down plugs into the stack with its component side (RP2350, USB port, `BOOTSEL`) facing outward on the back of the stack. The header grid in the layout matches this standard orientation, which is the only orientation the display supports. The Pico's USB port and `BOOTSEL` button remain directly accessible on the back of the stack.
- Board outline is the Pico 2's 51 × 21 mm, fitting inside the display's `52.0 × 25.0 mm` footprint.
- Place the 100 nF (`C1`) and 1 µF (`C2`) decoupling capacitors immediately adjacent to `U1` Pin 8 (`VCC`) over a continuous ground return.

## Still to resolve before fabrication

- Electrical BOM is pinned by the schematic (see `SCHEMATIC.md`): `U1` = `RNG90-SSVDA-T` (SOIC-8); `R1`/`R2` = `3.3 kΩ` 0603 resistors; `C1` = `100 nF` 0603 X7R ceramic capacitor; `C2` = `1 µF` 0603 X7R ceramic capacitor; `J1`/`J2` = two `1×20` 2.54 mm pass-through stacking headers.
- Meter-verify the received Pico-LCD-1.14 unit before assembly: pin 36 (`3V3`) isolated from the display's 3.3 V rail (`R14` unpopulated), pin 40 (`VBUS`) open, and the `RT9193-33` LDO fed from pin 39 (`VSYS`).
- Bench-verify on the prototype: the `3V3` ramp at USB power-on and RNG90 wake timing ($V_{\text{RISE}}$, $t_{\text{PU}}$) per `DS40002499A`.
- Decide after prototype usability testing whether die entry needs dedicated buttons on a future revision (GP6/GP7 pass straight through and remain free).

## PCB layout (Rev A)

Two layers, 51 × 21 mm, generated and verified by `tools/board-gen/` (see its README). The KiCad source of truth is `kicad/xorbit-pi.kicad_pcb`; preview renders are generated locally and are not tracked.

- **Stack orientation:** the top (`F`) side faces the display; the bottom (`B`) side faces the Pico 2's underside. The Pico pin grid is mirrored to match. Use a Pico 2 H, or solder the headers on the underside (the side with the printed pin names). The Pico 2's USB port and `BOOTSEL` button face outward on the back of the stack.
- **Component placement:** all surface-mount parts (`U1`, `R1`, `R2`, `C1`, `C2`) sit on the top (`F`) side directly between `J1` pins 6/7 (`SDA`/`SCL`) and `J2` pin 16 (`+3V3`).
  - `+3V3` runs vertically from `J2` pin 16 (Pico Pin 36) at `x = 11.53 mm` to feed pull-ups `R2` and `R1`, with a branch passing sequentially through `C2` (1 µF) and `C1` (100 nF) directly into `U1` pin 8 (`VCC`).
  - `SDA` and `SCL` route directly on `F.Cu` at 0.25 mm width with 45° corners between `J1` pins 6/7 (`GP4`/`GP5`), pull-ups `R1`/`R2`, and `U1` pins 5/6.
- **Ground:** a solid `GND` pour on both layers (`F.Cu` and `B.Cu`), stitched with 7 ground vias. Because all signal and `+3V3` traces live on `F.Cu` without crossing, the bottom layer (`B.Cu`) is a completely unbroken ground reference plane across the entire 51 × 21 mm board.
- **Silkscreen:** clear part references for all five surface-mount components (`U1`, `R1`, `R2`, `C1`, `C2`), board title, interface summary (`I2C0: GP4/GP5  3V3`), and revision on both sides.
- **Stacking header:** two `1×20` 2.54 mm Pico-style stacking headers (`J1`, `J2`). The female socket goes on the bottom to receive the Pico 2's pins, and the long tails pass up through the board into the display's sockets. All top-side SMD parts are under 1.8 mm tall, clearing a standard 8.5 mm display socket with room to spare.

## References

- [RNG90 datasheet](https://ww1.microchip.com/downloads/aemDocuments/documents/SCBU/ProductDocuments/DataSheets/RNG90-CryptoAuthentication-Data-Sheet-DS40002499A.pdf)
- [Rev A schematic capture](SCHEMATIC.md) and [KiCad project](kicad/) (ERC-clean, netlist-verified)
- [RNG90-SSVDA-T at Mouser](https://www.mouser.com/ProductDetail/Microchip-Technology/RNG90-SSVDA-T)
- [RNG90-SSVDA-T at DigiKey](https://www.digikey.ca/en/products/detail/microchip-technology/RNG90-SSVDA-T/18880597)
- [Raspberry Pi Pico 2 datasheet](https://pip-assets.raspberrypi.com/categories/1005-raspberry-pi-pico-2/documents/RP-008299-DS-3-pico-2-datasheet.pdf)
- [Waveshare Pico-LCD-1.14 product page](https://www.waveshare.com/pico-lcd-1.14.htm), [documentation](https://www.waveshare.com/wiki/Pico-LCD-1.14), and [schematic (V2 with joystick)](https://files.waveshare.com/wiki/Pico-LCD-1.14/Pico-LCD-1.14-SchDoc.pdf)
