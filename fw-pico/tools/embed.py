#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Gzips a file into a C header: python3 embed.py IN OUT.h NAME  ->  static const unsigned char NAME[] = {...};"""
import gzip, sys

src, out, name = sys.argv[1:4]
data = gzip.compress(open(src, "rb").read(), compresslevel=9, mtime=0)
rows = [", ".join(f"0x{b:02x}" for b in data[i:i + 16]) for i in range(0, len(data), 16)]
open(out, "w").write(f"// Generated from {src.rsplit('/', 1)[-1]} by embed.py: gzip, {len(data)} bytes\n#pragma once\n"
                     f"static const unsigned char {name}[] = {{\n  " + ",\n  ".join(rows) + "\n};\n")
