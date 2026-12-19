# Hardcraft wiring

One way to describe how ready-made modules are wired to a controller, as data, and to draw it. A build of a Hardcraft
device that is put together from modules on jumper wires has one `wiring.toml`; from it come

- **the wiring map** (`wiring.svg`): every net drawn as a line of a transit map, every pin a station, and beside each
  module its picture from above, all to one scale and turned as its wires leave. The picture is drawn from the module's
  numbers; a photograph of your own in the module's folder (`photo-top.jpg` or `.png`, square to the board) comes
  instead;
- **the connection table** (`wiring.md`): the same as a table, for reading while wiring, and for modules that have a
  craftcore driver the commands that load it with this wiring's pins;
- **the schematic** (`schematic/`, KiCad, through `pcbcraft schematic`): the same nets as a circuit diagram, and the
  start of a real board when the build becomes one;
- **the checks**: pins that do not exist, supplies outside a module's range, logic levels, pins used twice, a
  controller pin that cannot do what the net asks of it, modules whose pin order nobody has checked.

```sh
python3 wiring/wiring.py builds/x/wiring.toml                # wiring.svg, wiring.md and the checks beside it
python3 wiring/wiring.py builds/x/wiring.toml --schematic    # and the KiCad schematic, with pcbcraft
```

## The look

A wiring drawing is read at the bench, with a wire in one hand. So:

- **Colours are the wires.** The ten colours of a rainbow jumper ribbon, each with one meaning. Pick the wire of the
  colour you see.

  | colour | meaning | | colour | meaning |
  |---|---|---|---|---|
  | red | 5 V (USB, VBUS) | | green | data out of the controller (UART TX, MOSI) |
  | orange | 3.3 V | | white | data into the controller (UART RX, MISO) |
  | black | ground | | purple | an output: PWM, a LED, a driver |
  | yellow | clock (I2C SCL, SPI and I2S clocks) | | grey | an input: a detector, a button, a receiver |
  | blue | two-way data (I2C SDA, 1-Wire) | | brown | select, word clock, address |

  A module with its own cable (Grove, Qwiic, STEMMA) keeps that cable's colours at its end; the table says so.

- **Nets are lines, pins are stations.** Lines run in parallel lanes between the controller and the modules, each
  with a white edge so that a crossing reads as a crossing. A net that branches has interchanges where its branches
  leave the line.
- **Line index.** At the right, one row per lane, on the lane's own height: the net, the wire colour, the stations.
- **The real thing.** The controller is drawn as seen from above with its pins numbered as on the board; each module
  as a card with its connector facing the controller and its pins in the order they have on the module. A module with
  a row of pins along each long edge (another board: a Pico, a LoRa-E5 mini) is drawn as the board it is, both rows
  where they are, turned so that the row with most wires faces the controller; a wire to the far row crosses the board.
- **Doubt is drawn.** A module whose pin order has not been checked against a real one has a dashed edge, and the
  notes say what to check. Pin order comes from the maker's documentation or from a module in hand, never from a
  guess; a silkscreen can be wrong.

## Files

Modules are described once in [ModuleCraft](https://github.com/hardcraft-ai/modulecraft) (`modules/<id>/module.toml`,
format in its FORMAT.md, browsable at [modulecraft.hardcraft.ai](https://modulecraft.hardcraft.ai)). `wiring.py` looks
for a module in `--modules` folders, then the build's own `modules/` (where `modulecraft get ID BUILD/` puts a copy),
then the folders of `MODULECRAFT_PATH`, then a clone of ModuleCraft beside craftcore (`MODULECRAFT` names another).

`wiring.toml` describes one build:

```toml
title = "Room multitool on a Pico W"
controller = "pico"

[part.pico]
module = "raspberrypi-pico-w"
[part.climate]
module = "seeed-grove-sht40"
label = "SHT40"                 # optional, the card's title
# own_supply = true             # optional: the board is powered by itself (its own USB), only ground is wired

[[net]]
name = "I2C1_SDA"
fn = "i2c1.sda"                 # optional: what the controller pin must be able to do
pins = ["pico.GP26", "climate.SDA", "pressure.SDA"]
```

A pin is `part.NAME` or `part.NUMBER`. The net's colour comes from its name (`GND`, `3V3`, `5V`, `VBUS`, `*SCL*`,
`*SDA*`, `*_TX`, `*_RX` ...) or from `kind = "..."`. Modules may sit `above` (the default) or `below` the controller;
a net stays on one side of it.

## In the browser

`console/wiring.js` reads the same wiring.toml and draws the same map in the browser: the craftcore IDE
(console/ide/) shows it in its Wiring tab and keeps `board_pins.h` in step with it. It also wires a module on by
itself: it picks free controller pins so that the module's wires land side by side (ground on a ground pin, a small
module powered from a GPIO pin, I2C on pins the processor's own I2C can drive when that costs nothing), and writes the
part and its nets into wiring.toml as text, the file's comments kept. Modules come from ModuleCraft
(`/modules/ID/module.json`), or from the project's own `modules/ID/module.toml`.

## In 3D

`wiring.py` also writes `wiring.scene.json`: the boards on a table, each module above or below the controller over the
pins it is wired to, and every wire with its two ends. [viewer/](viewer) draws it with three.js: header pins and
jumper housings, wires arcing from pin to pin in their colours, cable plugs in their sockets. Drag to turn, scroll or
pinch to zoom, point at a wire for its net, click a board for the module.

```sh
sh viewer/vendor.sh                     # three.js into viewer/vendor/, checked by SHA-256 (not kept in this repository)
python3 -m http.server -d viewer        # with the scene beside it: http://localhost:8000/?scene=wiring.scene.json
```

In a page: `import { mount } from "wiring3d.js"; mount(element, "wiring.scene.json", { labels, legend })`, with an import
map for `three` (see [viewer/index.html](viewer/index.html)). `wiring3d.module_scene(module)` gives one module alone,
for ModuleCraft's module pages.

## Licence

Apache-2.0, as the rest of craftcore. Drawings made with it belong to whoever made them.
