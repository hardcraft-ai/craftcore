#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Packs what ESP-IDF built into one file for the first installation and one for updates (++fw)."""
import argparse
import hashlib
import struct
import zlib

p = argparse.ArgumentParser(description=__doc__)
for name in ("bootloader", "bootloader-at", "partitions", "otadata", "app", "version", "target", "full", "fw"):
    p.add_argument("--" + name, required=True)
a = p.parse_args()

start = int(a.bootloader_at, 0)
image = b""
for at, path in ((start, a.bootloader), (0x8000, a.partitions), (0xE000, a.otadata), (0x10000, a.app)):
    data = open(path, "rb").read()
    if len(image) > at - start:
        raise SystemExit(f"{path} at {at:#x} would lie over what is before it")
    image = image.ljust(at - start, b"\xff") + data
open(a.full, "wb").write(image)

app = open(a.app, "rb").read()
if len(a.version) > 23 or len(a.target) > 15:
    raise SystemExit("the version has room for 23 characters and the board for 15")
if len(app) > 0x1C0000:
    raise SystemExit(f"the program is {len(app)} bytes, the limit is {0x1C0000}")
# The same header as of every .fw file: "BCFW", its length, the image's length, SHA-256, version, board, CRC-32
header = b"BCFW" + struct.pack("<II32s24s16s", 96, len(app), hashlib.sha256(app).digest(), a.version.encode(), a.target.encode())
header += struct.pack("<I", zlib.crc32(header))
open(a.fw, "wb").write(header.ljust(96, b"\0") + app)
print(f"{a.full}: {len(image)} bytes, for address {start:#x}; {a.fw}: program {len(app)} bytes ({a.version}, {a.target})")
