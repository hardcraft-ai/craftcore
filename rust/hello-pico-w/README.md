# hello on a Raspberry Pi Pico W, in Rust

craftcore's hello for a Raspberry Pi Pico W (RP2040 and the CYW43439 radio), on [Embassy](https://embassy.dev). The
line protocol is on the Pico's own USB, as a serial port, and over Wi-Fi on TCP port 5025, as the C firmware has
it. Besides what every craftcore device answers:

| | |
|---|---|
| `++wifi [NAME PASSWORD \| off]` | join a network (`"A NAME" PASSWORD` for a name with spaces); alone it says how the link is. Kept sealed in the flash |
| `++blink [ms]` | blink the LED every ms milliseconds; 0 stops. Remembered over a restart and a firmware update |
| `++bootsel` | restart into the Pico's own USB drive (BOOTSEL) |
| `++ble` | how Bluetooth is: advertising, connected and how secure, requests refused for want of encryption |
| `++last` | why the start before ended: a panic (when, at which step of the start, how many in a row) or a way to BOOTSEL |
| `++panic` | a panic on purpose, for tests (USB and Bluetooth only) |
| any other line | answered with `hello, ` and the line |

A datagram `++id` to UDP port 5025, sent to the network's broadcast address, is answered with the `++id` line: one
packet finds every device. Over TCP the device is not trusted: `++wifi` with settings, `++bootsel` and `++fw` are
refused there. One client at a time; a new one takes the place of the last.

The device answers to its name on the network, `hello-e327da.local` (mDNS), and tells the network that name
and its address each time it gets an address. The answering is [craftcore's](../craftcore/src/mdns.rs): it
answers for IPv4 and says it has no IPv6 address, so a computer asking for both need not wait. Ping is answered.

`http://hello-e327da.local/` is craftcore's console (console/index.html, gzipped into the program when it is
built, 22.6 kB), and `/ws` on it a WebSocket that is a line link like the TCP socket: not trusted, one client at a
time, the newest taking the place of the last. The protocol is [craftcore's](../craftcore/src/web.rs); three tasks
listen on port 80, so that the page can be fetched while the WebSocket is open.

## Bluetooth

The device is a Bluetooth LE peripheral with the C firmware's service, so that the console connects to either the
same way: service `b72b0001-ce61-48a9-8a39-81a476335192`, a line written to `…0002` (each write ends a line), the
replies notified on `…0003` in pieces as large as the link allows, and the Wi-Fi status line read from `…0005`. It
advertises its title and the service; the scan response has the whole name (`Hello-e327da`).

A computer connects without pairing, and a link that is not encrypted is taken as TCP is: lines are answered, but
`++wifi NAME PASSWORD` and `++bootsel` are refused. Such a command is what makes the device ask for security: the
reply says to accept the pairing, the computer asks its user (macOS shows a dialog), and the two pair by LE Secure
Connections, "just works" (the board has no display or keys). The command is then sent again, over a link that an
eavesdropper cannot read, and is taken as over USB. A device nearby could pair with the board while it advertises,
as with the C firmware.

No bond is kept, on either side: the next connection is plain again and pairs only when it needs to. A bond was kept
up to 0.3.6, and it broke the link: a Mac that changed its address (macOS does at a restart) and gave no identity
key in pairing came back asking for encryption with a key the board could not match, the board closed the link, the
Mac tried again, and the browser waited for ever. From 0.4.0 to 0.4.1 every connection paired, and macOS asked its
user each time. A computer paired with 0.3.x keeps that bond until it is removed in its Bluetooth settings.

The host is [trouble-host](https://crates.io/crates/trouble-host) over cyw43's HCI. The radio's Bluetooth part
loads a second firmware of Infineon's (6 kB), fetched as the Wi-Fi one is. One pairing does two P-256 point
multiplications in software, 0.43 s each on the RP2040.

The radio is [cyw43](https://crates.io/crates/cyw43), the network [embassy-net](https://crates.io/crates/embassy-net)
(smoltcp, DHCP). The network's name and password are sealed with a key of this board's own
([craftcore-store](../craftcore-store)): a copy of the flash does not show them.

## The radio's bus

The CYW43439 talks over an SPI with one data line, which [src/radio_spi.rs](src/radio_spi.rs) makes with a PIO
state machine (31 MHz) and a DMA channel, for cyw43. It replaces the cyw43-pio crate (0.10), which corrupted
reads: it starts the DMA that empties the state machine's receive FIFO only after the command has gone out. The FIFO
holds four words; when the fifth arrives first, the state machine stops with the clock high and the word's last bit
is read wrong. Over Bluetooth this showed as the second byte of a written line with its lowest bit cleared (`++id`
came as `+*id`, `QQ` as `QP`) in 40 to 55 % of lines, depending on the build; the same board with the C firmware
had none. Here the DMA runs before the command is sent. Embassy's repository has a fix of its own since, not
released with 0.10.

## The radio's firmware

The CYW43439 runs firmware of Infineon's, which the program carries (231 kB of its 357) and loads into the chip at
every start. It is not in this repository. [build.rs](build.rs) fetches it once from the commit of Embassy's
repository that cyw43 0.7 was published from, checks it against its SHA-256, and puts it in the build folder with
its licence, Infineon's Permissive Binary License 1.0, which allows passing it on unchanged with that licence. A
machine without the network: `CYW43_FIRMWARE=folder` with the four files and the licence in it (the fourth is the
Bluetooth part's, `43439A0_btfw.bin`).

The program is built for size (`opt-level = "z"`): with Bluetooth it fills 506 kB of its 508 kB slot.

## Build and install

As [hello-pico](../hello-pico): Rust with `thumbv6m-none-eabi`, picotool, and the update bootloader
([boot-rp2040](../boot-rp2040)) once per board. Hold BOOTSEL while plugging the Pico W in, then:

```sh
picotool erase -r 0x10008000 0x10010000     # a Pico that had other firmware: empty notes and settings
(cd ../boot-rp2040 && cargo run --release)  # the bootloader; the Pico stays in BOOTSEL
cargo run --release                         # the program, and a restart into it
```

Then on its USB serial port:

```
++wifi workshop secret-words
wifi workshop: joining
++wifi
wifi workshop: up, 192.168.1.23 port 5025
```

and from any computer on that network, `nc 192.168.1.23 5025`. The next version goes over `++fw` as in hello-pico,
with the target `pico_w_rust`.

## Things to know

- The serial number and the name are the flash chip's unique id, as in the C firmware: hello-e327da on the board
  this was tried on, whichever firmware runs.
- The LED is the radio chip's: `++led` and `++blink` go through it, so they work once the radio has started.
- The radio stays awake (no power saving): the board is powered from USB, and answers come without delay.
- A network not found or a lost link is tried again after 1, 2 and 5 s, then every ten seconds; a wrong password
  every ten seconds. A join that has not ended in 15 s is given up and the radio told to leave. DHCP asks again
  after 2 s (smoltcp's own is 10 s). While it is not up,
  `++wifi` says why (the radio's status code when a join failed, or that the link went down after joining) and,
  from the second, which try it is.
- The random bits of the seal's nonce and of the network stack come from the RP2040's ring oscillator, which is
  not a vetted random number generator. The RP2040 keeps no key away from someone holding the board: the seal keeps
  a flash copy from showing the password, no more.
- `rescue` as in hello-pico.

## Tests

[tests/](tests) holds the TestCraft suites ([../../testing](../../testing)): `health.tc` (every way in once, at each
push), `provision.tc` (putting a board into use) and `endurance.tc` (restarts, many lines, an hour). They are
proofs of concept, written from the code; their limits come from the runs below.

## Tested

On a Pico W, from a Mac. `++id` gave the name the board has with the C firmware, and the USB serial number the
same. The radio started (its firmware loaded) at every start. A made-up network: `joining`, then `network not
found`, and again after a restart; the settings area read out through picotool held the name `wifi` and neither
the network's name nor its password. `++blink 500` kept over a restart. 0.1.1 sent with `update.py`: 357 kB in
6.5 s, back after 13.6 s, confirmed, slot A checked against its SHA-256, the network and the setting kept.

On a home network (WPA2), the name and password given over USB: `up` with an address from DHCP
(the status read before that: `joining` four times, then `no address yet`). Over TCP from a Mac on the same network: connected in 14 ms,
`++id` answered in 4.6 ms (median of 50, slowest 23 ms), lines of 100, 400 and 504 bytes came back whole.
`++wifi NAME PASSWORD`, `++bootsel` and `++fw` were refused over TCP. A second client took the place of the first
(the first got a reset), and three more after it in a row; a client that closed was followed by the next at once.
The UDP answer came to a packet sent to the board's address (4 ms) and to the network's broadcast address (60 ms).
0.1.2 sent with `update.py`: 357 kB in 7.5 s, back after 14.2 s, on the network again.

mDNS, 0.1.4: on the Mac `dns-sd`, `getaddrinfo` (6 ms, IPv4 only), `ping` and a TCP connection by name
(18 ms to the `++id` line) found the board; `dns-sd -Q ... AAAA` showed "No Such Record"; `dig -p 5353` sent
straight to the board got the answer with a time to live of 10 s and class IN. On Linux (nss-mdns) `getent hosts`
found it in 26 ms.

The browser console (Chrome, over USB): `++id`, `++wifi`, `++blink`, a plain line and `++fw` answered; 0.1.5 sent
from the console: 356 kB in 7.2 s, back as 0.1.5 and confirmed. From 0.1.5 the `++wifi` line names the device as
the C firmware's does (`port 5025 (hello-e327da.local)`), where the console reads it.

The web page, 0.2.1: the page fetched from the board is console/index.html byte for byte (22.6 kB gzipped in
80 to 90 ms); a wrong path 404, a POST 405. A WebSocket from Python: upgrade in 33 ms, `++id` in 4.8 ms (median of
30, slowest 29 ms), a 400-byte line whole, a ping answered with its pong, `++wifi` with settings, `++bootsel` and
`++fw` refused, a second client took the place of the first (which got a reset), a close answered, and the next
client in at once. Chrome at `http://hello-e327da.local/`: the page came from the board and talked to it.

Bluetooth, 0.3.6, Chrome's console on a Mac: the console found `Hello-e327da`, macOS paired with it ("just works",
the board's log: the method chosen, 3.7 s to an encrypted link, a bond given), and `++id`, `++wifi` and `++help`
answered. After a restart the board held one bond, and the next connection was encrypted with it in 0.24 s without
pairing again; the console knew the device at once. A write before the link was encrypted was refused with
"insufficient encryption". Twice before that, with a bond the Mac kept from an earlier build and none on the board,
pairing began and stopped: no answer from the Mac for 30 s. It did not happen again; why is open.

0.3.6 again after the Mac had restarted: the console never got a link. The board's log (trouble-host's, in a debug
build) showed the Mac connecting from an address one byte away from the one it paired from, the board finding no key
for it and closing the link, and the Mac connecting again at once. 0.4.0 keeps no bonds.

0.4.x without bonds: macOS asked to pair at every connection, so 0.5 asks only when a trusted command comes. Lines
written from the console had their second byte changed (see "The radio's bus"); the C firmware on the same board
with the same console, 0/53 lines changed. Ruled out one by one, each by a build that still changed lines: the
SPI clock (22 MHz), the HOST_CTRL register's read-modify-write, a newer Bluetooth firmware of the radio, an
encrypted link, and the way the connection's events are awaited. Starting the DMA first: 0/94.

0.5.1, the bus of its own: 100 lines written over a plain link (`hello, ` lines and `++id`, a line every 250 ms),
all answered unchanged. `++wifi NAME PASSWORD` over it was refused and macOS asked to pair (once, with 0.5.0, the
request was not sent: `++ble` now says why when that happens); accepted, `++ble` said `Encrypted`, the same line
sent again was taken, and the board joined the network. 100 lines more over the encrypted link with Wi-Fi up, all
unchanged, and `++id` over TCP at the same time.

A network that goes away and comes back, 0.5.1 on a phone's hotspot, the status read every 2 s over USB: the
hotspot turned off, `failed` (the link was seen down), then `network not found` every 10 s; turned on again, the
next try joined, `no address yet` for 2 s and `up` with the same address 4 s after the network was found again,
without a restart. The first join to the hotspot found no network either, and the try 10 s later joined. Back on the
home network after that: the name found by mDNS (6 ms), a TCP connection (6 ms) and `++id` over it, the page over
HTTP (200), and the UDP broadcast answered.

A supply cut, with `++blink 100` set: up to 0.5.1 the board never came back on the network. The Wi-Fi task waited
for the LED, a new network and a one-second timer together, and made the timer afresh each time round: with the
LED changing every 100 ms it never ran out, so the link was neither watched nor tried again, and a first join that
failed after the cut stayed `failed`. (Without the cut, a joined board kept its address but `++wifi` said `no
address yet` for ever.) From 0.5.4 the look at the link has its own deadline, starting when a join ends, and a link
not yet up in the first 5 s after a join is not taken as lost. 0.5.4 with `++blink 100`: `up` 3 s after a restart,
and after the USB cable was pulled and put back, up again with the name found by mDNS, TCP and the page answering.

Restarts in a row (`++rst`, then `++wifi` every 0.5 s until `up`), on a WPA2 mesh network:

| version | starts | up | the slowest | what showed |
|---|---|---|---|---|
| 0.5.4 | 20 | 20 | 18.4 s | the first join failed with the radio's status 1 in 4 starts; the next, 10 s later, joined |
| 0.5.5 | 40 | 40 | 19.1 s | the joins tried again after 1 s; twice the address came 11 s after the join (the first DHCP request lost) |
| 0.5.6 | 17 | 17 | 9.0 s | DHCP asking again after 2 s; the 18th start ended in BOOTSEL, why is not known (0.5.7 says it in `++last`) |
| 0.5.7 | 60 | 59 | 9.6 s | one join never ended: `joining` for the 60 s watched |
| 0.5.8 | 100 | 100 | 28.4 s | joins given up after 15 s: twice, up at 20 s; one BOOTSEL (start 51), not one of the program's own |
| 0.5.9 | 100 | 100 | 20.4 s | 7 joins failed with status 1 (up in 9 to 12 s), 1 never ended (up at 20 s); no BOOTSEL; in a later series of 50 (endurance.tc), BOOTSEL at the 10th |
| 0.5.10 | 50 | 50 | 9.4 s | endurance.tc: USB back in 3.1 to 4.0 s, up in 2.8 s (median), every join the first try |
| 0.5.10 | 200 | 199 | 18.6 s | once a DHCP answer lost (up at 18.6 s); start 149 a panic while the radio's firmware loaded, then BOOTSEL |
| 0.5.13 | 200 | 198 | 56.7 s | two panics while the radio's firmware loaded, each followed by a restart and up; joins that never ended far more often than before, twice not up in 60 s |

The joins of 0.5.13's series did worse than 0.5.10's of the afternoon, so the two were tried in turn the same
evening, 40 restarts each, twice: up in 4.2 s (median) for both, more than one try in 7 and 10 starts of 40 (0.5.10)
and 11 and 8 (0.5.13), not up in 60 s twice for each. The network, not the program: how a join fares changes with
the time of day on the same mesh. A join that never ends is left and tried again; after one, later joins often
fail the same way for a while, then one goes through (up at 36 to 57 s, 3 to 5 tries).

0.5.8 and 0.5.9 kept the reason for `++last` in the watchdog's second scratch register, which the boot ROM's way
to its drive overwrites with its own arguments: after a plain `++bootsel`, 0.5.9 said "no BOOTSEL of its own". So
the BOOTSEL of 0.5.8 could have been the program's own after all. 0.5.10 keeps the reason in the third and fourth
registers, and `++last` names `++bootsel` after one.

A series of 200 restarts on 0.5.10 found the BOOTSEL: at start 149 the program panicked 0.8 s after the start,
while the radio's firmware was being loaded (one of the radio driver's checks of what the radio answered), and a
panic went to BOOTSEL. From 0.5.11 a panic restarts the program, and only the third in a row (each within a minute
of its start) goes to BOOTSEL, where a program that cannot start can be put right. The restart is the watchdog's,
the whole chip with USB, as `++rst`: the port is back in 2 s. Tried with `++panic`: twice a restart, the third
BOOTSEL, and the next panic after that a restart again (0.5.12 still counted on from the BOOTSEL, fixed in 0.5.13).
Which check of the radio driver failed is not known: keeping a panic's place costs 35 kB of flash, which is not
there.

Not tested yet: a client connected over TCP while the network goes.
