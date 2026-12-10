# Hardcraft wiring

One way to describe how ready-made modules are wired to a controller, as data, and to draw it. A build of a Hardcraft
device that is put together from modules on jumper wires has one `wiring.toml`; from it come

- **the wiring map** (`wiring.svg`): every net drawn as a line of a transit map, every pin a station;
- **the connection table** (`wiring.md`): the same as a table, for reading while wiring;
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
  as a card with its connector facing the controller and its pins in the order they have on the module.
- **Doubt is drawn.** A module whose pin order has not been checked against a real one has a dashed edge, and the
  notes say what to check. Pin order comes from the maker's documentation or from a module in hand, never from a
  guess; a silkscreen can be wrong.

## Files

`modules/<id>.toml` describes a module once, for every build that uses it:

```toml
id = "seeed-grove-sht40"
name = "Grove SHT40"
what = "temperature, humidity"
maker = "Seeed Studio"
part = "101021032"
size = [20, 20]                 # mm
colour = "#2b5fae"              # the board's colour, for the card
supply = [3.3, 5.0]             # V, the range the module accepts on its supply pin
io = "supply"                   # logic level: "supply" (follows the supply) or volts
i2c = ["0x44"]
verified = "maker"              # pin order from: "maker" (documentation), "module" (checked on one in hand),
                                # or "no"; a dated note in verified_note
[[connector]]
name = "J1"
type = "grove"                  # header, grove, qwiic, jst-ph, ...
cable = true                    # the module's own cable: its colours count
# viewed from the component side with the connector at the bottom, left to right
pins = [
  { n = 1, name = "SCL", kind = "clock", wire = "yellow" },
  { n = 2, name = "SDA", kind = "data", wire = "white" },
  { n = 3, name = "VCC", kind = "supply", wire = "red" },
  { n = 4, name = "GND", kind = "ground", wire = "black" },
]
```

Pin kinds: `supply`, `supply-out` (a module that gives power, like the controller's regulator), `ground`, `clock`,
`data`, `tx`, `rx`, `out` (driven by the module), `in` (driven into the module), `select`, `nc`.

A controller module adds, per pin, what the processor can do there (`fn = ["i2c1.sda", "uart0.tx", "pwm1.a", ...]`).

`wiring.toml` describes one build:

```toml
title = "Room multitool on a Pico W"
controller = "pico"

[part.pico]
module = "raspberrypi-pico-w"
[part.climate]
module = "seeed-grove-sht40"
label = "SHT40"                 # optional, the card's title

[[net]]
name = "I2C1_SDA"
fn = "i2c1.sda"                 # optional: what the controller pin must be able to do
pins = ["pico.GP26", "climate.SDA", "pressure.SDA"]
```

A pin is `part.NAME` or `part.NUMBER`. The net's colour comes from its name (`GND`, `3V3`, `5V`, `VBUS`, `*SCL*`,
`*SDA*`, `*_TX`, `*_RX` ...) or from `kind = "..."`. Modules may sit `above` (the default) or `below` the controller;
a net stays on one side of it.

## Licence

Apache-2.0, as the rest of craftcore. Drawings made with it belong to whoever made them.
