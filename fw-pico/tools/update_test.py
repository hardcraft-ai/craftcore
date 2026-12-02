#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Update test with injected faults: alternates between two update files and restarts the bootloader at chosen
points of the exchange, then checks that the new image runs and both slots match their manifests.

usage: python3 update_test.py PORT A.fw B.fw [POINT ...]      (bootloader and both images built with CRAFT_BOOT_TEST)

Each sector pair has up to twelve points (three copies of erase, program, done, and three journal marks), after two
for the journal header; pairs with equal or already copied sectors have fewer. "rN" injects the fault into the way
back of an unconfirmed image instead. A run is evidence only if "bootloader starts" is 2: with 1 the point lay
beyond the end of the exchange. "points in the last start" of a run without a fault tells where the end is.
The very last point of the way in is the mark "started on trial": a restart there counts as a failed trial, by
design, and the previous image comes back with both slots intact. This script reports that as a failure.
The adapter must be running A.fw's or B.fw's version; the first update installs the other one.
"""
import re
import subprocess
import sys

port, files, points = sys.argv[1], sys.argv[2:4], sys.argv[4:]
here = __file__.rsplit("/", 1)[0]
bad = 0


def version(path):
    return open(path, "rb").read()[44:68].rstrip(b"\0").decode()


def update(path, *options):
    r = subprocess.run([sys.executable, f"{here}/update.py", port, path, *options], capture_output=True, text=True)
    return r.stdout + r.stderr


out = update(files[0])                       # known starting point: A running, confirmed
if f"A ok {version(files[0])}" not in out:
    sys.exit("could not install the first image:\n" + out)
turn = 1
for point in points or ["1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "11", "12", "13", "14", "15", "700", "r1", "r5", "r9", "r700"]:
    new, old = files[turn], files[1 - turn]
    if point.startswith("r"):
        out = update(new, "--revert", point[1:])
        want = f"A ok {version(old)}, B ok {version(new)}"      # the previous image is back, the rejected one is in slot B
    else:
        out = update(new, "--fail", point)
        want = f"A ok {version(new)}, B ok {version(old)}"
        turn = 1 - turn
    ok = want in out
    bad += not ok
    # Bootloader starts during the update, from the counter in "++fw": one more than usual when the fault was injected
    starts = [int(x) for x in re.findall(r"starts (\d+)", out)]
    if point.startswith("r"):
        starts = starts[1:]             # the way back is between the second and the third reading
    passed = re.findall(r"points (\d+)", out)
    back = re.search(r"back after ([0-9.]+) s", out)
    print(f"{'ok  ' if ok else 'FAIL'}  point {point:>5}: {version(new)} over {version(old)}, back after {back.group(1) if back else '?'} s, bootloader starts {starts[1] - starts[0] if len(starts) > 1 else '?'}, points in the last start {passed[-1] if passed else '?'} -> {out.strip().splitlines()[-1]}", flush=True)
    if not ok:
        print(out)
        break
print("all passed" if not bad else "FAILED")
sys.exit(bad)
