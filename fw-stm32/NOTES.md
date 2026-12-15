# Notes for an AI: STM32F042 and STM32F072

What to know before wiring something to these chips or writing a driver. The API is
[common/hal.h](../common/hal.h); pins are named `PA0`, `PB7` and so on.

## Which pins do what

| Part | Pins |
| --- | --- |
| Digital, I2C, soft SPI | any pin the package has, but PA11 and PA12 (USB), PA13 and PA14 (debug) |
| Edges | one interrupt for each pin *number*: PA3 and PB3 cannot both be watched |
| `craft_adc` | PA0 to PA7, PB0, PB1, PC0 to PC5 |
| `craft_pwm` | TIM1: PA8, PA9, PA10. TIM2: PA0 to PA3, PA5, PA15, PB3, PB10, PB11. TIM3: PA6, PA7, PB0, PB1, PB4, PB5, PC6 to PC9. TIM16: PB8. TIM17: PB9. Pins of one timer share its frequency; PA0, PA5 and PA15 are the same output, as are PA6, PB4 and PC6, and so on |
| `craft_uart_open` | USART1: TX PA9 or PB6, RX PA10 or PB7. USART2: TX PA2, RX PA3 or PA15 |
| `craft_spi_open`, the chip's own part | SPI1: clock PA5 or PB3, out PA7 or PB5, in PA6 or PB4. SPI2 (F072): clock PB13, out PB15, in PB14. Any other pins work too, slower |

## Good to know

- The line protocol is on USB, so both USARTs are free for modules.
- Many pins are 5 V tolerant (marked FT in the datasheet), but **not while used as an analog input**, and PC13 to PC15
  can hardly drive anything.
- Millivolts are worked out from the factory's reading of the internal reference, so they hold whatever the supply is.
- An STM32F042 has 32 kB of flash and 6 kB of RAM: the module example takes 87 % of the flash. Leave `MODULES_RAM`
  small there, or compile the drivers in.
- Cortex-M0: no unaligned reads and no hardware division. A driver that casts a byte buffer to `uint32_t *` stops here
  first, so put numbers together from bytes.
- These parts of the HAL (ADC, PWM, UART, SPI) are built but not yet tried on an STM32.
