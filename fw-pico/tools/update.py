#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Updates the firmware of a Hardcraft adapter over its USB serial port, through the update bootloader.

usage: python3 update.py PORT FILE.fw [--from OLD.fw]       (macOS, Linux; PORT like /dev/cu.usbmodem1101 or /dev/ttyACM0)

The image is sent to the adapter's staging slot and checked there. The bootloader then exchanges it with the
running image and starts it on trial; this script confirms it once the adapter answers with the new version.
Without the confirmation the bootloader brings the previous image back at the next restart, at the latest after
five minutes. Nothing is changed if the transfer is interrupted: run the script again.

--from names the update file of the program the adapter runs now: only the difference is sent, when that is what it
runs and its craftcore can take one (it needs Node.js here). Otherwise the whole image goes.

Test options (bootloader built with CRAFT_BOOT_TEST): --fail N restarts the bootloader at step N of the
exchange, --no-confirm leaves the new image on trial, --revert [N] then restarts it unconfirmed.
"""
import argparse
import base64
import os
import select
import struct
import subprocess
import sys
import tempfile
import termios
import time
import zlib

CHUNK = 288     # bytes of image per line


class Port:
    def __init__(self, path):
        self.path = path
        self.fd = None
        self.open()

    def open(self, wait=30.0):
        end = time.time() + wait
        while True:
            try:
                self.fd = os.open(self.path, os.O_RDWR | os.O_NOCTTY)
                break
            except OSError:
                if time.time() > end:
                    raise SystemExit(f"{self.path} did not come back")
                time.sleep(0.5)
        a = termios.tcgetattr(self.fd)
        a[0] = a[1] = 0
        a[3] &= ~(termios.ICANON | termios.ECHO | termios.ISIG)
        a[4] = a[5] = termios.B115200
        termios.tcsetattr(self.fd, termios.TCSANOW, a)

    def close(self):
        if self.fd is not None:
            try:
                os.close(self.fd)
            except OSError:
                pass
            self.fd = None

    def ask(self, line, wait=5.0, tries=4):
        """Sends one line and returns the reply line. A lost reply (another program opened the port for a moment) is
        answered by sending the line again: every ++fw command can be repeated, and a repeated piece of data is
        answered with the offset the adapter expects."""
        for attempt in range(tries):
            try:
                return self.ask_once(line, wait)
            except (TimeoutError, OSError):
                if attempt == tries - 1:
                    raise
                self.close()
                self.open()

    def ask_once(self, line, wait):
        while select.select([self.fd], [], [], 0)[0]:
            os.read(self.fd, 4096)                  # drop anything left over
        os.write(self.fd, line.encode() + b"\n")
        out, end = b"", time.time() + wait
        while not out.endswith(b"\n"):
            if not select.select([self.fd], [], [], max(0.0, end - time.time()))[0]:
                raise TimeoutError(f"no reply to {line[:30]!r}")
            out += os.read(self.fd, 4096)
        return out.decode(errors="replace").strip()


def restart(port):
    """The adapter leaves the bus and comes back; wait until it answers again."""
    port.close()
    time.sleep(2.0)
    end = time.time() + 120
    while time.time() < end:
        try:
            port.open(wait=60)
            return port.ask("++id", wait=2.0, tries=1)
        except (TimeoutError, OSError):
            port.close()
            time.sleep(1.0)
    raise SystemExit("the adapter did not come back")


p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
p.add_argument("port")
p.add_argument("file")
p.add_argument("--from", dest="old", metavar="OLD.fw")
p.add_argument("--fail", type=int)
p.add_argument("--no-confirm", action="store_true")
p.add_argument("--revert", type=int, nargs="?", const=0)
a = p.parse_args()

fw = open(a.file, "rb").read()
if fw[:4] != b"BCFW" or zlib.crc32(fw[:84]) != struct.unpack_from("<I", fw, 84)[0]:
    raise SystemExit(f"{a.file} is not a Hardcraft update file")
header, size, sha, version, target = struct.unpack_from("<II32s24s16s", fw, 4)
version, target, image = version.rstrip(b"\0").decode(), target.rstrip(b"\0").decode(), fw[header:]
if len(image) != size:
    raise SystemExit(f"{a.file} is cut short")

port = Port(a.port)
print("adapter:", port.ask("++id"))
print("before: ", port.ask("++fw"))
t0 = time.time()
reply = port.ask(f"++fw begin {size} {sha.hex()} {target} {version}")
if not reply.startswith("ok"):
    raise SystemExit(reply)
body = image
if a.old:
    old = open(a.old, "rb").read()
    if port.ask("++fw base") == f"ok {struct.unpack_from('<I', old, 8)[0]} {old[12:44].hex()}":
        with tempfile.NamedTemporaryFile() as f:
            subprocess.run(["node", os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../tools/delta.mjs"), a.old, a.file, f.name], check=True)
            delta = f.read()
        if len(delta) < size and port.ask(f"++fw delta {len(delta)}") == "ok 0":
            body = delta
    if body is image:
        print("the adapter does not take a difference from that file: the whole image goes")
sent = 0
while sent < len(body):
    reply = port.ask(f"++fw data {sent} {base64.b64encode(body[sent:sent + CHUNK]).decode()}")
    if reply.startswith("ok "):
        sent = int(reply[3:])
    elif reply.startswith("error: fw expected "):
        sent = int(reply[19:])              # the adapter says where it is
    else:
        raise SystemExit(reply)
print(f"sent {len(body)} bytes for an image of {size} in {time.time() - t0:.1f} s")
reply = port.ask("++fw end", wait=15)
if reply != "ok staged":
    raise SystemExit(reply)
t0 = time.time()
try:
    reply = port.ask("++fw install" + (f" {a.fail}" if a.fail else ""), tries=1)
except TimeoutError:
    reply = "ok"            # the reply was lost and the adapter is already restarting; what it runs is checked below
if not reply.startswith("ok"):
    raise SystemExit(reply)
identity = restart(port)
print(f"back after {time.time() - t0:.1f} s: {identity}")
state = port.ask("++fw")
print("after:  ", state)
if f" {version}" not in identity:
    raise SystemExit("the new image is not running: " + state)
if a.revert is not None:
    port.ask("++fw revert" + (f" {a.revert}" if a.revert else ""))
    print("reverted:", restart(port), "|", port.ask("++fw"))
elif not a.no_confirm:
    print(port.ask("++fw confirm"), "|", port.ask("++fw"))
print("slots:  ", port.ask("++fw verify", wait=15))
