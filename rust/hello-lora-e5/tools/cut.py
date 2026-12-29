#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Resets a LoRa-E5 mini through the debug probe while the bootloader exchanges the two slots, at many moments, and
checks after each reset that the board comes up with the right program, whole in its slot, and its settings kept.

    cut.py PORT A.fw B.fw [--singles N] [--log FILE]

A.fw and B.fw are two update files of hello with different versions; one of them runs on the board. PORT is the
board's serial port. probe-rs resets the chip and reads the bootloader's notes, which say how far the exchange was
when the reset came; with more than one probe on the machine name yours in PROBE_RS_PROBE.

Three parts: one reset in an exchange, N times, 0.3 s later each time (27 reach past the end of the exchange, into
the trial); resets coming every 0.5, 0.25 and 0.12 s through a whole exchange; and resets while an unconfirmed
program is exchanged back. A reset before the exchange is done must leave the new program on trial. One after it
finds a program that nobody confirmed, so the old one must come back.

A reset is not quite a power cut: the supply stays up while the flash is being written.
"""
import argparse, base64, json, os, re, select, struct, subprocess, termios, time, zlib

p = argparse.ArgumentParser()
p.add_argument("port")
p.add_argument("files", nargs=2)
p.add_argument("--singles", type=int, default=27)
p.add_argument("--log")
a = p.parse_args()
PORT, FILES, LOG = a.port, a.files, a.log
PROBE = ["--chip", "STM32WLE5JC"]
STATE, PAGES = 0x08004000, 57          # the bootloader's notes; pages in slot A
CHUNK = 288


def log(**kw):
    kw["at"] = time.strftime("%H:%M:%S")
    if LOG:
        with open(LOG, "a") as f:
            f.write(json.dumps(kw) + "\n")
    print(json.dumps(kw), flush=True)


class Port:
    def __init__(self):
        self.fd = os.open(PORT, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
        a = termios.tcgetattr(self.fd)
        a[0] = a[1] = a[3] = 0
        a[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
        a[4] = a[5] = termios.B115200
        termios.tcsetattr(self.fd, termios.TCSANOW, a)

    def ask(self, line, wait=5.0):
        """One line out, one line back; None when nothing came."""
        while select.select([self.fd], [], [], 0)[0]:
            try:
                os.read(self.fd, 4096)
            except BlockingIOError:
                break
        os.write(self.fd, line.encode() + b"\n")
        out, end = b"", time.time() + wait
        while not out.endswith(b"\n") and time.time() < end:
            if select.select([self.fd], [], [], 0.05)[0]:
                try:
                    out += os.read(self.fd, 4096)
                except BlockingIOError:
                    pass
        if not out.endswith(b"\n"):
            return None
        return out.decode(errors="replace").strip()

    def back(self, wait=90.0):
        """Waits until the board answers ++id; the seconds it took, and the answer."""
        t0 = time.time()
        while time.time() - t0 < wait:
            r = self.ask("++id", wait=0.4)
            if r and "serial" in r:
                time.sleep(0.6)             # answers to the askings before it, still on their way
                return time.time() - t0, r
        return None, None


def load(path):
    fw = open(path, "rb").read()
    assert fw[:4] == b"BCFW" and zlib.crc32(fw[:84]) == struct.unpack_from("<I", fw, 84)[0]
    header, size, sha, version, target = struct.unpack_from("<II32s24s16s", fw, 4)
    return dict(size=size, sha=sha.hex(), version=version.rstrip(b"\0").decode(), target=target.rstrip(b"\0").decode(),
                image=fw[header:])


def send(port, fw):
    r = port.ask(f"++fw begin {fw['size']} {fw['sha']} {fw['target']} {fw['version']}", wait=15)
    assert r and r.startswith("ok"), r
    sent = 0
    while sent < fw["size"]:
        r = port.ask(f"++fw data {sent} {base64.b64encode(fw['image'][sent:sent + CHUNK]).decode()}")
        assert r, "no reply to data"
        if r.startswith("ok "):
            sent = int(r[3:])
        elif r.startswith("error: fw expected "):
            sent = int(r[19:])
        else:
            raise AssertionError(r)
    r = port.ask("++fw end", wait=15)
    assert r == "ok staged", r


def reset():
    t = time.time()
    for attempt in range(4):
        r = subprocess.run(["probe-rs", "reset"] + PROBE, capture_output=True, text=True)
        if r.returncode == 0:
            break
    assert r.returncode == 0, r.stderr
    return time.time() - t


def notes():
    """The bootloader's notes right now: its first word, and how many steps of the exchange it has marked done.
    The exchange is two steps a page, 114 in all; bringing the old program back is 114 more."""
    for attempt in range(4):
        r = subprocess.run(["probe-rs", "read"] + PROBE + ["b8", hex(STATE), "2048"], capture_output=True, text=True)
        d = bytearray()
        for line in r.stdout.splitlines():
            d += bytes(int(x, 16) for x in line.split(":", 1)[-1].split() if re.fullmatch("[0-9a-fA-F]{2}", x))
        if r.returncode == 0 and len(d) == 2048:
            break
    else:
        return "??", None                   # the flash was busy every time
    steps = 0
    for i in range(2, 2 + 4 * PAGES):
        if d[8 * i:8 * i + 8] == b"\xff" * 8:
            break
        steps += 1
    return f"{d[0]:02x}", steps


def cut(t0):
    at = time.time() - t0
    took = reset()
    word, steps = notes()
    return dict(at=round(at, 2), reset_s=round(took, 2), word=word, steps=steps)


def check(port, new, old, cuts, what):
    """After the board is back. A reset before the exchange was done must leave the new program, on trial; a reset
    after it found a program nobody had confirmed, so the old one must be back. Either way whole in its slot, and
    the settings as they were. Returns the version that runs."""
    fw = port.ask("++fw")
    if fw and "serial" in fw:
        fw = port.ask("++fw")
    verify = port.ask("++fw verify", wait=20)
    blink = port.ask("++blink")
    secret = port.ask("++secret")
    unseen = any(c["steps"] is None for c in cuts)
    most = max([c["steps"] or 0 for c in cuts], default=0)
    back = any(c["word"] == "c0" for c in cuts) or most >= 2 * PAGES + 6
    runs = None
    for version, word in ((new, "trial"), (old, "reverted")):
        if fw and f" {version} " in fw and word in fw and verify and verify.startswith(f"A ok {version}"):
            runs = version
    ok = runs is not None and (blink, secret) == SETTINGS
    if cuts and most <= 2 * PAGES - 6 and not back and not unseen:
        ok = ok and runs == new
    if back:
        ok = ok and runs == old
    log(what=what, ok=ok, runs=runs, most_steps=most, fw=fw, verify=verify, blink=blink, secret=secret)
    if not ok:
        raise SystemExit("FAILED: the board is left as it is")
    return runs


def trial(port, fw, old, delays, name):
    """Sends fw, starts the exchange and resets the board at each of the delays (seconds after the board said it
    restarts, each counted from the one before). Returns the version that runs afterwards."""
    send(port, fw)
    r = port.ask("++fw install", wait=3)
    assert r and r.startswith("ok"), r
    t0 = time.time()
    cuts = []
    for d in delays:
        time.sleep(d)
        cuts.append(cut(t0))
    secs, ident = port.back()
    log(what=name, version=fw["version"], cuts=cuts, back_s=secs and round(time.time() - t0, 1), id=ident)
    assert ident, "the board did not come back"
    runs = check(port, fw["version"], old["version"], cuts, name + ": check")
    if runs == fw["version"]:
        r = port.ask("++fw confirm")
        assert r == "ok confirmed", r
    return runs


port = Port()
images = [load(f) for f in FILES]
secs, ident = port.back(10)
assert ident, "no board answers on " + PORT
runs = re.search(r" (\d+\.\d+\.\d+)$", ident).group(1)
by = {i["version"]: i for i in images}
other = lambda v: next(i for i in images if i["version"] != v)
SETTINGS = (port.ask("++blink"), port.ask("++secret"))      # must read the same after every exchange
assert None not in SETTINGS, "the board does not answer ++blink and ++secret"
log(what="start", id=ident, fw=port.ask("++fw"), blink=SETTINGS[0], secret=SETTINGS[1])

# 1. one reset, at moments spread over the exchange and a little past it
for i in range(a.singles):
    runs = trial(port, other(runs), by[runs], [0.2 + 0.3 * i], f"one reset at {0.2 + 0.3 * i:.1f} s")

# 2. many resets in one exchange
runs = trial(port, other(runs), by[runs], [0.5] * 14, "a reset every 0.5 s, 14 times")
runs = trial(port, other(runs), by[runs], [0.25] * 30, "a reset every 0.25 s, 30 times")
runs = trial(port, other(runs), by[runs], [0.12] * 40, "a reset every 0.12 s, 40 times")

# 3. the way back under resets: a program left unconfirmed, the board restarted, resets while the old one returns
fw, old = other(runs), by[runs]
send(port, fw)
assert port.ask("++fw install", wait=3).startswith("ok")
time.sleep(2.0)                             # the old program still answers for a moment
secs, ident = port.back()
assert ident and ident.endswith(fw["version"]), ident
check(port, fw["version"], old["version"], [], "before the way back")
port.ask("++rst", wait=0.5)
t0 = time.time()
cuts = []
for d in [1.0, 1.0, 1.0, 1.0, 0.5, 0.5]:
    time.sleep(d)
    cuts.append(cut(t0))
secs, ident = port.back()
log(what="the way back, 6 resets", cuts=cuts, back_s=secs and round(time.time() - t0, 1), id=ident)
assert ident, "the board did not come back"
runs = check(port, fw["version"], old["version"], [dict(word="c0", steps=0)], "the way back: check")
log(what="done", runs=runs)
