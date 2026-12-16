#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
# Writes src/pins_<chip>.h: what each pin of a SAM or PIC32CM can do, read from the chip's header in Microchip's
# device pack (the PINMUX_ names). For a new chip:
#   python3 fw-sam/tools/pins.py build/_deps/.../include/pio/same51j20a.h > fw-sam/src/pins_same51j20a.h
import os
import re
import sys

text = open(sys.argv[1], encoding='utf8', errors='replace').read()
chip = os.path.basename(sys.argv[1])[:-2]
pins = {}
for port, n in re.findall(r'define PORT_P([AB])(\d\d)\s', text):
    pins['AB'.index(port) * 32 + int(n)] = {}
for port, n, fn, what in re.findall(r'define PINMUX_P([AB])(\d\d)([A-N])_(\w+)', text):
    pin = pins.setdefault('AB'.index(port) * 32 + int(n), {})
    if m := re.fullmatch(r'SERCOM(\d)_PAD(\d)', what):
        pin.setdefault('sercom', []).append((fn, int(m[1]), int(m[2])))
    elif m := re.fullmatch(r'EIC_EXTINT(\d+)', what):
        pin['ext'] = int(m[1])
    elif m := re.fullmatch(r'ADC(\d)_AIN(\d+)', what):
        pin.setdefault('adc', []).append((int(m[1]), int(m[2])))
    elif m := re.fullmatch(r'TCC(\d)_WO(\d)', what):
        pin.setdefault('tcc', []).append((fn, int(m[1]), int(m[2])))


def mux(entries):           # two at most: the function's number, the part, its pad or output
    two = (sorted(entries) + [None, None])[:2]
    return ', '.join('NONE' if e is None else 'MUX(%d, %d, %d)' % ('ABCDEFGHIJKLMN'.index(e[0]), e[1], e[2]) for e in two)


print('// SPDX-License-Identifier: Apache-2.0')
print('// What each pin of the %s can do; written by tools/pins.py from the names in the chip\'s header' % chip)
print('static const struct pin pins[CRAFT_PINS] = {')
for p in sorted(pins):
    d = pins[p]
    adc = sorted(d.get('adc', []))
    print('    [%2d] = { 1, %2d, %s, { %s }, { %s } },     // P%s%d' % (
        p, d.get('ext', -1), 'AIN(%d, %2d)' % adc[0] if adc else 'NONE      ', mux(d.get('sercom', [])), mux(d.get('tcc', [])),
        'AB'[p // 32], p % 32))
print('};')
