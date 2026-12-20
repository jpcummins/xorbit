#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
"""Xorbit-Pi Rev A board generator (pcbnew API).

Builds the simplified RNG90 pass-through add-on board (51 x 21 mm, Pico 2 form
factor). Footprints, values, nets, and schematic links all come from the
exported schematic netlist (out/xorbit-pi.net), so board connectivity matches
the schematic by construction.

All traces (+3V3, SDA, SCL) are routed directly and deterministically on F.Cu
with a two-layer ground pour (F.Cu and B.Cu) and GND stitching vias, leaving
B.Cu as an unbroken solid ground reference plane.

Coordinates: board-local mm. X = 0 at the Pico's USB end .. 51 at the far end.
Y = 0 .. 21, Pico pins 1-20 (J1) along y = 1.61, pins 21-40 (J2) along
y = 19.39. The F side faces the display; the B side faces the Pico 2's
underside.
"""
import copy
import json
import os
import re
import sys

sys.path.append(os.environ.get("KICAD_PYTHON_DIR", "/usr/lib/kicad/python"))
import pcbnew  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "out")
NETLIST = os.path.join(OUT, "xorbit-pi.net")
PCB = os.path.join(OUT, "xorbit-pi.kicad_pcb")
FP_DIR = os.environ.get("KICAD_FOOTPRINT_DIR", "/usr/share/kicad/footprints")
TEMPLATE_PRO = os.environ.get(
    "KICAD_TEMPLATE_PRO",
    "/usr/share/kicad/template/API_Series-500/API_Series-500.kicad_pro",
)

ORIGIN = (100.0, 70.0)          # where board-local (0, 0) sits on the page
BOARD_L, BOARD_W = 51.0, 21.0
ROW_A_Y, ROW_B_Y = 1.61, 19.39
PIN1_X, PIN20_X = 1.37, 49.63

POWER_NETS = ["+3V3", "GND"]


def mm(v):
    return pcbnew.FromMM(v)


def P(x, y):
    return pcbnew.VECTOR2I(mm(ORIGIN[0] + x), mm(ORIGIN[1] + y))


def local(v):
    return (pcbnew.ToMM(v.x) - ORIGIN[0], pcbnew.ToMM(v.y) - ORIGIN[1])


# ----------------------------------------------------------------------------
# Netlist parser
# ----------------------------------------------------------------------------

def parse_sexp(text):
    tokens = re.findall(r'\(|\)|"(?:\\.|[^"\\])*"|[^\s()]+', text)
    stack, cur = [], []
    for t in tokens:
        if t == "(":
            stack.append(cur)
            cur = []
        elif t == ")":
            done = cur
            cur = stack.pop()
            cur.append(done)
        else:
            cur.append(t[1:-1] if t.startswith('"') else t)
    return cur[0]


def find(node, key):
    return [c for c in node if isinstance(c, list) and c and c[0] == key]


def first(node, key):
    r = find(node, key)
    return r[0] if r else None


def load_netlist():
    root = parse_sexp(open(NETLIST).read())
    comps = {}
    for c in find(first(root, "components"), "comp"):
        ref = first(c, "ref")[1]
        comps[ref] = dict(
            ref=ref,
            value=first(c, "value")[1],
            footprint=first(c, "footprint")[1],
            tstamp=first(c, "tstamps")[1],
            fields={f[1][1]: (f[2] if len(f) > 2 else "")
                    for f in find(first(c, "fields") or [], "field")},
        )
    pin_net = {}
    for n in find(first(root, "nets"), "net"):
        name = first(n, "name")[1]
        for node in find(n, "node"):
            ref, pin = first(node, "ref")[1], first(node, "pin")[1]
            pin_net[(ref, pin)] = name
    return comps, pin_net


# ----------------------------------------------------------------------------
# Placement: ref -> (x, y, rotation_deg, side)
# ----------------------------------------------------------------------------

PLACE = {
    # Pass-through headers on the Pico 2 grid
    "J1": (PIN1_X, ROW_A_Y, 90, "F"),       # pins 1..20 run +x along y = 1.61
    "J2": (PIN20_X, ROW_B_Y, 270, "F"),     # pins 21..40 run -x along y = 19.39
    # RNG90 + I2C pull-ups + local VCC decoupling
    "U1": (19.50, 10.50, 180, "F"),
    "R1": (12.442, 7.50, 0, "F"),           # SDA pull-up (pad 1 at x = 11.53)
    "R2": (12.442, 9.865, 0, "F"),          # SCL pull-up (pad 1 at x = 11.53)
    "C1": (16.00, 15.20, 270, "F"),         # 100nF local decoupling adjacent to U1.8
    "C2": (13.50, 15.20, 270, "F"),         # 1uF local decoupling adjacent to C1
}


# ----------------------------------------------------------------------------
# Direct deterministic routing (all signal/power traces on F.Cu)
# ----------------------------------------------------------------------------

ROUTES = [
    # +3V3: J2.16 (11.53, 19.39) -> vertical spine to R2.1 and R1.1,
    # with horizontal branch at y = 14.337 through C2.1 (1uF) and C1.1 (100nF)
    # directly into U1.8 (VCC).
    ("+3V3", 0.4, [("J2", "16"), ("R2", "1"), ("R1", "1")]),
    ("+3V3", 0.4, [(11.53, 14.337), ("C2", "1"), ("C1", "1"),
                   (17.025, 13.312), ("U1", "8")]),

    # SDA: U1.5 (17.025, 8.595) -> R1.2 (13.354, 7.50) -> J1.6 (14.07, 1.61)
    ("/SDA", 0.25, [("U1", "5"), (14.449, 8.595), ("R1", "2"),
                    (14.07, 6.784), ("J1", "6")]),

    # SCL: R2.2 (13.354, 9.865) -> U1.6 (17.025, 9.865) -> center channel of U1 -> J1.7 (16.61, 1.61)
    ("/SCL", 0.25, [("R2", "2"), ("U1", "6"), (19.00, 9.865),
                    (19.00, 6.00), (16.61, 3.61), ("J1", "7")]),
]

# Ground stitching vias tying the F.Cu and B.Cu ground planes together
# around the active circuit and board perimeter (clear of all silkscreen text).
STITCH_VIAS = [
    (6.45, 10.50),
    (14.75, 17.50),
    (24.00, 8.595),
    (25.00, 5.00),
    (25.00, 16.00),
    (44.55, 5.00),
    (44.55, 16.00),
]


def add_routes(board, fps, nets):
    def pt(p):
        if isinstance(p[0], str):
            pad = fps[p[0]].FindPadByNumber(p[1])
            return pad.GetPosition()
        return P(*p)

    def via(net, x, y, size=0.6, drill=0.3):
        v = pcbnew.PCB_VIA(board)
        v.SetPosition(P(x, y))
        v.SetWidth(mm(size))
        v.SetDrill(mm(drill))
        v.SetNet(nets[net])
        v.SetLocked(True)
        board.Add(v)

    for spec in ROUTES:
        net, width, pts = spec[:3]
        layer = pcbnew.B_Cu if len(spec) > 3 and spec[3] == "B" else pcbnew.F_Cu
        for a, b in zip(pts, pts[1:]):
            t = pcbnew.PCB_TRACK(board)
            t.SetStart(pt(a))
            t.SetEnd(pt(b))
            t.SetWidth(mm(width))
            t.SetLayer(layer)
            t.SetNet(nets[net])
            t.SetLocked(True)
            board.Add(t)

    for vx, vy in STITCH_VIAS:
        via("GND", vx, vy)


# ----------------------------------------------------------------------------
# Board rules, outline, zones, footprints, silkscreen
# ----------------------------------------------------------------------------

def setup_rules(board):
    ds = board.GetDesignSettings()
    ds.m_MinClearance = mm(0.2)
    ds.m_TrackMinWidth = mm(0.2)
    ds.m_ViasMinSize = mm(0.6)
    ds.m_MinThroughDrill = mm(0.3)
    ds.m_HoleToHoleMin = mm(0.25)
    ds.m_CopperEdgeClearance = mm(0.3)
    ds.m_SolderMaskMinWidth = mm(0.0)
    ns = ds.m_NetSettings
    dflt = ns.GetDefaultNetclass()
    dflt.SetClearance(mm(0.2))
    dflt.SetTrackWidth(mm(0.25))
    dflt.SetViaDiameter(mm(0.6))
    dflt.SetViaDrill(mm(0.3))
    pwr = pcbnew.NETCLASS("Power")
    pwr.SetClearance(mm(0.2))
    pwr.SetTrackWidth(mm(0.4))
    pwr.SetViaDiameter(mm(0.6))
    pwr.SetViaDrill(mm(0.3))
    ns.SetNetclass("Power", pwr)
    for n in POWER_NETS:
        ns.SetNetclassPatternAssignment(n, "Power")


def write_project():
    """Design rules and net classes live in the .kicad_pro in KiCad 10."""
    pro_path = PCB.replace(".kicad_pcb", ".kicad_pro")
    pro = json.load(open(pro_path)) if os.path.exists(pro_path) else {}
    tmpl = json.load(open(TEMPLATE_PRO))
    board = copy.deepcopy(tmpl["board"])
    ds = board["design_settings"]
    ds["rules"].update({
        "min_clearance": 0.2, "min_track_width": 0.2, "min_via_diameter": 0.6,
        "min_through_hole_diameter": 0.3, "min_hole_to_hole": 0.25,
        "min_hole_clearance": 0.25, "min_copper_edge_clearance": 0.3,
        "min_via_annular_width": 0.13, "min_silk_clearance": 0.0,
        "min_text_height": 0.6, "min_text_thickness": 0.1,
        "min_resolved_spokes": 1,
        "solder_mask_to_copper_clearance": 0.0,
    })
    ds["track_widths"] = [0.0, 0.25, 0.4]
    ds["via_dimensions"] = [{"diameter": 0.0, "drill": 0.0},
                            {"diameter": 0.6, "drill": 0.3}]
    ds["drc_exclusions"] = []
    ds["rule_severities"]["lib_footprint_mismatch"] = "ignore"
    pro["board"] = board
    classes = []
    for c in tmpl["net_settings"]["classes"]:
        c = dict(c)
        if c["name"] == "Default":
            c.update(clearance=0.2, track_width=0.25, via_diameter=0.6, via_drill=0.3)
        else:
            c.update(name="Power", clearance=0.2, track_width=0.4,
                     via_diameter=0.6, via_drill=0.3)
        classes.append(c)
    pro["net_settings"] = {
        "classes": classes, "meta": {"version": 4}, "net_colors": None,
        "netclass_assignments": None,
        "netclass_patterns": [{"netclass": "Power", "pattern": n} for n in POWER_NETS],
    }
    pro.setdefault("meta", {})["filename"] = os.path.basename(pro_path)
    json.dump(pro, open(pro_path, "w"), indent=2)


def add_outline(board):
    pts = [(0, 0), (BOARD_L, 0), (BOARD_L, BOARD_W), (0, BOARD_W)]
    for i in range(4):
        s = pcbnew.PCB_SHAPE(board)
        s.SetShape(pcbnew.SHAPE_T_SEGMENT)
        s.SetStart(P(*pts[i]))
        s.SetEnd(P(*pts[(i + 1) % 4]))
        s.SetLayer(pcbnew.Edge_Cuts)
        s.SetWidth(mm(0.05))
        board.Add(s)


def add_zone(board, layer, net):
    z = pcbnew.ZONE(board)
    z.SetLayer(layer)
    z.SetNet(net)
    z.SetLocalClearance(mm(0.25))
    z.SetMinThickness(mm(0.2))
    z.SetPadConnection(pcbnew.ZONE_CONNECTION_THERMAL)
    z.SetThermalReliefGap(mm(0.3))
    z.SetThermalReliefSpokeWidth(mm(0.4))
    z.SetIslandRemovalMode(pcbnew.ISLAND_REMOVAL_MODE_ALWAYS)
    o = z.Outline()
    o.NewOutline()
    for x, y in [(0, 0), (BOARD_L, 0), (BOARD_L, BOARD_W), (0, BOARD_W)]:
        o.Append(P(x, y))
    board.Add(z)
    return z


def place_footprints(board, comps, pin_net, nets):
    fps = {}
    for ref, c in sorted(comps.items()):
        if ref not in PLACE:
            raise SystemExit(f"no placement for {ref}")
        lib, name = c["footprint"].split(":", 1)
        fp = pcbnew.FootprintLoad(f"{FP_DIR}/{lib}.pretty", name)
        if fp is None:
            raise SystemExit(f"footprint not found: {c['footprint']}")
        fp.SetReference(ref)
        fp.SetValue(c["value"])
        fp.SetFPIDAsString(c["footprint"])
        fp.SetPath(pcbnew.KIID_PATH(f"/{c['tstamp']}"))
        ds = c["fields"].get("Datasheet", "")
        if ds and ds != "~":
            fp.GetField(pcbnew.FIELD_T_DATASHEET).SetText(ds)
        fp.Models().clear()
        x, y, rot, side = PLACE[ref]
        board.Add(fp)
        fp.SetPosition(P(x, y))
        fp.SetOrientationDegrees(rot)
        if side == "B":
            fp.Flip(fp.GetPosition(), pcbnew.FLIP_DIRECTION_LEFT_RIGHT)
        for pad in fp.Pads():
            net = pin_net.get((ref, pad.GetNumber()))
            if net:
                pad.SetNet(nets[net])
        fps[ref] = fp
    return fps


SILK_DROP = {"J1", "J2"}
REF_HIDE = {"J1", "J2"}
REF_SIZE, REF_THICK = 0.8, 0.15

# Explicit clean reference label positions: ref -> (x, y, angle)
REF_POS = {
    "U1": (20.40, 14.30, 0),
    "R1": (9.50, 7.50, 0),
    "R2": (9.50, 9.865, 0),
    "C1": (18.00, 15.60, 0),
    "C2": (9.80, 15.60, 0),
}

# Free-standing silkscreen: (text, x, y, angle, size, layer)
SILK_TEXT = [
    ("xorbit", 35.5, 8.4, 0, 1.6, "F"),
    ("RNG90 Add-on  Rev A", 35.5, 11.0, 0, 0.9, "F"),
    ("I2C0: GP4/GP5  3V3", 35.5, 13.0, 0, 0.8, "F"),
    ("xorbit", 34.0, 8.4, 0, 1.6, "B"),
    ("Rev A  2026", 34.0, 11.0, 0, 1.0, "B"),
    ("RNG90 pass-through board", 34.0, 13.0, 0, 0.8, "B"),
]


def strip_silk(fp):
    for item in list(fp.GraphicalItems()):
        if item.GetLayer() in (pcbnew.F_SilkS, pcbnew.B_SilkS) and \
                item.GetClass() != "PCB_TEXT":
            fp.Remove(item)


def add_text(board, text, x, y, angle, size, layer):
    t = pcbnew.PCB_TEXT(board)
    t.SetText(text)
    t.SetPosition(P(x, y))
    t.SetTextSize(pcbnew.VECTOR2I(mm(size), mm(size)))
    t.SetTextThickness(mm(max(0.15, size * 0.16)))
    t.SetLayer(pcbnew.B_SilkS if layer == "B" else pcbnew.F_SilkS)
    if layer == "B":
        t.SetMirrored(True)
    t.SetTextAngleDegrees(angle)
    board.Add(t)
    return t


def place_refs(fps):
    for ref, fp in fps.items():
        t = fp.Reference()
        if ref in REF_HIDE:
            t.SetVisible(False)
        else:
            x, y, ang = REF_POS[ref]
            t.SetTextSize(pcbnew.VECTOR2I(mm(REF_SIZE), mm(REF_SIZE)))
            t.SetTextThickness(mm(REF_THICK))
            t.SetTextAngleDegrees(ang)
            t.SetPosition(P(x, y))
            t.SetVisible(True)
        fp.Value().SetVisible(False)


def build():
    pcbnew.KIID.SeedGenerator(0x0b1b39)
    comps, pin_net = load_netlist()
    board = pcbnew.NewBoard(PCB)
    board.SetCopperLayerCount(2)
    nets = {}
    for name in sorted(set(pin_net.values())):
        ni = pcbnew.NETINFO_ITEM(board, name)
        board.Add(ni)
        nets[name] = ni
    setup_rules(board)
    add_outline(board)
    fps = place_footprints(board, comps, pin_net, nets)
    add_routes(board, fps, nets)
    add_zone(board, pcbnew.F_Cu, nets["GND"])
    add_zone(board, pcbnew.B_Cu, nets["GND"])
    for ref in SILK_DROP:
        strip_silk(fps[ref])
    for spec in SILK_TEXT:
        add_text(board, *spec)
    place_refs(fps)
    return board, fps, nets


def main():
    os.makedirs(OUT, exist_ok=True)
    board, fps, nets = build()
    pcbnew.SaveBoard(PCB, board)
    write_project()
    board = pcbnew.LoadBoard(PCB)
    filler = pcbnew.ZONE_FILLER(board)
    filler.Fill(board.Zones())
    pcbnew.SaveBoard(PCB, board)
    write_project()
    print(f"wrote {PCB}: {len(fps)} footprints, {len(nets)} nets", file=sys.stderr)


if __name__ == "__main__":
    main()
