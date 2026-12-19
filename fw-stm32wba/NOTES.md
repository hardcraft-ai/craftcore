# STM32WBA55 notes

- **The core is behind access port 1.** A generic Cortex-M setup on AP 0 reads a part number of 0; with `-ap-num 1`
  the Cortex-M33 (CPUID 0x410FD214) answers. `target/stm32wbax.cfg` knows this.
- OpenOCD 0.12.0 as most systems package it has no flash driver for the family; xPack OpenOCD 0.12.0-7 has one.
- DBGMCU IDCODE 0x20006492 on our board: device 0x492, revision 0x2000. Flash 1 MB in one bank of 8 kB pages, RAM
  128 kB. The 96-bit unique number is at 0x0FF90700.
- The board's virtual serial port is **USART1** on PB12 (TX, AF7) and PA8 (RX, AF7). The user manual's table names
  LPUART1; the pins and the working port say USART1.
- LEDs LD1 PB4 (blue), LD2 PB11 (green), LD3 PB8 (red), lit by a low pin. Buttons B1 PC13, B2 PB6, B3 PB7, each to
  ground when pressed: use a pull-up.
- After reset the chip runs from HSI16 in voltage range 2. We go to range 1 (PWR_VOSR, wait for VOSRDY), two flash
  wait states, PLL1 from HSI16 (M 1, N 12, R 2: VCO 192 MHz, 96 MHz out). The clock may rise by at most 43 MHz in one
  step: switch with PLL1RCLKPRE set (divided, three steps) and clear it after, waiting for PLL1RCLKPRERDY. HPRE5
  (AHB5 at most 32 MHz, and at least 16 MHz while the radio runs) is written before the switch and takes effect with
  it: 96 / 3.
- The ADC is ADC4, unlike the other families' ADCs; not written yet.
- GPIOH is at GPIOA + 0x1C00, so the port address is still GPIOA + 0x400 × port.
