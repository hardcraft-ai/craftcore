# SPDX-License-Identifier: Apache-2.0
"""The part of nedbg.mjs that runs on the computer a Curiosity Nano is plugged into (Linux):

  hid SERIAL         carries the debugger's HID reports, 64 bytes each, between it and standard input and output
  power SERIAL MS    cuts the chip's supply for MS milliseconds, with the debugger's commands (a text file on its drive)
"""
import fcntl
import glob
import os
import select
import sys
import time

what, serial = sys.argv[1:3]


def text(path):
    try:
        with open(path) as f:
            return f.read()
    except OSError:
        return ""


def end(words):
    sys.exit(words)


if what == "hid":
    node = next((p for p in glob.glob("/sys/class/hidraw/*")
                 if f"HID_UNIQ={serial}\n" in text(p + "/device/uevent") + "\n" and ":000003EB:" in text(p + "/device/uevent")), None)
    if not node:
        end(f"no nEDBG {serial} on this computer")
    try:
        fd = os.open("/dev/" + os.path.basename(node), os.O_RDWR)
        fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except BlockingIOError:
        end(f"the nEDBG {serial} is in use by another nedbg.mjs")
    except OSError as e:
        end(f"the nEDBG {serial}: {e.strerror}")
    print("ready", file=sys.stderr, flush=True)
    held = b""
    while True:
        for f in select.select([0, fd], [], [])[0]:
            if f == fd:
                os.write(1, os.read(fd, 64).ljust(64, b"\0"))
                continue
            data = os.read(0, 4096)
            if not data:
                sys.exit(0)
            held += data
            while len(held) >= 64:
                os.write(fd, b"\0" + held[:64])     # report 0
                held = held[64:]
else:
    where = None
    for disk in glob.glob("/sys/block/sd*"):
        d = os.path.realpath(disk)
        while len(d) > 1 and not os.path.exists(d + "/serial"):
            d = os.path.dirname(d)
        if text(d + "/serial").strip() == serial:
            name = "/dev/" + os.path.basename(disk)
            where = next((m.split()[1] for m in text("/proc/mounts").splitlines() if m.split()[0] == name), None)
            where or end(f"the drive of the nEDBG {serial}, {name}, is not mounted")
    where or end(f"no drive of an nEDBG {serial} on this computer")

    def command(words):
        fd = os.open(where + "/CMD.TXT", os.O_WRONLY | os.O_CREAT | os.O_TRUNC)
        os.write(fd, words.encode())
        os.fsync(fd)
        os.close(fd)
    command("CMD:0V")
    time.sleep(int(sys.argv[3]) / 1000)
    command("CMD:3V3")
