# Board generators (Rev A)

**Frozen 2026-11-24.** The KiCad files in `kicad/` are the source of truth.
These scripts deterministically build and verify the simplified RNG90
pass-through schematic and PCB. `check_all.sh` writes to this folder's `out/`
and never overwrites `kicad/` directly. `verify_pcb.py` also works directly
against the board in `kicad/`:

```bash
python3 verify_pcb.py ../../kicad/xorbit-pi.kicad_pcb
```

| File | Role |
|---|---|
| `gen_sch.py` | Schematic generator (writes `out/xorbit-pi.kicad_sch`, `.kicad_sym`, `sym-lib-table`, `.kicad_pro`) |
| `verify_net.py` | Design intent: every net's exact pin membership and the intentional no-connects. Checks the exported netlist. |
| `gen_pcb.py` | Board generator (pcbnew API). Footprints, values, nets, and schematic links come from the netlist; places the 7 components, routes `+3V3`, `SDA`, and `SCL` on `F.Cu`, pours `GND` on both layers with stitching vias, and sets silkscreen. |
| `verify_pcb.py` | Board pad-net cross-check against the same intent tables as `verify_net.py` |
| `bodycheck.py` | Confirms no two component bodies (Fab outlines) overlap |
| `check_all.sh` | Runs the full verification chain and stops on the first failure |
| `render.py`, `padmap.py` | Review helpers (PNG renders, pad coordinate dump) |

## Running

Requires KiCad 10 (`kicad-cli` and the `pcbnew` Python module). Default library
paths assume standard Linux KiCad locations (`/usr/share/kicad/...` and
`/usr/lib/kicad/python`), and can be overridden via environment variables if
needed: `KICAD_SYMBOL_DIR`, `KICAD_FOOTPRINT_DIR`, `KICAD_PYTHON_DIR`, and
`KICAD_TEMPLATE_PRO`.

```bash
cd tools/board-gen
./check_all.sh            # schematic -> ERC -> netlist check -> board -> DRC + parity -> pad-net check -> body check
```

The script writes to `out/`; copy `xorbit-pi.kicad_sch`, `xorbit-pi.kicad_sym`,
`sym-lib-table`, `xorbit-pi.kicad_pro`, and `xorbit-pi.kicad_pcb` from `out/`
into `kicad/` once the chain passes.

## What "passing" means

- ERC: 0 errors, 0 warnings.
- `verify_net.py`: PASS (4 named nets, 34 intentional no-connects).
- DRC (zones refilled, schematic parity on): 0 errors, 0 warnings, 0 unconnected,
  0 parity issues.
- `verify_pcb.py`: PASS.
- `bodycheck.py`: 0 body overlaps.
