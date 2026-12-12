#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Packs the craftcore bootloader and a device's application for an RP2040 or RP2350 board.

  --uf2 FILE   full image for the first installation over USB (BOOTSEL): bootloader, application, manifest, and an
               empty update journal
  --fw FILE    update file for the bootloader path: a 96-byte header (below) followed by the application

The flash layout is the one in boot/layout.h, the same on both chips.
"""
import argparse
import hashlib
import struct
import zlib

XIP = 0x10000000
BOOT_SIZE = 0x8000
SLOT_SIZE = 0xEF000
SLOT_A = BOOT_SIZE
MANIFEST_OFFSET = SLOT_SIZE - 0x1000
JOURNAL = SLOT_A + 2 * SLOT_SIZE
BOOT_VERSION_AT = BOOT_SIZE - 16
MANIFEST_MAGIC = 0x464D4342         # "BCMF"
FW_MAGIC = b"BCFW"
FAMILY = {"rp2040": 0xE48BFF56, "rp2350": 0xE48BFF59}      # RP2350: Arm, secure


def manifest(image, version, target):
    m = struct.pack("<II32s24s16s", MANIFEST_MAGIC, len(image), hashlib.sha256(image).digest(), version.encode(), target.encode())
    return m + struct.pack("<I", zlib.crc32(m))


def uf2(pieces, chip):
    """pieces: [(flash offset, bytes)] -> UF2 file contents, 256 bytes of payload per block.

    Every piece starts on a flash sector and is padded to whole sectors (16 blocks). The RP2040 ROM decides when to
    erase from a block's position in the file, sixteen blocks to a sector, not from its address: a piece that began
    in the middle of such a group was programmed over the old contents without an erase (measured, 2026-11-29).
    """
    blocks = []
    for offset, data in pieces:
        assert offset % 4096 == 0
        data += b"\xff" * (-len(data) % 4096)
        blocks += [(XIP + offset + i, data[i:i + 256]) for i in range(0, len(data), 256)]
    out = b""
    if chip == "rp2350":
        # A block before the image as in the SDK's own .uf2 for an RP2350 (its erratum E10: a drive copy could
        # otherwise land in a partition instead of where the addresses say): a family of its own, at the top of
        # flash, 0xef bytes and an extension tag
        out += struct.pack("<IIIIIIII", 0x0A324655, 0x9E5D5157, 0xA000, 0x10FFFF00, 256, 0, 2, 0xE48BFF57)
        out += (b"\xef" * 256 + bytes([0x04, 0xE3, 0x57, 0x99])).ljust(476, b"\0") + struct.pack("<I", 0x0AB16F30)
    for n, (address, payload) in enumerate(blocks):
        out += struct.pack("<IIIIIIII", 0x0A324655, 0x9E5D5157, 0x2000, address, 256, n, len(blocks), FAMILY[chip])
        out += payload.ljust(476, b"\0") + struct.pack("<I", 0x0AB16F30)
    return out


p = argparse.ArgumentParser()
for name in ("boot", "app", "version", "boot-version", "target", "uf2", "fw"):
    p.add_argument("--" + name, required=True)
p.add_argument("--chip", choices=sorted(FAMILY), default="rp2040")
a = p.parse_args()

boot = open(a.boot, "rb").read()
app = open(a.app, "rb").read()
if len(boot) > BOOT_VERSION_AT:
    raise SystemExit(f"bootloader is {len(boot)} bytes, the limit is {BOOT_VERSION_AT}")
if len(app) > MANIFEST_OFFSET:
    raise SystemExit(f"application is {len(app)} bytes, the limit is {MANIFEST_OFFSET}")
if len(a.version) > 23 or len(a.target) > 15 or len(a.boot_version) > 15:
    raise SystemExit("version or target name too long")

boot = boot.ljust(BOOT_VERSION_AT, b"\xff") + a.boot_version.encode().ljust(16, b"\0")
# The journal is cleared as well: a board flashed this way in the middle of a trial would otherwise have the fresh
# image exchanged away at its first start.
open(a.uf2, "wb").write(uf2([(0, boot), (SLOT_A, app), (SLOT_A + MANIFEST_OFFSET, manifest(app, a.version, a.target)),
                             (JOURNAL, b"\xff" * 4096)], a.chip))

# magic, header size, image size, sha256, version, target, CRC-32 of the header so far
header = FW_MAGIC + struct.pack("<II32s24s16s", 96, len(app), hashlib.sha256(app).digest(), a.version.encode(), a.target.encode())
header += struct.pack("<I", zlib.crc32(header))
header = header.ljust(96, b"\0")
open(a.fw, "wb").write(header + app)
print(f"bootloader {len(open(a.boot, 'rb').read())} bytes, application {len(app)} bytes ({a.version}, {a.target}) -> {a.uf2}, {a.fw}")
