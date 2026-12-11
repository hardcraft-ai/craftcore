# Sheet archive

KiCad schematic sheets, each one a small circuit ready to be dropped into a board as a hierarchical
sheet: a sensor with its regulator and level shifter, an IR transmitter, a microphone. A project
takes a copy, and the copy remembers where it came from, so that the archive can tell later whether it
moved on.

```
sheets/
  index.toml                  every sheet: id, version, status, ports, sha256 of the file
  <id>/
    <id>.kicad_sch            the sheet: its parts, a hierarchical label for every port
    <id>.svg                  how it looks
    sheet.toml                what it is: ports, parts, version, status, where it came from, what is missing
```

## Taking a sheet into a board

```sh
pcbcraft schematic sheet BOARD.kicad_sch --add ~/hardcraft/craftcore/sheets/adafruit-bh1750/adafruit-bh1750.kicad_sch \
    --nets VIN=+3V3,SCL_HOST=I2C_SCL,SDA_HOST=I2C_SDA
```

The sheet is copied beside the board's schematic and gets a box with a pin for each port. Its
references are numbered on where the board already has them. The box carries the source
(repository, path, commit), the archive's version and the file's sha256. `--nets` joins the ports to
the board's nets; a port left out stays open and is listed.

The copy is the project's own from then on: change it there as the board needs. A change worth
keeping for every board goes back into the archive, with a new version.

## What a sheet is made of

Only symbols and footprints of KiCad's own libraries, and where KiCad has none, ours in
[`../kicad/`](../kicad/). The sheet file carries its symbols inside, so it opens anywhere. A footprint
of ours must be copied into the project with it: `sheet.toml` lists it under `missing` when there is
none yet.

Ports are named for what they carry (`VIN`, `SCL_HOST`, `SDA_HOST`, `SIG`). Ground is the one global
net (`GND`). A supply is a port, never a global name: a sheet's `VCC` must not join a board's `VCC`
behind its back.

`status` says how far a sheet is trusted:

| status | meaning |
| --- | --- |
| drawn | drawn from a module's circuit, not yet built on a board of ours |
| built | on a board of ours that was made and powered |
| tested | on a board that passed its tests, with the test named in `sheet.toml` |

## Sheets drawn from modules

Most sheets come from the [module registry](../wiring/modules/): a module's `[circuit]` is the
circuit on the little board, and its `sheet` key says how it becomes a sheet of ours.

```toml
[circuit]
sheet = { style = "labels", omit = ["J1", "D1", "R1"], rename = { VCC = "VIN" }, internal = ["3V3"],
          mirror = ["IC1"], noconnect = ["U2.4"], place = ["U2.1@60.96,60.96", "C2.1@45.72,63.5/90"] }
parts = [
  { ref = "U2", part = "AP2112K-3.3", symbol = "Regulator_Linear:AP2112K-3.3" },
  { ref = "C2", value = "10uF", symbol = "Device:C", footprint = "Capacitor_SMD:C_0805_2012Metric" },
  { ref = "Q1", part = "BSS138 x2", symbol = "Transistor_FET:Q_Dual_NMOS_S1G1D2S2G2D1",
    pins = { S1 = "1", G1 = "2", D2 = "3", S2 = "4", G2 = "5", D1 = "6" } },
]
```

- `omit`: the module's connectors and what a board of ours does not want (a power LED). The nets that
  reached an omitted part become the ports.
- `ports`: ports beyond those, `internal`: nets that stay inside although they reached a connector.
- `rename`: a net's name on the sheet.
- `pins`: the module's pin names as the symbol numbers them.
- `place`: where the parts stand, as `pcbcraft schematic move` takes them: a pin at a point (mm, y
  down), `/90` to turn. Supplies up, ground down, signals left to right.
- `headings`: a heading over each group, `"Words@x,y"` in the same frame as `place`.
- `mirror`, `noconnect`, `style` (`wires` or `labels`): as pcbcraft's commands of those names.
- `rewire_max` (20.32 mm): labels a wire this short or shorter can stand for become wires; `edges = false` leaves
  the ports by their pins instead of taking them out to the sheet's edge.

```sh
python3 sheets/sheets.py module adafruit-bh1750     # draw one
python3 sheets/sheets.py modules                    # every module with symbols in its circuit
python3 sheets/sheets.py index                      # index.toml again
```

Drawing is done with pcbcraft, one command at a time: the parts on a top sheet with one connector
standing for the outside world, joined, then moved into a sheet of their own
(`pcbcraft schematic sheet --new`), laid out and tidied. A drawing that comes out the same circuit
as the archive's leaves the file as it was, so git shows only real changes.
