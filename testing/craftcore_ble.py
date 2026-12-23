# SPDX-License-Identifier: Apache-2.0
"""The Bluetooth side of the device library: a central that talks to a craftcore device's line service.

Run by craftcore_device.py on this computer or on another of the bench (ssh, the script on standard input), with
one argument, a JSON object: {"do": "find" | "ask" | "lines", "name": ..., ...}. It prints one JSON object and ends.
It needs bleak (pip install bleak), which works on Linux (BlueZ, an adapter with LE), macOS and Windows.

The line service is the same on every craftcore chip: a line written to ...0002, the replies notified on ...0003, a
status line read from ...0005. The device takes commands only over an encrypted link; the first write to a device
that has no bond with this computer pairs it (LE Secure Connections, "just works"), which the operating system does.
"""
import asyncio
import json
import statistics
import sys
import time

from bleak import BleakClient, BleakScanner

BASE = "-ce61-48a9-8a39-81a476335192"
SERVICE, COMMAND, RESPONSE, STATUS = (f"b72b000{n}{BASE}" for n in "1235")


async def find(name, seconds):
    t0, hit, seen = time.monotonic(), {}, asyncio.Event()

    def heard(d, a):
        if (a.local_name or d.name or "").lower() == name.lower():
            hit.update(d=d, a=a)
            seen.set()
    async with BleakScanner(heard):
        try:
            await asyncio.wait_for(seen.wait(), seconds)
        except asyncio.TimeoutError:
            pass
    took = round(time.monotonic() - t0, 2)
    if not hit:
        return None, None, {"found": False, "name": name, "seconds": took}
    d, a = hit["d"], hit["a"]
    return d, a, {"found": True, "name": a.local_name or d.name, "rssi": a.rssi,
                  "service": SERVICE in [u.lower() for u in a.service_uuids], "seconds": took}


class Line:
    """One connection: lines written, the notified replies gathered until the device is quiet."""

    def __init__(self, client):
        self.c, self.got, self.at = client, bytearray(), 0.0

    def _note(self, _, data):
        self.got += data
        self.at = time.monotonic()

    async def start(self):
        await self.c.start_notify(RESPONSE, self._note)

    async def ask(self, line, wait, quiet=0.3, until=None):
        self.got.clear()
        t0 = self.at = time.monotonic()
        first = None
        await self.c.write_gatt_char(COMMAND, line.encode() + b"\n", response=True)
        end = t0 + wait
        while time.monotonic() < end:
            if self.got and first is None:
                first = self.at - t0
            if self.got and time.monotonic() - self.at >= quiet:
                break
            if until and self.got.endswith(until):
                break
            await asyncio.sleep(0.002)
        return self.got.decode(errors="replace"), (round(first * 1000, 1) if first is not None else None)


async def connected(args, work):
    d, a, out = await find(args["name"], float(args.get("seconds", 10)))
    if not d:
        raise RuntimeError(f"no Bluetooth device named {args['name']} in {out['seconds']} s")
    t0 = time.monotonic()
    async with BleakClient(d, timeout=20.0) as c:
        out["connect_ms"] = round((time.monotonic() - t0) * 1000, 1)
        out["mtu"] = c.mtu_size
        out["status"] = bytes(await c.read_gatt_char(STATUS)).decode(errors="replace").strip()
        line = Line(c)
        await line.start()
        await work(line, out)
    return out


async def ask(args):
    async def work(line, out):
        t0 = time.monotonic()
        out["text"], out["first_ms"] = await line.ask(args["line"], float(args.get("wait", 3)))
        out["ms"] = round((time.monotonic() - t0) * 1000, 1)
    return await connected(args, work)


async def lines(args):
    """`count` plain lines over one connection, each answered `hello, LINE` as over USB (the device library's
    `echo`). How many came back changed or not at all, the first of them, the time to an answer."""
    async def work(line, out):
        count, length = int(args.get("count", 100)), int(args.get("length", 24))
        times, wrong = [], []
        for i in range(count):
            text = f"e{i}-" + "".join(chr(0x41 + (i + k) % 58) for k in range(length))
            text = text.replace("\\", "/").replace("`", "'")
            t0 = time.monotonic()
            got, _ = await line.ask(text, 3.0, until=b"\n")
            times.append((time.monotonic() - t0) * 1000)
            if got.splitlines()[-1:] != [f"hello, {text}"]:
                wrong.append(f"{text!r} -> {got[:80]!r}")
        out.update({"sent": count, "wrong": len(wrong), "first_wrong": wrong[0] if wrong else "",
                    "median_ms": round(statistics.median(times), 1), "slowest_ms": round(max(times), 1)})
    return await connected(args, work)


async def main(args):
    if args["do"] == "find":
        return (await find(args["name"], float(args.get("seconds", 10))))[2]
    return await {"ask": ask, "lines": lines}[args["do"]](args)


if __name__ == "__main__":
    try:
        print(json.dumps(asyncio.run(main(json.loads(sys.argv[1])))))
    except Exception as e:
        print(json.dumps({"error": f"{type(e).__name__}: {e}"}))
        sys.exit(1)
