# Xorbit-Pi Rev A Schematic

**Status:** Captured 2026-11-24 in `kicad/xorbit-pi.kicad_sch` (KiCad 10 format, A4 sheet).
ERC-clean (**0 errors, 0 warnings**) and **netlist-verified** against the design
intent (all 4 named nets and all 34 intentionally-unconnected pins match
exactly).

The schematic source is `kicad/xorbit-pi.kicad_sch`; render a preview locally with KiCad if needed.

Implements the simplified RNG90 pass-through architecture in `HARDWARE_DESIGN.md`.

## Layout

The schematic is arranged cleanly on an A4 sheet, left to right:

```text
[C2 1uF] [C1 100nF] ──► U1 RNG90-SSVDA-T ──► [R1/R2 3.3k I2C pull-ups] ──► J1 / J2 Pico 2 Pass-Through Headers
```

- The RNG90 power and decoupling block on the left connects `U1` pin 8 (`VCC`)
  and pin 4 (`GND`) directly to local decoupling capacitors `C1` (100 nF) and
  `C2` (1 µF) between `+3V3` and `GND`.
- The I2C0 lines (`SDA` from `U1` pin 5, `SCL` from `U1` pin 6) route without
  crossings to 3.3 kΩ pull-up resistors `R1` and `R2` tied to `+3V3`.
- The two `1×20` pass-through stacking headers (`J1` for Pico 2 pins 1–20 and
  `J2` for Pico 2 pins 21–40) sit on the right half of the sheet, tapping
  `+3V3` (`J2` pin 16 / Pico Pin 36), `SDA` (`J1` pin 6 / Pico Pin 6, GP4),
  `SCL` (`J1` pin 7 / Pico Pin 7, GP5), and `GND` (`J1` pins 3, 8, 13, 18 and
  `J2` pins 3, 8, 18).

## Blocks & BOM

| Block | Parts | Function |
|---|---|---|
| RNG90 TRNG | `U1` (`RNG90-SSVDA-T`, SOIC-8) | NIST SP 800-90A/B/C hardware random-number generator at fixed I2C address `0x40` |
| I2C pull-ups | `R1`, `R2` (`3.3k`, 0603) | Pull-ups to `+3V3` on `SDA` (`GP4`) and `SCL` (`GP5`) |
| VCC decoupling | `C1` (`100nF`, 0603), `C2` (`1uF`, 0603) | Local bypass capacitors placed adjacent to `U1` pin 8 (`VCC`) |
| Pass-through headers | `J1`, `J2` (`1×20` 2.54 mm) | Pico 2 pins 1–20 / 21–40; connects the Pico 2 (below), add-on board, and Pico-LCD-1.14 display (above) |

## Verified pinout used for capture

| Part | Verified pinout | Source |
|---|---|---|
| `RNG90-SSVDA-T` SOIC-8 | 4=GND, 5=SDA, 6=SCL, 8=VCC, 1–3/7=NC | Microchip DS40002499A Table 1 & Figure 1 |

## Nets

| Net | Connects |
|---|---|
| `+3V3` | `J2.16` (Pico Pin 36) → `U1.8` (VCC), `R1.1`, `R2.1`, `C1.1`, `C2.1` |
| `SDA` | `J1.6` (Pico Pin 6 / GP4) ↔ `U1.5`, pull-up `R1.2` |
| `SCL` | `J1.7` (Pico Pin 7 / GP5) ↔ `U1.6`, pull-up `R2.2` |
| `GND` | 10 nodes: `U1.4`, `C1.2`, `C2.2`, `J1.3/8/13/18`, `J2.3/8/18` |

All other 30 header pins (`J1` ×14, `J2` ×16) plus the 4 unused `RNG90` pins
(`U1` pins 1, 2, 3, 7) carry explicit no-connect flags on this board. All 40
header pins remain electrically continuous between the Pico 2 below and the
Pico-LCD-1.14 display above through the physical stacking headers.

## Verification record

- **Geometry lint** (generator-internal, run before every write): every wire
  segment is checked against component body rectangles, foreign pin points,
  and text anchors — **0 violations** and **0 wire-to-wire crossings** on the
  sheet.
- `kicad-cli sch erc`: **0 Errors, 0 Warnings** (project symbol library table
  `sym-lib-table` maps `xorbit_pi` to `xorbit-pi.kicad_sym`).
- Netlist cross-check (`kicad-cli sch export netlist`, parsed and verified by
  `verify_net.py`): **PASS** — all 4 nets match the design intent node-for-node,
  and the 34 unconnected pins are exactly the intended NC set (`J1` ×14,
  `J2` ×16, `U1` ×4).
- Re-run the full verification chain with:
  `./tools/board-gen/check_all.sh`
