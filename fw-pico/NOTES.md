# Notes for an AI: RP2040 and RP2350 boards (Pico, Pico W, Pico 2)

What to know before wiring something to a Pico or writing a driver for it. The API is
[common/hal.h](../common/hal.h); pins are named `GP0` to `GP28`.

## Which pins do what

| Part | Pins |
| --- | --- |
| Digital, edges, I2C, soft SPI | any of GP0 to GP22, GP26 to GP28 |
| `craft_adc` | GP26, GP27, GP28 |
| `craft_pwm` | any pin. GP0 and GP1 share a timer and so a frequency, GP2 and GP3, and so on; GP*n* and GP*n*+16 are the same output |
| `craft_uart_open` | UART0: TX GP0, GP12, GP16; RX GP1, GP13, GP17. UART1: TX GP4, GP8, GP20; RX GP5, GP9, GP21. Both can be open at once |
| `craft_spi_open`, the chip's own part | SPI0: clock GP2, GP6, GP18, GP22; out GP3, GP7, GP19; in GP0, GP4, GP16, GP20. SPI1: clock GP10, GP14, GP26; out GP11, GP15, GP27; in GP8, GP12, GP28. Any other pins work too, slower |

Not to be had: GP23 to GP25 and GP29, which the board uses itself (supply, LED; the radio of a W).

## Good to know

- The line protocol is on USB, so both UARTs are free for modules.
- 3.3 V pins, not 5 V tolerant. A 5 V module's output needs a divider or a level shifter. VBUS (pin 40) gives 5 V from USB.
- The ADC reads a few tens of millivolts high near zero (50 mV for a pin held to ground by its own pull-down) and is
  measured against the board's 3.3 V, so a noisy supply shows in the reading.
- The pull-ups are weak (50 to 80 kΩ). Short I2C wires work with them; add 4.7 kΩ if a device comes and goes.
- A module file (`.cmod`) built for an STM32F0 loads on an RP2040 as it is: both are Cortex-M0+ class.
- An update goes in over the same USB (`++update`), is on trial for five minutes, and goes back by itself if not confirmed.
- **Modules in flash**: the store (`src/store.c`) is 44 kB at 0x1F0000, on boards with more than 2 MB 256 kB at 0x200000.
  The log of events (`++log`, `src/log.c`) has the 8 kB after it. The store was 48 kB before the log: a module in its last 4 kB is gone.
  Wi-Fi settings and Bluetooth bonds are at the very end of flash: do not let the store grow into them.
- **`watchdog_reboot()` does not stop the program.** It only sets the watchdog short; a main loop that goes on feeding
  it never restarts, or much later, at the next flash erase. Loop in place after it. `craft_poll()` stops feeding once
  it was called, so `picotool reboot` works on a running program.
- **The watchdog's scratch registers 3 to 7 are taken**: 3 by the log's count of repeated starts, 4 by the SDK, 5 to 7 by `++last` (how the program ended, a
  fault's address). They keep over a restart what the RAM does not, as the bootloader runs in between.
- **`++last` gives a fault's address**: `arm-none-eabi-addr2line -e hello.elf ADDRESS` says the line. The SDK's `panic()`
  ends in a fault of its own, in `_exit`, so its message on the serial port says more.
