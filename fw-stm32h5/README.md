# fw-stm32h5

craftcore for ST's STM32H563, as on the NUCLEO-H563ZI.

Which pin has which part of the chip, and what surprised us: [NOTES.md](NOTES.md).

## What a device gets

- The line protocol on a UART (115200 baud, 8N1). On the board that is the serial port of its own debugger, the
  STLINK-V3: the console's **Connect over USB** opens it like any other serial port. Received bytes go into a ring from
  the UART's interrupt, so a long reply sent meanwhile loses none.
- The name and serial number (`++id`) from the chip's own 96-bit number, `++ver`, `++led`, `++up` (milliseconds since the start), `++rst`, `++help`.
- The watchdog, fed in `craft_poll()`: a device that stops calling it restarts in four seconds.
  `++last` says what started the chip (the watchdog, a software reset, power on, the reset pin); after a fault, the
  address of the instruction too (`arm-none-eabi-addr2line -e hello.elf ADDRESS` names the line). `++hang` stops the
  program on purpose, `++hang fault` in a fault (over the serial port only).
- The pins, edges, a timer, I2C, SPI, UART, ADC and PWM of [common/hal.h](../common/hal.h), and
  [modules](../tools/mod) loaded into the running program.
- **Install on a Nucleo** in the console writes hello and connects to it.
- No update bootloader: a program goes in through the debug port. The console's **Debug probe** section writes the
  `.bin` at the start of the flash, or the `.hex`: in the browser's list the board is *STLINK-V3*. The board's drive
  (`NOD_H563ZI`) takes the `.bin` too.

The core and the buses run at 250 MHz from a PLL on the chip's own oscillator; no crystal is needed. TrustZone stays
off, as the chip comes. The chip's own USB is not used.

## The network

Built with `-DCRAFT_NET=ON`, the board's Ethernet is a second way in: plug it into a network with DHCP and ask `++net`
over the serial port.

- `++net` says the address, the port, the name and the speed agreed on, or what is missing (no cable, no address yet).
  `++net phy` gives the PHY's registers.
- The line protocol on TCP port 5025, one client at a time: the newest gets the device. The socket is not trusted:
  anyone on the network can open it, so what changes the device itself is refused there.
- `NAME.local` by mDNS, with the program's service when it has one, and a datagram `++id` to port 5025, to the device or
  the broadcast address, answered with its `++id` line.
- An address of its own making (169.254.x.x) when no DHCP server answers, for a cable straight to a computer.
- The hardware address is made from the chip's serial number (02:…, marked as made locally).

It adds some 42 kB of flash and 126 kB of RAM, lwIP's and the frames' buffers, and takes PA1, PA2, PA7, PB15, PC1, PC4,
PC5, PG11 and PG13. Everything runs in `craft_poll()`: a program that stays away from it for long loses frames, which
TCP sends again.

In the console and the IDE it is a board of its own, "NUCLEO-H563ZI with Ethernet" (`nucleo_h563zi_net`): nothing opens a
port on the network unless it is chosen.

## Building

```sh
cmake -S examples/hello-stm32h5 -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=$PWD/fw-stm32h5/toolchain.cmake
ninja -C build          # build/hello.bin and build/hello.hex
```

| Setting | Default | |
| --- | --- | --- |
| `CRAFT_BOARD` | `nucleo_h563zi` | its name in `++fw`; another name is a board of your own: say the rest |
| `CRAFT_CHIP` | `stm32h563z` | the only one so far |
| `CRAFT_LED` | `PB0` | the LED's pin, `PB0-` for one that lights low, empty for none |
| `CRAFT_BUTTON` | `PC13` | the button's pin for `craft_button()`, with `-` for one that is low when pressed, empty for none |
| `CRAFT_NET` | `OFF` | the network on the board's Ethernet, with lwIP |
| `CRAFT_UART` | `PD8,PD9` | TX and RX pins, on one UART |

The build fetches Arm's CMSIS core headers and ST's device headers for the family, each checked against its SHA-256;
see NOTICE. What each pin can do (`src/pins_*.h`) is written from ST's open pin data by [tools/pins.py](tools/pins.py).

With `-DCRAFT_RAM_RUN=ON` the program is linked to run from RAM, to try a change without writing the flash
([common/ramrun.cmake](../common/ramrun.cmake); the IDE's **Run in RAM** does all of it).

To write the program with OpenOCD (0.12 or later): `sh fw-stm32h5/tools/flash.sh build/hello.bin [PROBE]`, PROBE the
ST-LINK's serial number when more than one is plugged in. OpenOCD's releases have no flash driver for the family: the
script writes through the flash's registers ([tools/flash.tcl](tools/flash.tcl)) and reads it back; programs up to 192 kB.

## Tests

[examples/hello-stm32h5/tests](../examples/hello-stm32h5/tests) has the TestCraft suites for hello on the board:
`health.tc`, `provision.tc` (a board put into use), `endurance.tc` (nightly) and `net.tc` (the build with `CRAFT_NET`); see [testing](../testing/README.md).

## Tested

On a NUCLEO-H563ZI, through its own ST-LINK with the console's code (**Install on a Nucleo** in Chrome, the rest of it in Node): hello written to flash (11 kB in
0.2 s), the whole 2 MB flash in 8.9 s, again with only the changed blocks, both banks of the flash and the border
between them, and a program run from RAM; built by the browser's compiler too. hello's commands over the serial port
the three LEDs and the button; inputs with pull-ups and pull-downs, edges, the timer, PWM from 50 Hz to 100 kHz, the ADC against
the chip's own DAC (within 0.5 %), a UART looped back inside the chip at 1200 to 10 000 000 baud, SPI looped back to
50 MHz and its four modes, a module loaded and taken out, the watchdog restarting a core left in a loop and one
stopped by a fault.

With the suites (0.1.1, through an ST-LINK on another computer reached with ssh): `health.tc` 7 of 7, the reset pin
pulled by the ST-LINK among them; `provision.tc` 4 of 4, written and verified in 4.2 s; of `endurance.tc`, 100
restarts, 5 faults on purpose each with its address in `++last`, a hung program started again by the watchdog 5 times
out of 5, 3.95 to 3.96 s after `++hang`, and 5000 lines of 48 bytes back whole (slowest 190 ms);
an hour of `++id` and `++up` every ten seconds with every answer and no restart of its own. After its USB was pulled out and put back, `++last` said power on.

The network (0.1.1 with `CRAFT_NET`), on a switch at 100 Mbit/s full duplex: `net.tc` commit 7 of 7, an address 1.75 s
after a restart, 500 lines answered in 0.3 ms each, 2000 lines sent without waiting all back at 15 700 a second; nightly
without its hour 23 of 23, up again after 20 restarts and the watchdog, 500 connections one after another, 50 000 lines
sent without waiting all whole. `health.tc` passes on that build too.

The cable pulled out for nine seconds and put back: `++net` said "no cable", then the same address again; TCP, UDP and the
name answered after it, 2000 lines came back whole, and the board had not restarted.

An hour of it: `++id` over the serial port and over TCP every ten seconds, 343 rounds, none failed, the network never down
and no restart.

The same built in the browser (the console's "NUCLEO-H563ZI with Ethernet"), written with `tools/flash.sh`:
`provision.tc`, `net.tc` commit with 50 000 lines and 500 connections, and `health.tc` pass; run from RAM instead of the
flash, it was on the network and gave 2000 lines back whole.

Not tested: 10 Mbit/s, half duplex, an address without DHCP, I2C and SPI with a device, ADC2, the low-power modes.
