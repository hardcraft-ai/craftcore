#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Loads modules into a running craftcore device over its serial port, and looks after those it keeps (macOS, Linux).

    insmod.py PORT sht40.cmod [sda=GP0 scl=GP1 …]     into RAM and into use, instead of one of the same name
    insmod.py PORT -l                                 what is loaded, and what is in the store
    insmod.py PORT -r sht40                           out of use

With a store in the device's flash, several versions side by side; a label is the module's version number or a word:

    insmod.py PORT -s sht40.cmod [dev]                into the store only (++loadmod)
    insmod.py PORT sht40 [dev] [sda=GP0 …]            that one into use; without a label the latest
    insmod.py PORT -d sht40 dev                       away from the store
    insmod.py PORT -a thermostat [dev] [key=value …]  starts the app, instead of the one that runs
    insmod.py PORT -x                                 stops the app
"""
import os
import select
import sys
import termios
import time


class Port:
    def __init__(self, path):
        self.fd = os.open(path, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
        t = termios.tcgetattr(self.fd)
        t[0] = t[1] = t[3] = 0
        t[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
        t[4] = t[5] = termios.B115200
        termios.tcsetattr(self.fd, termios.TCSANOW, t)
        os.set_blocking(self.fd, True)
        self.rest = b""
        self.ask("", 0.2)                   # an empty line ends what may be half typed; old text goes
        self.rest = b""                     # and half a line of a program that restarted in the middle of it

    def ask(self, line, wait=3.0, until=lambda s: False):
        data = line.encode() + b"\n"
        # The serial port of an ST-LINK/V2-1 stops for good at a multiple of 16 bytes sent at once, and at some 300 or more
        while data:
            n = min(len(data), 255)
            if n % 16 == 0:
                n -= 1
            os.write(self.fd, data[:n])
            data = data[n:]
            if data:
                time.sleep(0.008 + n / 11520)
        lines, end = [], time.monotonic() + wait
        while time.monotonic() < end:
            if select.select([self.fd], [], [], 0.05)[0]:
                self.rest += os.read(self.fd, 4096)
            while b"\n" in self.rest:
                s, self.rest = self.rest.split(b"\n", 1)
                lines.append(s.decode(errors="replace").strip())
                if until(lines[-1]):
                    return lines
        return lines


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    port, what, rest = Port(sys.argv[1]), sys.argv[2], sys.argv[3:]
    said = ("loaded ", "started ", "stored ", "deleted ", "removed ", "stopped ", "no app ", "error")

    def one(line):
        answer = (port.ask(line, until=lambda s: s.startswith(said)) or ["no answer"])[-1]
        print(answer)
        sys.exit(not answer.startswith(said[:-1]))

    if what == "-l":
        print("\n".join(port.ask("++lsmod", until=lambda s: s.endswith("bytes free") or s.startswith("error"))))
        store = port.ask("++store", until=lambda s: s.startswith(("room for", "error")))
        if store and not store[-1].startswith("error"):
            print("\n".join(["store:", *store]))
        return
    words = {"-r": "++rmmod", "-d": "++delmod", "-a": "++start", "-x": "++stop"}
    if what in words:
        one(" ".join([words[what], *rest]))
    command = "++insmod"
    if what == "-s":
        command, what, rest = "++loadmod", (rest or sys.exit(__doc__))[0], rest[1:]
    elif not os.path.exists(what) and not what.endswith(".cmod"):
        one(" ".join(["++insmod", what, *rest]))
    data = open(what, "rb").read()

    def step(line, want):
        # Other lines (a module's readings) may come in between
        got = port.ask(line, until=lambda s: s == want or s.startswith(said))
        if not got or not (got[-1] == want or got[-1].startswith(said[:3])):
            sys.exit(got[-1] if got else "no answer")
        return got[-1]
    answer = step(" ".join([f"{command} {len(data)}", *rest]), "0")
    for i in range(0, len(data), 240):
        part = data[i:i + 240]
        answer = step(f"{command} +" + part.hex(), str(i + len(part)))
    print(answer)
    sys.exit(not answer.startswith(said[:3]))


if __name__ == "__main__":
    main()
