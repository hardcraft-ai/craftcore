# SPDX-License-Identifier: Apache-2.0
"""The serial port of an ESP32 board, by the serial number of its USB chip (or its own, where the ESP32 is on USB
itself), which has to be in the port's name; CRAFT_PORT names the port outright. With "reset" the chip is
reset through it.

usage: python3 port.py SERIAL [reset]

An ESP32-S3's own USB port resets the chip on the same signals. The boards with a USB chip wire the port's two control lines so that EN is low while RTS is on and DTR off, and GPIO0 is low (the ROM's
download mode) while DTR is on and RTS off. A program that opens the port turns both on, which does neither, so the port
may be open in another program meanwhile.
"""
import fcntl
import glob
import os
import struct
import sys
import termios
import time

named = os.environ.get("CRAFT_PORT")
ports = [named] if named else sorted(p for at in ("/dev/serial/by-id/*", "/dev/cu.*") for p in glob.glob(at) if sys.argv[1] in p)
if len(ports) != 1:
    sys.exit(f"port.py: {len(ports)} serial ports with {sys.argv[1]} in their name")
if sys.argv[2:] != ["reset"]:
    print(ports[0])
    sys.exit()
own = os.environ.get("CRAFT_PORT_FD")          # open already in the program that asks
fd = int(own) if own else os.open(ports[0], os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
dtr, both = struct.pack("i", termios.TIOCM_DTR), struct.pack("i", termios.TIOCM_DTR | termios.TIOCM_RTS)
fcntl.ioctl(fd, termios.TIOCMBIS, both)
fcntl.ioctl(fd, termios.TIOCMBIC, dtr)
time.sleep(0.05)
fcntl.ioctl(fd, termios.TIOCMBIS, dtr)
os.close(fd)
