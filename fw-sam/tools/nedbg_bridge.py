# SPDX-License-Identifier: Apache-2.0
"""The part of nedbg.mjs that runs on the computer a Curiosity Nano is plugged into (Linux or macOS):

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


def mac():
    """The same over macOS's own HID interface (IOKit), without a package."""
    import ctypes
    import ctypes.util
    import tempfile
    import threading
    cf = ctypes.CDLL(ctypes.util.find_library("CoreFoundation"))
    io = ctypes.CDLL(ctypes.util.find_library("IOKit"))
    ptr, num = ctypes.c_void_p, ctypes.c_long

    def of(lib, name, result, *args):
        f = getattr(lib, name)
        f.restype, f.argtypes = result, args
        return f
    string = of(cf, "CFStringCreateWithCString", ptr, ptr, ctypes.c_char_p, ctypes.c_uint32)
    get = of(cf, "CFStringGetCString", ctypes.c_bool, ptr, ctypes.c_char_p, num, ctypes.c_uint32)
    number = of(cf, "CFNumberCreate", ptr, ptr, num, ptr)
    dictionary = of(cf, "CFDictionaryCreateMutable", ptr, ptr, num, ptr, ptr)
    put = of(cf, "CFDictionarySetValue", None, ptr, ptr, ptr)
    count = of(cf, "CFSetGetCount", num, ptr)
    values = of(cf, "CFSetGetValues", None, ptr, ptr)
    prop = of(io, "IOHIDDeviceGetProperty", ptr, ptr, ptr)
    utf8 = 0x08000100

    def key(name):
        return string(None, name.encode(), utf8)
    manager = of(io, "IOHIDManagerCreate", ptr, ptr, ctypes.c_uint32)(None, 0)
    only = dictionary(None, 0, ctypes.addressof(ctypes.c_char.in_dll(cf, "kCFTypeDictionaryKeyCallBacks")),
                      ctypes.addressof(ctypes.c_char.in_dll(cf, "kCFTypeDictionaryValueCallBacks")))
    for name, value in (("VendorID", 0x03EB), ("ProductID", 0x2175)):       # no other device is looked at
        put(only, key(name), number(None, 3, ctypes.byref(ctypes.c_int32(value))))
    of(io, "IOHIDManagerSetDeviceMatching", None, ptr, ptr)(manager, only)
    found = of(io, "IOHIDManagerCopyDevices", ptr, ptr)(manager)
    devices = (ptr * (count(found) if found else 0))()
    if found:
        values(found, devices)
    device = None
    for d in devices:
        name, b = prop(d, key("SerialNumber")), ctypes.create_string_buffer(64)
        if name and get(name, b, 64, utf8) and b.value.decode() == serial:
            device = d
    if not device:
        end(f"no nEDBG {serial} on this computer")
    lock = open(os.path.join(tempfile.gettempdir(), f"nedbg-{serial}.lock"), "w")
    try:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except BlockingIOError:
        end(f"the nEDBG {serial} is in use by another nedbg.mjs")
    r = of(io, "IOHIDDeviceOpen", ctypes.c_uint32, ptr, ctypes.c_uint32)(device, 0)
    if r:
        end(f"the nEDBG {serial} does not open (0x{r:08x})")

    @ctypes.CFUNCTYPE(None, ptr, ctypes.c_int, ptr, ctypes.c_int, ctypes.c_uint32, ptr, num)
    def came(_context, _result, _sender, _kind, _id, data, length):
        os.write(1, ctypes.string_at(data, length)[:64].ljust(64, b"\0"))
    room = ctypes.create_string_buffer(64)
    of(io, "IOHIDDeviceRegisterInputReportCallback", None, ptr, ptr, num, ptr, ptr)(device, room, 64, ctypes.cast(came, ptr), None)
    run = of(cf, "CFRunLoopGetCurrent", ptr)()
    of(io, "IOHIDDeviceScheduleWithRunLoop", None, ptr, ptr, ptr)(device, run, ptr.in_dll(cf, "kCFRunLoopDefaultMode"))
    send = of(io, "IOHIDDeviceSetReport", ctypes.c_uint32, ptr, ctypes.c_int, num, ctypes.c_char_p, num)

    def out():
        while True:
            data = b""
            while len(data) < 64:
                more = os.read(0, 64 - len(data))
                if not more:
                    os._exit(0)
                data += more
            if send(device, 1, 0, data, 64):        # an output report
                print("the nEDBG took no report", file=sys.stderr, flush=True)
                os._exit(1)
    threading.Thread(target=out, daemon=True).start()
    print("ready", file=sys.stderr, flush=True)
    of(cf, "CFRunLoopRun", None)()


if what == "hid" and sys.platform == "darwin":
    mac()
elif what == "hid":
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
    # Not on macOS: its FAT driver hung on this drive for minutes when cuts came one after another, and with it every
    # program that asked for the computer's open files
    if not sys.platform.startswith("linux"):
        end("the supply is cut from a Linux computer only")
    # The debugger's drive says its serial number itself
    places = [m.split()[1] for m in text("/proc/mounts").splitlines() if m.split()[2] == "vfat"]
    where = next((p for p in places if serial in text(p + "/KIT-INFO.TXT").split()), None)
    where or end(f"the drive of the nEDBG {serial} is not mounted on this computer")

    def command(words):
        fd = os.open(where + "/CMD.TXT", os.O_WRONLY | os.O_CREAT | os.O_TRUNC)
        os.write(fd, words.encode())
        os.fsync(fd)
        os.close(fd)
    command("CMD:0V")
    time.sleep(int(sys.argv[3]) / 1000)
    command("CMD:3V3")
