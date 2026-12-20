#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
"""Physical-body check: pairwise overlap of footprint Fab outlines (same side)."""
import os
import sys
sys.path.append(os.environ.get("KICAD_PYTHON_DIR", "/usr/lib/kicad/python"))
import pcbnew
b = pcbnew.LoadBoard(sys.argv[1] if len(sys.argv) > 1 else __import__("os").path.join(__import__("os").path.dirname(__import__("os").path.abspath(__file__)), "out", "xorbit-pi.kicad_pcb"))
boxes = []
for fp in b.GetFootprints():
    side = fp.GetLayer()
    fab = pcbnew.F_Fab if side == pcbnew.F_Cu else pcbnew.B_Fab
    xs, ys = [], []
    for it in fp.GraphicalItems():
        if it.GetLayer() == fab and it.GetClass() != "PCB_TEXT":
            bb = it.GetBoundingBox()
            xs += [bb.GetX(), bb.GetRight()]; ys += [bb.GetY(), bb.GetBottom()]
    if xs:
        boxes.append((fp.GetReference(), side, min(xs), min(ys), max(xs), max(ys)))
bad = 0
for i in range(len(boxes)):
    for j in range(i + 1, len(boxes)):
        a, c = boxes[i], boxes[j]
        if a[1] != c[1]:
            continue
        ox = min(a[4], c[4]) - max(a[2], c[2]); oy = min(a[5], c[5]) - max(a[3], c[3])
        if ox > 0 and oy > 0:
            bad += 1
            print(f"body overlap {a[0]} / {c[0]}: {pcbnew.ToMM(ox):.2f} x {pcbnew.ToMM(oy):.2f} mm")
print("body overlaps:", bad)
