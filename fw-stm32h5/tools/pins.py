#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
# Writes src/pins_<chip>.h: which pins reach the chip's UARTs, SPIs, timers and ADCs, read from ST's open pin data as
# the Zephyr project keeps it (hal_stm32, dts/st/h5). For the 144-pin STM32H563:
#   python3 fw-stm32h5/tools/pins.py .../dts/st/h5/stm32h563zitx-pinctrl.dtsi stm32h563z > fw-stm32h5/src/pins_stm32h563z.h
# (fw-stm32g0 has its table from here too, dts/st/g0)
import re
import sys

text = open(sys.argv[1], encoding='utf8').read()
uart, spi, tim, adc = set(), set(), set(), set()
for name, port, n, fn in re.findall(r"(\w+): \w+ \{\s*pinmux = <STM32_PINMUX\('([A-I])', (\d+), (\w+)\)>", text):
    pin = (ord(port) - ord('A')) * 16 + int(n)
    if pin >= 128:
        continue
    af = int(fn[2:]) if fn.startswith('AF') else 0
    if m := re.match(r'(?:usart|uart)(\d+)_(tx|rx)_', name):
        uart.add((pin, af, int(m[1]), ('tx', 'rx').index(m[2])))
    elif m := re.match(r'spi([123])_(sck|mosi|miso)_', name):
        spi.add((pin, af, int(m[1]), ('sck', 'mosi', 'miso').index(m[2])))
    elif m := re.match(r'tim(\d+)_ch(\d)(n?)_', name):
        tim.add((pin, af, int(m[1]), int(m[2]) - 1 + (4 if m[3] else 0)))
    elif m := re.match(r'adc(\d)_inp?(\d+)_', name):
        adc.add((pin, 0, int(m[1]), int(m[2])))

print('// SPDX-License-Identifier: Apache-2.0')
print('// Which pins reach which parts of the %s; written by fw-stm32h5/tools/pins.py from ST\'s open pin data' % sys.argv[2])
print('// { the pin, its alternate function, the number of the part, the line or channel }')
for what, about, entries in (('uart_pins', '0 TX, 1 RX', uart), ('spi_pins', '0 SCK, 1 MOSI, 2 MISO', spi),
                             ('tim_pins', 'channel 1 is 0; 4 more for its N output', tim), ('adc_pins', 'the input', adc)):
    print('static const struct route %s[] = {       // %s' % (what, about))
    for e in sorted(entries):
        print('    { P%s(%2d), %2d, %2d, %2d },' % ('ABCDEFGH'[e[0] // 16], e[0] % 16, e[1], e[2], e[3]))
    print('};')
