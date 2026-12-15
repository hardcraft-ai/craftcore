#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Loads a module into a running craftcore device over its serial port, and takes one out (macOS, Linux).

    insmod.py PORT sht40.cmod [sda=P0.0 scl=P0.1 …]
    insmod.py PORT -r sht40
    insmod.py PORT -l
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
        os.write(self.fd, line.encode() + b"\n")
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
    if what == "-l":
        print("\n".join(port.ask("++lsmod", until=lambda s: s.endswith("bytes free") or s.startswith("error"))))
        return
    if what == "-r":
        answer = (port.ask(f"++rmmod {rest[0]}", until=lambda s: s.startswith(("removed", "error"))) or ["no answer"])[-1]
        print(answer)
        sys.exit(not answer.startswith("removed"))
    data = open(what, "rb").read()

    def step(line, want):
        # Other lines (a module's readings) may come in between
        got = port.ask(line, until=lambda s: s == want or s.startswith(("loaded ", "error")))
        if not got or not (got[-1] == want or got[-1].startswith("loaded ")):
            sys.exit(got[-1] if got else "no answer")
        return got[-1]
    answer = step(" ".join([f"++insmod {len(data)}", *rest]), "0")
    for i in range(0, len(data), 240):
        part = data[i:i + 240]
        answer = step("++insmod +" + part.hex(), str(i + len(part)))
    print(answer)
    sys.exit(not answer.startswith("loaded "))


if __name__ == "__main__":
    main()
