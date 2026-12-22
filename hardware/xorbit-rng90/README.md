# xorbit-pi Rev A — Optional RNG90 Add-on Board

An optional, open-source `51 × 21 mm` pass-through PCB that sandwiches between a
Raspberry Pi Pico 2 and a Waveshare Pico-LCD display to add a dedicated
Microchip **RNG90** (`RNG90-SSVDA-T`) hardware random-number generator over
I2C0 (`GP4`/`GP5`, address `0x40`).

The standard 2-board xorbit setup (Pico 2 + Waveshare Pico-LCD) requires no
custom PCB and no soldering. Build this board only if you want a third
independent entropy source for 3-Source XOR mode.

## Quick Overview

- **Status:** Rev A schematic and 2-layer PCB frozen (ERC 0 errors/0 warnings,
  DRC 0 errors/0 warnings, netlist and pad-net verified).
- **Components (7 total):** `U1` (`RNG90-SSVDA-T` SOIC-8), `R1`/`R2` (3.3 kΩ
  0603 I2C pull-ups), `C1`/`C2` (100 nF + 1 µF 0603 decoupling), and `J1`/`J2`
  (1×20 2.54 mm pass-through stacking headers).
- **License:** BSD 3-Clause (see root [`LICENSE`](../../LICENSE)).

## Directory Guide

- [`HARDWARE_DESIGN.md`](HARDWARE_DESIGN.md) — Electrical architecture, RNG90
  interface, mechanical stacking details, and Rev A PCB layout notes.
- [`SCHEMATIC.md`](SCHEMATIC.md) — Schematic capture summary, verified pinout,
  net table, and ERC/netlist verification record.
- [`HANDOFF.md`](HANDOFF.md) — Concise engineering brief and design invariants.
- [`PROJECT_PLAN.md`](PROJECT_PLAN.md) — Overall hardware/entropy design goals,
  security claims, and fail-closed requirements.
- [`kicad/`](kicad/) — KiCad 10 source project (`xorbit-pi.kicad_sch`,
  `xorbit-pi.kicad_pcb`, `xorbit-pi.kicad_sym`, `sym-lib-table`,
  `xorbit-pi.kicad_pro`).
- [`fab/`](fab/) — Fab-ready Gerbers (`xorbit-pi-revA-gerbers.zip` and
  `gerbers/`), BOMs, PCBWay SMT centroid/assembly files, and assembly PDFs
  (see [`fab/README.md`](fab/README.md)).
- [`tools/board-gen/`](tools/board-gen/) — Deterministic KiCad schematic/PCB
  generators and automated ERC/DRC/netlist/body-overlap verification scripts
  (see [`tools/board-gen/README.md`](tools/board-gen/README.md)).
