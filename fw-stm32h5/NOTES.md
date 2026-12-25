# Notes for an AI: STM32H563

What to know before wiring something to a NUCLEO-H563ZI or writing a driver. The API is
[common/hal.h](../common/hal.h); pins are named `PA0` to `PH1`. The whole tables, pin by pin, are in
[src/pins_stm32h563z.h](src/pins_stm32h563z.h).

## Which pins do what

| Part | Pins |
| --- | --- |
| Digital, edges, I2C, soft SPI | every pin the package has, but the ones below |
| `craft_adc` | PA0 to PA7, PB0, PB1, PC0 to PC5, PF11 to PF14 |
| `craft_pwm` | 55 pins, such as PA5, PB8, PB9, PC6 to PC9, PD12 to PD15, PE9 to PE14. Twelve timers, each with one frequency for all its pins |
| `craft_uart_open`, four at most | TX and RX of the same part: PB6 and PB7, PC10 and PC11, PC12 and PD2, PD5 and PD6, PE8 and PE7, PG14 and PG9 |
| `craft_spi_open`, the chip's own part | clock, out, in: PA5, PB5, PG9; PB13, PC3, PC2; PC10, PC12, PC11. Any other pins work too, slower |

The chip's own SPI runs at 100 MHz divided by 2, 4, 8 and so on to 256: 50 MHz at the most, and the next one below what
was asked.

## Not free on the board

- PB0 (green LED), PD8 and PD9 (the serial port), PA13 and PA14 (the debug port) are refused by `craft_pin()`.
- PF4 (yellow LED) and PG4 (red LED): usable, and lit when high.
- PC13: the blue button, high when pressed. The black one is the reset.
- PA1, PA2, PA7, PB15, PC1, PC4, PC5, PG11, PG13 go to the network chip.
- PA11 and PA12 are the second USB-C socket, the chip's own; PA4 measures that socket's supply through a divider, so it
  is no good as an analog output.

## Good to know

- **Edges share sixteen lines**, one for the pins of the same number: PA3 and PB3 cannot be watched at once.
- **While the ADC reads a pin, its pull does nothing.** A pin with nothing on it reads what it likes.
- The ADC measures against the supply, and the supply once, at the first reading, against the chip's own reference.
- A PWM pin whose timer already runs at another frequency is refused when the pin has no other timer; craftcore looks
  for a free one first.
- **The factory's data beside the flash (0x08FFF800 on: the serial number, the flash's size, the reference's
  calibration) cannot be read through the instruction cache**: a read of it is a bus fault. craftcore reads it
  before the cache is on.
- Closing an SPI must leave SSI set: without it the part takes itself for a second controller on the bus, sets MODF and
  stays locked.
- The watchdog's status register has a bit that stays set while it runs: wait for its update bits only, not for zero.
- **Ethernet:** the PHY is a LAN8742A at address 0 on RMII; it gives the 50 MHz the MAC runs from, and the MAC's DMA does
  not come out of its reset without it. RMII is chosen in SBS (its clock on first) before the MAC's clocks. TXD1 is PB15.
  The DMA's tail pointers stand past the last descriptor: it then goes by the owner's bit alone.
- **For probe tools:** the core is behind access port 1; access port 0 is a bus without it. The identity is at
  0x44024000, not at 0xE0044000 as on many STM32s, which reads 0. The flash is written 16 bytes at a time, each once
  between erases of its 8 kB sector.
- A charge-only or poor USB cable lights the ST-LINK but leaves the board off the USB, or makes a write fail: try
  another cable before looking further.
