# The update bootloader for an STM32WL

For an STM32WL with 256 kB of flash, such as the STM32WLE5JC of a Seeed LoRa-E5. It sits in the first 16 kB of the
flash (5.6 kB of them used) and does one thing at every start: what was asked for at the last one.

- A new program waits in slot B and `++fw install` asked for it: the two slots change places, page by page.
- The new program was started and nobody confirmed it: they change back.
- Otherwise nothing.

Then it starts the program in slot A. The exchange is [embassy-boot](https://docs.embassy.dev/embassy-boot)'s, called
through [craftcore-boot](../craftcore-boot): it notes its progress in flash and goes on where it was after a power
cut or a reset. The watchdog is started here, with eight seconds, and fed at every page.

| from | bytes | |
|---|---|---|
| 0x08000000 | 16 kB | the bootloader; its last 16 bytes are its version, which `++fw` shows |
| 0x08004000 | 4 kB | the bootloader's notes |
| 0x08005000 | 6 kB | the device's settings ([craftcore-store](../craftcore-store)): left alone by updates |
| 0x08006800 | 114 kB | slot A: the program, at most 112 kB, and in the last page what it is (size, SHA-256, version) |
| 0x08023000 | 116 kB | slot B: a new image is received here |

The numbers are `layout::STM32WL_256K` in craftcore-boot, and [memory.x](memory.x) here and in the program.

## Build and install

```sh
cargo build --release
probe-rs download --chip STM32WLE5JC target/thumbv7em-none-eabi/release/boot-stm32wl
```

Once per board, through a debug probe; the program after it the same way the first time
([hello-lora-e5](../hello-lora-e5)), and over `++fw` from then on. A board that had other firmware is best erased
first (`probe-rs erase --chip STM32WLE5JC`): what lies where the notes and slot B are would otherwise be taken for
theirs.

With blank flash where the program should be, the bootloader stays in a loop, feeding the watchdog: a debug probe
finds the chip there.

## Tested

On a LoRa-E5 mini: see [hello-lora-e5](../hello-lora-e5/README.md#tested), resets in the middle of an exchange
among it: 117 of them, at moments spread over the exchange and the way back, and the board came up whole after
each. Not tested: the supply itself cut during an exchange.
