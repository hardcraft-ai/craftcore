#!/usr/bin/env python3
"""The sheet archive: KiCad schematic sheets, each ready to be dropped into a board as a hierarchical sheet.

    python3 sheets/sheets.py module MODULE_ID [--version V]   draw a module's circuit as a sheet of the archive
    python3 sheets/sheets.py modules                          every module that has a [circuit] with symbols
    python3 sheets/sheets.py index                            sheets/index.toml from the sheets there are
    --force                                                   write the sheet even when its circuit is the same (a new layout)

A sheet of the archive is a folder sheets/<id>/ with
    <id>.kicad_sch   the sheet: its parts, and a hierarchical label for every port
    <id>.svg         how it looks
    sheet.toml       what it is: its ports, parts, where it came from, what is still missing

Sheets are drawn with pcbcraft (pcbcraft schematic ...), one command at a time, as a person would:
the parts go on a top sheet with a connector standing for the outside world, they are joined, and
`pcbcraft schematic sheet --new` moves them into a sheet of their own, whose ports are the nets that
crossed to the connector. A drawing that comes out the same circuit as the one in the archive leaves
the archive's file as it is, so that git shows only real changes.
"""
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import tomllib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SHEETS = os.path.join(ROOT, "sheets")
MODULES = os.path.join(ROOT, "wiring", "modules")
KICAD_LIB = os.path.join(ROOT, "kicad")
POWER = {"GND", "GNDA", "GNDD"}     # grounds are global on every board; a supply is a port (rename = { VCC = "VIN" })
PASSIVE = ("Device:R", "Device:C", "Device:L", "Jumper:")


def run(*args, ok=(0,)):
    p = subprocess.run(["pcbcraft", *args], capture_output=True, text=True)
    if p.returncode not in ok:
        raise SystemExit(f"pcbcraft {' '.join(args)}\n{p.stdout}{p.stderr}")
    return p.stdout


def load_module(mid):
    for p in (os.path.join(MODULES, mid, "module.toml"), os.path.join(MODULES, mid + ".toml")):
        if os.path.exists(p):
            with open(p, "rb") as f:
                return tomllib.load(f)
    raise SystemExit(f"no module {mid}")


def pin_of(part, pin):
    """A pin of the module's circuit as the symbol names it: the part's pins map, else as written."""
    return str(part.get("pins", {}).get(pin, pin))


def plan(m):
    """What goes on the sheet: parts, nets (with the symbols' pin names), ports."""
    c = m["circuit"]
    cfg = c.get("sheet", {})
    omit = set(cfg.get("omit", []))
    parts = {p["ref"]: p for p in c["parts"] if p["ref"] not in omit}
    nosym = [r for r, p in parts.items() if "symbol" not in p]
    if nosym:
        raise SystemExit(f"{m['id']}: parts without a symbol: {', '.join(nosym)} (add symbol = \"LIB:NAME\", or omit them)")
    nets, ports = [], list(cfg.get("ports", []))
    rename = cfg.get("rename", {})
    for n in c["nets"]:
        n = dict(n, net=rename.get(n["net"], n["net"]))
        pins, outside = [], False
        for pr in n["pins"]:
            ref, pin = pr.split(".", 1)
            if ref in parts:
                pins.append(f"{ref}.{pin_of(parts[ref], pin)}")
            else:
                outside = True
        if not pins:
            continue
        nets.append((n["net"], pins))
        if outside and n["net"] not in POWER and n["net"] not in ports and n["net"] not in cfg.get("internal", []):
            ports.append(n["net"])
    return cfg, parts, nets, ports


def draw(m, work):
    cfg, parts, nets, ports = plan(m)
    sid = cfg.get("id", m["id"])
    top = os.path.join(work, "top.kicad_sch")
    run("schematic", "new", top, "--title", m["name"], "--style", cfg.get("style", "wires"))
    with open(os.path.join(work, "sym-lib-table"), "w") as f:
        f.write(f'(sym_lib_table\n  (version 7)\n  (lib (name "hardcraft")(type "KiCad")(uri "{KICAD_LIB}/hardcraft.kicad_sym")(options "")(descr "Hardcraft"))\n)\n')
    # the parts: the active ones in a row, each passive by the first pin it joins that is already on the sheet
    active = [r for r, p in parts.items() if not p["symbol"].startswith(PASSIVE)]
    passive = [r for r in parts if r not in active]
    placed = set()
    def add(ref, *where):
        p = parts[ref]
        a = ["schematic", "add", top, p["symbol"], "--ref", ref]
        if p.get("value"):
            a += ["--value", p["value"]]
        elif p.get("part"):
            a += ["--value", p["part"].split(",")[0]]
        if p.get("footprint"):
            a += ["--footprint", p["footprint"]]
        if p.get("part"):
            a += ["--field", f"MPN={p['part']}"]
        if p.get("what"):
            a += ["--field", f"Purpose={p['what']}"]
        if p.get("lcsc"):
            a += ["--field", f"LCSC={p['lcsc']}"]
        run(*a, *where)
        placed.add(ref)
    for i, ref in enumerate(active):
        add(ref, "--at", f"{100 + 60 * i:.2f},{100:.2f}")
    for ref in passive:
        near = next((pin for _, pins in nets if any(x.startswith(ref + ".") for x in pins)
                     for pin in pins if pin.split(".")[0] in placed), None)
        add(ref, *(["--near", near] if near else []))
    for ref in cfg.get("mirror", []):
        run("schematic", "set", top, ref, "--mirror", "y")
    # where each part stands, as the module says (pins at points, as pcbcraft schematic move takes them)
    if cfg.get("place"):
        plan_file = os.path.join(work, "place.txt")
        with open(plan_file, "w") as f:
            f.write("\n".join(cfg["place"]) + "\n")
        run("schematic", "move", top, "--plan", plan_file)
    # the outside world: one connector, a pin for each port
    if ports:
        run("schematic", "add", top, f"Connector_Generic:Conn_01x{len(ports):02d}", "--ref", "J999", "--at", cfg.get("connector_at", "30,100"))
    for name, pins in nets:
        if name in ports:
            pins = pins + [f"J999.{ports.index(name) + 1}"]
        run("schematic", "connect", top, *pins, "--net", name)
    for p in ports:
        if not any(n == p for n, _ in nets):
            raise SystemExit(f"{m['id']}: port {p} is on no net")
    if cfg.get("noconnect"):
        run("schematic", "noconnect", top, *cfg["noconnect"])
    out = run("schematic", "sheet", top, "--new", sid, "--parts", ",".join(parts))
    sub = os.path.join(work, sid + ".kicad_sch")
    # as the schematic skill lays a sheet out: rewire labels that a clear wire can stand for, the page in order,
    # a heading over each group, texts off each other
    if cfg.get("rewire", True):
        run("schematic", "rewire", top, "--sheet", sid, "--max", str(cfg.get("rewire_max", 20.32)), ok=(0, 1))
    lay = run("schematic", "layout", top, "--sheet", sid, *([] if cfg.get("edges", True) else ["--no-edges"]), ok=(0, 1))
    mv = re.search(r"moved\s+(-?[\d.]+),\s*(-?[\d.]+)", lay)
    dx, dy = (float(mv.group(1)), float(mv.group(2))) if mv else (0.0, 0.0)
    for h in cfg.get("headings", []):
        words, at = h.split("@")
        x, y = (float(v) for v in at.split(","))
        run("schematic", "text", sub, words, "--at", f"{x + dx:.2f},{y + dy:.2f}", "--size", "2")
    run("schematic", "tidy", top, "--sheet", sid, ok=(0, 1))
    run("schematic", "page", sub, "--title", m["name"], "--company", "Hardcraft sheet archive",
        "--comment1", f"from module {m['id']}", "--rev", cfg.get("version", "0.1.0"), ok=(0, 1))
    check = run("schematic", "check", top, ok=(0, 1))
    return sid, sub, top, cfg, parts, ports, out, check


KICAD_CLI = next((p for p in (shutil.which("kicad-cli"), "/Applications/KiCad/KiCad.app/Contents/MacOS/kicad-cli",
                               "/usr/bin/kicad-cli") if p and os.path.exists(p)), None)


def drawing_svg(top, sid, work):
    """The sheet as SVG without the drawing frame, cropped to the drawing with a margin."""
    if not KICAD_CLI:
        return None
    out = os.path.join(work, "svgx")
    subprocess.run([KICAD_CLI, "sch", "export", "svg", "-e", "-o", out, top], capture_output=True)
    f = os.path.join(out, f"top-{sid}.svg")
    if not os.path.exists(f):
        return None
    s = open(f).read()
    s = re.sub(r'<rect x="0\.0+" y="0\.0+" width="[\d.]+" height="[\d.]+"[^>]*/>', "", s, count=1)   # the page's background
    xs, ys = [], []
    for m in re.finditer(r'[ML]\s*([\d.]+)[ ,]([\d.]+)', s):
        xs.append(float(m.group(1)))
        ys.append(float(m.group(2)))
    for m in re.finditer(r'<(?:circle|text)[^>]*?(?:cx|x)="([\d.]+)"[^>]*?(?:cy|y)="([\d.]+)"', s):
        xs.append(float(m.group(1)))
        ys.append(float(m.group(2)))
    if not xs:
        return s
    pad = 4
    x0, y0, x1, y1 = min(xs) - pad, min(ys) - pad, max(xs) + pad, max(ys) + pad
    w, h = x1 - x0, y1 - y0
    return re.sub(r'width="[\d.]+mm" height="[\d.]+mm" viewBox="[^"]+"',
                  f'width="{w:.2f}mm" height="{h:.2f}mm" viewBox="{x0:.3f} {y0:.3f} {w:.3f} {h:.3f}"', s, count=1)


def labels(path):
    s = open(path).read()
    return {n: k for n, k in re.findall(r'\(hierarchical_label "([^"]+)"\s*\(shape (\w+)\)', s)}


def toml_str(v):
    return json.dumps(v, ensure_ascii=False)


def write_meta(m, sid, sub, cfg, parts, ports, check, dest):
    kinds = labels(sub)
    conn = {p["name"]: p for c in m.get("connector", []) for p in c.get("pins", [])}
    missing = [f"{r}: no footprint (the symbol has none and none is given)" for r, p in parts.items()
               if not p.get("footprint") and p["symbol"].startswith("hardcraft:")]
    lines = [
        "# A sheet of the Hardcraft sheet archive, drawn by sheets/sheets.py from the module named below.",
        f"id = {toml_str(sid)}",
        f"name = {toml_str(m['name'])}",
        f"what = {toml_str(m.get('what', ''))}",
        f"version = {toml_str(cfg.get('version', '0.1.0'))}",
        f"module = {toml_str(m['id'])}",
        f"status = {toml_str('drawn')}           # drawn: not yet built on a board of ours; built; tested",
        f"supply = {toml_str(m.get('supply', []))}",
    ]
    if cfg.get("note"):
        lines.append(f"note = {toml_str(cfg['note'])}")
    lines.append(f"missing = {toml_str(missing)}")
    lines.append("ports = [")
    for p in ports:
        what = conn.get(p, {}).get("kind", "")
        lines.append(f"  {{ name = {toml_str(p)}, shape = {toml_str(kinds.get(p, '?'))}, kind = {toml_str(what)} }},")
    lines.append("]")
    lines.append("parts = [")
    for r, p in parts.items():
        f = {"ref": r, "symbol": p["symbol"]}
        for k in ("value", "part", "footprint", "lcsc"):
            if p.get(k):
                f[k] = p[k]
        lines.append("  { " + ", ".join(f"{k} = {toml_str(v)}" for k, v in f.items()) + " },")
    lines.append("]")
    notes = m["circuit"].get("notes", [])
    if notes:
        lines.append(f"notes = {toml_str(notes)}")
    if check.strip():
        lines.append("# pcbcraft schematic check, when drawn:")
        lines += ["#   " + x for x in check.strip().splitlines()]
    with open(os.path.join(dest, "sheet.toml"), "w") as f:
        f.write("\n".join(lines) + "\n")


def module(mid):
    m = load_module(mid)
    with tempfile.TemporaryDirectory() as work:
        sid, sub, top, cfg, parts, ports, out, check = draw(m, work)
        dest = os.path.join(SHEETS, sid)
        os.makedirs(dest, exist_ok=True)
        old = os.path.join(dest, sid + ".kicad_sch")
        same = False
        if os.path.exists(old) and not FORCE:
            alone = os.path.join(work, "alone")          # the new sheet by itself, not through the top sheet it was drawn on
            os.makedirs(alone, exist_ok=True)
            shutil.copy(sub, os.path.join(alone, sid + ".kicad_sch"))
            p = subprocess.run(["pcbcraft", "schematic", "same", old, os.path.join(alone, sid + ".kicad_sch"), "--names", "--no-kicad"],
                               capture_output=True, text=True)
            same = p.returncode == 0
        if not same:
            shutil.copy(sub, old)
        svg = drawing_svg(top, sid, work)
        if svg and (not same or not os.path.exists(os.path.join(dest, sid + ".svg"))):
            with open(os.path.join(dest, sid + ".svg"), "w") as f:
                f.write(svg)
        write_meta(m, sid, old, cfg, parts, ports, check, dest)
    print(f"{sid:20s} {'unchanged' if same else 'drawn'}  ports {', '.join(ports) or '-'}")
    for x in (check or "").strip().splitlines()[:6]:
        print("   ", x)


def modules():
    for d in sorted(os.listdir(MODULES)):
        p = os.path.join(MODULES, d, "module.toml")
        if not os.path.exists(p):
            continue
        with open(p, "rb") as f:
            m = tomllib.load(f)
        if any("symbol" in x for x in m.get("circuit", {}).get("parts", [])):
            module(m["id"])
    index()


def index():
    rows = []
    for d in sorted(os.listdir(SHEETS)):
        p = os.path.join(SHEETS, d, "sheet.toml")
        if os.path.exists(p):
            with open(p, "rb") as f:
                s = tomllib.load(f)
            h = hashlib.sha256(open(os.path.join(SHEETS, d, d + ".kicad_sch"), "rb").read()).hexdigest()[:16]
            rows.append(f'  {{ id = {toml_str(s["id"])}, name = {toml_str(s["name"])}, version = {toml_str(s["version"])}, '
                        f'status = {toml_str(s["status"])}, ports = {toml_str([x["name"] for x in s["ports"]])}, sha256 = {toml_str(h)} }},')
    with open(os.path.join(SHEETS, "index.toml"), "w") as f:
        f.write("# The sheets of the archive (sheets/sheets.py index). sha256: the first 16 hex of the .kicad_sch.\n"
                "archive = \"hardcraft\"\nsheets = [\n" + "\n".join(rows) + "\n]\n")
    print(f"index      {len(rows)} sheet(s)")


FORCE = False

if __name__ == "__main__":
    a = [x for x in sys.argv[1:] if x != "--force"]
    FORCE = "--force" in sys.argv
    if a[:1] == ["module"] and len(a) >= 2:
        for mid in a[1:]:
            module(mid)
        index()
    elif a[:1] == ["modules"]:
        modules()
    elif a[:1] == ["index"]:
        index()
    else:
        print(__doc__)
        sys.exit(2)
