# SPDX-License-Identifier: Apache-2.0
"""A craftcore device as a TestCraft keyword library (testcraft py craftcore_device:Device).

The device is named by its USB serial number, the board's own unique id that `++id` gives too: the library finds
its serial port from that, never from a port name, which changes with the socket and the order of plugging in.
A board whose serial port is its debugger's (an ST-LINK on a Nucleo) is named by the debugger's serial number,
`probe`, and checked against the chip's own that `++id` gives. A board plugged into another computer of the bench,
`host`, is reached through ssh: a few lines of Python there carry the port's bytes, and nothing listens on the
network.
Every reply is handed back as the device wrote it, so that a failure in the report says what the device said.

Only Python's standard library is used, but for the Bluetooth keywords, whose central (craftcore_ble.py) needs
bleak where it runs. macOS and Linux.

Keywords that measure return a dictionary; a suite checks its fields (`${w.seconds}`). Keywords that cannot do
what they were asked raise, with the device's own words in the error.
"""
import fcntl
import glob
import json
import os
import re
import select
import shlex
import socket
import subprocess
import sys
import termios
import time
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
UPDATE = os.path.join(REPO, "fw-pico", "tools", "update.py")
RP2_BOOT = ("2e8a", "0003")         # the RP2040's boot ROM drive (BOOTSEL)

# Run on the bench computer the board is plugged into: its serial port's bytes to and from ssh's standard streams.
# The first line out names the port, so that the caller knows the port is open before it sends anything, and before it
# the seconds waited for another program to let go of the port (as `_alone` does for a port of this computer).
#
# PIECES: the serial port of an ST-LINK/V2-1 stops for good at a multiple of 16 bytes sent at once, and at some 300 or
# more (fw-stm32g0/NOTES.md). A board on its debugger gets its lines in pieces that are neither, wherever it is.
PIECES = r"""
def pieces(data, write):
    import time
    while data:
        n = min(len(data), 255)
        if n % 16 == 0:
            n -= 1
        write(data[:n])
        data = data[n:]
        if data:
            time.sleep(0.008 + n / 11520)
"""
exec(PIECES)

BRIDGE = PIECES + r"""
import fcntl, glob, os, re, select, subprocess, sys, termios, time
def mac(key):           # macOS has no by-id names: the port of the USB device with this serial number, from IOKit's tree
    out = subprocess.run(["ioreg", "-r", "-c", "IOUSBHostDevice", "-l", "-w0"], stdout=subprocess.PIPE).stdout
    found, own = [], None
    for line in out.decode(errors="replace").splitlines():
        if "<class IOUSBHostDevice" in line:
            own = None
        m = re.search('"(USB Serial Number|IOCalloutDevice)" = "([^"]*)"', line)
        if m and m.group(1) == "IOCalloutDevice":
            if own == key and m.group(2) not in found:
                found.append(m.group(2))
        elif m and own is None:
            own = m.group(2)
    return found
class Raw:              # what is used of pyserial, for a computer without it
    def __init__(self, path):
        self.fd = os.open(path, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
        a = termios.tcgetattr(self.fd)
        a[0] = a[1] = 0
        a[2] = a[2] | termios.CS8 | termios.CREAD | termios.CLOCAL
        a[3] = 0
        a[4] = a[5] = termios.B115200
        a[6][termios.VMIN] = a[6][termios.VTIME] = 0
        termios.tcsetattr(self.fd, termios.TCSANOW, a)
    def fileno(self):
        return self.fd
    def read(self, n):
        d = os.read(self.fd, n)
        if not d:
            sys.exit("the serial port went")
        return d
    def write(self, d):
        while d:
            try:
                d = d[os.write(self.fd, d):]
            except BlockingIOError:
                select.select([], [self.fd], [], 1)
    def flush(self):
        termios.tcdrain(self.fd)
    def reset_input_buffer(self):
        termios.tcflush(self.fd, termios.TCIFLUSH)
ports = sorted(glob.glob(sys.argv[1])) or (mac(sys.argv[1].split("*")[1]) if sys.platform == "darwin" else [])
if not ports:
    sys.exit("no serial port " + sys.argv[1])
try:
    import serial
    s = serial.Serial(ports[0], 115200, timeout=0)
except ImportError:
    s = Raw(ports[0])
fcntl.ioctl(s.fileno(), termios.TIOCEXCL)
t0 = time.time()
while True:
    try:
        r = subprocess.run(["lsof", "-t", ports[0]], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, timeout=10)
    except (OSError, subprocess.TimeoutExpired):
        break
    others = [p for p in r.stdout.decode().split() if p != str(os.getpid())]
    if not others:
        break
    if time.time() > t0 + 30:
        sys.exit(ports[0] + " is open in another program too (process " + ", ".join(others) + ")")
    time.sleep(0.2)
s.reset_input_buffer()
os.write(1, ("craft-bridge %.2f %s\n" % (time.time() - t0, ports[0])).encode())
while True:
    r, _, _ = select.select([0, s.fileno()], [], [])
    if 0 in r:
        d = os.read(0, 4096)
        if not d:
            break
        pieces(d, lambda p: (s.write(p), s.flush()))
    if s.fileno() in r:
        d = s.read(4096)
        if d:
            os.write(1, d)
"""


# ---------------------------------------------------------------- finding the port

def _mac_usb_devices():
    """macOS: every USB device in IOKit's tree, with its vendor and product id, serial number and serial port."""
    out = subprocess.run(["ioreg", "-r", "-c", "IOUSBHostDevice", "-l", "-w0"], capture_output=True).stdout.decode(errors="replace")
    devices, stack = [], []         # stack: (depth, the USB device the node is in, or None)
    for line in out.splitlines():
        at = line.find("+-o ")
        if at >= 0:
            while stack and stack[-1][0] >= at:
                stack.pop()
            inside = stack[-1][1] if stack else None
            if "<class IOUSBHostDevice" in line:
                inside = {"vid": None, "pid": None, "serial": None, "port": None}
                devices.append(inside)
            stack.append((at, inside))
            continue
        dev = stack[-1][1] if stack else None
        if dev is None:
            continue
        m = re.search(r'"(idVendor|idProduct|USB Serial Number|IOCalloutDevice)" = (.*)', line)
        if not m:
            continue
        key, val = m.group(1), m.group(2).strip().strip('"')
        own = stack[-1][1] is dev and line.find('"') <= stack[-1][0] + 8
        if key == "IOCalloutDevice":
            dev["port"] = dev["port"] or val
        elif own and key == "idVendor":
            dev["vid"] = int(val)
        elif own and key == "idProduct":
            dev["pid"] = int(val)
        elif own and key == "USB Serial Number":
            dev["serial"] = val
    return devices


def usb_serial_ports():
    """{USB serial number: serial port} for every USB serial port there is."""
    ports = {}
    if sys.platform == "darwin":
        for d in _mac_usb_devices():
            if d["serial"] and d["port"]:
                ports.setdefault(d["serial"], d["port"])
    else:
        for dev in glob.glob("/sys/bus/usb/devices/*"):
            try:
                serial = open(os.path.join(dev, "serial")).read().strip()
            except OSError:
                continue
            ttys = sorted(glob.glob(os.path.join(dev, "*:*", "tty", "tty*")) +
                          glob.glob(os.path.join(dev, "*:*", "tty*")))
            if ttys:
                ports.setdefault(serial, "/dev/" + os.path.basename(ttys[0]))
    return ports


def usb_devices(vid, pid):
    """The serial numbers of the USB devices with this vendor and product id."""
    found = []
    if sys.platform == "darwin":
        for d in _mac_usb_devices():
            if d["vid"] == int(vid, 16) and d["pid"] == int(pid, 16):
                found.append(d["serial"] or "")
    else:
        for dev in glob.glob("/sys/bus/usb/devices/*"):
            try:
                if (open(os.path.join(dev, "idVendor")).read().strip(),
                        open(os.path.join(dev, "idProduct")).read().strip()) == (vid, pid):
                    found.append(open(os.path.join(dev, "serial")).read().strip())
            except OSError:
                continue
    return found


# ---------------------------------------------------------------- the device

class Device:
    """A craftcore device on USB, and on the network once its Wi-Fi is up."""

    def __init__(self, serial=None, bootrom=None, probe=None, host=None, debugger=None):
        self.serial = str(serial) if serial is not None else None
        self.bootrom = str(bootrom) if bootrom is not None else None
        self.probe = str(probe) if probe else None
        self.host = str(host) if host else None
        self.debugger = str(debugger) if debugger else None
        self.path = None
        self.fd = None          # read from; written to as well, except through a bridge
        self.wfd = None
        self.bridge = None
        self.address = None
        self.others_s = 0.0     # waited for another program to leave the port
        self.wired = None       # the network is on a cable (++net), not Wi-Fi

    # ---- the serial port

    def attach(self, serial=None, bootrom=None, probe=None, host=None, debugger=None):
        """Names the device by its USB serial number (and the boot ROM's, to bring it back from BOOTSEL). A board on
        its debugger's serial port: `probe` the debugger's serial number, and `serial` the chip's own when known
        (else taken from `++id`). A board on its own USB port that has a debugger as well: `serial`, and `debugger` the
        debugger's serial number, for `flash` and the resets. `host`: the bench computer it is plugged into, reached with ssh."""
        self.serial = str(serial) if serial else None
        if bootrom:
            self.bootrom = str(bootrom)
        if probe:
            self.probe = str(probe)
        if host:
            self.host = str(host)
        if debugger:
            self.debugger = str(debugger)
        if not self.serial and not self.probe:
            raise RuntimeError("attach SERIAL, or probe=DEBUGGER for a board on its debugger's serial port")
        if self.probe:
            self.identity()         # the chip's own serial number, checked or learnt
        return self.port()

    def unit(self):
        """The device's unit id for the history: its USB serial number, the board's own id."""
        return self.serial

    def port(self, wait=0.0):
        """The serial port the device is on now, waiting up to `wait` seconds for it to appear."""
        if self.host:
            return f"{self.host}:/dev/serial/by-id/*{self.probe or self.serial}*"
        key = self.probe or self.serial
        if not key:
            raise RuntimeError("no device named: attach SERIAL first")
        end = time.time() + wait
        back = time.time() + 1.5
        while True:
            # The port found before is taken while it is there: looking the serial number up in the system's
            # device tree takes seconds where many devices are plugged in. A port name belongs to a socket, and
            # `identity` checks the serial number the device gives.
            if self.path and os.path.exists(self.path):
                return self.path
            # A port that went with a restart comes back under the same name, in less time than the looking up takes
            if self.path and time.time() < min(end, back):
                time.sleep(0.02)
                continue
            path = usb_serial_ports().get(key)
            if path:
                self.path = path
                return path
            if time.time() >= end:
                raise RuntimeError(f"no serial port with the USB serial number {key}")
            time.sleep(0.25)

    def _open(self, wait=0.0):
        if self.fd is not None:
            return
        if self.host:
            return self._open_bridge(wait)
        self.path = self.port(wait)
        end = time.time() + max(wait, 2.0)
        while True:
            try:
                self.fd = os.open(self.path, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
                break
            except OSError:
                if time.time() >= end:
                    raise
                time.sleep(0.2)
        # Nobody else opens it meanwhile: a program that looks at every port that comes would take some of the bytes
        fcntl.ioctl(self.fd, termios.TIOCEXCL)
        self._alone(self.path)
        try:
            a = termios.tcgetattr(self.fd)
            a[0] = a[1] = 0
            a[3] &= ~(termios.ICANON | termios.ECHO | termios.ISIG)
            a[4] = a[5] = termios.B115200
            termios.tcsetattr(self.fd, termios.TCSANOW, a)
        except termios.error as e:      # no OSError of its own: the port went while it was being opened
            self.close()
            raise OSError(*e.args)

    def _alone(self, path, wait=30.0):
        """Waits until no other program has the port: one that had opened it before still reads, and takes bytes of the
        replies. Without lsof nothing is known of them. The wait is kept apart (`others_s`): it is not the device's."""
        t0 = time.time()
        try:
            while True:
                r = subprocess.run(["lsof", "-t", path], capture_output=True, text=True, timeout=10)
                others = [p for p in r.stdout.split() if p != str(os.getpid())]
                if not others:
                    return
                if time.time() > t0 + wait:
                    self.close()
                    raise RuntimeError(f"{path} is open in another program too (process {', '.join(others)})")
                time.sleep(0.2)
        except (OSError, subprocess.TimeoutExpired):
            pass
        finally:
            self.others_s += time.time() - t0

    def _open_bridge(self, wait):
        pattern = f"/dev/serial/by-id/*{self.probe or self.serial}*"
        self.bridge = subprocess.Popen(
            ["ssh", "-o", "BatchMode=yes", "-o", "ConnectTimeout=10", self.host,
             f"python3 -u -c {shlex.quote(BRIDGE)} {shlex.quote(pattern)}"],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE, bufsize=0)
        self.fd, self.wfd = self.bridge.stdout.fileno(), self.bridge.stdin.fileno()
        first, end = b"", time.time() + max(wait, 15.0) + 30.0          # 30 s: another program's turn
        while b"\n" not in first:
            r, _, _ = select.select([self.fd], [], [], max(0.0, end - time.time()))
            data = os.read(self.fd, 1) if r else b""
            if not data:
                err = "no answer"
                if r:                                           # it ended: ssh says why
                    try:
                        err = self.bridge.communicate(timeout=5)[1].decode(errors="replace").strip()
                    except subprocess.TimeoutExpired:
                        pass
                self.close()
                raise OSError(f"{self.host}: {err or 'the bridge ended'}")
            first += data
        _, waited, path = first.decode().split(" ", 2)
        self.others_s += float(waited)
        self.path = f"{self.host}:{path.strip()}"

    def close(self):
        """Lets go of the serial port, for another program to use it."""
        if self.bridge is not None:
            try:
                self.bridge.stdin.close()
                self.bridge.wait(timeout=3)
            except Exception:
                self.bridge.kill()
            self.bridge, self.fd, self.wfd = None, None, None
            return
        if self.fd is not None:
            try:
                os.close(self.fd)
            except OSError:
                pass
        self.fd = None

    def _read(self, wait, quiet=0.15, until=None):
        """What the device writes: until `until` is in it, else until it has been quiet for `quiet` seconds after
        writing something, at most `wait` seconds."""
        out, end, last = b"", time.time() + wait, None
        while True:
            now = time.time()
            if until is not None and until.encode() in out:
                break
            limit = end if last is None or until is not None else min(end, last + quiet)
            if now >= limit:
                break
            r, _, _ = select.select([self.fd], [], [], limit - now)
            if r:
                try:
                    data = os.read(self.fd, 4096)
                except BlockingIOError:
                    continue
                if not data:
                    raise OSError("the port closed")
                out += data
                last = time.time()
        return out.decode(errors="replace")

    def ask(self, line, wait=3.0, until=None):
        """Sends a line over USB and returns the device's reply: all its lines, or up to `until` when given."""
        for attempt in range(2):
            try:
                self._open(wait=5.0)
                self._read(0, quiet=0)                          # anything left over
                self._write(line.encode() + b"\n")
                reply = self._read(wait, until=until).strip()
                if reply:
                    return reply
            except OSError:
                self.close()
                if attempt:
                    raise
        raise TimeoutError(f"no reply to {line[:30]!r} in {wait} s")

    def tell(self, line, wait=0.5):
        """Sends a command that may answer nothing (`++led 1`): returns what came within `wait` seconds, if anything."""
        try:
            return self.ask(line, wait=float(wait))
        except TimeoutError:
            return ""

    def collect(self, line, seconds=5.0, match=""):
        """Sends a line and takes everything the device writes for `seconds` (frames heard by a radio, lines of a
        watch). Returns the lines that contain `match` (all with ""), how many, and the strongest -NNdBm among them."""
        self._open(wait=5.0)
        self._read(0, quiet=0)
        self._write(line.encode() + b"\n")
        seconds = float(seconds)
        out = self._read(seconds, quiet=seconds)
        lines = [l for l in out.splitlines() if match in l]
        levels = [int(m) for l in lines for m in re.findall(r"(-\d+)dBm", l)]
        return {"count": len(lines), "lines": lines, "strongest": max(levels) if levels else None}

    # ---- who it is

    def identity(self):
        """`++id` taken apart: name, serial, firmware and its version."""
        line = self.ask("++id").splitlines()[-1]
        m = re.match(r"(\S+), serial (\S+), (\S+) (\S+)", line)
        if not m:
            raise RuntimeError(f"++id answered: {line}")
        name, serial, firmware, version = m.groups()
        if self.serial and serial != self.serial:
            raise RuntimeError(f"++id says serial {serial}, the device was named {self.serial}")
        self.serial = self.serial or serial         # a board on its debugger's port: the chip's own, learnt
        return {"name": name, "serial": serial, "firmware": firmware, "version": version, "line": line}

    def firmware(self):
        """`++fw`: the running image's version and state (confirmed, trial, reverted) and the other slot."""
        line = self.ask("++fw").splitlines()[-1]
        # "fw-... VERSION (TARGET), boot VERSION, STATE, slot B: ..."
        parts = [p.strip() for p in line.split(",")]
        state = parts[2] if len(parts) > 2 else ""
        return {"state": state, "settled": state in ("normal", "confirmed"), "line": line}

    def value(self, line, wait=3.0):
        """Sends a command and takes the first number of its last line: a measurement (`++radio rssi`,
        `++adc PB0`, `++pin PB0 up`) for a suite to check. Returns the number and the line."""
        reply = self.ask(line, wait=float(wait)).splitlines()[-1]
        m = re.search(r"-?\d+(\.\d+)?", reply)
        if not m or reply.startswith("error"):
            raise RuntimeError(f"{line}: {reply}")
        return {"value": float(m.group(0)) if m.group(1) else int(m.group(0)), "line": reply}

    def up(self):
        """`++up`: the milliseconds since the device started."""
        line = self.ask("++up").splitlines()[-1]
        m = re.match(r"(\d+) ms", line)
        if not m:
            raise RuntimeError(f"++up answered: {line}")
        return {"ms": int(m.group(1)), "line": line}

    def last(self):
        """`++last`: what the device knows of its last start: what started the chip (the watchdog, a fault, a software
        reset, the reset pin, power on), or in Rust on a Pico whether it went to BOOTSEL and why."""
        return self.ask("++last").splitlines()[-1]

    # ---- the log of events (++log)

    def log(self, start=None):
        """`++log`: where it is (`place`), the number of the next entry (`next`), the lines listed (`lines`) and all of
        their text (`text`), the last of them (`last`). `start` lists from that entry on, without it the newest 20."""
        head, *rest = self.ask("++log" + ("" if start is None else f" {int(start)}"), wait=10.0).splitlines()
        m = re.fullmatch(r"log: in (\w+), next (\d+), (\d+) lines", head)
        if not m:
            raise RuntimeError(f"++log answered {head!r}")
        if len(rest) != int(m[3]):
            raise RuntimeError(f"++log said {m[3]} lines, {len(rest)} came")
        return {"place": m[1], "next": int(m[2]), "lines": len(rest), "text": "\n".join(rest), "last": rest[-1] if rest else ""}

    def log_clear(self):
        """`++log clear`."""
        if self.ask("++log clear", wait=5.0) != "ok":
            raise RuntimeError("++log clear was refused")
        return self.log()

    def _notes(self, since):
        """The whole log read back: the numbers of hello's notes from entry `since` on, and how many notes are wrong:
        not whole, anywhere in the log, or not one after another from `since` on. Those before are of earlier runs,
        whose numbers begin again."""
        found = [(int(n), int(a), int(b)) for n, a, b in
                 re.findall(r"^(\d+)  up \d+ s  note (\d+) (\d+)$", self.log(0)["text"], re.M)]
        new = [a for n, a, _ in found if n >= since]
        wrong = sum(b != a ^ 0xffffffff for _, a, b in found) + sum(y != x + 1 for x, y in zip(new, new[1:]))
        return new, wrong

    def log_fill(self, count=1000, first=0, wait=60.0):
        """hello's `++note`: `count` events, one after another, and then the whole log read back. `kept`: how many of them it still has, `wrong`: how many of those are not what was
        written or not in their order, `newest`: whether the last one is there. `seconds`: how long the writing took."""
        t0 = time.time()
        before = self.log()["next"]
        self.ask(f"++note {int(first)} {int(count)}")
        while self.log()["next"] < before + int(count):
            if time.time() > t0 + wait:
                raise TimeoutError(f"{self.log()['next'] - before} of {count} events in {wait} s")
        seconds = round(time.time() - t0, 2)
        kept, wrong = self._notes(before)
        return {"kept": len(kept), "wrong": wrong, "newest": bool(kept) and kept[-1] == int(first) + int(count) - 1, "seconds": seconds}

    def log_cut(self, count=20000, wait=30.0, by="pin", ap=0):
        """Writes events as fast as the device can and pulls the reset pin in the middle, as a power cut would
        come; by="core": resets the core instead (reset_core, `ap` as there). `wrong` as in log_fill, `last`: what `++last` then says, `written`: how many events the log took."""
        before = self.log()["next"]
        first = f"++note 0 {int(count)}"
        r = self.reset_core(wait, first, ap) if by == "core" else self.reset_pin(wait, first)
        now = self.log()
        kept, wrong = self._notes(before)
        if not kept or now["next"] - before >= int(count):
            raise RuntimeError(f"the reset did not come while events were written ({now['next'] - before} of {count})")
        return {"kept": len(kept), "wrong": wrong, "written": now["next"] - before, "last": r["last"]}

    # ---- restarts

    def restart(self, wait=30.0):
        """`++rst`, then waits for the device to answer again. Returns the seconds it took and what `++id` said.
        A device that went to its boot ROM's drive instead is brought back (with `bootrom` given) and the step
        fails with what `++last` then says."""
        return self._gone_and_back("++rst", wait)

    def restart_first(self):
        """`++rst` twice, a second apart and nothing between: the second is the first line the fresh start gets, before
        it has sent anything. Returns `++up` (`up_ms`) some two seconds after it, and what `++last` said."""
        self._send("++rst")
        time.sleep(1.0)
        self._send("++rst")
        time.sleep(2.0)
        return {"up_ms": self.up()["ms"], "last": self.last()}

    def panic(self, wait=30.0):
        """`++panic`: the program panics on purpose. Returns the seconds until it answered again and what `++last`
        said then: a restart for the first two in a row, BOOTSEL for the third (which fails, as `restart`)."""
        r = self._gone_and_back("++panic", wait)
        r["last"] = self.last()
        return r

    def hang(self, wait=30.0, how=""):
        """`++hang`: the program stops as a hung one would (`how=fault`: in a fault), for the watchdog to restart the chip. Returns the seconds
        until it answered again, when the chip started again counted from the command (`restarted_s`: those
        seconds less its `++up`, where `++up` is known) and what `++last` said then."""
        r = self._gone_and_back(f"++hang {how}".strip(), wait)
        if "up_ms" in r:
            r["restarted_s"] = round(r["seconds"] - r["up_ms"] / 1000, 2)
        r["last"] = self.last()
        return r

    def sleep(self, ms, how="", wait=30.0):
        """`++sleep MS` (`how=deep`: with the RAM off): the device sleeps with its USB port gone, and comes back.
        Returns the seconds until it answered again, its `++up` then, what `++last` said, and how far its clock went
        against this computer's over the sleep, in percent (`clock`; nothing to compare after a deep one)."""
        ms = int(ms)
        before, t0 = self.up()["ms"], time.time()
        self.others_s = 0.0
        self._send(f"++sleep {ms} {how}".strip())        # its answer may go with the port
        self.close()
        time.sleep(ms / 1000)
        while True:
            try:
                if re.search(r", serial \S+, \S+ \d+\.\d+\.\d+", self.ask("++id", wait=0.5, until="\n")):
                    break
            except (OSError, TimeoutError, RuntimeError):
                self.close()
            if time.time() - t0 > ms / 1000 + wait:
                raise RuntimeError(f"not back in {wait:.0f} s after a sleep of {ms} ms")
        seconds = time.time() - t0 - self.others_s
        up, t = self.up()["ms"], time.time()
        r = {"seconds": round(seconds, 2), "up_ms": up, "last": self.last()}
        if not how:
            r["clock"] = round(abs((up - before) / ((t - t0) * 1000) - 1) * 100, 2)
        return r

    def _gone_and_back(self, command, wait):
        if self.probe or self.host:
            return self._restarted(command, wait)
        self.others_s = 0.0
        t0 = time.time()           # before the port is closed: a hung device's stays shut for as long as it hangs
        self._send(command)
        path = self.path or self.port()
        self.close()
        # The device has restarted once its port has gone: before that, it is still the one that was asked
        while os.path.exists(path):
            if time.time() - t0 > min(wait, 12.0):
                raise RuntimeError(f"{command}: the device did not restart, {path} stayed")
            time.sleep(0.02)
        # The same port comes back under the same name, on the same USB socket: watching for it is quicker than
        # asking the system for the serial number again
        while not os.path.exists(path) and time.time() - t0 < min(wait, 10.0):
            time.sleep(0.02)
        try:
            self._open(wait=max(1.0, wait - (time.time() - t0)))
            ident = self.identity()
        except (OSError, RuntimeError, TimeoutError) as e:
            self.close()
            raise RuntimeError(self._lost(f"not back in {wait:.0f} s after {command} ({e})"))
        return {"seconds": round(time.time() - t0 - self.others_s, 1), "identity": ident["line"]}

    def _restarted(self, command, wait):
        """A board on its debugger's serial port, which stays through the restart, or on another computer, where the
        bridge ends with the port and is made again. The device answers again, and `++up` says it started after the
        command."""
        self.others_s = 0.0         # of this restart alone
        t0 = time.time()            # before the line goes: _send waits a moment after it
        self._send(command)
        return self._answers_again(command, t0, wait)

    def _answers_again(self, command, t0, wait):
        """Waits for the device to answer `++id`, and checks from `++up` that it started after `t0`."""
        while True:
            try:
                ident = self.ask("++id", wait=0.5, until="\n").splitlines()[-1]
                # the whole line, not the command's own reply ("ok, hanging ...") nor one cut short by a boot ROM's messages
                if re.search(r", serial \S+, \S+ \d+\.\d+\.\d+", ident):
                    break
                e = f"answered {ident!r}"
            except (OSError, TimeoutError) as err:
                e = err
                if self.debugger:       # its own USB port went with the restart, and comes back as a new one
                    self.close()
            except RuntimeError as err:
                if not self.debugger:
                    raise
                e = err
                self.close()
            if time.time() - t0 > wait:
                self.close()
                raise RuntimeError(f"not back in {wait:.0f} s after {command} ({e})")
        seconds = time.time() - t0 - (self.others_s if self.debugger else 0)
        up = self.up()["ms"]
        if up > (time.time() - t0) * 1000 + 500:
            raise RuntimeError(f"{command}: the device did not restart, up {up} ms")
        # quick: the seconds to the hundredth
        return {"seconds": round(seconds, 2), "identity": ident, "up_ms": up}

    def reset_pin(self, wait=30.0, first=""):
        """Pulls the chip's reset pin low for a moment, as its button does, with the ST-LINK it is plugged into
        (OpenOCD, where the board is; `OPENOCD` names another than the one on the path). The core is left alone: no
        debugger's reset, only the pin. Returns the seconds until the device answered again, OpenOCD's own among
        them, its `++up` and what `++last` said then."""
        return self._reset("reset_pin", "the reset pin", wait, first, "reset_config srst_only; init",
                           "adapter assert srst; sleep 50; adapter deassert srst")

    def reset_core(self, wait=30.0, first="", ap=0):
        """Resets the chip through its core's own register (AIRCR), as a debugger does: for a board whose ST-LINK
        does not reach the reset pin. `ap`: the access port of the core on the chip's debug port, 0 on most, 1 on
        the STM32WBA; through another one the write goes nowhere and the chip does not restart. Returns what reset_pin does; `++last` says a software reset."""
        return self._reset("reset_core", "the debugger's reset", wait, first,
                           "swd newdap chip cpu -expected-id 0; dap create chip.dap -chain-position chip.cpu; "
                           f"target create chip.mem mem_ap -dap chip.dap -ap-num {int(ap)}; init",
                           # some chips are gone before the write is acknowledged: whether it came through, ++up tells
                           "catch {chip.mem mww 0xe000ed0c 0x05fa0004}")

    def _reset(self, name, what, wait, first, prepare, do):
        probe = self.probe or self.debugger
        if not probe:
            raise RuntimeError(f"{name}: only a board with its debugger (attach probe=DEBUGGER, or debugger=DEBUGGER)")
        tool = os.path.join(REPO, self.identity()["firmware"], "tools", "reset.sh")
        own = os.path.exists(tool)  # a platform whose debugger is no ST-LINK brings its own
        cmd = [os.environ.get("OPENOCD", "openocd"), "-f", "interface/stlink-dap.cfg",
               "-c", f"adapter serial {probe}; adapter speed 1000",
               "-c", "if {[catch {transport select dapdirect_swd}]} {transport select swd}",
               "-c", prepare,
               "-c", do + "; echo {reset: done}; shutdown"]
        there = None
        away = self.host and not (own and self._reaches(tool))      # the tool is to run on the bench computer
        if own:
            if away:
                there = self._tools_there(os.path.dirname(tool))
                tool = there + "/reset.sh"
            cmd = ["sh", tool, probe, "pin" if name == "reset_pin" else "core"]
        if away:
            cmd = ["ssh", "-o", "BatchMode=yes", self.host, shlex.join(cmd)]
        try:
            if first:               # a command to be under way when the pin goes down
                self.ask(first)
            env = self._tool_env()
            if self.debugger:       # the port goes with the restart
                self.close()
                self.others_s = 0.0
            t0 = time.time()
            r = subprocess.run(cmd, capture_output=True, text=True, timeout=30, env=env,
                               pass_fds=[self.fd] if self.fd is not None and not self.host else [])
        finally:
            if there:
                self._tools_away(there)
        out = (r.stdout + r.stderr).strip().splitlines()
        if r.returncode != 0 if own else "reset: done" not in out:
            raise RuntimeError(f"{name}: " + next((l for l in out if "Error" in l), out[-1] if out else "the debugger's tool said nothing"))
        back = self._answers_again(what, t0, wait)
        back["last"] = self.last()
        return back

    def power_cut(self, seconds=3.0, wait=30.0):
        """Cuts the chip's supply for some seconds, where the board's debugger can (fw-PLATFORM/tools/power.sh PROBE
        MILLISECONDS). Its serial port stays. Returns what reset_pin does: `++last` says power on."""
        if not self.probe:
            raise RuntimeError("power_cut: only a board on its debugger (attach probe=DEBUGGER)")
        firmware = self.identity()["firmware"]
        tool = os.path.join(REPO, firmware, "tools", "power.sh")
        if not os.path.exists(tool):
            raise RuntimeError(f"power_cut: no power.sh for {firmware}")
        if self.host and not self._reaches(tool):
            raise RuntimeError("power_cut: this tool works on the board's own computer only")
        t0 = time.time()
        r = subprocess.run(["sh", tool, self.probe, str(int(float(seconds) * 1000))], capture_output=True, text=True,
                           timeout=30 + float(seconds), env=self._tool_env())
        if r.returncode != 0:
            raise RuntimeError("power_cut: " + ((r.stdout + r.stderr).strip().splitlines() or ["the tool said nothing"])[-1])
        back = self._answers_again("the power cut", t0, wait)
        back["last"] = self.last()
        return back

    @staticmethod
    def _reaches(tool):
        """Whether a platform's tool runs here and goes to the bench computer itself: then it names CRAFT_HOST."""
        with open(tool) as f:
            return "CRAFT_HOST" in f.read()

    def _tools_there(self, tools, *files):
        """A platform's tools ("": none), the updater over ++fw and `files`, copied to a new folder on the bench computer."""
        there = subprocess.run(["ssh", "-o", "BatchMode=yes", self.host, "mktemp -d"], capture_output=True, text=True, check=True).stdout.strip()
        subprocess.run(["scp", "-q", "-o", "BatchMode=yes", *(p for p in glob.glob(os.path.join(tools, "*")) if tools and os.path.isfile(p)),
                        UPDATE, *files, f"{self.host}:{there}/"], check=True)
        return there

    def _tool_env(self):
        """For a platform's tool on this computer: the port, which on a Mac does not always have the serial number in its name."""
        if self.host:
            return {**os.environ, "CRAFT_HOST": self.host}
        # Nobody else may open the port while the library has it (_open): the tool gets it open
        return {**os.environ, "CRAFT_PORT": self.port(), **({"CRAFT_PORT_FD": str(self.fd)} if self.fd is not None else {})}

    def _tools_away(self, there):
        subprocess.run(["ssh", "-o", "BatchMode=yes", self.host, f"rm -rf {shlex.quote(there)}"], capture_output=True)

    def _write(self, data):
        fd = self.wfd if self.wfd is not None else self.fd
        if self.probe and not self.host:
            pieces(data, lambda p: os.write(fd, p))
        else:
            os.write(fd, data)

    def _send(self, line):
        """Writes a line and waits until it has left: closing the port at once would drop what was not sent yet."""
        self._open(wait=5.0)
        self._write(line.encode() + b"\n")
        if self.bridge is None:
            termios.tcdrain(self.fd)
        time.sleep(0.1)

    def _lost(self, what):
        """Says where the device went, bringing it back from BOOTSEL when it is there."""
        if self.probe or self.host:
            return what
        boot = usb_devices(*RP2_BOOT)
        if self.bootrom and self.bootrom in boot:
            # picotool names a board in BOOTSEL by its flash's id, which is the serial number the program gives
            subprocess.run(["picotool", "reboot", "--ser", self.serial], capture_output=True)
            try:
                self._open(wait=20.0)
                return f"{what}: it was in BOOTSEL and was restarted; {self.last()}"
            except Exception as e:
                return f"{what}: it was in BOOTSEL and did not come back from it ({e})"
        if boot:
            return f"{what}: a board is in BOOTSEL ({', '.join(boot)})"
        return what

    # ---- Wi-Fi

    def wifi(self):
        """`++wifi` taken apart: the network, its state, the address when up, the try, the line itself."""
        line = [l for l in self.ask("++wifi").splitlines() if l.startswith(("wifi", "Wi-Fi"))]
        if not line:
            raise RuntimeError("++wifi gave no status line")
        line = line[-1]
        m = re.match(r"wifi (.*?): (.*)", line)
        if not m:
            return {"network": "", "state": line, "address": "", "tries": 0, "line": line}
        network, rest = m.groups()
        state = rest.split(",")[0].split(" (try")[0].strip()
        addr = re.search(r"up, (\d+\.\d+\.\d+\.\d+)", rest)
        tries = re.search(r"\(try (\d+)\)", rest)
        if addr:
            self.address = addr.group(1)
        return {"network": network, "state": "up" if addr else state, "address": addr.group(1) if addr else "",
                "tries": int(tries.group(1)) if tries else 1, "line": line}

    def wait_wifi(self, wait=60.0):
        """Waits for the network to be up. Returns the seconds, the address, the joins tried and every state the
        device went through on the way (with the seconds when it was first seen)."""
        t0, seen, w, tries = time.time(), [], None, 1
        while time.time() - t0 < wait:
            w = self.wifi()
            # the line that says `up` does not say the try: the most any line on the way said
            tries = max(tries, w["tries"])
            if not seen or seen[-1][1] != w["line"]:
                seen.append((round(time.time() - t0, 1), w["line"]))
            if w["state"] == "up":
                return {"seconds": round(time.time() - t0, 1), "address": w["address"], "tries": tries,
                        "states": [f"{t} s {l}" for t, l in seen]}
            time.sleep(0.5)
        raise RuntimeError(f"Wi-Fi not up in {wait:.0f} s: " + " | ".join(f"{t} s {l}" for t, l in seen))

    def set_wifi(self, name, password):
        """`++wifi "NAME" PASSWORD` over USB. The password is never written to the log."""
        reply = self.ask(f'++wifi "{name}" {password}').replace(str(password), "***")
        if reply.startswith("error"):
            raise RuntimeError(reply)
        return reply

    def set_wifi_from(self, name, variable="CRAFT_WIFI_PASSWORD"):
        """`++wifi "NAME" PASSWORD` with the password taken from an environment variable, so that it is never a
        suite's input: inputs are kept in the report and the history."""
        password = os.environ.get(variable)
        if not password:
            raise RuntimeError(f"no password: set {variable} in the environment of the run")
        return self.set_wifi(name, password)

    # ---- a network on a cable

    def net(self):
        """`++net` taken apart: the state (up, no cable, no address yet), the address, the speed in Mbit/s, the line."""
        line = self.ask("++net").splitlines()[-1]
        if not line.startswith("net: "):
            raise RuntimeError(f"++net answered: {line}")
        addr = re.search(r"up, (\d+\.\d+\.\d+\.\d+)", line)
        speed = re.search(r"(\d+) Mbit/s", line)
        if addr:
            self.address = addr.group(1)
        return {"state": line[5:].split(",")[0], "address": addr.group(1) if addr else "",
                "mbits": int(speed.group(1)) if speed else 0, "line": line}

    def wait_net(self, wait=30.0):
        """Waits for the network on the cable to be up. Returns the seconds, the address and the speed."""
        t0 = time.time()
        while True:
            n = self.net()
            if n["state"] == "up":
                return {"seconds": round(time.time() - t0, 2), "address": n["address"], "mbits": n["mbits"]}
            if time.time() - t0 > float(wait):
                raise RuntimeError(f"the network is not up in {float(wait):.0f} s: {n['line']}")
            time.sleep(0.1)

    def _network(self):
        """The network's state, whichever the device has: on a cable (`++net`) or Wi-Fi (`++wifi`)."""
        if self.wired is None:
            self.wired = self.ask("++net").startswith("net: ")
        return self.net() if self.wired else self.wifi()

    # ---- lines over USB and TCP

    def echo(self, count=100, length=24):
        """Sends `count` plain lines over USB, each answered `hello, LINE`. Returns how many came back changed or
        not at all, the first of them, and the time to an answer (median and slowest, ms)."""
        return self._echo(lambda line: self.ask(line, wait=2.0, until="\n"), count, length)

    def tcp_echo(self, count=100, length=24, port=5025):
        """The same as `echo` over a TCP connection to the device's address."""
        s = self._tcp(port)
        try:
            buf = b""

            def ask(line):
                nonlocal buf
                s.sendall(line.encode() + b"\n")
                end = time.time() + 3.0
                while b"\n" not in buf:
                    s.settimeout(max(0.01, end - time.time()))
                    data = s.recv(4096)
                    if not data:
                        raise OSError("the device closed the connection")
                    buf += data
                reply, _, buf = buf.partition(b"\n")
                return reply.decode(errors="replace")
            return self._echo(ask, count, length)
        finally:
            s.close()

    def tcp_burst(self, count=1000, length=48, port=5025):
        """Sends `count` lines over TCP without waiting for the answers, and reads them meanwhile. Every answer must
        come, whole and in order: a device that cannot keep up holds the sender back and loses nothing. Returns the
        answers that came, how many were wrong or missing, and the lines a second."""
        lines = [f"b{i}-" + "".join(chr(0x41 + (i + k) % 26) for k in range(int(length))) for i in range(int(count))]
        want = b"".join(b"hello, " + l.encode() + b"\n" for l in lines)
        out, got = b"".join(l.encode() + b"\n" for l in lines), b""
        s = self._tcp(port)
        t0 = last = time.time()
        try:
            s.setblocking(False)
            while len(got) < len(want) and time.time() - last < 5:
                r, w, _ = select.select([s], [s] if out else [], [], 1)
                if w:
                    out = out[s.send(out[:8192]):]
                if r:
                    data = s.recv(65536)
                    if not data:
                        break
                    got += data
                    last = time.time()
        finally:
            s.close()
        seconds = max(last - t0, 0.001)
        g, w = got.split(b"\n")[:-1], want.split(b"\n")[:-1]
        return {"answers": len(g), "wrong": sum(a != b for a, b in zip(g, w)) + abs(len(w) - len(g)),
                "lines_s": round(len(g) / seconds), "seconds": round(seconds, 2)}

    def tcp_connects(self, count=50, port=5025):
        """Opens `count` connections one after another, each asking `++id`. Returns how many failed and the slowest."""
        failed, first, slowest = 0, "", 0.0
        name = self.identity()["name"]
        for i in range(int(count)):
            try:
                r = self.tcp_ask("++id", port)
                slowest = max(slowest, r["connect_ms"] + r["answer_ms"])
                if not r["reply"].startswith(name):
                    raise RuntimeError(r["reply"])
            except Exception as e:
                failed += 1
                first = first or f"{i + 1}: {e}"
        return {"failed": failed, "first_failed": first, "slowest_ms": round(slowest, 1)}

    def tcp_takeover(self, port=5025):
        """A second client connects while a first one holds the socket: the newest gets the device and the first one's
        connection ends. Returns the second's answer and whether the first was closed."""
        a = self._tcp(port)
        try:
            a.sendall(b"++id\n")
            a.settimeout(3)
            a.recv(4096)
            r = self.tcp_ask("++id", port)
            try:
                closed = a.recv(4096) == b""
            except ConnectionError:
                closed = True
            except socket.timeout:
                closed = False
        finally:
            a.close()
        return {"reply": r["reply"], "first_closed": closed}

    def _echo(self, ask, count, length):
        wrong, times = [], []
        for i in range(int(count)):
            line = f"e{i}-" + "".join(chr(0x41 + (i + k) % 58) for k in range(int(length)))
            line = line.replace("\\", "/").replace("`", "'")
            t = time.time()
            try:
                reply = ask(line)
            except (OSError, TimeoutError) as e:
                reply = f"<{e}>"
            times.append((time.time() - t) * 1000)
            if reply.splitlines()[-1:] != [f"hello, {line}"]:
                wrong.append(f"{line!r} -> {reply[:80]!r}")
        times.sort()
        return {"sent": int(count), "wrong": len(wrong), "first_wrong": wrong[0] if wrong else "",
                "median_ms": round(times[len(times) // 2], 1), "slowest_ms": round(times[-1], 1)}

    def _tcp(self, port=5025):
        if not self.address:
            self._network()
        if not self.address:
            raise RuntimeError("the device has no network address: its network is not up")
        s = socket.create_connection((self.address, port), timeout=5)
        return s

    def tcp_ask(self, line, port=5025):
        """Sends a line over TCP and returns the reply. Returns the time to connect and to answer too."""
        t0 = time.time()
        s = self._tcp(port)
        t1 = time.time()
        try:
            s.sendall(line.encode() + b"\n")
            s.settimeout(3.0)
            reply = s.recv(4096).decode(errors="replace").strip()
        finally:
            s.close()
        return {"reply": reply, "connect_ms": round((t1 - t0) * 1000, 1),
                "answer_ms": round((time.time() - t1) * 1000, 1)}

    # ---- the network's other ways in

    def resolve(self):
        """Finds NAME.local by mDNS (the name from ++id). Returns the address and the milliseconds."""
        name = self.identity()["name"]
        t0 = time.time()
        addr = socket.getaddrinfo(f"{name}.local", None, socket.AF_INET)[0][4][0]
        return {"address": addr, "ms": round((time.time() - t0) * 1000, 1)}

    def udp_id(self, port=5025, broadcast=False):
        """A datagram `++id` to the device (or to the network's broadcast address) and the answer to it. A datagram
        lost on the air is not sent again by anything, broadcasts least of all: up to three are sent, a second
        apart, and `sends` says how many it took."""
        if not self.address:
            self._network()
        to = self.address.rsplit(".", 1)[0] + ".255" if broadcast else self.address
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
        try:
            for sends in (1, 2, 3):
                t0 = time.time()
                s.sendto(b"++id\n", (to, port))
                try:
                    while True:
                        s.settimeout(max(0.01, 1.0 - (time.time() - t0)))
                        data, frm = s.recvfrom(1024)
                        if frm[0] == self.address:
                            return {"reply": data.decode(errors="replace").strip(),
                                    "ms": round((time.time() - t0) * 1000, 1), "sends": sends}
                except socket.timeout:
                    pass
            raise TimeoutError(f"no answer to ++id from {self.address} ({to}), 3 datagrams a second apart")
        finally:
            s.close()

    def http(self, path="/"):
        """Fetches a page from the device. Returns the status, the bytes and the milliseconds."""
        if not self.address:
            self._network()
        t0 = time.time()
        try:
            with urllib.request.urlopen(f"http://{self.address}{path}", timeout=10) as r:
                body = r.read()
                status = r.status
        except urllib.error.HTTPError as e:
            body, status = b"", e.code
        return {"status": status, "bytes": len(body), "ms": round((time.time() - t0) * 1000, 1)}

    # ---- Bluetooth, as the device sees it

    def ble(self, until="", seconds=10):
        """`++ble`: the device's own account of Bluetooth: its state (advertising, connected, off), the name it
        advertises, how many peers it keeps bonds with, and the line itself. Both ways the firmwares say it:
        `bluetooth: advertising as NAME, N paired` (the C ones) and `ble STATE; ...` (the Rust ones).
        `until`: asks again until the state is that one (a link the central has closed takes the device a moment),
        for at most `seconds`; the last answer is returned either way, with the seconds waited."""
        t0 = time.time()
        while True:
            out = self._ble()
            if not until or out["state"] == until or time.time() - t0 >= float(seconds):
                out["waited_s"] = round(time.time() - t0, 2)
                return out
            time.sleep(0.2)

    def _ble(self):
        line = self.ask("++ble").splitlines()[-1]
        out = {"state": "", "name": "", "paired": None, "line": line}
        m = re.match(r"ble (\w+)", line) or re.match(r"bluetooth:? (\w+)", line)
        if m:
            out["state"] = m.group(1)
        m = re.search(r" as ([^,\s]+)", line)
        if m:
            out["name"] = m.group(1)
        m = re.search(r"(\d+) paired", line)
        if m:
            out["paired"] = int(m.group(1))
        return out

    # ---- Bluetooth, as a computer sees it: a central on this computer or on another of the bench (`at`), with
    # bleak (testing/craftcore_ble.py). The device is found by the name it advertises, from `++ble`. On this computer
# the central runs in the Python of CRAFT_BLE_PYTHON when it is set (one that has bleak), else in this one.

    def _central(self, do, at="", name="", **args):
        if not name:
            name = self.ble_name = getattr(self, "ble_name", "") or self.ble()["name"]
        if not name:
            raise RuntimeError("the device does not say the name it advertises (++ble)")
        args.update(do=do, name=name)
        script = os.path.join(HERE, "craftcore_ble.py")
        if at:
            with open(script, "rb") as f:
                r = subprocess.run(["ssh", "-o", "BatchMode=yes", "-o", "ConnectTimeout=10", str(at),
                                    f"python3 - {shlex.quote(json.dumps(args))}"],
                                   stdin=f, capture_output=True, text=True, timeout=300)
        else:
            python = os.environ.get("CRAFT_BLE_PYTHON", sys.executable)
            r = subprocess.run([python, script, json.dumps(args)], capture_output=True, text=True, timeout=300)
        try:
            out = json.loads(r.stdout.strip().splitlines()[-1])
        except (IndexError, ValueError):
            raise RuntimeError(f"the Bluetooth central gave no answer: {(r.stderr or r.stdout).strip()[-400:]}")
        if "error" in out:
            raise RuntimeError(f"Bluetooth: {out['error']}")
        return out

    def ble_find(self, seconds=10, at="", name=""):
        """Looks for the device's advertisement. Returns whether it was found, its name, RSSI (dBm), whether the
        line service is in it, and the seconds it took. `at`: the computer the central runs on, empty for this one."""
        return self._central("find", at, name, seconds=seconds)

    def ble_ask(self, line, wait=3, at="", name=""):
        """Connects, reads the status, sends a line over Bluetooth and returns what was notified back (`text`), with
        the time to connect, to the first reply and to the whole, the MTU and the status line. The first write to a
        device with no bond pairs it."""
        return self._central("ask", at, name, line=line, wait=wait)

    def ble_echo(self, count=100, length=24, at="", name=""):
        """The same as `echo` over one Bluetooth connection."""
        return self._central("lines", at, name, count=count, length=length)

    def ble_log(self, count=40000, lines=50, length=48, at="", name="", wait=60.0):
        """`ble_echo` of `lines` while the device writes `count` events into its log as fast as it can (hello's
        `++note`), asked for over the serial port. Returns what ble_echo does and, of the log: `during`, how many
        events were written by the time the connection had ended (fewer than `count`, or the lines were not all sent
        during the writing: an error), and `log_wrong` and `newest` as log_fill says them when all are written."""
        before = self.log()["next"]
        self.ask(f"++note 0 {int(count)}")
        out = self.ble_echo(lines, length, at, name)
        during = self.log()["next"] - before
        if during >= int(count):
            raise RuntimeError(f"the {count} events were written before the lines had been sent: ask for more")
        t0 = time.time()
        while self.log()["next"] < before + int(count):
            if time.time() > t0 + float(wait):
                raise TimeoutError(f"{self.log()['next'] - before} of {count} events in {wait} s more")
            time.sleep(0.2)
        kept, wrong = self._notes(before)
        return {**out, "during": during, "log_wrong": wrong, "newest": bool(kept) and kept[-1] == int(count) - 1}

    # ---- firmware

    def install(self, file):
        """Installs a .fw file through the update bootloader (fw-pico/tools/update.py) and confirms it, or a .uf2
        through the board's own bootloader (`++uf2`) and its drive. Returns
        the version it runs then and the seconds the whole took. A board on its debugger: `flash`."""
        if self.probe:
            return self.flash(file)
        if str(file).endswith(".uf2"):
            return self._install_uf2(file)
        self.close()
        t0 = time.time()
        if self.host:
            there = self._tools_there("", file)
            try:
                cmd = f"cd {there} && python3 update.py /dev/serial/by-id/*{shlex.quote(self.serial)}* {shlex.quote(os.path.basename(file))}"
                r = subprocess.run(["ssh", "-o", "BatchMode=yes", self.host, cmd], capture_output=True, text=True)
            finally:
                self._tools_away(there)
        else:
            r = subprocess.run([sys.executable, UPDATE, self.port(wait=10), file], capture_output=True, text=True)
        out = (r.stdout + r.stderr).strip().splitlines()
        for l in out:
            print(l)
        if r.returncode != 0 or not any(l.startswith("ok confirmed") for l in out):
            raise RuntimeError(out[-1] if out else f"update.py ended with {r.returncode}")
        return {"version": self.identity()["version"], "seconds": round(time.time() - t0, 1)}

    def _install_uf2(self, file):
        def drives():
            return {os.path.dirname(p) for at in ("/Volumes/*", "/media/*/*", "/run/media/*/*") for p in glob.glob(at + "/INFO_UF2.TXT")}
        with open(file, "rb") as f:
            image = f.read()
        before, t0 = drives(), time.time()
        self._send("++uf2")
        self.close()
        while not (new := drives() - before):
            if time.time() > t0 + 30:
                raise RuntimeError("++uf2: no new drive in 30 s")
            time.sleep(0.2)
        if len(new) > 1:
            raise RuntimeError(f"++uf2: more than one new drive ({', '.join(sorted(new))})")
        try:
            with open(os.path.join(new.pop(), "new.uf2"), "wb") as f:
                f.write(image)
                f.flush()
                os.fsync(f.fileno())
        except OSError:
            pass            # the board restarts as soon as it has the last block: what runs then says how it went
        self._open(wait=30.0)
        return {"version": self.identity()["version"], "seconds": round(time.time() - t0, 1)}

    def flash(self, file):
        """Writes a program through the debug port, with the flash tool of the device's port
        (fw-PLATFORM/tools/flash.sh FILE PROBE), on the bench computer the board is plugged into. Returns the
        version it runs then and the seconds the whole took."""
        probe = self.probe or self.debugger
        if not probe:
            raise RuntimeError("flash: only a board with its debugger (attach probe=DEBUGGER, or debugger=DEBUGGER)")
        firmware = self.identity()["firmware"]
        tools = os.path.join(REPO, firmware, "tools")
        if not os.path.exists(os.path.join(tools, "flash.sh")):
            raise RuntimeError(f"no flash tool for {firmware}: {tools}/flash.sh")
        self.close()
        t0 = time.time()
        if self.host and not self._reaches(os.path.join(tools, "flash.sh")):
            # the tool and the program to a folder of their own there, run, and the folder taken away
            there = self._tools_there(tools, file)
            try:
                cmd = f"cd {there} && sh flash.sh {shlex.quote(os.path.basename(file))} {shlex.quote(probe)}"
                r = subprocess.run(["ssh", "-o", "BatchMode=yes", self.host, cmd], capture_output=True, text=True)
            finally:
                self._tools_away(there)
        else:
            r = subprocess.run(["sh", os.path.join(tools, "flash.sh"), os.path.abspath(file), probe],
                               capture_output=True, text=True, cwd=tools, env=self._tool_env())
        out = (r.stdout + r.stderr).strip().splitlines()
        for l in out:
            print(l)
        if r.returncode != 0:
            raise RuntimeError(out[-1] if out else f"flash.sh ended with {r.returncode}")
        end = time.time() + 10
        while True:
            try:
                ident = self.identity()
                break
            except (OSError, TimeoutError, RuntimeError):
                self.close()
                if time.time() > end:
                    raise
                time.sleep(0.5)
        return {"version": ident["version"], "seconds": round(time.time() - t0, 1)}

    # ---- long runs

    def soak(self, minutes=60, every=10.0, network=True):
        """Watches the device for `minutes`: every `every` seconds `++id` and `++up` over USB and, while the network is
        up (`network`), a line over TCP. Returns the rounds, how many failed on each way, the restarts it made on its
        own (`++up` went back), the first failure, and how often the network was not up."""
        network = str(network).lower() not in ("false", "0", "no")
        end = time.time() + float(minutes) * 60
        rounds, usb_bad, tcp_bad, wifi_down, restarts, first = 0, 0, 0, 0, 0, ""
        name = self.identity()["name"]
        was = self.up()["ms"]
        while time.time() < end:
            rounds += 1
            try:
                self.identity()
                up = self.up()["ms"]
                if up < was:
                    restarts += 1
                    first = first or f"round {rounds}: restarted on its own, up {up} ms after {was} ms"
                was = up
            except Exception as e:
                usb_bad += 1
                first = first or f"round {rounds}: USB: {e}"
                self.close()
            if not network:
                time.sleep(float(every))
                continue
            try:
                w = self._network()
                if w["state"] != "up":
                    wifi_down += 1
                    first = first or f"round {rounds}: {w['line']}"
                else:
                    r = self.tcp_ask("++id")
                    if not r["reply"].startswith(name):
                        raise RuntimeError(r["reply"])
            except Exception as e:
                tcp_bad += 1
                first = first or f"round {rounds}: TCP: {e}"
            time.sleep(float(every))
        return {"rounds": rounds, "usb_failed": usb_bad, "tcp_failed": tcp_bad, "wifi_down": wifi_down,
                "restarts": restarts, "first_failure": first}
