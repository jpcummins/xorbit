# Handoff Brief — Xorbit-Pi Rev A Optional RNG90 Add-on Board

**Status:** Rev A PCB simplified and frozen 2026-11-24; reframed as optional add-on 2026-11-30.

## 1. The project in one paragraph

Xorbit-Pi is an offline, open-source BIP39 mnemonic generator. Its standard
build uses just two off-the-shelf boards—a **Raspberry Pi Pico 2** and a
**Waveshare Pico-LCD-1.14** display/input module—powered directly through the
Pico 2's onboard USB port. For builders who want a third independent entropy
source, this repository also provides an **optional** custom pass-through
add-on board that sits between the Pico 2 and display and exposes a Microchip
RNG90 hardware random-number generator (`RNG90-SSVDA-T`) over I2C0
(`GP4`/`GP5`). The add-on board is Pico-footprinted (`51 × 21 mm`, 40-pin
header grid on the Pico's exact hole coordinates), so it mates with the Pico 2
below and the display above without altering the 2-board footprint.

## 2. File map

- `HARDWARE_DESIGN.md` — architecture, RNG90 interface, mechanical requirements,
  and PCB layout summary.
- `SCHEMATIC.md` — record of the schematic capture, verified pinout, BOM, nets,
  and verification record.
- `PROJECT_PLAN.md` — project goals, entropy generation flow, security claims,
  and fail-closed behavior.
- `kicad/` — the KiCad 10 source project: `xorbit-pi.kicad_sch`,
  `xorbit-pi.kicad_pcb`, `xorbit-pi.kicad_sym`, `sym-lib-table`, and
  `xorbit-pi.kicad_pro`. Rendered previews and local KiCad state are generated
  locally and are not included.
- `tools/board-gen/` — deterministic schematic and PCB generators (`gen_sch.py`,
  `gen_pcb.py`) and the automated verification suite (`verify_net.py`,
  `verify_pcb.py`, `bodycheck.py`, `check_all.sh`).
- `fab/` — Gerbers, drill files, drill maps, BOM (`bom.csv`), and assembly
  drawings (`assembly-top.pdf`, `assembly-bottom.pdf`).

## 3. Design invariants

1. **Board outline and header grid:** `51 × 21 mm`; pin 1 at `X = 1.37 mm`;
   rows at `Y = 1.61 / 19.39 mm`; Ø1.0 mm holes, Ø1.6 mm pads matching the
   Raspberry Pi Pico 2 footprint. `J1` = Pico pins 1–20, `J2` = Pico pins 21–40
   (position `p` = Pico pin `20 + p`).
2. **Components (7 total):**
   - `U1`: `RNG90-SSVDA-T` (SOIC-8: 4=GND, 5=SDA, 6=SCL, 8=VCC, 1–3/7=NC)
   - `R1`, `R2`: `3.3 kΩ` I2C pull-up resistors to `+3V3` on `SDA` and `SCL` (0603 HandSolder)
   - `C1`, `C2`: `100 nF` and `1 µF` local decoupling capacitors on `+3V3` adjacent to `U1` pin 8 (0603 HandSolder)
   - `J1`, `J2`: `1×20` 2.54 mm pass-through stacking headers
3. **Verification chain (`tools/board-gen/check_all.sh`):**
   - Schematic geometry linter: 0 issues, 0 wire crossings
   - `kicad-cli sch erc`: 0 errors, 0 warnings
   - `verify_net.py`: PASS (4 named nets, 34 intentional no-connects)
   - `kicad-cli pcb drc --schematic-parity`: 0 errors, 0 warnings, 0 unconnected, 0 parity issues
   - `verify_pcb.py`: PASS (every pad on the PCB matches the netlist intent tables)
   - `bodycheck.py`: 0 physical body overlaps
