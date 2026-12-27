#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""A board's package for the i.MX page: pack.py BOARD.json OUT.imxboard

BOARD.json is the package (console/imx.js says what is in it) with file names, relative to it, in "files":
  "ddr": "ddr.bin"                                   as it is
  "uboot": {"file": "u-boot-dtb.bin", "at": "87800000"}   a plain program: gets a vector table in front, for {"imx": "uboot"}
"""
import base64, json, os, struct, sys


def ivt(program, at):
    head = struct.pack('<8I', 0x402000d1, at, 0, 0, at - 0x3e0, at - 0x400, 0, 0) + struct.pack('<4I', at - 0x400, len(program) + 0x400, 0, 0)
    return head.ljust(0x400, b'\0') + program


def main(source, out):
    board = json.load(open(source))
    assert board.get('format') == 'imxboard/1', 'format is not imxboard/1'
    here = os.path.dirname(os.path.abspath(source))
    for name, f in board['files'].items():
        spec = {'file': f} if isinstance(f, str) else f
        data = open(os.path.join(here, spec['file']), 'rb').read()
        if 'at' in spec:
            data = ivt(data, int(spec['at'], 16))
        board['files'][name] = base64.b64encode(data).decode()
    json.dump(board, open(out, 'w'))
    print(f'{out}: {os.path.getsize(out) // 1024} kB, {len(board["files"])} files')


if __name__ == '__main__':
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    main(*sys.argv[1:])
