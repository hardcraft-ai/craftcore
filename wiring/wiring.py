#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Hardcraft wiring: draw and check how modules are wired to a controller, from a wiring.toml (see README.md).

    python3 wiring.py BUILD/wiring.toml [--modules DIR ...] [--schematic] [--date YYYY-MM-DD]

Writes wiring.svg (the wiring map), wiring.md (the connection table and the checks) and wiring.scene.json (the same
build in 3D, for viewer/) beside wiring.toml, and with
--schematic a KiCad schematic in schematic/ made with pcbcraft. Exit code 1 if a check found an error.
"""
import argparse
import base64
import datetime
import json
import math
import os
import re
import subprocess
import sys
import textwrap
import tomllib
from html import escape

HERE = os.path.dirname(os.path.abspath(__file__))
VERSION = "1"

# The ten colours of a rainbow jumper ribbon, each with one meaning
WIRE = {
    "brown": "#8a5a2b", "red": "#d7263d", "orange": "#f08a24", "yellow": "#efbe1d", "green": "#24945a",
    "blue": "#2f6fdf", "purple": "#8e44ad", "grey": "#8d949b", "white": "#ffffff", "black": "#22262b",
}
KIND_WIRE = {"5v": "red", "3v3": "orange", "gnd": "black", "clock": "yellow", "data": "blue", "tx": "green",
             "rx": "white", "out": "purple", "in": "grey", "select": "brown"}
KIND_TEXT = {"5v": "5 V", "3v3": "3.3 V", "gnd": "ground", "clock": "clock", "data": "two-way data",
             "tx": "out of the controller", "rx": "into the controller", "out": "output", "in": "input",
             "select": "select / word clock"}

PAPER, INK, FAINT = "#f7f3ea", "#22262b", "#8b8578"
SANS = "'Inter','Helvetica Neue',Helvetica,Arial,sans-serif"
MONO = "'JetBrains Mono','SF Mono',Menlo,Consolas,monospace"
S = 7.0                 # px per mm on the controller
P = 2.54 * S            # pin pitch, px
LANE = 15               # lane spacing in the channel
CARD_H = 124
PS = 4.6                # px per mm in a module's picture: one scale for all, so that they tell apart by size too


class Fail(Exception):
    pass


# ---------------------------------------------------------------------------------------------------- the data
def load_module(mid, dirs):
    for d in dirs:
        f = os.path.join(d, mid, "module.toml")
        if not os.path.exists(f):
            f = os.path.join(d, mid + ".toml")
        if os.path.exists(f):
            with open(f, "rb") as fh:
                m = tomllib.load(fh)
            m["_file"] = f
            m["_pins"] = [dict(p, connector=c["name"], cable=c.get("cable", False), ctype=c.get("type", "header"),
                               edge=c.get("edge")) for c in m.get("connector", []) for p in c["pins"]]
            return m
    raise Fail(f"module {mid}: no {mid}.toml in " + ", ".join(dirs))


def net_kind(net, ctrl_pin):
    if net.get("kind"):
        return net["kind"]
    fn = (net.get("fn") or "").lower()
    if fn.endswith(".tx"): return "tx"
    if fn.endswith(".rx"): return "rx"
    if fn.endswith(".scl") or fn.endswith(".sck"): return "clock"
    if fn.endswith(".sda"): return "data"
    if fn.startswith("pwm"): return "out"
    n = net["name"].upper()
    if "GND" in n: return "gnd"
    if n in ("3V3", "+3V3", "3.3V", "VDD"): return "3v3"
    if n in ("5V", "+5V", "VBUS", "VSYS", "VIN"): return "5v"
    if re.search(r"SCL|SCK|BCLK|CLK", n): return "clock"
    if re.search(r"SDA|DQ|1WIRE|DIO", n): return "data"
    if re.search(r"(_TX|MOSI|TXD)$", n): return "tx"
    if re.search(r"(_RX|MISO|RXD)$", n): return "rx"
    if re.search(r"LRCL|WS|CS|SEL|ADDR", n): return "select"
    if re.search(r"PWM|LED|IR_TX|DRIVE", n): return "out"
    return "in"


def resolve(build, dirs):
    parts = {}
    for pid, p in build["part"].items():
        parts[pid] = dict(p, id=pid, m=load_module(p["module"], dirs))
    ctrl = build.get("controller") or next(k for k, v in parts.items() if v["m"].get("controller"))
    if ctrl not in parts:
        raise Fail(f"controller {ctrl} is not among the parts")
    nets = []
    for net in build.get("net", []):
        ends = []
        for ref in net["pins"]:
            pid, _, pin = ref.partition(".")
            if pid not in parts:
                raise Fail(f"net {net['name']}: no part {pid}")
            pins = parts[pid]["m"]["_pins"]
            hit = [q for q in pins if str(q["n"]) == pin] or [q for q in pins if q["name"].upper() == pin.upper()]
            if not hit:
                raise Fail(f"net {net['name']}: {parts[pid]['m']['name']} has no pin {pin}")
            if len(hit) > 1:
                raise Fail(f"net {net['name']}: {pid}.{pin} is {len(hit)} pins ({', '.join(str(q['n']) for q in hit)}): "
                           f"name one by its number")
            ends.append((pid, hit[0]))
        cp = [q for pid, q in ends if pid == ctrl]
        kind = net_kind(net, cp[0] if cp else None)
        n = dict(net, ends=ends, kind=kind, wire=KIND_WIRE[kind])
        n["colour_name"], n["cable"] = net_wire(n)
        nets.append(n)
    return parts, ctrl, nets


# ---------------------------------------------------------------------------------------------------- checks
def volts_of(net, parts, ctrl):
    """A net's voltage: the controller pin's own, or, for a pin driven high, the controller's logic level. The kind
    "3v3" is the controller's low supply, whatever its voltage (3.0 V on an nRF52 DK)."""
    for pid, q in net["ends"]:
        if pid == ctrl and q.get("volts"):
            return q["volts"]
    return {"5v": 5.0, "3v3": parts[ctrl]["m"].get("io", 3.3)}.get(net["kind"])


def check(parts, ctrl, nets):
    errors, warnings, infos = [], [], []
    used = {}
    for net in nets:
        for pid, q in net["ends"]:
            key = (pid, q["n"])
            if key in used:
                errors.append(f"{parts[pid]['m']['name']} pin {q['n']} {q['name']} is on {used[key]} and {net['name']}")
            used[key] = net["name"]
    cm = parts[ctrl]["m"]
    ctrl_io = cm.get("io", 3.3)
    supply_of = {}
    for net in nets:
        v = volts_of(net, parts, ctrl)
        for pid, q in net["ends"]:
            if pid == ctrl:
                if net.get("fn") and net["fn"] not in q.get("fn", []):
                    errors.append(f"{net['name']}: {q['name']} cannot be {net['fn']} (it can be {', '.join(q.get('fn', [])) or 'nothing'})")
                continue
            if q["kind"] == "supply":
                src_pin = next((qq for e, qq in net["ends"] if e == ctrl), None)
                ma = parts[pid]["m"].get("supply_ma", 5)
                if src_pin and src_pin["kind"] == "io" and ma > 12:
                    errors.append(f"{parts[pid]['m']['name']} draws about {ma} mA, more than a GPIO pin gives (12 mA)")
                lo, hi = parts[pid]["m"].get("supply", [0, 99])
                if v is None:
                    warnings.append(f"{net['name']} feeds {parts[pid]['m']['name']} but its voltage is unknown")
                elif not lo <= v <= hi:
                    errors.append(f"{parts[pid]['m']['name']} takes {lo}-{hi} V but {net['name']} is {v} V")
                else:
                    supply_of[pid] = v
            if q["kind"] == "ground" and net["kind"] != "gnd":
                errors.append(f"{parts[pid]['m']['name']} {q['name']} is a ground pin on {net['name']}")
    for pid, p in parts.items():
        if pid == ctrl:
            continue
        m = p["m"]
        io = m.get("io", 3.3)
        if io == "supply":
            io = supply_of.get(pid)
        # A board with a supply of its own (own_supply = true: its USB) needs no supply wire, only a ground; and one
        # of its ground pins wired is enough, they are one ground on the board
        own = p.get("own_supply", False)
        grounded = any((pid, q["n"]) in used for q in m["_pins"] if q["kind"] == "ground")
        for q in m["_pins"]:
            if (pid, q["n"]) not in used:
                if (q["kind"] == "supply" and own) or (q["kind"] == "ground" and grounded):
                    infos.append(f"{m['name']} {q['name']} is left open")
                elif q["kind"] in ("supply", "ground"):
                    errors.append(f"{m['name']} {q['name']} is not connected")
                elif q["kind"] != "nc":
                    infos.append(f"{m['name']} {q['name']} is left open")
            elif q["kind"] not in ("supply", "ground") and io and io > ctrl_io + 0.3:
                warnings.append(f"{m['name']} {q['name']} works at {io} V logic, the controller at {ctrl_io} V")
        if m.get("verified", "no") == "no":
            warnings.append(f"{p.get('label', m['name'])}: pin order not checked against a real module "
                            f"({m.get('verified_note', 'no source')}). Check the print, then set verified")
    # supply budget on the controller's regulator
    for net in nets:
        for pid, q in net["ends"]:
            if pid == ctrl and q.get("max_ma"):
                ma = sum(parts[e]["m"].get("supply_ma", 5) for e, qq in net["ends"] if e != ctrl and qq["kind"] == "supply")
                (warnings if ma > q["max_ma"] else infos).append(
                    f"{net['name']}: about {ma} mA of {q['max_ma']} mA the controller's {q['name']} gives")
    # I2C addresses on one bus
    for net in nets:
        if net["kind"] == "data" and "i2c" in (net.get("fn") or net["name"].lower()):
            seen = {}
            for pid, q in net["ends"]:
                for a in parts[pid]["m"].get("i2c", [])[:1]:
                    if a in seen:
                        errors.append(f"{net['name']}: {seen[a]} and {parts[pid]['m']['name']} both answer at {a}")
                    seen[a] = parts[pid]["m"]["name"]
    return errors, warnings, infos


# ---------------------------------------------------------------------------------------------------- drawing
def t(x, y, s, size=11, w=400, fill=INK, anchor="start", font=SANS, rot=None, extra=""):
    tr = f' transform="rotate({rot} {x:.1f} {y:.1f})"' if rot is not None else ""
    return (f'<text x="{x:.1f}" y="{y:.1f}" font-family="{font}" font-size="{size}" font-weight="{w}" '
            f'fill="{fill}" text-anchor="{anchor}"{tr}{extra}>{escape(str(s))}</text>')


def rounded(pts, r=8):
    """A polyline of horizontal and vertical segments with rounded corners."""
    d = f"M{pts[0][0]:.1f},{pts[0][1]:.1f}"
    for i in range(1, len(pts) - 1):
        (x0, y0), (x1, y1), (x2, y2) = pts[i - 1], pts[i], pts[i + 1]
        l1, l2 = abs(x1 - x0) + abs(y1 - y0), abs(x2 - x1) + abs(y2 - y1)
        rr = min(r, l1 / 2, l2 / 2)
        ax = x1 - (x1 - x0) / (l1 or 1) * rr; ay = y1 - (y1 - y0) / (l1 or 1) * rr
        bx = x1 + (x2 - x1) / (l2 or 1) * rr; by = y1 + (y2 - y1) / (l2 or 1) * rr
        d += f" L{ax:.1f},{ay:.1f} Q{x1:.1f},{y1:.1f} {bx:.1f},{by:.1f}"
    return d + f" L{pts[-1][0]:.1f},{pts[-1][1]:.1f}"


def stroke(d, colour, under=PAPER):
    out = f'<path d="{d}" fill="none" stroke="{under}" stroke-width="11" stroke-linecap="round" stroke-linejoin="round"/>'
    if colour == WIRE["white"]:
        out += f'<path d="{d}" fill="none" stroke="#8d949b" stroke-width="7" stroke-linecap="round" stroke-linejoin="round"/>'
        return out + f'<path d="{d}" fill="none" stroke="#ffffff" stroke-width="4.2" stroke-linecap="round" stroke-linejoin="round"/>'
    return out + f'<path d="{d}" fill="none" stroke="{colour}" stroke-width="5.5" stroke-linecap="round" stroke-linejoin="round"/>'


def station(x, y, colour, big=False):
    r = 5.5 if big else 4.2
    ring = "#8d949b" if colour == WIRE["white"] else colour
    return f'<circle cx="{x:.1f}" cy="{y:.1f}" r="{r}" fill="#fff" stroke="{ring}" stroke-width="{3 if big else 2.6}"/>'


def draw_controller(m, x0, y0, used, netcol):
    """The controller seen from the top; returns (svg, {pin number: (x, y)})."""
    w, h = m["size"][0] * S, m["size"][1] * S
    o = [f'<g class="controller">',
         f'<rect x="{x0:.1f}" y="{y0:.1f}" width="{w:.1f}" height="{h:.1f}" rx="7" fill="{m.get("colour", "#1d6b45")}"/>',
         f'<rect x="{x0 + 3:.1f}" y="{y0 + 3:.1f}" width="{w - 6:.1f}" height="{h - 6:.1f}" rx="5" fill="none" stroke="#ffffff" stroke-opacity=".12"/>']
    # USB at the left, the processor, the radio and its antenna at the right: landmarks to hold the board by
    o.append(f'<rect x="{x0 - 20:.1f}" y="{y0 + h / 2 - 28:.1f}" width="26" height="56" rx="3" fill="#c9ccd1" stroke="#9aa0a6"/>')
    o.append(t(x0 - 4, y0 + h / 2 + 3.5, "USB", 9, 700, "#4b5157", "middle", rot=-90))
    cy0 = y0 + h / 2
    o.append(f'<rect x="{x0 + 0.40 * w:.1f}" y="{cy0 - 13:.1f}" width="48" height="26" rx="2" fill="#17191c"/>')
    o.append(t(x0 + 0.40 * w + 24, cy0 + 3.5, m.get("chip", "RP2040"), 8.5, 700, "#9aa0a6", "middle", MONO))
    o.append(f'<rect x="{x0 + 0.60 * w:.1f}" y="{cy0 - 13:.1f}" width="70" height="26" rx="3" fill="#d6d9dd" stroke="#a7adb3"/>')
    o.append(t(x0 + 0.60 * w + 35, cy0 + 4.5, m["name"], 11, 800, "#5c636a", "middle"))
    pos = {}
    for c in m.get("connector", []):
        pins = c["pins"]
        top = c.get("edge", "top") == "top"
        span = (len(pins) - 1) * P
        cy = y0 + (1.61 * S if top else h - 1.61 * S)
        for i, q in enumerate(pins):
            cx = x0 + (w - span) / 2 + i * P
            pos[q["n"]] = (cx, cy)
            on = q["n"] in used
            col = netcol.get(q["n"])
            o.append(f'<circle cx="{cx:.1f}" cy="{cy:.1f}" r="4.6" fill="#d9b44a"/>'
                     f'<circle cx="{cx:.1f}" cy="{cy:.1f}" r="2" fill="#5c4a14"/>')
            ly = cy + (11 if top else -11)
            label = f"{q['n']} {q['name']}"
            o.append(t(cx + 3.5, ly, label, 8.6 if on else 8, 700 if on else 400, "#ffffff", "end" if top else "start",
                       MONO, rot=-90, extra='' if on else ' fill-opacity=".45"'))
    o.append("</g>")
    return "".join(o), pos


def card_width(m):
    if is_board(m):
        return m["size"][0] * S
    return max(len(m["_pins"]) * P + 30, 132, picture(m, False)[1] + 16)


def fit(s, px, size):
    n = int(px / (size * 0.58))
    return s if len(s) <= n else s[:max(1, n - 1)].rstrip(" ,·") + "…"


def card_pins(m, below):
    """Pins left to right as drawn, seen from the top: a connector whose pin 1 is at the right (dir = "-x") runs
    backwards, and a card below the controller is turned round, so its order reverses again."""
    pins = list(m["_pins"])
    if any(c.get("dir") == "-x" for c in m.get("connector", [])):
        pins.reverse()
    return list(reversed(pins)) if below else pins


def pin_dx(m, i):
    w = card_width(m)
    return (w - (len(m["_pins"]) - 1) * P) / 2 + i * P


def is_board(m):
    """A board with a row of pins along each long edge (a Pico, a LoRa-E5 mini) is drawn as it is, to the controller's
    scale, and not as a card with all its pins in one row."""
    edges = [c.get("edge") for c in m.get("connector", [])]
    return "top" in edges and "bottom" in edges and all(c.get("dir", "x") in ("x", "-x") for c in m["connector"])


def card_h(m):
    return m["size"][1] * S if is_board(m) else CARD_H


def board_flipped(m, below):
    """The row with the wires (m["_near"], set when the sides are known) faces the controller: the board is turned
    half a turn when that is not the row at that edge already."""
    near = m.get("_near") or ("top" if below else "bottom")
    return (near == "top") != below


def board_pins(m, below):
    """A board's pins where they are on its card: [(pin, x, y, near)], x and y from the card's top left corner."""
    w, h = m["size"][0] * S, m["size"][1] * S
    flip = board_flipped(m, below)
    out = []
    for c in m["connector"]:
        top = c.get("edge") == "top"
        n = len(c["pins"])
        pitch = c.get("pitch", 2.54) * S * (-1 if c.get("dir") == "-x" else 1)
        if c.get("pos"):
            x1, y1 = c["pos"][0] * S, h - c["pos"][1] * S
        else:
            x1, y1 = (w - (n - 1) * pitch) / 2, (1.61 * S if top else h - 1.61 * S)
        for i, q in enumerate(c["pins"]):
            x, y = x1 + i * pitch, y1
            if flip:
                x, y = w - x, h - y
            out.append((q, x, y, (y < h / 2) == below))
    return out


def card_slots(m, below):
    """Where each pin's wire leaves the card: [(pin, x from the card's left edge)]. On a board the far row's wires
    leave between the pins of the near row."""
    if is_board(m):
        return [(q, x if near else x + P / 2) for q, x, y, near in board_pins(m, below)]
    return [(q, pin_dx(m, i)) for i, q in enumerate(card_pins(m, below))]


def picture(m, below):
    """The module seen from above, its pins left to right as on the card: (svg around 0,0 to w,h, w, h). A photograph in
    the module's folder (photo-top.jpg or .png: your own, square to the board, the component side up) is taken before the
    drawing made from its numbers."""
    import wiring3d
    b = wiring3d._board(m)
    w, h = b["size"]
    conns = wiring3d._connectors(m, b)
    ends = [q for c in conns if not c["unused"] for q in c["pins"]]
    if len(ends) < 2:
        return "", 0, 0
    has_photo = any(os.path.exists(os.path.join(os.path.dirname(m["_file"]), "photo-top." + x)) for x in ("jpg", "png"))
    if is_board(m):
        if not has_photo:               # the card is the board's drawing already
            return "", 0, 0
        a = 180 if board_flipped(m, below) else 0
    else:
        # the angle that brings the way from the first pin to the last to point right (or left, where the card is reversed)
        dx, dy = ends[-1]["x"] - ends[0]["x"], ends[-1]["y"] - ends[0]["y"]
        turned = [q["n"] for q in card_pins(m, below)] != [q["n"] for q in m["_pins"]]
        a = round(math.degrees(math.atan2(dy, dx)) / 90) * 90 + (180 if turned else 0)      # clockwise on the page, y down
        a %= 360
    out = max([0] + [max(-q["x"], -q["y"], q["x"] - w, q["y"] - h) + 1 for q in ends])     # legs beyond the board's edge
    W, H = (h, w) if a % 180 else (w, h)
    H += 2 * out
    y = lambda v: h - v                                 # the board's y runs up, the page's down
    o = [f'<g transform="scale({PS}) translate({W / 2:.2f} {H / 2:.2f}) rotate({a}) translate({-w / 2:.2f} {-h / 2:.2f})">']
    photo = next((p for p in (os.path.join(os.path.dirname(m["_file"]), "photo-top." + x) for x in ("jpg", "png")) if os.path.exists(p)), None)
    if photo:
        with open(photo, "rb") as fh:
            data = base64.b64encode(fh.read()).decode()
        o.append(f'<image width="{w}" height="{h}" preserveAspectRatio="xMidYMid slice" href="data:image/{"png" if photo.endswith("png") else "jpeg"};base64,{data}"/>')
    else:
        o.append(f'<rect width="{w}" height="{h}" rx="{min(w, h) * .05:.2f}" fill="{b["colour"]}" stroke="#000" stroke-opacity=".35" stroke-width=".2"/>')
        for q in b["holes"]:
            o.append(f'<circle cx="{q["x"]:.2f}" cy="{y(q["y"]):.2f}" r="{q.get("d", 2.2) / 2:.2f}" fill="{PAPER}" stroke="#d8b463" stroke-width=".4"/>')
        for q in m.get("part3d", []):
            pw, ph, px, py = q.get("w", 2), q.get("h", 2), q["x"], y(q["y"])
            o.append(f'<rect x="{px - pw / 2:.2f}" y="{py - ph / 2:.2f}" width="{pw:.2f}" height="{ph:.2f}" rx=".3" fill="{q.get("colour", "#222")}" '
                     f'stroke="#000" stroke-opacity=".3" stroke-width=".12"/>')
            size = min(ph * .6, pw / max(len(q.get("what", "")), 1) / .62, 2.2)
            if q.get("what") and size * PS >= 4.5 and not (a % 180):
                c = q.get("colour", "#222222").lstrip("#")
                light = sum(int(c[i:i + 2], 16) for i in (0, 2, 4)) > 380 if len(c) == 6 else False
                o.append(t(px, py + size * .35, q["what"], round(size, 2), 600, "#22262b" if light else "#ffffff", "middle", MONO,
                           rot=180 if a == 180 else None))
        wires = {q["n"]: q.get("wire") or KIND_WIRE.get({"supply": "3v3", "ground": "gnd"}.get(q.get("kind"), q.get("kind")), "grey") for q in m["_pins"]}
        for c in conns:
            r = min(c["pitch"] * .34, .9)
            for q in c["pins"]:
                o.append(f'<rect x="{q["x"] - r:.2f}" y="{y(q["y"]) - r:.2f}" width="{2 * r:.2f}" height="{2 * r:.2f}" rx=".25" '
                         f'fill="{"#d8b463" if c["unused"] else WIRE[wires.get(q["n"], "grey")]}" stroke="#d8b463" stroke-width=".3"/>')
    o.append("</g>")
    return "".join(o), W * PS, H * PS


def draw_board_card(p, x0, y0, wired, below, netcol):
    """A two-row board as a part: drawn as the controller is, seen from the top, the wired row towards the controller."""
    m = p["m"]
    w, h = m["size"][0] * S, m["size"][1] * S
    unchecked = m.get("verified", "no") == "no"
    edge = ' stroke="#e0a020" stroke-width="2.5" stroke-dasharray="7 5"' if unchecked else ""
    flip = board_flipped(m, below)
    o = [f'<g class="module">',
         f'<rect x="{x0:.1f}" y="{y0:.1f}" width="{w:.1f}" height="{h:.1f}" rx="7" fill="{m.get("colour", "#333")}"{edge}/>',
         f'<rect x="{x0 + 3:.1f}" y="{y0 + 3:.1f}" width="{w - 6:.1f}" height="{h - 6:.1f}" rx="5" fill="none" stroke="#ffffff" stroke-opacity=".12"/>']
    pic, pw, ph = picture(m, below)
    if pic:
        o.append(f'<g transform="translate({x0 + (w - pw) / 2:.1f} {y0 + h + (24 if unchecked else 10) if below else y0 - ph - (14 if unchecked else 10):.1f})">{pic}</g>')
    if m.get("usb") in ("left", "right"):
        ux = x0 - 20 if (m["usb"] == "left") != flip else x0 + w - 6
        o.append(f'<rect x="{ux:.1f}" y="{y0 + h / 2 - 28:.1f}" width="26" height="56" rx="3" fill="#c9ccd1" stroke="#9aa0a6"/>')
        o.append(t(ux + 16, y0 + h / 2 + 3.5, "USB", 9, 700, "#4b5157", "middle", rot=-90))
    # the texts are drawn last and with an edge of the board's colour: a wire to the far row may pass under them
    halo = f' paint-order="stroke" stroke="{m.get("colour", "#333")}" stroke-width="3.5" stroke-linejoin="round"'
    texts = [t(x0 + w / 2, y0 + h / 2 + 1, fit(p.get("label", m["name"]), w - 60, 13), 13, 700, "#ffffff", "middle", extra=halo),
             t(x0 + w / 2, y0 + h / 2 + 16, fit(m.get("what", ""), w - 60, 9.5), 9.5, 400, "#e3ece6", "middle", extra=halo)]
    if unchecked:
        by = y0 + h - 8 if below else y0 - 9
        o.append(f'<rect x="{x0 + w - 74:.1f}" y="{by:.1f}" width="66" height="17" rx="8.5" fill="#e0a020"/>')
        o.append(t(x0 + w - 41, by + 12, "check pins", 9, 700, "#22262b", "middle"))
    pos, far = {}, []
    y_edge = y0 if below else y0 + h
    for q, x, y, near in board_pins(m, below):
        cx, cy = x0 + x, y0 + y
        on = q["n"] in wired
        o.append(f'<circle cx="{cx:.1f}" cy="{cy:.1f}" r="4.6" fill="#d9b44a"/><circle cx="{cx:.1f}" cy="{cy:.1f}" r="2" fill="#5c4a14"/>')
        upper = y < h / 2
        texts.append(t(cx + 3.5, cy + (11 if upper else -11), q["name"], 8.6 if on else 8, 700 if on else 400,
                       "#ffffff" if on else "#a9c4b4", "end" if upper else "start", MONO, rot=-90, extra=halo))
        if near or not on:
            pos[q["n"]] = (cx, cy)
        else:
            # a wire to the far row crosses the board, between the pins of the near row
            xo, turn = cx + P / 2, cy + (-9 if below else 9)
            pos[q["n"]] = (xo, y_edge)
            col = netcol.get(q["n"], WIRE["grey"])
            far.append(stroke(rounded([(cx, cy), (cx, turn), (xo, turn), (xo, y_edge)], 5), col, m.get("colour", "#333")) + station(cx, cy, col))
    o += far + texts
    o.append("</g>")
    return "".join(o), pos, w


def draw_card(p, x0, y0, wired, below, netcol=None):
    m = p["m"]
    if is_board(m):
        return draw_board_card(p, x0, y0, wired, below, netcol or {})
    w = card_width(m)
    unchecked = m.get("verified", "no") == "no"
    edge = ' stroke="#e0a020" stroke-width="2.5" stroke-dasharray="7 5"' if unchecked else ""
    o = [f'<g class="module">',
         f'<rect x="{x0:.1f}" y="{y0:.1f}" width="{w:.1f}" height="{CARD_H}" rx="10" fill="{m.get("colour", "#333")}"{edge}/>']
    pic, pw, ph = picture(m, below)
    if pic:
        o.append(f'<g transform="translate({x0 + (w - pw) / 2:.1f} {y0 + CARD_H + (24 if unchecked else 10) if below else y0 - ph - (14 if unchecked else 10):.1f})">{pic}</g>')
    ty = y0 + (58 if below else 0)
    o += [t(x0 + 13, ty + 23, p.get("label", m["name"]), 14, 700, "#ffffff"),
          t(x0 + 13, ty + 39, fit(m.get("what", ""), w - 22, 10.5), 10.5, 400, "#ffffff", extra=' fill-opacity=".8"')]
    meta = []
    if m.get("i2c"): meta.append("I²C " + "/".join(m["i2c"]))
    if m.get("supply"): meta.append(f"{m['supply'][0]:g}–{m['supply'][1]:g} V")
    o.append(t(x0 + 13, ty + 54, fit(" · ".join(meta), w - 22, 9.5 * 1.08), 9.5, 400, "#ffffff", font=MONO, extra=' fill-opacity=".7"'))
    if unchecked:
        by = y0 + CARD_H - 8 if below else y0 - 9
        o.append(f'<rect x="{x0 + w - 74:.1f}" y="{by:.1f}" width="66" height="17" rx="8.5" fill="#e0a020"/>')
        o.append(t(x0 + w - 41, by + 12, "check pins", 9, 700, "#22262b", "middle"))
    pins = card_pins(m, below)
    span = (len(pins) - 1) * P
    band_y = y0 + 10 if below else y0 + CARD_H - 32
    o.append(f'<rect x="{x0 + (w - span) / 2 - 11:.1f}" y="{band_y:.1f}" width="{span + 22:.1f}" height="22" rx="4" fill="#000" fill-opacity=".28"/>')
    pos = {}
    for i, q in enumerate(pins):
        cx = x0 + (w - span) / 2 + i * P
        cy = y0 if below else y0 + CARD_H
        pos[q["n"]] = (cx, cy)
        if below:
            o.append(t(cx + 3.5, band_y + 26, q["name"], 9, 700, "#ffffff", "end", MONO, rot=-90))
        else:
            o.append(t(cx + 3.5, band_y - 4, q["name"], 9, 700, "#ffffff", "start", MONO, rot=-90))
        if q["n"] not in wired:
            o.append(f'<circle cx="{cx:.1f}" cy="{cy:.1f}" r="3.4" fill="none" stroke="#ffffff" stroke-opacity=".5" stroke-width="1.5"/>')
    o.append("</g>")
    return "".join(o), pos, w


def lanes_for(spans, gap=14):
    """Left-edge channel routing: each span gets the lowest lane where it does not touch another."""
    order = sorted(range(len(spans)), key=lambda i: spans[i][0])
    ends, lane = [], [0] * len(spans)
    for i in order:
        a, b = spans[i]
        for k, e in enumerate(ends):
            if a > e + gap:
                lane[i] = k
                ends[k] = b
                break
        else:
            lane[i] = len(ends)
            ends.append(b)
    return lane, len(ends)


def net_wire(net):
    """A net from a module with its own cable takes the cable's colour, end to end."""
    if len(net["ends"]) == 2:
        for pid, q in net["ends"]:
            if q.get("cable") and q.get("wire"):
                return q["wire"], q["ctype"]
    return net["wire"], None


def draw(build, parts, ctrl, nets, checks, src):
    cm = parts[ctrl]["m"]
    cw, ch = cm["size"][0] * S, cm["size"][1] * S
    used_ctrl = {q["n"] for n in nets for pid, q in n["ends"] if pid == ctrl}
    _, cpos0 = draw_controller(cm, 0, 0, used_ctrl, {})
    top_pins = {q["n"] for c in cm["connector"] if c.get("edge", "top") == "top" for q in c["pins"]}
    # Which side each module sits: where its controller pins are
    side = {}
    for pid in parts:
        if pid == ctrl:
            continue
        cn = [q["n"] for n in nets if any(e == pid for e, _ in n["ends"]) for e, q in n["ends"] if e == ctrl]
        up = sum(1 for n in cn if n in top_pins)
        side[pid] = parts[pid].get("side") or ("above" if up >= len(cn) - up else "below")
    # A two-row board turns the row with most of its wires towards the controller
    for pid in side:
        m = parts[pid]["m"]
        if is_board(m):
            n_edge = {"top": 0, "bottom": 0}
            for net in nets:
                for e, q in net["ends"]:
                    if e == pid and q.get("edge") in n_edge:
                        n_edge[q["edge"]] += 1
            natural = "top" if side[pid] == "below" else "bottom"
            other = "bottom" if natural == "top" else "top"
            m["_near"] = other if n_edge[other] > n_edge[natural] else natural
    for net in nets:
        sides = {side[e] for e, _ in net["ends"] if e != ctrl}
        cs = {"above" if q["n"] in top_pins else "below" for e, q in net["ends"] if e == ctrl}
        if len(sides | cs) > 1:
            # a supply or ground from the controller's other row: one module and one controller pin, drawn around
            # the controller's right end
            mods = [e for e, _ in net["ends"] if e != ctrl]
            if len(net["ends"]) != 2 or len(mods) != 1:
                raise Fail(f"net {net['name']} has ends on both sides of the controller: give each side its own net")
            net["cross"] = True
            net["side"] = side[mods[0]]
            continue
        net["side"] = (sides | cs).pop()

    # Cards: each where most of its wires drop straight onto the controller pin they go to
    card_x = {}
    for sd in ("above", "below"):
        mods = [p for p in parts if p != ctrl and side[p] == sd]
        want = {}
        for pid in mods:
            m = parts[pid]["m"]
            slot = {q["n"]: dx for q, dx in card_slots(m, sd == "below")}
            votes = {}
            for net in nets:
                if len(net["ends"]) != 2:
                    continue
                (a, qa), (b, qb) = net["ends"]
                if {a, b} != {pid, ctrl}:
                    continue
                qm, qc = (qa, qb) if a == pid else (qb, qa)
                off = round(cpos0[qc["n"]][0] - slot[qm["n"]], 1)
                votes[off] = votes.get(off, 0) + 1
            want[pid] = max(votes, key=lambda k: (votes[k], -k)) if votes else 0.0
        x_end = -1e9
        for pid in sorted(mods, key=lambda p: want[p]):
            x = max(want[pid], x_end + 18)
            card_x[pid] = x
            x_end = x + card_width(parts[pid]["m"])
        if mods:
            shift = sum(want[p] - card_x[p] for p in mods) / len(mods)
            for p in mods:
                card_x[p] += shift
    min_x = min([0.0] + list(card_x.values()))
    ox = 70 - min_x

    # Positions of every pin, then lanes for the wires that cannot drop straight
    px = {}
    for pid, x in card_x.items():
        m = parts[pid]["m"]
        for q, dx in card_slots(m, side[pid] == "below"):
            px[(pid, q["n"])] = x + ox + dx
    for n in cpos0:
        px[(ctrl, n)] = cpos0[n][0] + ox
    lane_of, n_lanes = {}, {}
    for sd in ("above", "below"):
        idx = [i for i, net in enumerate(nets) if net["side"] == sd]
        bent = []
        for i in idx:
            xs = [px[(e, q["n"])] for e, q in nets[i]["ends"]]
            nets[i]["straight"] = not nets[i].get("cross") and len(xs) == 2 and abs(xs[0] - xs[1]) < 0.6
            if not nets[i]["straight"]:
                bent.append(i)
        # Ribbons: a wire running right takes a lane further from the controller the further right it starts, a wire
        # running left the further left it starts; then no two wires of a ribbon cross.
        def card_end(i):
            e = [px[(e_, q["n"])] for e_, q in nets[i]["ends"] if e_ != ctrl]
            c = [px[(e_, q["n"])] for e_, q in nets[i]["ends"] if e_ == ctrl]
            return (e[0] if e else min(c)), (c[0] if c else max(e))
        right_ = sorted([i for i in bent if card_end(i)[1] >= card_end(i)[0]], key=lambda i: card_end(i)[0])
        left_ = sorted([i for i in bent if card_end(i)[1] < card_end(i)[0]], key=lambda i: -card_end(i)[0])
        span = lambda i: (min(card_end(i)), max(card_end(i)))
        clash = any(span(a)[0] <= span(b)[1] + 14 and span(b)[0] <= span(a)[1] + 14 for a in right_ for b in left_)
        for k_, i in enumerate(right_):
            lane_of[i] = k_
        for k_, i in enumerate(left_):
            lane_of[i] = k_ + (len(right_) if clash else 0)
        k = max([lane_of[i] + 1 for i in bent], default=0)
        n_lanes[sd] = k
    # the wires around the controller: a lane of their own on the controller's other side, and a column to its right
    lane_far, col_of = {}, {}
    for i, net in enumerate(nets):
        if net.get("cross"):
            far = "below" if net["side"] == "above" else "above"
            lane_far[i] = n_lanes[far]
            n_lanes[far] += 1
            col_of[i] = len(col_of)
    ctrl_right = ox + cw + 24
    has = {sd: any(side[p] == sd for p in side) for sd in ("above", "below")}
    chan = {sd: max(64, 40 + n_lanes[sd] * LANE) for sd in ("above", "below")}
    y = 110
    card_y = {}
    tall = {sd: max([picture(parts[q]["m"], sd == "below")[2] for q in side if side[q] == sd], default=0) for sd in ("above", "below")}
    high = {sd: max([card_h(parts[q]["m"]) for q in side if side[q] == sd], default=CARD_H) for sd in ("above", "below")}
    if has["above"]:
        y += tall["above"] + 14
        card_y["above"] = y
        y += high["above"] + chan["above"]
    elif n_lanes["above"]:
        y += chan["above"]
    ctrl_y = y
    y += ch
    if has["below"]:
        y += chan["below"]
        card_y["below"] = y
        y += high["below"] + tall["below"] + 24
    elif n_lanes["below"]:
        y += chan["below"]
    bottom = y

    body = []
    ctrl_col = {}
    for net in nets:
        for e, q in net["ends"]:
            if e == ctrl:
                ctrl_col[q["n"]] = WIRE[net["colour_name"]]
    csvg, cpos = draw_controller(cm, ox, ctrl_y, used_ctrl, ctrl_col)
    body.append(csvg)
    pos = {(ctrl, n): v for n, v in cpos.items()}
    for pid, x in card_x.items():
        wired = {q["n"] for n in nets for e, q in n["ends"] if e == pid}
        netcol = {q["n"]: WIRE[n["colour_name"]] for n in nets for e, q in n["ends"] if e == pid}
        # cards above the controller stand on the channel, whatever their height
        cy_ = card_y[side[pid]] + (high["above"] - card_h(parts[pid]["m"]) if side[pid] == "above" else 0)
        g, pp, _ = draw_card(parts[pid], x + ox, cy_, wired, side[pid] == "below", netcol)
        body.append(g)
        for k, v in pp.items():
            pos[(pid, k)] = v
    lines, stations = [], []
    for i, net in enumerate(nets):
        col = WIRE[net["colour_name"]]
        ends = sorted(net["ends"], key=lambda e: pos[(e[0], e[1]["n"])][0])
        pts = [pos[(e, q["n"])] for e, q in ends]
        if net.get("cross"):
            pm = next(pos[(e, q["n"])] for e, q in net["ends"] if e != ctrl)
            pc = next(pos[(e, q["n"])] for e, q in net["ends"] if e == ctrl)
            near = ctrl_y - 22 - lane_of[i] * LANE if net["side"] == "above" else ctrl_y + ch + 22 + lane_of[i] * LANE
            far = ctrl_y + ch + 22 + lane_far[i] * LANE if net["side"] == "above" else ctrl_y - 22 - lane_far[i] * LANE
            xr = ctrl_right + col_of[i] * LANE
            lines.append(stroke(rounded([pm, (pm[0], near), (xr, near), (xr, far), (pc[0], far), pc]), col))
        elif net["straight"]:
            lines.append(stroke(f"M{pts[0][0]:.1f},{pts[0][1]:.1f} L{pts[1][0]:.1f},{pts[1][1]:.1f}", col))
        else:
            sd = net["side"]
            if sd == "above":
                ly = ctrl_y - 22 - lane_of[i] * LANE
            else:
                ly = ctrl_y + ch + 22 + lane_of[i] * LANE
            lines.append(stroke(rounded([pts[0], (pts[0][0], ly), (pts[-1][0], ly), pts[-1]]), col))
            for (px_, py_) in pts[1:-1]:
                lines.append(stroke(f"M{px_:.1f},{py_:.1f} L{px_:.1f},{ly:.1f}", col))
                stations.append(station(px_, ly, col, True))
        for p_ in pts:
            stations.append(station(p_[0], p_[1], col))
    body += lines + stations
    right = max([v[0] for v in pos.values()] + [ctrl_right + len(col_of) * LANE] + [card_x[p] + ox + card_width(parts[p]["m"]) for p in card_x]) + 30

    # The wiring list: module by module, wire by wire, in the order of the module's pins
    ix = right + 60
    iy = 110
    idx = [t(ix, iy - 14, "WIRE BY WIRE", 10, 800, FAINT, extra=' letter-spacing="2"')]
    iy += 8
    order = sorted(card_x, key=lambda p: (side[p] != "above", card_x[p]))
    for pid in order:
        p = parts[pid]; m = p["m"]
        idx.append(t(ix, iy + 12, p.get("label", m["name"]), 12.5, 800, INK))
        cab = m["_pins"][0].get("cable") and m["_pins"][0].get("ctype")
        if cab:
            idx.append(t(ix + 7.6 * len(p.get("label", m["name"])) + 10, iy + 12, f"{cab.capitalize()} cable", 10, 600, FAINT))
        iy += 22
        for q in m["_pins"]:
            net = next((n for n in nets if any(e == pid and qq["n"] == q["n"] for e, qq in n["ends"])), None)
            if not net:
                idx.append(t(ix + 6, iy + 4, f"{q['name']:<5}", 10.5, 400, FAINT, font=MONO))
                idx.append(t(ix + 70, iy + 4, "open", 10.5, 400, FAINT))
                iy += 18
                continue
            col = WIRE[net["colour_name"]]
            idx.append(t(ix + 6, iy + 4, q["name"], 10.5, 700, INK, font=MONO))
            idx.append(stroke(f"M{ix + 56:.1f},{iy:.1f} L{ix + 104:.1f},{iy:.1f}", col).replace('stroke-width="11"', 'stroke-width="0"'))
            to = [f"{qq['n']} {qq['name']}" if e == ctrl else f"{parts[e].get('label', parts[e]['m']['name'])} {qq['name']}"
                  for e, qq in net["ends"] if not (e == pid and qq["n"] == q["n"])]
            idx.append(t(ix + 116, iy + 4, " · ".join(to), 10.5, 400, INK, font=MONO))
            idx.append(t(ix + 250, iy + 4, f"{net['colour_name']}", 10, 600, FAINT))
            iy += 18
        iy += 12
    width = ix + 330

    errors, warnings, infos = checks
    ny = max(bottom, iy) + 44
    notes = [t(70, ny, "BEFORE WIRING", 10, 800, FAINT, extra=' letter-spacing="2"')]
    ny += 22
    items = [("#c0392b", "✕", e) for e in errors] + [("#c98a0b", "!", w) for w in warnings] + \
            [("#4b5157", "·", s) for s in build.get("notes", [])] + [(FAINT, "·", s) for s in infos]
    for colr, mark, s in items:
        notes.append(t(76, ny, mark, 12, 800, colr, "middle"))
        for line in textwrap.wrap(s, max(60, int((width - 120) / 5.9))):
            notes.append(t(90, ny, line, 11.5, 400, INK if colr != FAINT else FAINT))
            ny += 16
        ny += 3
    ky = ny + 22
    notes.append(t(70, ky, "WIRE COLOURS", 10, 800, FAINT, extra=' letter-spacing="2"'))
    kx = 70
    for kind, wname in KIND_WIRE.items():
        c = WIRE[wname]
        notes.append(f'<rect x="{kx:.1f}" y="{ky + 12:.1f}" width="26" height="7" rx="3.5" fill="{c}"' +
                     (' stroke="#8d949b"' if wname == "white" else "") + "/>")
        notes.append(t(kx, ky + 34, wname, 9.5, 700, INK))
        notes.append(t(kx, ky + 47, KIND_TEXT[kind], 9, 400, FAINT))
        kx += max(80, 5.4 * len(KIND_TEXT[kind]) + 14)
    notes.append(t(70, ky + 68, "A module with its own cable (Grove, Qwiic) keeps the cable's colours.", 9.5, 400, FAINT))
    height = ky + 100
    width = max(width, kx + 40)
    head = [t(70, 50, build.get("title", "Wiring"), 24, 800, INK, extra=' letter-spacing="-.3"'),
            t(70, 74, build.get("subtitle", ""), 12.5, 400, FAINT)]
    stamp = f"Hardcraft wiring {VERSION} · {src} · {build.get('_date')}" + (f" · {build['_rev']}" if build.get("_rev") else "")
    head.append(t(width - 40, height - 18, stamp, 9.5, 400, FAINT, "end", MONO))
    if errors:
        head.append(f'<rect x="{width - 260:.1f}" y="30" width="220" height="28" rx="14" fill="#c0392b"/>')
        head.append(t(width - 150, 49, f"{len(errors)} error{'s' if len(errors) > 1 else ''}: do not wire yet", 11, 700, "#fff", "middle"))
    grid = (f'<defs><pattern id="holes" width="{P:.2f}" height="{P:.2f}" patternUnits="userSpaceOnUse">'
            f'<circle cx="{P / 2:.2f}" cy="{P / 2:.2f}" r="1.1" fill="#ddd5c4"/></pattern></defs>'
            f'<rect width="100%" height="100%" fill="{PAPER}"/><rect width="100%" height="100%" fill="url(#holes)"/>')
    return (f'<svg xmlns="http://www.w3.org/2000/svg" width="{width:.0f}" height="{height:.0f}" '
            f'viewBox="0 0 {width:.0f} {height:.0f}">' + grid + "".join(head + body + idx + notes) + "</svg>\n")


# ---------------------------------------------------------------------------------------------------- table
def table(build, parts, ctrl, nets, checks, src):
    errors, warnings, infos = checks
    o = [f"# {build.get('title', 'Wiring')}: connections", "",
         f"Made from [{os.path.basename(src)}]({os.path.basename(src)}) with Hardcraft wiring {VERSION}, "
         f"{build.get('_date')}. Do not edit: change wiring.toml and run the tool again.", "",
         "| Net | Wire | Controller | Modules |", "|---|---|---|---|"]
    for net in nets:
        c = [f"{q['n']} {q['name']}" for pid, q in net["ends"] if pid == ctrl]
        mods = []
        for pid, q in net["ends"]:
            if pid == ctrl:
                continue
            s = f"{parts[pid].get('label', parts[pid]['m']['name'])} {q['name']}"
            if q.get("cable"):
                s += f" ({q.get('wire')} in its {q['ctype'].capitalize()} cable)"
            mods.append(s)
        o.append(f"| {net['name']} | {net['colour_name']}{' (' + net['cable'] + ' cable)' if net['cable'] else ''} | {', '.join(c)} | {', '.join(mods)} |")
    o += ["", "## Parts", "", "| Part | Module | Pin order |", "|---|---|---|"]
    for pid, p in parts.items():
        m = p["m"]
        who = " ".join(x for x in (m.get("maker"), m.get("part")) if x and x != "own")
        ver = {"maker": "maker's documentation", "module": "checked on a module", "no": "**not checked**"}[m.get("verified", "no")]
        o.append(f"| {p.get('label', m['name'])} | {m['name']}{' (' + who + ')' if who else ''} | {ver} |")
    if errors or warnings or infos or build.get("notes"):
        o += ["", "## Checks", ""]
        o += [f"- **Error:** {e}" for e in errors] + [f"- **Check:** {w}" for w in warnings]
        o += [f"- {s}" for s in build.get("notes", [])] + [f"- {s}" for s in infos]
    return "\n".join(o) + "\n"


# ---------------------------------------------------------------------------------------------------- firmware
def loads(parts, ctrl, nets):
    """For each module with a driver (its [driver] table), the arguments this wiring gives it: (part, file, "sda=GP4 scl=GP5")."""
    at = {(pid, q["name"]): next((c for e, c in n["ends"] if e == ctrl), None) for n in nets for pid, q in n["ends"] if pid != ctrl}
    out = []
    for pid, p in parts.items():
        d = p["m"].get("driver")
        if pid == ctrl or not d:
            continue
        words = []
        for arg, pin in d.get("pins", {}).items():
            c = at.get((pid, pin))
            if c and c.get("kind") == "io":             # a supply pin that is not fed by a pin needs no word
                words.append(f"{arg}={c['name']}")
        words += [f"{k}={v}" for k, v in p.get("driver", {}).items()]       # [part.X.driver] addr = "77"
        out.append((pid, d["name"], " ".join(words)))
    return out


def pins_header(build, parts, ctrl, nets, src):
    """The controller's pin of every net as a C constant: the firmware takes its pins from the same file as the
    drawing, so the two cannot disagree."""
    o = ["// SPDX-License-Identifier: Apache-2.0",
         f"// Made from {os.path.basename(src)} by Hardcraft wiring {VERSION}. Do not edit: change wiring.toml and run it again.",
         "#pragma once", ""]
    for net in nets:
        for pid, q in net["ends"]:
            m = re.fullmatch(r"(?:GP|P0\.)(\d+)", q["name"]) if pid == ctrl else None    # a Pico's GP26, an nRF52's P0.26
            if m:
                ends = ", ".join(f"{parts[e].get('label', parts[e]['m']['name'])} {qq['name']}" for e, qq in net["ends"] if e != ctrl)
                line = f"#define PIN_{re.sub(r'[^A-Z0-9]', '_', net['name'].upper()):<14} {int(m.group(1)):>2}   // pin {q['n']}, to {ends}"
                if net["kind"] == "3v3" and q.get("kind") == "io":
                    line += ": drive it high to power the module"
                o.append(line)
    return "\n".join(o) + "\n"


# ---------------------------------------------------------------------------------------------------- schematic
POWER = {"GND": "GND", "3V3": "+3V3", "+3V3": "+3V3", "VBUS": "VBUS", "VSYS": "VSYS", "5V": "+5V", "+5V": "+5V"}
KICAD = {"raspberrypi-pico-w": "MCU_Module:RaspberryPi_Pico_W"}


def schematic(build, parts, ctrl, nets, out_dir):
    """The same nets as a KiCad schematic, one pcbcraft command at a time; the commands are kept in make.sh. Each
    module is its connector, on the side of the controller's symbol where its pins are, in the order of those pins."""
    import json
    os.makedirs(out_dir, exist_ok=True)
    name = build.get("name", "wiring")
    sch = os.path.join(out_dir, name + ".kicad_sch")
    if os.path.exists(sch):
        os.remove(sch)
    done = []

    def run(*c):
        c = list(c)
        done.append(c)
        r = subprocess.run(c, capture_output=True, text=True)
        if r.returncode:
            raise Fail("pcbcraft: " + " ".join(c[2:4]) + ": " + (r.stderr or r.stdout).strip()[-400:])
        return r.stdout

    cm = parts[ctrl]["m"]
    sym = cm.get("kicad_symbol") or KICAD.get(cm["id"])
    if not sym:
        raise Fail(f"no KiCad symbol for {cm['id']}: give kicad_symbol in its module file")
    run("pcbcraft", "schematic", "new", sch, "--title", build.get("title", name))
    run("pcbcraft", "schematic", "style", sch, "--set", "power=labels")
    run("pcbcraft", "schematic", "add", sch, sym, "--at", "148,105", "--ref", "U1", "--value", cm["name"])
    upins = {p["number"]: p for p in json.loads(subprocess.run(["pcbcraft", "schematic", "pins", sch, "U1", "--json"],
                                                               capture_output=True, text=True).stdout)}
    refs = {ctrl: "U1"}
    cols = {"left": [], "right": []}
    for pid in parts:
        if pid == ctrl:
            continue
        ys, sides = [], []
        for net in nets:
            if any(e == pid for e, _ in net["ends"]):
                for e, q in net["ends"]:
                    u = upins.get(str(q["n"])) if e == ctrl else None
                    if u and u["out"] in ("left", "right"):
                        ys.append(u["y"]); sides.append(u["out"])
        sd = "left" if sides.count("left") >= sides.count("right") else "right"
        cols[sd].append((sum(ys) / len(ys) if ys else 105, pid))
    n = 0
    for sd, items in cols.items():
        y_end = 25.0
        for want, pid in sorted(items):
            m = parts[pid]["m"]
            k = len(m["_pins"])
            h = 2.54 * (k - 1)
            y = max(want - h / 2, y_end + 10.16)
            y = round(y / 2.54) * 2.54
            n += 1
            refs[pid] = f"J{n}"
            x = 70 if sd == "left" else 226
            c = ["pcbcraft", "schematic", "add", sch, m.get("kicad_symbol") or f"Connector:Conn_01x{k:02d}_Pin",
                 "--at", f"{x},{y:.2f}", "--ref", f"J{n}", "--value", parts[pid].get("label", m["name"]),
                 "--field", f"Module={m['id']}",
                 "--footprint", f"Connector_PinHeader_2.54mm:PinHeader_1x{k:02d}_P2.54mm_Vertical"]
            if sd == "right":
                c += ["--mirror", "y"]
            run(*c)
            y_end = y + h
    for net in nets:
        pins = [f"{refs[pid]}.{q['n']}" for pid, q in net["ends"]]
        cpin = next((q["name"] for pid, q in net["ends"] if pid == ctrl), "")
        nn = "GND" if net["kind"] == "gnd" else POWER.get(cpin.upper()) or POWER.get(net["name"].upper(), net["name"])
        run("pcbcraft", "schematic", "connect", sch, *pins, "--net", nn, "--as", "labels")
    used = {(pid, q["n"]) for net in nets for pid, q in net["ends"]}
    opens = [f"{refs[pid]}.{q['n']}" for pid, p in parts.items() for q in p["m"]["_pins"]
             if (pid, q["n"]) not in used and q["kind"] != "ground"]
    if opens:
        run("pcbcraft", "schematic", "noconnect", sch, *opens)
    run("pcbcraft", "schematic", "text", sch, "Ready-made modules on jumper wires: each J is a module's own connector "
        "(see wiring.svg). Made from wiring.toml by Hardcraft wiring.", "--at", "20,160", "--size", "2")
    with open(os.path.join(out_dir, "make.sh"), "w") as f:
        f.write("#!/bin/sh\n# Made by Hardcraft wiring from wiring.toml: the schematic, one pcbcraft command at a time.\nset -e\n")
        f.write(f"rm -f {name}.kicad_sch\n")
        for c in done:
            c = [os.path.basename(a) if a == sch else a for a in c]
            f.write(" ".join(f"'{a}'" if re.search(r"[ ,;:()·]", a) else a for a in c) + "\n")
    return sch


# ---------------------------------------------------------------------------------------------------- main
def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("wiring")
    ap.add_argument("--modules", action="append", default=[], help="another folder of module files (before the build's modules/, MODULECRAFT_PATH and ModuleCraft)")
    ap.add_argument("--schematic", action="store_true", help="also make the KiCad schematic with pcbcraft")
    ap.add_argument("--date", default=datetime.date.today().isoformat())
    a = ap.parse_args()
    src = a.wiring
    bdir = os.path.dirname(os.path.abspath(src))
    with open(src, "rb") as f:
        build = tomllib.load(f)
    build["_date"] = a.date
    r = subprocess.run(["git", "-C", bdir, "describe", "--always", "--dirty"], capture_output=True, text=True)
    build["_rev"] = r.stdout.strip() if r.returncode == 0 else ""
    mc = os.environ.get("MODULECRAFT", os.path.join(os.path.dirname(os.path.dirname(HERE)), "modulecraft"))
    own = [d for d in os.environ.get("MODULECRAFT_PATH", "").split(":") if d]
    dirs = a.modules + [os.path.join(bdir, "modules")] + own + [os.path.join(mc, "modules")]   # ModuleCraft's registry
    try:
        parts, ctrl, nets = resolve(build, dirs)
        checks = check(parts, ctrl, nets)
        rel = os.path.relpath(src, os.path.dirname(bdir))
        with open(os.path.join(bdir, "wiring.svg"), "w") as f:
            f.write(draw(build, parts, ctrl, nets, checks, rel))
        with open(os.path.join(bdir, "wiring.md"), "w") as f:
            f.write(table(build, parts, ctrl, nets, checks, src))
            drivers = loads(parts, ctrl, nets)
            if drivers:
                f.write("\n## Drivers\n\nFor a controller running craftcore's module loader (PORT: its serial port; the files come from\n"
                        "craftcore's examples/modules, built with `-DMODULECRAFT=`):\n\n```sh\n"
                        + "".join(f"insmod.py PORT {n}.cmod {w}".rstrip() + f"     # {parts[i].get('label', parts[i]['m']['name'])}\n" for i, n, w in drivers)
                        + "```\n")
        import wiring3d
        with open(os.path.join(bdir, "wiring.scene.json"), "w") as f:
            sc = wiring3d.scene(build, parts, ctrl, nets, lambda c: WIRE[c])
            sc["legend"] = [{"colour": KIND_WIRE[k], "hex": WIRE[KIND_WIRE[k]], "means": KIND_TEXT[k]} for k in KIND_WIRE]
            json.dump(sc, f, indent=1)
            f.write("\n")
        if build.get("pins_header"):
            hp = os.path.join(bdir, build["pins_header"])
            os.makedirs(os.path.dirname(hp), exist_ok=True)
            with open(hp, "w") as f:
                f.write(pins_header(build, parts, ctrl, nets, src))
        if a.schematic:
            sch = schematic(build, parts, ctrl, nets, os.path.join(bdir, "schematic"))
            print("schematic:", sch)
    except Fail as e:
        print("error:", e, file=sys.stderr)
        return 2
    errors, warnings, infos = checks
    for e in errors: print("error:", e)
    for w in warnings: print("check:", w)
    for s in infos: print("note:", s)
    print(f"wiring.svg, wiring.md, wiring.scene.json: {len(nets)} nets, {len(parts) - 1} modules, {len(errors)} errors, {len(warnings)} to check")
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
