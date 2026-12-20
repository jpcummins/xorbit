#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
"""Board pad-net cross-check: the routed .kicad_pcb against the design intent.

Independent of the generator: reads the board file through the pcbnew API
and checks every pad's net against verify_net.py's EXPECT / GROUPS / NC
tables (the same intent the schematic netlist is held to). Closes the loop
schematic netlist <-> board pads.

    python3 verify_pcb.py [board.kicad_pcb]
"""
import os
import sys

sys.path.append(os.environ.get("KICAD_PYTHON_DIR", "/usr/lib/kicad/python"))
import pcbnew  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
pcb_path = sys.argv[1] if len(sys.argv) > 1 else os.path.join(HERE, "out", "xorbit-pi.kicad_pcb")

# Pull the intent tables out of verify_net.py without running its netlist parse.
src = open(os.path.join(HERE, "verify_net.py")).read()
ns = {}
start = src.index("EXPECT = {")
end = src.index("fails = 0")
exec(src[start:end], ns)
nc_start = src.index("EXPECT_NC = set()")
nc_end = src.index("got_nc = set()")
exec(src[nc_start:nc_end], ns)
EXPECT, GROUPS, EXPECT_NC = ns["EXPECT"], ns["GROUPS"], ns["EXPECT_NC"]

board = pcbnew.LoadBoard(pcb_path)
pads = {}          # (ref, pad) -> netname ("" if none); numbered pads only
for fp in board.GetFootprints():
    for pad in fp.Pads():
        num = pad.GetNumber()
        if not num:
            continue
        key = (fp.GetReference(), num)
        name = pad.GetNetname()
        if name.startswith("/"):
            name = name[1:]
        if name.startswith("unconnected-"):
            name = ""
        prev = pads.get(key)
        if prev is not None and prev != name:
            pads[key] = f"CONFLICT({prev}|{name})"
        else:
            pads[key] = name

by_net = {}
for key, name in pads.items():
    if name:
        by_net.setdefault(name, set()).add(key)

fails = 0


def fail(msg):
    global fails
    fails += 1
    print("FAIL:", msg)


for key, name in pads.items():
    if name.startswith("CONFLICT"):
        fail(f"{key} has pads with different nets: {name}")

intent = dict(EXPECT)
for gname, members in GROUPS:
    intent[gname] = members

for net, want in sorted(intent.items()):
    got = by_net.get(net, set())
    missing, extra = want - got, got - want
    if missing or extra:
        fail(f"net {net}: missing={sorted(missing)} extra={sorted(extra)}")
    else:
        print(f"OK  : {net} ({len(got)} pads)")

for net in sorted(set(by_net) - set(intent)):
    fail(f"unexpected net on the board: {net} -> {sorted(by_net[net])}")

bad_nc = sorted(k for k in EXPECT_NC if pads.get(k, "") != "")
missing_pads = sorted(k for k in EXPECT_NC if k not in pads)
if bad_nc:
    fail(f"intentionally-unconnected pins carry a net: {[(k, pads[k]) for k in bad_nc]}")
if missing_pads:
    fail(f"intentionally-unconnected pins missing from the board: {missing_pads}")
if not bad_nc and not missing_pads:
    print(f"OK  : {len(EXPECT_NC)} intentionally-unconnected pins are net-free")

designed = set(EXPECT_NC)
for members in intent.values():
    designed |= members
stray = sorted(k for k, n in pads.items() if k not in designed)
if stray:
    fail(f"pads not covered by the intent tables: {stray}")
else:
    print(f"OK  : every numbered pad ({len(pads)}) is accounted for")

print("VERDICT:", "PASS" if fails == 0 else f"FAIL ({fails})")
sys.exit(1 if fails else 0)
