#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""A .bin as a .uf2 for the Adafruit nRF52 bootloader: blocks of 256 bytes, family nRF52840.

    uf2.py program.bin 0x27000 program.uf2
"""
import struct
import sys

FAMILY_NRF52840 = 0xADA52840


def uf2(data: bytes, base: int, family: int = FAMILY_NRF52840) -> bytes:
    data += b"\xff" * (-len(data) % 256)
    n = len(data) // 256
    out = bytearray()
    for i in range(n):
        head = struct.pack("<IIIIIIII", 0x0A324655, 0x9E5D5157, 0x2000, base + 256 * i, 256, i, n, family)
        out += head + data[256 * i:256 * i + 256] + b"\0" * (476 - 256) + struct.pack("<I", 0x0AB16F30)
    return bytes(out)


if __name__ == "__main__":
    src, base, dst = sys.argv[1], int(sys.argv[2], 0), sys.argv[3]
    with open(src, "rb") as f:
        out = uf2(f.read(), base)
    with open(dst, "wb") as f:
        f.write(out)
