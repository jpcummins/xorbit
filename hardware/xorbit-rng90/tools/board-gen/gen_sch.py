#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
"""xorbit-pi Rev A schematic generator.

Simplified RNG90 pass-through add-on board for the Raspberry Pi Pico 2.
Exposes the Microchip RNG90-SSVDA-T over I2C0 (GP4/GP5) powered from the
Pico 2's 3V3 rail (Pin 36), while passing all 40 pins through between the
Pico 2 (powered via its USB port) and the Waveshare Pico-LCD-1.14 display.

Verification loop: internal geometry linter, `kicad-cli sch erc` (0 errors,
0 warnings), and the netlist cross-check (`verify_net.py`).
"""
import json
import os
import re
import sys
import uuid

SYM_DIR = os.environ.get("KICAD_SYMBOL_DIR", "/usr/share/kicad/symbols")
OUT_DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), "out")
PROJECT = "xorbit-pi"
SHEET_UUID_KEY = "root-sheet"
VERSION = 20250114

NS = uuid.NAMESPACE_URL


def U(key: str) -> str:
    return str(uuid.uuid5(NS, "xorbit-pi:" + key))


# ----------------------------------------------------------------------------
# S-expression raw-text extraction
# ----------------------------------------------------------------------------

def node_span(text: str, start: int) -> int:
    assert text[start] == "("
    depth = 0
    i = start
    in_str = False
    esc = False
    while i < len(text):
        c = text[i]
        if in_str:
            if esc:
                esc = False
            elif c == "\\":
                esc = True
            elif c == '"':
                in_str = False
        else:
            if c == '"':
                in_str = True
            elif c == "(":
                depth += 1
            elif c == ")":
                depth -= 1
                if depth == 0:
                    return i + 1
        i += 1
    raise ValueError("unbalanced node")


def top_level_symbols(text: str):
    depth = 0
    i = 0
    in_str = False
    esc = False
    results = []
    n = len(text)
    while i < n:
        c = text[i]
        if in_str:
            if esc:
                esc = False
            elif c == "\\":
                esc = True
            elif c == '"':
                in_str = False
            i += 1
            continue
        if c == '"':
            in_str = True
            i += 1
            continue
        if c == "(":
            depth += 1
            if depth == 2:
                m = re.match(r"\(\s*symbol\s", text[i:])
                if m:
                    j = i + m.end()
                    nm = re.match(r'"([^"]*)"', text[j:])
                    if nm:
                        start = i
                        end = node_span(text, i)
                        results.append((nm.group(1), start, end))
                        i = end
                        depth = 1
                        continue
            i += 1
            continue
        if c == ")":
            depth -= 1
        i += 1
    return results


def extract_pins(raw: str):
    pins = []
    for m in re.finditer(r"\(pin\s", raw):
        start = m.start()
        end = node_span(raw, start)
        node = raw[start:end]
        at = re.search(r"\(at\s+(-?[\d.]+)\s+(-?[\d.]+)\s+(-?[\d.]+)\)", node)
        ln = re.search(r"\(length\s+(-?[\d.]+)", node)
        num = re.search(r'\(number\s+"([^"]+)"', node)
        nm = re.search(r'\(name\s+"([^"]*)"', node)
        typ = re.match(r"\(pin\s+(\w+)\s+(\w+)", node)
        if not (at and num):
            continue
        pins.append({
            "number": num.group(1),
            "name": nm.group(1) if nm else "",
            "etype": typ.group(1) if typ else "passive",
            "x": float(at.group(1)),
            "y": float(at.group(2)),
            "angle": float(at.group(3)),
            "length": float(ln.group(1)) if ln else 0.0,
        })
    return pins


def load_symbol(lib_filename: str, full_name: str):
    short = full_name.split(":", 1)[1]
    text = open(f"{SYM_DIR}/{lib_filename}").read()
    for name, start, end in top_level_symbols(text):
        if name in (short, full_name):
            raw = text[start:end].strip()
            if not raw.startswith(f'(symbol "{full_name}"'):
                raw = re.sub(
                    r'^\(symbol "[^"]*"',
                    '(symbol "%s"' % full_name.replace('"', '\\"'),
                    raw, count=1)
            return raw, extract_pins(raw)
    raise KeyError(f"symbol {full_name} not found in {lib_filename}")


# ----------------------------------------------------------------------------
# Custom symbol: RNG90-SSVDA-T (SOIC-8)
# ----------------------------------------------------------------------------

def pin_line(number, name, x, y, angle, etype):
    return (
        f'    (pin {etype} line (at {x:g} {y:g} {angle:g}) (length 2.54)\n'
        f'      (name "{name}" (effects (font (size 1.016 1.016))))\n'
        f'      (number "{number}" (effects (font (size 1.27 1.27))))\n'
        f'    )\n'
    )


def ic_symbol(full_name, ref, descr, datasheet, footprint, pins, body_w=7.62):
    short = full_name.split(":", 1)[1]
    ymax = max(p[3] for p in pins)
    ymin = min(p[3] for p in pins)
    h = max(abs(ymax), abs(ymin)) + 1.27
    out = []
    out.append(f'(symbol "{full_name}" (pin_names (offset 1.016)) (in_bom yes) (on_board yes)\n')
    out.append(f'  (property "Reference" "{ref}" (at 0 {h + 2.54:g} 0) (effects (font (size 1.27 1.27))))\n')
    out.append(f'  (property "Value" "{short}" (at 0 -{h + 2.54:g} 0) (effects (font (size 1.27 1.27))))\n')
    out.append(f'  (property "Footprint" "{footprint}" (at 0 0 0) (effects (font (size 1.27 1.27)) (hide yes)))\n')
    out.append(f'  (property "Datasheet" "{datasheet}" (at 0 0 0) (effects (font (size 1.27 1.27)) (hide yes)))\n')
    out.append(f'  (property "Description" "{descr}" (at 0 0 0) (effects (font (size 1.27 1.27)) (hide yes)))\n')
    out.append(f'  (symbol "{short}_0_1"\n')
    out.append(f'    (rectangle (start -{body_w:g} {h:g}) (end {body_w:g} -{h:g}) (stroke (width 0.254) (type default)) (fill (type background)))\n')
    out.append('  )\n')
    out.append(f'  (symbol "{short}_1_1"\n')
    for number, name, x, y, etype in pins:
        angle = 0 if x < 0 else 180
        out.append(pin_line(number, name, x, y, angle, etype))
    out.append('  )\n')
    out.append(')\n')
    return "".join(out), extract_pins("".join(out))


CUSTOM = {
    # RNG90-SSVDA-T, SOIC-8: 1-3,7=NC 4=GND 5=SDA 6=SCL 8=VCC (DS40002499A)
    "xorbit_pi:RNG90": ic_symbol(
        "xorbit_pi:RNG90", "U",
        "NIST SP 800-90A/B/C hardware true random number generator, I2C 0x40, up to 400 kHz",
        "https://ww1.microchip.com/downloads/aemDocuments/documents/SCBU/ProductDocuments/DataSheets/RNG90-CryptoAuthentication-Data-Sheet-DS40002499A.pdf",
        "Package_SO:SOIC-8_3.9x4.9mm_P1.27mm",
        [
            ("8", "VCC", -10.16, 6.35, "power_in"),
            ("1", "NC", -10.16, 2.54, "passive"),
            ("2", "NC", -10.16, 0.0, "passive"),
            ("3", "NC", -10.16, -2.54, "passive"),
            ("4", "GND", -10.16, -6.35, "power_in"),
            ("5", "SDA", 10.16, 2.54, "bidirectional"),
            ("6", "SCL", 10.16, -2.54, "bidirectional"),
            ("7", "NC", 10.16, -6.35, "passive"),
        ],
    ),
}


# ----------------------------------------------------------------------------
# Sheet model
# ----------------------------------------------------------------------------

CORE = {
    "Device:R": (1.27, 3.81),
    "Device:C": (1.27, 3.81),
    "Connector_Generic:Conn_01x20": (2.54, 24.13),
}


def core_of(lib_id, pins):
    if lib_id in CORE:
        return CORE[lib_id]
    ymax = max(abs(p["y"]) for p in pins)
    if lib_id.startswith("xorbit_pi:"):
        return (6.35, ymax - 1.27)
    return (3.81, ymax + 1.27)


class Sch:
    def __init__(self):
        self.lib_symbols = {}
        self.lib_pins = {}
        self.instances = []
        self.wires = []
        self.labels = []
        self.no_connects = []
        self.junctions = []
        self.texts = []
        self.net_points = {}
        self.pwr_counter = 0
        self.flg_counter = 0
        self.pin_pts = {}
        self.bodies = {}
        self.segments = []
        self.text_anchors = []

    def add_lib(self, full_name, raw, pins):
        if full_name not in self.lib_symbols:
            self.lib_symbols[full_name] = raw
            self.lib_pins[full_name] = pins

    def stub_direction(self, angle):
        return {
            0: (-3.81, 0.0),
            90: (0.0, 2.54),
            180: (3.81, 0.0),
            270: (0.0, -2.54),
        }[int(angle) % 360]

    def pin_point(self, comp, pin):
        return (comp["x"] + pin["x"], comp["y"] - pin["y"])

    def wire(self, p1, p2, owners=()):
        self.wires.append(
            f'(wire (pts (xy {p1[0]:g} {p1[1]:g}) (xy {p2[0]:g} {p2[1]:g})) '
            f'(stroke (width 0) (type default)) (uuid "{U("wire:%s:%s:%d" % (p1, p2, len(self.wires)))}"))\n')
        self.segments.append((p1, p2, tuple(owners)))

    def label(self, net, p, left_side):
        ang = 180 if left_side else 0
        just = "right bottom" if left_side else "left bottom"
        self.labels.append(
            f'(label "{net}" (at {p[0]:g} {p[1]:g} {ang}) '
            f'(effects (font (size 1.27 1.27)) (justify {just})) '
            f'(uuid "{U("label:%s:%s" % (net, p))}"))\n')
        self.text_anchors.append(("label", net, p))

    def no_connect(self, p):
        self.no_connects.append(
            f'(no_connect (at {p[0]:g} {p[1]:g}) (uuid "{U("nc:%s" % (p,))}"))\n')

    def junction(self, p):
        self.junctions.append(
            f'(junction (at {p[0]:g} {p[1]:g}) (diameter 0) (color 0 0 0 0) '
            f'(uuid "{U("jct:%s" % (p,))}"))\n')

    def power_symbol(self, lib_id, at, value, ref, val_offset=(0.0, 0.0)):
        pins = self.lib_pins[lib_id]
        pin = pins[0]
        vx, vy = at[0] + val_offset[0], at[1] + val_offset[1]
        block = (
            f'(symbol (lib_id "{lib_id}") (at {at[0]:g} {at[1]:g} 0) (unit 1)\n'
            f'  (exclude_from_sim no) (in_bom yes) (on_board yes) (dnp no)\n'
            f'  (uuid "{U("inst:%s:%s" % (lib_id, at))}")\n'
            f'  (property "Reference" "{ref}" (at {at[0]:g} {at[1]:g} 0) (effects (font (size 1.27 1.27)) (hide yes)))\n'
            f'  (property "Value" "{value}" (at {vx:g} {vy:g} 0) (effects (font (size 1.27 1.27))))\n'
            f'  (property "Footprint" "" (at {at[0]:g} {at[1]:g} 0) (effects (font (size 1.27 1.27)) (hide yes)))\n'
            f'  (property "Datasheet" "" (at {at[0]:g} {at[1]:g} 0) (effects (font (size 1.27 1.27)) (hide yes)))\n'
            f'  (pin "{pin["number"]}" (uuid "{U("pin:%s:%s" % (lib_id, at))}"))\n'
            f'  (instances (project "{PROJECT}" (path "/{U(SHEET_UUID_KEY)}" (reference "{ref}") (unit 1))))\n'
            f')\n')
        self.instances.append(block)
        self.pin_pts[(ref, pin["number"])] = at

    def drop_gnd(self, p, angle=90, ref="", pin=""):
        if int(angle) % 360 == 90:
            end = (p[0], p[1] + 2.54)
            self.wire(p, end, owners=((ref,) if ref else ()))
            val_off = (0.0, 3.81)
        elif int(angle) % 360 == 270:
            end = (p[0], p[1] - 2.54)
            self.wire(p, end, owners=((ref,) if ref else ()))
            val_off = (0.0, 3.81)
        else:
            end = p
            val_off = (-3.81, 1.27)
        self.net_points.setdefault("GND", []).append((end, ref, pin))
        self.pwr_counter += 1
        self.power_symbol("power:GND", end, "GND", f"#PWR01{self.pwr_counter:02d}", val_offset=val_off)

    def raise_3v3(self, p, angle=270, ref="", pin=""):
        if int(angle) % 360 == 270:
            end = (p[0], p[1] - 2.54)
            self.wire(p, end, owners=((ref,) if ref else ()))
            val_off = (0.0, -3.175)
        elif int(angle) % 360 == 90:
            end = (p[0], p[1] + 2.54)
            self.wire(p, end, owners=((ref,) if ref else ()))
            val_off = (0.0, -3.175)
        else:
            end = p
            val_off = (-3.81, -1.27)
        self.net_points.setdefault("+3V3", []).append((end, ref, pin))
        self.pwr_counter += 1
        self.power_symbol("power:+3V3", end, "+3V3", f"#PWR01{self.pwr_counter:02d}", val_offset=val_off)

    def add_component(self, comp):
        lib_id = comp["lib"]
        pins = self.lib_pins[lib_id]
        nets = comp["nets"]
        wire_pins = comp.get("wire_pins", set())
        dnp = comp.get("dnp", False)
        dx, dy = core_of(lib_id, pins)
        self.bodies[comp["ref"]] = (comp["x"], comp["y"], dx, dy)
        for p in pins:
            self.pin_pts[(comp["ref"], p["number"])] = self.pin_point(comp, p)
        ymax = max(p["y"] for p in pins)
        h = abs(ymax) + 1.27
        if comp.get("text_side"):
            tdx = comp.get("text_dx", 5.08)
            ref_at = (comp["x"] + tdx, comp["y"] - 1.27)
            val_at = (comp["x"] + tdx, comp["y"] + 1.27)
        else:
            ref_at = comp.get("ref_at", (comp["x"], comp["y"] - h - 2.54))
            val_at = comp.get("val_at", (comp["x"], comp["y"] + h + 2.54))
        self.text_anchors.append(("ref", comp["ref"], ref_at))
        self.text_anchors.append(("val", comp["ref"], val_at))
        pin_uuid_lines = "".join(
            f'  (pin "{p["number"]}" (uuid "{U("pin:%s:%s:%s" % (comp["ref"], lib_id, p["number"]))}"))\n'
            for p in pins)
        block = (
            f'(symbol (lib_id "{lib_id}") (at {comp["x"]:g} {comp["y"]:g} 0) (unit 1)\n'
            f'  (exclude_from_sim no) (in_bom yes) (on_board yes) (dnp {"yes" if dnp else "no"})\n'
            f'  (uuid "{U("inst:%s" % comp["ref"])}")\n'
            f'  (property "Reference" "{comp["ref"]}" (at {ref_at[0]:g} {ref_at[1]:g} 0) (effects (font (size 1.27 1.27))))\n'
            f'  (property "Value" "{comp["value"]}" (at {val_at[0]:g} {val_at[1]:g} 0) (effects (font (size 1.27 1.27))))\n'
            f'  (property "Footprint" "{comp.get("fp", "")}" (at {comp["x"]:g} {comp["y"]:g} 0) (effects (font (size 1.27 1.27)) (hide yes)))\n'
            f'  (property "Datasheet" "{comp.get("ds", "~")}" (at {comp["x"]:g} {comp["y"]:g} 0) (effects (font (size 1.27 1.27)) (hide yes)))\n'
            + pin_uuid_lines +
            f'  (instances (project "{PROJECT}" (path "/{U(SHEET_UUID_KEY)}" (reference "{comp["ref"]}") (unit 1))))\n'
            f')\n')
        self.instances.append(block)
        seen = set()
        for p in pins:
            if p["number"] in wire_pins:
                continue
            pt = self.pin_point(comp, p)
            net = nets.get(p["number"], "NC")
            if net == "NC":
                self.no_connect(pt)
                continue
            key = (round(pt[0], 2), round(pt[1], 2), net)
            if key in seen:
                continue
            seen.add(key)
            dxs, dys = self.stub_direction(p["angle"])
            stub_end = (pt[0] + dxs, pt[1] + dys)
            left_side = dxs < 0 or dys < 0
            self.wire(pt, stub_end, owners=(comp["ref"],))
            if net == "GND":
                self.drop_gnd(stub_end, p["angle"], comp["ref"], p["number"])
            elif net == "+3V3":
                self.raise_3v3(stub_end, p["angle"], comp["ref"], p["number"])
            else:
                self.net_points.setdefault(net, []).append((stub_end, comp["ref"], p["number"]))
                self.label(net, stub_end, left_side)

    def resolve(self, spec):
        if spec[0] == "pin":
            return self.pin_pts[(spec[1], spec[2])]
        return (spec[1], spec[2])

    def route(self, points, jcts=(), label_at=None, label_net=None, label_left=True):
        pts = [self.resolve(s) for s in points]
        owners = tuple({s[1] for s in points if s[0] == "pin"} |
                       {j[1] for j in jcts if isinstance(j, tuple) and j[0] == "pin"})
        for i in range(len(pts) - 1):
            self.wire(pts[i], pts[i + 1], owners=owners)
        for j in jcts:
            self.junction(self.resolve(j) if not isinstance(j, tuple) or j[0] == "pin" else (j[1], j[2]))
        if label_at is not None and label_net is not None:
            self.label(label_net, label_at, label_left)
            self.net_points.setdefault(label_net, []).append((label_at, "route", ""))

    def text(self, s, at):
        self.texts.append(
            f'(text "{s}" (exclude_from_sim no) '
            f'(at {at[0]:g} {at[1]:g} 0) '
            f'(effects (font (size 1.27 1.27)) (justify left top)) '
            f'(uuid "{U("text:%s" % s[:40])}"))\n')

    # ------------------------------------------------------------------
    # geometry linter
    # ------------------------------------------------------------------
    @staticmethod
    def seg_intersects_rect(p1, p2, cx, cy, dx, dy):
        x0, x1 = cx - dx, cx + dx
        y0, y1 = cy - dy, cy + dy
        t0, t1 = 0.0, 1.0
        ddx = p2[0] - p1[0]
        ddy = p2[1] - p1[1]
        for p, q in ((-ddx, p1[0] - x0), (ddx, x1 - p1[0]),
                     (-ddy, p1[1] - y0), (ddy, y1 - p1[1])):
            if abs(p) < 1e-12:
                if q < 0:
                    return False
                continue
            r = q / p
            if p < 0:
                if r > t1:
                    return False
                if r > t0:
                    t0 = r
            else:
                if r < t0:
                    return False
                if r < t1:
                    t1 = r
        return t0 <= t1

    @staticmethod
    def point_on_segment(p, p1, p2, tol=0.05):
        cross = (p2[0] - p1[0]) * (p[1] - p1[1]) - (p2[1] - p1[1]) * (p[0] - p1[0])
        L = max(abs(p2[0] - p1[0]), abs(p2[1] - p1[1]))
        if L < 1e-9:
            return False
        if abs(cross / L) > tol:
            return False
        return (min(p1[0], p2[0]) - tol <= p[0] <= max(p1[0], p2[0]) + tol and
                min(p1[1], p2[1]) - tol <= p[1] <= max(p1[1], p2[1]) + tol)

    def lint(self):
        issues = []
        crossings = []
        segs = self.segments
        for (p1, p2, owners) in segs:
            for ref, (cx, cy, dx, dy) in self.bodies.items():
                if ref in owners:
                    continue
                if self.seg_intersects_rect(p1, p2, cx, cy, dx, dy):
                    issues.append(f"wire {p1}->{p2} passes through body of {ref}")
        for (p1, p2, owners) in segs:
            for (ref, pin), pt in self.pin_pts.items():
                if ref in owners:
                    continue
                if pt in (p1, p2):
                    continue
                if self.point_on_segment(pt, p1, p2):
                    issues.append(f"wire {p1}->{p2} passes through pin {ref}.{pin} at {pt}")
        for i in range(len(segs)):
            for j in range(i + 1, len(segs)):
                a1, a2, _ = segs[i]
                b1, b2, _ = segs[j]
                d1 = (a2[0] - a1[0], a2[1] - a1[1])
                d2 = (b2[0] - b1[0], b2[1] - b1[1])
                den = d1[0] * d2[1] - d1[1] * d2[0]
                if abs(den) < 1e-9:
                    continue
                t = ((b1[0] - a1[0]) * d2[1] - (b1[1] - a1[1]) * d2[0]) / den
                u = ((b1[0] - a1[0]) * d1[1] - (b1[1] - a1[1]) * d1[0]) / den
                if 0.02 < t < 0.98 and 0.02 < u < 0.98:
                    px = a1[0] + t * d1[0]
                    py = a1[1] + t * d1[1]
                    crossings.append(f"crossing at ({px:.2f}, {py:.2f})")
        for kind, ref, p in self.text_anchors:
            if kind == "label":
                for (r2, pin), pt in self.pin_pts.items():
                    if abs(pt[0] - p[0]) < 0.9 and abs(pt[1] - p[1]) < 0.9:
                        issues.append(f"label {ref} at {p} collides with pin {r2}.{pin}")
                continue
            for (p1, p2, owners) in segs:
                if ref in owners:
                    continue
                if self.point_on_segment(p, p1, p2, tol=0.9):
                    issues.append(f"{kind} text of {ref} at {p} lies on wire {p1}->{p2}")
            for (r2, pin), pt in self.pin_pts.items():
                if r2 == ref:
                    continue
                if abs(pt[0] - p[0]) < 0.9 and abs(pt[1] - p[1]) < 0.9:
                    issues.append(f"{kind} text of {ref} at {p} collides with pin {r2}.{pin}")
        if crossings:
            for s in crossings:
                issues.append(s)
        print("lint issues:", len(issues), file=sys.stderr)
        for s in issues:
            print("  FAIL:", s, file=sys.stderr)
        return len(issues)

    def render(self):
        lib_block = "(lib_symbols\n" + "".join(self.lib_symbols.values()) + ")\n"
        body = "".join(self.junctions) + "".join(self.wires) + "".join(self.labels)
        body += "".join(self.no_connects) + "".join(self.instances) + "".join(self.texts)
        title = (
            '(title_block\n'
            '  (title "xorbit-pi Rev A - RNG90 Pass-Through Add-on")\n'
            '  (date "2026-11-24")\n'
            '  (rev "A")\n'
            '  (company "xorbit-pi")\n'
            '  (comment 1 "RNG90-SSVDA-T on I2C0 (GP4/GP5) with 3.3k pull-ups and 100nF + 1uF decoupling")\n'
            '  (comment 2 "Powered from Raspberry Pi Pico 2 3V3 rail (Pin 36); unit powered via Pico USB port")\n'
            ')\n')
        return (
            f'(kicad_sch (version {VERSION}) (generator "eeschema") (generator_version "10.0")\n'
            f'  (uuid "{U(SHEET_UUID_KEY)}")\n'
            f'  (paper "A4")\n'
            f'  {title}'
            f'  {lib_block}'
            f'  {body}'
            f'  (sheet_instances (path "/" (page "1")))\n'
            f'  (embedded_fonts no)\n'
            f')\n')


# ----------------------------------------------------------------------------
# Build
# ----------------------------------------------------------------------------

def build():
    std = {}
    for name, libfile in [
        ("Device:R", "Device.kicad_sym"),
        ("Device:C", "Device.kicad_sym"),
        ("Connector_Generic:Conn_01x20", "Connector_Generic.kicad_sym"),
        ("power:GND", "power.kicad_sym"),
        ("power:+3V3", "power.kicad_sym"),
        ("power:PWR_FLAG", "power.kicad_sym"),
    ]:
        raw, _ = load_symbol(libfile, name)
        std[name] = raw

    sch = Sch()
    for name, raw in std.items():
        sch.add_lib(name, raw, extract_pins(raw))
    for name, (raw, pins) in CUSTOM.items():
        sch.add_lib(name, raw, pins)

    FP_R = "Resistor_SMD:R_0603_1608Metric_Pad0.98x0.95mm_HandSolder"
    FP_C = "Capacitor_SMD:C_0603_1608Metric_Pad1.08x0.95mm_HandSolder"

    comps = [
        # ---------------- RNG90 + local decoupling + I2C pull-ups ----------------
        dict(ref="U1", lib="xorbit_pi:RNG90", x=96.52, y=91.44,
             value="RNG90-SSVDA-T",
             ds="https://ww1.microchip.com/downloads/aemDocuments/documents/SCBU/ProductDocuments/DataSheets/RNG90-CryptoAuthentication-Data-Sheet-DS40002499A.pdf",
             fp="Package_SO:SOIC-8_3.9x4.9mm_P1.27mm",
             ref_at=(96.52, 81.28), val_at=(96.52, 102.87),
             wire_pins={"4", "5", "6", "8"},
             nets={"1": "NC", "2": "NC", "3": "NC", "4": "GND",
                   "5": "SDA", "6": "SCL", "7": "NC", "8": "+3V3"}),
        dict(ref="C1", lib="Device:C", x=71.12, y=93.98,
             value="100nF", fp=FP_C, ds="~",
             text_side=True, text_dx=5.08,
             wire_pins={"1", "2"},
             nets={"1": "+3V3", "2": "GND"}),
        dict(ref="C2", lib="Device:C", x=53.34, y=93.98,
             value="1uF", fp=FP_C, ds="~",
             text_side=True, text_dx=5.08,
             wire_pins={"1", "2"},
             nets={"1": "+3V3", "2": "GND"}),
        dict(ref="R1", lib="Device:R", x=121.92, y=77.47,
             value="3.3k", fp=FP_R, ds="~",
             text_side=True, text_dx=5.08,
             wire_pins={"1", "2"},
             nets={"1": "+3V3", "2": "SDA"}),
        dict(ref="R2", lib="Device:R", x=139.70, y=77.47,
             value="3.3k", fp=FP_R, ds="~",
             text_side=True, text_dx=5.08,
             wire_pins={"1", "2"},
             nets={"1": "+3V3", "2": "SCL"}),

        # ---------------- Pass-through stacking headers ----------------
        dict(ref="J1", lib="Connector_Generic:Conn_01x20", x=195.58, y=91.44,
             value="Pico 2 pins 1-20",
             fp="Connector_PinHeader_2.54mm:PinHeader_1x20_P2.54mm_Vertical", ds="~",
             ref_at=(195.58, 62.23), val_at=(195.58, 120.65),
             nets={"3": "GND", "6": "SDA", "7": "SCL", "8": "GND",
                   "13": "GND", "18": "GND"}),
        dict(ref="J2", lib="Connector_Generic:Conn_01x20", x=251.46, y=91.44,
             value="Pico 2 pins 21-40",
             fp="Connector_PinHeader_2.54mm:PinHeader_1x20_P2.54mm_Vertical", ds="~",
             ref_at=(251.46, 62.23), val_at=(251.46, 120.65),
             nets={"3": "GND", "8": "GND", "16": "+3V3", "18": "GND"}),
    ]

    for c in comps:
        sch.add_component(c)

    # Decoupling +3V3 rail (left of U1): U1.8 (86.36, 85.09) -> C1.1 -> C2.1 -> PWR_FLAG
    sch.route([("pt", 40.64, 85.09), ("pin", "U1", "8")],
              jcts=[("pt", 53.34, 85.09), ("pt", 71.12, 85.09)])
    sch.route([("pt", 71.12, 85.09), ("pin", "C1", "1")])
    sch.route([("pt", 53.34, 85.09), ("pin", "C2", "1")])
    sch.route([("pt", 53.34, 85.09), ("pt", 53.34, 81.28)])
    sch.pwr_counter += 1
    sch.power_symbol("power:+3V3", (53.34, 81.28), "+3V3", f"#PWR01{sch.pwr_counter:02d}",
                     val_offset=(0.0, -3.175))
    sch.flg_counter += 1
    sch.power_symbol("power:PWR_FLAG", (40.64, 85.09), "PWR_FLAG", f"#FLG0{sch.flg_counter}",
                     val_offset=(0.0, -3.81))

    # Decoupling + U1 GND bus (left of U1): U1.4 (86.36, 97.79) -> y=102.87 bus -> C1.2, C2.2, GND, PWR_FLAG
    sch.route([("pin", "U1", "4"), ("pt", 86.36, 102.87), ("pt", 40.64, 102.87)],
              jcts=[("pt", 53.34, 102.87), ("pt", 71.12, 102.87)])
    sch.route([("pin", "C1", "2"), ("pt", 71.12, 102.87), ("pt", 71.12, 106.68)])
    sch.route([("pin", "C2", "2"), ("pt", 53.34, 102.87)])
    sch.pwr_counter += 1
    sch.power_symbol("power:GND", (71.12, 106.68), "GND", f"#PWR01{sch.pwr_counter:02d}",
                     val_offset=(0.0, 3.81))
    sch.route([("pt", 40.64, 102.87), ("pt", 40.64, 106.68)])
    sch.flg_counter += 1
    sch.power_symbol("power:PWR_FLAG", (40.64, 106.68), "PWR_FLAG", f"#FLG0{sch.flg_counter}",
                     val_offset=(0.0, 2.54))

    # Pull-up +3V3 bar above R1 and R2
    sch.route([("pin", "R1", "1"), ("pt", 121.92, 71.12), ("pt", 139.70, 71.12), ("pin", "R2", "1")],
              jcts=[("pt", 121.92, 71.12)])
    sch.route([("pt", 121.92, 71.12), ("pt", 121.92, 68.58)])
    sch.pwr_counter += 1
    sch.power_symbol("power:+3V3", (121.92, 68.58), "+3V3", f"#PWR01{sch.pwr_counter:02d}",
                     val_offset=(0.0, -3.175))

    # I2C SDA and SCL routes from U1 to pull-ups R1/R2 (crossing-free)
    sch.route([("pin", "U1", "5"), ("pt", 121.92, 88.90), ("pin", "R1", "2")],
              label_at=(113.03, 88.90), label_net="SDA", label_left=False)
    sch.route([("pin", "U1", "6"), ("pt", 139.70, 93.98), ("pin", "R2", "2")],
              label_at=(113.03, 93.98), label_net="SCL", label_left=False)

    notes = [
        ("NOTES:", 25.4, 154.94),
        ("1. Pass-through stacking headers J1 (pins 1-20) and J2 (pins 21-40) mate with the Raspberry Pi Pico 2", 25.4, 160.02),
        ("   below and the Waveshare Pico-LCD-1.14 display above. All 40 pins are continuous through the stack.", 25.4, 165.10),
        ("2. The unit is powered via the Pico 2 USB port. The add-on taps 3V3 (Pin 36, J2.16) and GND to power", 25.4, 170.18),
        ("   U1 (RNG90-SSVDA-T) and 3.3k I2C0 pull-up resistors R1/R2 on GP4 (SDA, J1.6) and GP5 (SCL, J1.7).", 25.4, 175.26),
        ("3. Place local decoupling capacitors C1 (100nF) and C2 (1uF) immediately adjacent to U1 pin 8 (VCC).", 25.4, 180.34),
    ]
    for s, x, y in notes:
        sch.text(s, (x, y))

    return sch


def main():
    os.makedirs(OUT_DIR, exist_ok=True)
    sch = build()
    fails = sch.lint()
    if fails:
        print(f"LINT FAILED ({fails}) - not writing files", file=sys.stderr)
        sys.exit(1)
    out = os.path.join(OUT_DIR, f"{PROJECT}.kicad_sch")
    with open(out, "w") as f:
        f.write(sch.render())
    pro = {
        "board": {"3dviewports": []},
        "boards": [],
        "cvpcb": {"equivalence_files": []},
        "libraries": {"pinned_footprint_libs": [], "pinned_symbol_libs": []},
        "meta": {"filename": f"{PROJECT}.kicad_pro", "version": 1},
        "net_settings": {"classes": []},
        "pcbnew": {},
        "schematic": {"legacy_lib_dir": "", "legacy_lib_list": []},
        "sheets": [[U(SHEET_UUID_KEY), ""]],
        "text_variables": {},
    }
    with open(os.path.join(OUT_DIR, f"{PROJECT}.kicad_pro"), "w") as f:
        json.dump(pro, f, indent=2)
    lib = ["(kicad_symbol_lib (version 20220914) (generator kicad_symbol_editor)"]
    for full, (raw, _) in CUSTOM.items():
        short = full.split(":", 1)[1]
        lib.append(raw.replace(f'(symbol "{full}"', f'(symbol "{short}"', 1))
    lib.append(")\n")
    with open(os.path.join(OUT_DIR, f"{PROJECT}.kicad_sym"), "w") as f:
        f.write("\n".join(lib))
    sym_table = (
        '(sym_lib_table\n'
        '  (version 7)\n'
        '  (lib (name "xorbit_pi")(type "KiCad")(uri "${KIPRJMOD}/xorbit-pi.kicad_sym")(options "")(descr "xorbit-pi project symbols"))\n'
        ')\n'
    )
    with open(os.path.join(OUT_DIR, "sym-lib-table"), "w") as f:
        f.write(sym_table)
    print(f"wrote {out}", file=sys.stderr)


if __name__ == "__main__":
    main()
