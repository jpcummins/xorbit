#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
"""Dump pad positions (board-local mm) and nets for planning."""
import sys
sys.path.insert(0, __import__("os").path.dirname(__import__("os").path.abspath(__file__)))
import gen_pcb as g
import pcbnew
b = pcbnew.LoadBoard(sys.argv[1] if len(sys.argv) > 1 else g.PCB)
refs = sys.argv[2].split(",") if len(sys.argv) > 2 else None
for fp in sorted(b.GetFootprints(), key=lambda f: f.GetReference()):
    if refs and fp.GetReference() not in refs:
        continue
    row = []
    for p in fp.Pads():
        x, y = g.local(p.GetPosition())
        sz = p.GetBoundingBox()
        w, h = pcbnew.ToMM(sz.GetWidth()), pcbnew.ToMM(sz.GetHeight())
        row.append(f'{p.GetNumber() or "-"}:{p.GetNetname() or "."}@({x:.2f},{y:.2f}){w:.2f}x{h:.2f}')
    bb = fp.GetCourtyard(pcbnew.F_CrtYd if fp.GetLayer() == pcbnew.F_Cu else pcbnew.B_CrtYd).BBox()
    x0, y0 = g.local(pcbnew.VECTOR2I(bb.GetX(), bb.GetY()))
    x1, y1 = g.local(pcbnew.VECTOR2I(bb.GetRight(), bb.GetBottom()))
    print(f"{fp.GetReference():4s} crt[{x0:.2f},{y0:.2f}..{x1:.2f},{y1:.2f}] " + " ".join(row))
