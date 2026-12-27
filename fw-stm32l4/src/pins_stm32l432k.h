// SPDX-License-Identifier: Apache-2.0
// Which pins reach which parts of the 32-pin STM32L432 (KB and KC), from its datasheet; the same as ST's open pin
// data gives through fw-stm32h5/tools/pins.py.
// PA11 and PA12 are the USB port's and are not here.
// The pins the package has, a bit for each: PA0 to PA15, PB0, PB1, PB3 to PB7, PC14, PC15, PH3
#define CRAFT_PORT_PINS(port) ((port) == 0 ? 0xffffu : (port) == 1 ? 0x00fbu : (port) == 2 ? 0xc000u : (port) == 7 ? 0x0008u : 0u)
// { the pin, its alternate function, the number of the part, the line or channel }
static const struct route uart_pins[] = {       // 0 TX, 1 RX
    { PA( 2),  7,  2,  0 },
    { PA( 3),  7,  2,  1 },
    { PA( 9),  7,  1,  0 },
    { PA(10),  7,  1,  1 },
    { PA(15),  3,  2,  1 },
    { PB( 6),  7,  1,  0 },
    { PB( 7),  7,  1,  1 },
};
static const struct route spi_pins[] = {       // 0 SCK, 1 MOSI, 2 MISO
    { PA( 1),  5,  1,  0 },
    { PA( 5),  5,  1,  0 },
    { PA( 6),  5,  1,  2 },
    { PA( 7),  5,  1,  1 },
    { PB( 3),  5,  1,  0 },
    { PB( 3),  6,  3,  0 },
    { PB( 4),  5,  1,  2 },
    { PB( 4),  6,  3,  2 },
    { PB( 5),  5,  1,  1 },
    { PB( 5),  6,  3,  1 },
};
static const struct route tim_pins[] = {       // channel 1 is 0; 4 more for its N output
    { PA( 0),  1,  2,  0 },
    { PA( 1),  1,  2,  1 },
    { PA( 1), 14, 15,  4 },
    { PA( 2),  1,  2,  2 },
    { PA( 2), 14, 15,  0 },
    { PA( 3),  1,  2,  3 },
    { PA( 3), 14, 15,  1 },
    { PA( 5),  1,  2,  0 },
    { PA( 6), 14, 16,  0 },
    { PA( 7),  1,  1,  4 },
    { PA( 8),  1,  1,  0 },
    { PA( 9),  1,  1,  1 },
    { PA(10),  1,  1,  2 },
    { PA(15),  1,  2,  0 },
    { PB( 0),  1,  1,  5 },
    { PB( 1),  1,  1,  6 },
    { PB( 3),  1,  2,  1 },
    { PB( 6), 14, 16,  4 },
};
static const struct route adc_pins[] = {       // the input
    { PA( 0),  0,  1,  5 },
    { PA( 1),  0,  1,  6 },
    { PA( 2),  0,  1,  7 },
    { PA( 3),  0,  1,  8 },
    { PA( 4),  0,  1,  9 },
    { PA( 5),  0,  1, 10 },
    { PA( 6),  0,  1, 11 },
    { PA( 7),  0,  1, 12 },
    { PB( 0),  0,  1, 15 },
    { PB( 1),  0,  1, 16 },
};
