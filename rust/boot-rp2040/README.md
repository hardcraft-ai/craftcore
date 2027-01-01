# The update bootloader for an RP2040 and an RP2350

For an RP2040 with 2 MB of flash, such as a Raspberry Pi Pico, and an RP2350 with 4 MB, such as a Pico 2. It sits in the first 32 kB of the flash (6 kB of them
used) and does one thing at every start: what was asked for at the last one.

- A new program waits in slot B and `++fw install` asked for it: the two slots change places, unit by unit.
- The new program was started and nobody confirmed it: they change back.
- Otherwise nothing.

Then it starts the program in slot A. The exchange is [embassy-boot](https://docs.embassy.dev/embassy-boot)'s, called
through [craftcore-boot](../craftcore-boot): it notes its progress in flash and goes on where it was after a power
cut or a reset. The watchdog is started here, with eight seconds, and fed at every unit. The code is the same forty
lines as [boot-stm32wl](../boot-stm32wl), with another chip's flash driver in them.

| from | bytes | |
|---|---|---|
| 0x10000000 | 32 kB | the bootloader, the boot ROM's second stage in its first 256 bytes; its last 16 bytes are its version, which `++fw` shows |
| 0x10008000 | 4 kB | the bootloader's notes |
| 0x10009000 | 28 kB | the device's settings ([craftcore-store](../craftcore-store)): left alone by updates |
| 0x10010000 | 512 kB | slot A: the program, at most 508 kB, and in the last 4 kB what it is (size, SHA-256, version) |
| 0x10090000 | 516 kB | slot B: a new image is received here |
| 0x10111000 | 956 kB | nobody's |

The numbers are `layout::RP2040_2M` in craftcore-boot, and [memory-rp2040.x](memory-rp2040.x) here and the program's own. On an
RP2350 (`layout::RP2350_4M`, [memory-rp2350.x](memory-rp2350.x)) the slots are twice as long, so slot B is at 0x10110000, and in
place of the second stage there is the image definition its boot ROM looks for. They are
not the C firmware's ([fw-pico](../../fw-pico)): an update file made for one is refused by the other.

## Build and install

Rust with the target `thumbv6m-none-eabi` and [picotool](https://github.com/raspberrypi/picotool). Hold the Pico's
BOOTSEL button while plugging it in, then:

```sh
picotool erase -r 0x10008000 0x10010000     # a Pico that had other firmware: empty notes and settings
cargo run --release                         # picotool writes the bootloader; the Pico stays in BOOTSEL
```

For an RP2350, with the target `thumbv8m.main-none-eabihf`:

```sh
cargo run --release --no-default-features --features rp2350 --target thumbv8m.main-none-eabihf
```

Once per board. The program goes in after it the same way the first time ([hello-pico](../hello-pico)), and over
`++fw` from then on. What other firmware left where the notes and the settings are would be taken for theirs, which
is what the first line is for; `picotool erase` alone empties the whole flash.

With no program in slot A the bootloader goes to the boot ROM's drive (BOOTSEL), where one can be put.

The feature `rescue` is for a Pico nobody is near while programs are tried on it: the third start in a row goes to
the boot ROM's drive, unless the program has cleared the count, which [hello-pico](../hello-pico) built with its
own `rescue` does once a computer has taken it into use. A program built without it never clears the count: use
the two together or neither.

## Tested

On a Pico: see [hello-pico](../hello-pico/README.md#tested). Not tested: a power cut or a reset in the middle of
an exchange on this chip (on the STM32WL the same exchange was reset 117 times), and a board with more flash. The RP2350's has started a program on an emulated chip
only.
