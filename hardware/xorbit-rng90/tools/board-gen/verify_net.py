#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
"""Verify the generated netlist against the xorbit-pi Rev A design intent."""
import os
import re
import sys

text = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "out", "xorbit-pi.net")).read()

# parse nets -> set of (ref, pin)
nets = {}
for m in re.finditer(r'\(net\s*\(code "\d+"\)\s*\(name "([^"]+)"', text):
    start = m.start()
    depth = 0
    i = text.index("(net", start)
    j = i
    in_str = False
    while j < len(text):
        c = text[j]
        if in_str:
            if c == '"':
                in_str = False
        elif c == '"':
            in_str = True
        elif c == "(":
            depth += 1
        elif c == ")":
            depth -= 1
            if depth == 0:
                break
        j += 1
    node = text[i:j + 1]
    nodes = set()
    for nm in re.finditer(r'\(node\s*\(ref "([^"]+)"\)\s*\(pin "([^"]+)"', node):
        nodes.add((nm.group(1), nm.group(2)))
    name = m.group(1)
    if name.startswith("/") and not name.startswith("/unconnected"):
        name = name[1:]
    nets[name] = nodes

EXPECT = {
    "+3V3": {("J2", "16"), ("U1", "8"), ("R1", "1"), ("R2", "1"),
             ("C1", "1"), ("C2", "1")},
    "SDA": {("J1", "6"), ("U1", "5"), ("R1", "2")},
    "SCL": {("J1", "7"), ("U1", "6"), ("R2", "2")},
    "GND": {("U1", "4"), ("C1", "2"), ("C2", "2"),
            ("J1", "3"), ("J1", "8"), ("J1", "13"), ("J1", "18"),
            ("J2", "3"), ("J2", "8"), ("J2", "18")},
}

GROUPS = []

fails = 0
for net, want in EXPECT.items():
    got = nets.get(net)
    if got is None:
        print(f"FAIL: net '{net}' missing from netlist")
        fails += 1
        continue
    missing = want - got
    extra = got - want
    if missing or extra:
        fails += 1
        print(f"FAIL: net '{net}': missing={sorted(missing)} extra={sorted(extra)}")
    else:
        print(f"OK  : {net} ({len(got)} nodes)")

# unconnected-pin check: the no_connect flags must be exactly the intended set
EXPECT_NC = set()
for p in ("1", "2", "4", "5", "9", "10", "11", "12", "14", "15", "16", "17", "19", "20"):
    EXPECT_NC.add(("J1", p))
for p in ("1", "2", "4", "5", "6", "7", "9", "10", "11", "12", "13", "14", "15", "17", "19", "20"):
    EXPECT_NC.add(("J2", p))
for p in ("1", "2", "3", "7"):
    EXPECT_NC.add(("U1", p))

got_nc = set()
for name in nets:
    m = re.match(r"unconnected-\(([^-]+)-.*-Pad(.+)\)$", name)
    if m:
        got_nc.add((m.group(1), m.group(2)))
nc_missing = EXPECT_NC - got_nc
nc_extra = got_nc - EXPECT_NC
if nc_missing or nc_extra:
    fails += 1
    print(f"FAIL: no_connect pins: missing={sorted(nc_missing)} extra={sorted(nc_extra)}")
else:
    print(f"OK  : no_connect pins ({len(EXPECT_NC)} pins exactly as designed)")

# routed-wire groups: each set must be exactly one net, no extras
for gname, want in GROUPS:
    found = None
    for netname, nodes in nets.items():
        if want <= nodes:
            found = (netname, nodes)
            break
    if found is None:
        fails += 1
        print(f"FAIL: group {gname} is not together on any one net: {sorted(want)}")
        continue
    extra = found[1] - want
    if found[0] != gname:
        fails += 1
        print(f"FAIL: group {gname} is on net '{found[0]}' (expected the name '{gname}')")
    elif extra:
        fails += 1
        print(f"FAIL: group {gname} net has extra nodes: {sorted(extra)}")
    else:
        print(f"OK  : {gname} routed as one net ({len(want)} nodes)")

# no unexpected extra nets?
consumed = set()
for gname, want in GROUPS:
    consumed |= want
labeled_nodes = set()
for netname, nodes in nets.items():
    if netname in EXPECT:
        labeled_nodes |= nodes
unlabeled = [n for n in nets
             if not n.startswith("unconnected-") and n not in EXPECT]
extra_unexpected = False
for netname in unlabeled:
    nodes = nets[netname]
    if not (nodes <= consumed or nodes <= labeled_nodes):
        print(f"unexpected leftover net: {netname} -> {sorted(nodes)}")
        fails += 1
        extra_unexpected = True
if not extra_unexpected:
    print("OK  : no leftover/unexpected nets beyond the designed set")

print()
print("TOTAL NETS:", len(nets))
print("VERDICT:", "PASS" if fails == 0 else f"FAIL ({fails})")
sys.exit(0 if fails == 0 else 1)
