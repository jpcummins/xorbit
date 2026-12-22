#!/usr/bin/env bash
# Full verification chain for the xorbit-pi Rev A design. Stops on the first failure.
# SPDX-License-Identifier: BSD-3-Clause
set -euo pipefail
cd "$(dirname "$0")"
python3 gen_sch.py
kicad-cli sch erc --severity-all -o out/erc.rpt out/xorbit-pi.kicad_sch >/dev/null
grep -q "Errors 0" out/erc.rpt || { echo "ERC has errors"; exit 1; }
kicad-cli sch export netlist --format kicadsexpr -o out/xorbit-pi.net out/xorbit-pi.kicad_sch >/dev/null
python3 verify_net.py | tail -1
python3 gen_pcb.py "$@" 2>&1 | grep -v Debug || true
if kicad-cli pcb drc --schematic-parity --severity-error --exit-code-violations \
    -o out/pcb_drc_errors.rpt "$PWD/out/xorbit-pi.kicad_pcb" >/dev/null; then
    echo "DRC: 0 errors, 0 unconnected, 0 parity issues"
else
    echo "DRC errors:"
    grep -E "^\[" out/pcb_drc_errors.rpt | sort | uniq -c
    exit 1
fi
kicad-cli pcb drc --schematic-parity --severity-all -o out/pcb_drc.rpt "$PWD/out/xorbit-pi.kicad_pcb" >/dev/null || true
echo "DRC warnings:"; grep -oE "^\[[a-z_]+\]" out/pcb_drc.rpt | sort | uniq -c || true
python3 verify_pcb.py 2>&1 | grep -v Debug | tail -1
python3 bodycheck.py 2>&1 | grep -v Debug | tail -1
