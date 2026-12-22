# xorbit-pi Rev A — fabrication outputs

Exported 2026-11-24 from the frozen `kicad/xorbit-pi.kicad_pcb`.

| File | Use |
|---|---|
| `xorbit-pi-revA-gerbers.zip` | Upload to the board house: copper, mask, silkscreen, outline, plated and non-plated drill files |
| `gerbers/` | The same files unzipped, plus drill maps (PDF) |
| `digikey-bom.csv` / `bom.csv` | DigiKey-ready parts list (MPNs, DigiKey part numbers, quantities, references) using a single stacking header part for both the add-on board and the Raspberry Pi Pico 2 |
| `assembly-top.pdf` / `assembly-bottom.pdf` | Where each part goes, with pin numbers, for hand assembly |
| `pcba-bom-smt-only.csv` | PCBWay assembly BOM for the five SMT parts only; excludes `J1`/`J2` |
| `pcba-centroid-smt-only.csv` | KiCad-exported top-side SMT placement file; coordinates are in mm |
| `pcba-assembly-notes.txt` | Assembly instructions for the SMT-only order |

**Board order:** 2 layers, 1.6 mm, 1 oz copper, 51 × 21 mm, any colour.
The smallest features are 0.2 mm clearance, 0.25 mm traces, and 0.3 mm via
drills, which are standard for any low-cost board house.
No stencil is needed for hand assembly.

**PCBWay SMT assembly package**
- Upload the Gerber ZIP, `pcba-bom-smt-only.csv`, and `pcba-centroid-smt-only.csv`.
- Attach `assembly-top.pdf` and `pcba-assembly-notes.txt` as assembly references.
- The PCBA BOM intentionally excludes `J1` and `J2`; install these headers by hand.

**Header on the BOM:**
- `J1, J2` (Qty 2, Samtec `SSQ-120-03-T-S`, DigiKey `612-SSQ-120-03-T-S-ND`,
  ~$1.28 each; or Qty 1 pack of Adafruit `5582` / DigiKey `1528-5582-ND` at
  $1.50 per 2-pack): `1×20` 2.54 mm pass-through stacking headers (8.51 mm
  female socket, 10.0 mm through-hole posts).
  - The two 10 mm-post headers pass through both the Pico 2 and the `xorbit`
    board, leaving the top ~7 mm of the posts protruding above `xorbit` to plug
    directly into the Waveshare display's female sockets (or if using a
    pre-headered Pico 2 H, the Pico 2 H's male pins plug into `J1`/`J2`'s female
    sockets on the bottom of `xorbit` while `J1`/`J2`'s posts plug into the
    display above).

**Assembly notes**
- All five surface-mount components (`U1`, `R1`, `R2`, `C1`, `C2`) go on the
  **top** (`F`) side and have clear silkscreen reference labels next to their
  footprints.
- `U1` (`RNG90-SSVDA-T`, SOIC-8) pin 1 is marked by the triangle on the top
  silkscreen (bottom-right corner of the `U1` footprint).
- `C1` (100 nF) sits closest to `U1` pin 8 (`VCC`); `C2` (1 µF) sits immediately
  to the left of `C1`.
- `R1` and `R2` are both 3.3 kΩ 0603 pull-up resistors (`R1` on `SDA`, `R2` on
  `SCL`).
