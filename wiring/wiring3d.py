# SPDX-License-Identifier: Apache-2.0
"""Hardcraft wiring in 3D: the same build as wiring.svg, as a scene of boards on a table and jumper wires arcing from
pin to pin. wiring.py writes it as wiring.scene.json; viewer/ draws it in a browser (three.js).

Coordinates are millimetres. The table is the x-y plane, x to the right, y away from the viewer, z up. A board's
own coordinates have their origin at its lower left corner seen from above (component side), and its [board] pos
is where that corner lands on the table, turned by rot degrees about it.
"""
import math

STANDOFF = 2.5          # boards rest on their solder tails
HEADER_BODY = 2.5       # plastic of a 0.1 inch header
PIN_ABOVE = 6.0         # pin above the plastic
HOUSING = 14.0          # a female dupont housing
GAP = 34.0              # from the controller's edge to a module's header edge
SPACING = 10.0          # between neighbouring modules
LEG = 12.0              # legs of a leaded part, out of its body


def _board(m):
    """The module's [board] table, with defaults from the old flat fields."""
    b = dict(m.get("board", {}))
    b.setdefault("size", list(m.get("size", [20, 15])))
    b.setdefault("thickness", 1.6)
    b.setdefault("colour", m.get("colour", "#1d4f8a"))
    b.setdefault("holes", [])
    b.setdefault("standoff", STANDOFF)
    b.setdefault("mask", True)
    return b


def _connectors(m, b):
    """Each connector with its pins placed on the board. A connector without pos gets a 0.1 inch header along the
    bottom edge, centred (a guess, said so in the scene)."""
    out = []
    w, h = b["size"]
    for c in m.get("connector", []) + [dict(c, unused=True) for c in m.get("other_connector", [])]:
        pins = c["pins"]
        typ = c.get("type", "header")
        pitch = c.get("pitch", {"grove": 2.0, "qwiic": 1.0}.get(typ, 2.54))
        guessed = "pos" not in c
        if guessed:
            edge = c.get("edge", "bottom")
            span = pitch * (len(pins) - 1)
            if edge == "top":
                pos, d = [(w - span) / 2, h - 1.6], "x"
            else:
                pos, d = [(w - span) / 2, 1.6], "x"
        else:
            pos, d = c["pos"], c.get("dir", "x")
        dx, dy = {"x": (1, 0), "-x": (-1, 0), "y": (0, 1), "-y": (0, -1)}[d]
        placed = []
        for i, p in enumerate(pins):
            name = p["name"] if isinstance(p, dict) else p
            placed.append({"n": p.get("n", i + 1) if isinstance(p, dict) else i + 1, "name": name,
                           "x": round(pos[0] + dx * pitch * i, 3), "y": round(pos[1] + dy * pitch * i, 3)})
        faces = c.get("faces", "-y")
        out.append({"name": c.get("name", ""), "type": typ, "pitch": pitch, "dir": d, "faces": faces,
                    "cable": bool(c.get("cable") or typ in ("grove", "qwiic")), "guessed": guessed, "pins": placed,
                    "unused": bool(c.get("unused")),
                    "body": c.get("body")})
    return out


def _rot(x, y, deg):
    a = math.radians(deg)
    return x * math.cos(a) - y * math.sin(a), x * math.sin(a) + y * math.cos(a)


def _world(bd, x, y):
    rx, ry = _rot(x, y, bd["rot"])
    return bd["pos"][0] + rx, bd["pos"][1] + ry


def _vec(faces, deg):
    dx, dy = {"x": (1, 0), "-x": (-1, 0), "y": (0, 1), "-y": (0, -1)}[faces]
    return _rot(dx, dy, deg)


def _find_pin(bd, q):
    wired = [c for c in bd["headers"] if not c["unused"]]
    for c in wired:
        for p in c["pins"]:
            if str(p["n"]) == str(q["n"]) and (p["name"] == q["name"] or c["name"] == q.get("connector")):
                return c, p
    for c in wired:
        for p in c["pins"]:
            if p["name"].upper() == q["name"].upper():
                return c, p
    return None, None


def _end(bd, c, p):
    """Where a wire meets a pin: its point, the direction it leaves in, and what holds it."""
    x, y = _world(bd, p["x"], p["y"])
    top = bd["standoff"] + bd["thickness"]
    if c["type"] in ("grove", "qwiic"):
        fx, fy = _vec(c["faces"], bd["rot"])
        reach = 8.0 if c["type"] == "grove" else 5.0
        return {"p": [x + fx * reach, y + fy * reach, top + 2.0], "d": [fx, fy, 0.0], "hold": c["type"]}
    if c["type"] == "leads":
        # legs straight out of the body's edge, the housings pushed 7 mm onto them
        fx, fy = _vec(c["faces"], bd["rot"])
        z = bd["standoff"] + bd["thickness"] / 2
        return {"p": [x + fx * (LEG - 7 + HOUSING), y + fy * (LEG - 7 + HOUSING), z], "d": [fx, fy, 0.0],
                "hold": "housing-flat", "pin": [x + fx * (LEG - 7), y + fy * (LEG - 7), z]}
    return {"p": [x, y, top + HEADER_BODY + HOUSING], "d": [0.0, 0.0, 1.0], "hold": "housing",
            "pin": [x, y, top + HEADER_BODY]}


def scene(build, parts, ctrl, nets, wire_hex):
    boards = {}
    for pid, p in parts.items():
        m = p["m"]
        b = _board(m)
        boards[pid] = {
            "id": pid, "label": p.get("label", m["name"]), "name": m["name"], "maker": m.get("maker", ""),
            "part": m.get("part", ""), "what": m.get("what", ""), "verified": m.get("verified", "no"),
            "controller": pid == ctrl, "size": b["size"], "thickness": b["thickness"], "colour": b["colour"],
            "silk": b.get("silk", "#f4f1ea"), "holes": b["holes"], "parts": m.get("part3d", []),
            "headers": _connectors(m, b), "supply": m.get("supply"), "i2c": m.get("i2c"),
            "standoff": b["standoff"], "mask": b["mask"], "leg": LEG,
            "sources": m.get("sources", {}).get("urls", []), "rot": 0, "pos": [0, 0],
            "guessed": "board" not in m,
        }
    # the controller in the middle of the table
    cb = boards[ctrl]
    cw, ch = cb["size"]
    cb["pos"] = [-cw / 2, -ch / 2]

    # each module goes above or below the controller, over the middle of the controller pins it is wired to
    want = {}
    for n in nets:
        cp = [q for pid, q in n["ends"] if pid == ctrl]
        for pid, q in n["ends"]:
            if pid == ctrl or not cp:
                continue
            c, p = _find_pin(cb, cp[0])
            if p:
                want.setdefault(pid, []).append(_world(cb, p["x"], p["y"]))
    rows = {"above": [], "below": []}
    for pid, pts in want.items():
        mx = sum(x for x, _ in pts) / len(pts)
        my = sum(y for _, y in pts) / len(pts)
        rows["above" if my > 0 else "below"].append([mx, pid])
    for side, row in rows.items():
        row.sort()
        # push apart left to right, then centre the row on its wishes
        xs = []
        for i, (mx, pid) in enumerate(row):
            w = boards[pid]["size"][0]
            left = mx - w / 2
            if xs:
                left = max(left, xs[-1][1] + SPACING)
            xs.append((left, left + w))
        shift = (sum(mx for mx, _ in row) - sum((a + b) / 2 for a, b in xs)) / max(len(row), 1)
        for (mx, pid), (a, b) in zip(row, xs):
            bd = boards[pid]
            w, h = bd["size"]
            if side == "above":
                bd["rot"], bd["pos"] = 0, [a + shift, ch / 2 + GAP]
            else:
                bd["rot"], bd["pos"] = 180, [b + shift, -ch / 2 - GAP]
            bd["side"] = side
    # what is wired to nothing sits to the right
    x = cw / 2 + GAP
    for pid, bd in boards.items():
        if pid != ctrl and "side" not in bd:
            bd["pos"], x = [x, -bd["size"][1] / 2], x + bd["size"][0] + SPACING

    wires = []
    for n in nets:
        ends = []
        for pid, q in n["ends"]:
            bd = boards[pid]
            c, p = _find_pin(bd, q)
            if not p:
                continue
            e = _end(bd, c, p)
            e.update(board=pid, pin=p["name"], n=p["n"], pinpos=e.pop("pin", None))
            ends.append(e)
        if len(ends) < 2:
            continue
        cname = n["colour_name"]
        for a, b in zip(ends, ends[1:]):
            wires.append({"net": n["name"], "kind": n["kind"], "colour": wire_hex(cname), "colour_name": cname,
                          "cable": bool(n["cable"]), "a": a, "b": b})
    for bd in boards.values():
        bd["pos"] = [round(v, 3) for v in bd["pos"]]
    return {"format": "hardcraft-wiring-scene 1", "title": build.get("title", build.get("name", "")),
            "subtitle": build.get("subtitle", ""), "notes": build.get("notes", []),
            "boards": list(boards.values()), "wires": wires,
            "dims": {"standoff": STANDOFF, "header_body": HEADER_BODY, "pin_above": PIN_ABOVE, "housing": HOUSING}}


def module_scene(m):
    """One module alone on the table, for its own page in a module registry."""
    b = _board(m)
    w, h = b["size"]
    bd = {"id": m["id"], "label": m["name"], "name": m["name"], "maker": m.get("maker", ""), "part": m.get("part", ""),
          "what": m.get("what", ""), "verified": m.get("verified", "no"), "controller": False, "size": b["size"],
          "thickness": b["thickness"], "colour": b["colour"], "silk": b.get("silk", "#f4f1ea"), "holes": b["holes"],
          "parts": m.get("part3d", []), "headers": _connectors(m, b), "supply": m.get("supply"), "i2c": m.get("i2c"),
          "standoff": b["standoff"], "mask": b["mask"], "leg": LEG, "rot": 0, "pos": [-w / 2, -h / 2],
          "guessed": "board" not in m, "sources": m.get("sources", {}).get("urls", [])}
    return {"format": "hardcraft-wiring-scene 1", "title": m["name"], "subtitle": m.get("what", ""), "notes": [],
            "boards": [bd], "wires": [], "legend": [],
            "dims": {"standoff": STANDOFF, "header_body": HEADER_BODY, "pin_above": PIN_ABOVE, "housing": HOUSING}}
