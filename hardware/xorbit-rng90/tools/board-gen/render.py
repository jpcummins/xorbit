#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
"""Render the board to PNGs for visual review.

  python3 render.py [pcb] [outprefix]
Produces <prefix>_front.png (F side as seen from the display side) and
<prefix>_back.png (B side, mirrored = as seen from the Pico side).
"""
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
pcb = sys.argv[1] if len(sys.argv) > 1 else os.path.join(HERE, "out", "xorbit-pi.kicad_pcb")
prefix = sys.argv[2] if len(sys.argv) > 2 else os.path.join(HERE, "out", "render", "board")
os.makedirs(os.path.dirname(prefix), exist_ok=True)

VIEWS = {
    "front": ("F.Cu,F.Mask,F.Silkscreen,F.Courtyard,F.Fab,Edge.Cuts", False),
    "back": ("B.Cu,B.Mask,B.Silkscreen,B.Courtyard,B.Fab,Edge.Cuts", True),
    "copper": ("F.Cu,B.Cu,Edge.Cuts", False),
    "fcu": ("F.Cu,F.Silkscreen,Edge.Cuts", False),
    "bcu": ("B.Cu,B.Silkscreen,Edge.Cuts", True),
}
which = sys.argv[3].split(",") if len(sys.argv) > 3 else ["front", "back"]
for name in which:
    layers, mirror = VIEWS[name]
    svg = f"{prefix}_{name}.svg"
    cmd = ["kicad-cli", "pcb", "export", "svg", "--mode-single", "-l", layers,
           "--page-size-mode", "2", "--exclude-drawing-sheet", "-o", svg, pcb]
    if mirror:
        cmd.insert(4, "--mirror")
    subprocess.run(cmd, check=True, capture_output=True)
    png = f"{prefix}_{name}.png"
    subprocess.run(["rsvg-convert", "-w", "1800", "-b", "#101418", svg, "-o", png], check=True)
    print(png)
