// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 Hardcraft
//
// Which board is on the serial port the user chose: from what the browser tells of the port (its USB vendor and
// product), from what a craftcore program answers to ++id (its name, serial number and platform), and from what this
// browser remembers of the device by its serial number. Each narrows the boards it could be; when one is left, that
// is the board. When more are left the user picks once, and the answer is kept with the device's serial number, so
// the same device is known at once the next time.
//
//   const usb = fromPort(port.getInfo())        // { what, boards } or null
//   const id = parseId(line)                    // { name, app, serial, fw, version } or null
//   const r = identify({ usb, id })              // { board, boards, why, device }
//   remember(serial, { board, project, build })  // after the user chose, or a program was written

// The USB serial ports the boards come up as. A port tells only its vendor and product: one ST-LINK looks like any
// other, so a port names the boards it could be, and ++id or the user narrows them.
const PORTS = [
  { vid: 0x2e8a, pid: 0x000a, what: 'a Raspberry Pi Pico running a program', boards: ['pico', 'pico_w', 'pico2', 'pico2_w', 'tiny2040'] },
  { vid: 0x2e8a, what: 'a Raspberry Pi board', boards: ['pico', 'pico_w', 'pico2', 'pico2_w', 'tiny2040'] },
  { vid: 0x0483, pid: 0x5740, what: 'an STM32 running craftcore', boards: ['stm32f072', 'stm32f042', 'stm32l432'] },
  { vid: 0x0483, pids: [0x374b, 0x374e, 0x374f, 0x3752, 0x3753, 0x3754], what: "an ST-LINK's serial port (a Nucleo)", boards: ['nucleo_g071rb', 'nucleo_h563zi', 'nucleo_h563zi_net', 'nucleo_wba55cg', 'nucleo_wl33cc1'] },
  { vid: 0x1915, pid: 0x520f, what: 'an nRF52840 running craftcore', boards: ['xiao_nrf52840'] },
  { vid: 0x2886, what: "Seeed's bootloader", boards: ['xiao_nrf52840'] },
  { vid: 0x1366, what: "a J-Link's serial port (a kit with its own debugger)", boards: ['efr32mg22', 'efr32mg24', 'simg301', 'nrf52dk', 'max32657'] },
  { vid: 0x0451, pid: 0xbef3, what: "an XDS110's serial port (a LaunchPad)", boards: ['cc2652'] },
  { vid: 0x03eb, pid: 0x2175, what: "an nEDBG's serial port (a Curiosity Nano)", boards: ['same51_cnano', 'pic32cm_cnano'] },
  { vid: 0x303a, pid: 0x1001, what: "an ESP32's own USB serial port", boards: ['xiao_esp32c3', 'xiao_esp32c6', 'feather_esp32s3'] },
  { vid: 0x303a, what: 'an Espressif chip', boards: ['xiao_esp32c3', 'xiao_esp32c6', 'feather_esp32s3'] },
  { vid: 0x1a86, what: 'a CH340 or CH9102 USB serial bridge (an ESP32 board)', boards: ['maker_esp32'] },
  { vid: 0x10c4, what: 'a CP210x USB serial bridge (an ESP32 board)', boards: ['maker_esp32'] },
  { vid: 0x239a, what: 'an Adafruit board', boards: ['feather_esp32s3'] },
];

// The platform a craftcore program names in ++id, and the boards it runs on
const FW = {
  'fw-pico': ['pico', 'pico_w', 'pico2', 'pico2_w', 'tiny2040'],
  'fw-stm32': ['stm32f072', 'stm32f042'],
  'fw-stm32g0': ['nucleo_g071rb'],
  'fw-stm32h5': ['nucleo_h563zi', 'nucleo_h563zi_net'],
  'fw-stm32l4': ['stm32l432'],
  'fw-stm32wba': ['nucleo_wba55cg'],
  'fw-stm32wl3': ['nucleo_wl33cc1'],
  'fw-nrf52': ['xiao_nrf52840', 'nrf52dk'],
  'fw-efr32': ['efr32mg22', 'efr32mg24', 'simg301'],
  'fw-cc26x2': ['cc2652'],
  'fw-max32': ['max32657'],
  'fw-sam': ['same51_cnano', 'pic32cm_cnano'],
  'fw-esp32': ['maker_esp32', 'feather_esp32s3', 'xiao_esp32c3', 'xiao_esp32c6'],
};

// For the browser's list of serial ports: only the makers a board here can come from
export const PORT_FILTERS = [...new Set(PORTS.map((p) => p.vid))].map((usbVendorId) => ({ usbVendorId }));

// A chip in its ROM's loader, as WebUSB sees it: { what, chips } or null. The loader tells the chip, not the board
const LOADERS = [
  { vid: 0x2e8a, pid: 0x0003, what: 'a Pico in BOOTSEL', chips: ['rp2040'] },
  { vid: 0x2e8a, pid: 0x000f, what: 'a Pico 2 in BOOTSEL', chips: ['rp2350'] },
  { vid: 0x0483, pid: 0xdf11, what: 'an STM32 in DFU mode', chips: ['stm32', 'stm32l4'] },
];
export const LOADER_FILTERS = LOADERS.map((l) => ({ vendorId: l.vid, productId: l.pid }));
export const fromLoader = (d) => LOADERS.find((l) => l.vid === d.vendorId && l.pid === d.productId) || null;

// The boards this file knows by their port, and by their program (for the tests: every board of the IDE is here)
export const known = () => ({ ports: PORTS.flatMap((p) => p.boards), programs: Object.values(FW).flat() });

const usbId = (vid, pid) => `${vid.toString(16).padStart(4, '0')}:${(pid ?? 0).toString(16).padStart(4, '0')}`;
export function fromPort(info = {}) {
  const { usbVendorId: vid, usbProductId: pid } = info;
  if (vid == null) return null;
  const hit = PORTS.find((x) => x.vid === vid && (x.pid == null || x.pid === pid) && (!x.pids || x.pids.includes(pid)));
  const usb = usbId(vid, pid);
  return hit ? { usb, what: hit.what, boards: hit.boards } : { usb, what: `a USB serial port (${usb})`, boards: [] };
}

// "hello-6e7ecb, serial 680947E3CF70, fw-esp32 0.1.0 (feather_esp32s3)": the board last, which older programs leave out
export function parseId(line) {
  const m = /^\s*([^,\s]+), serial ([0-9A-Fa-f]+), (fw-[a-z0-9]+) (\S+)(?: \(([\w-]+)\))?/.exec(line || '');
  if (!m) return null;
  return { name: m[1], app: m[1].replace(/-[0-9a-f]{6}$/, ''), serial: m[2].toUpperCase(), fw: m[3], version: m[4], ...(m[5] ? { target: m[5] } : {}) };
}

// The devices this browser has met: the console's registry (index.html), which both pages keep, so a nickname given on
// one is on the other too. A device there: { name, serial, fw, nick, first, seen, … }, and of the IDE's own `ideBoard`
// (the board's id here; `board` is the console's words for it) and `project`.
const KEY = 'craft-registry', OLD = 'craft-ide.devices';
const day = () => new Date().toLocaleDateString('sv');
function registry() {
  let r = null;
  try { r = JSON.parse(localStorage.getItem(KEY) || 'null'); } catch { /* begun anew */ }
  r = { usb: [], ...r, devices: r?.devices || {} };
  const old = localStorage.getItem(OLD);         // the IDE's own list, before it shared the console's
  if (old) {
    try {
      for (const [k, d] of Object.entries(JSON.parse(old))) {
        const x = (r.devices[k] ||= { name: k, serial: k, first: d.seen });
        x.ideBoard ||= d.board; x.project ||= d.project; x.nick ||= d.name; x.seen ||= d.seen;
      }
    } catch { /* not readable: nothing to bring */ }
    localStorage.removeItem(OLD);
    localStorage.setItem(KEY, JSON.stringify(r));
  }
  return r;
}
const shown = (serial, d) => ({ serial, board: d.ideBoard, project: d.project, name: d.nick || '', probe: d.probe, parts: d.parts || [], device: d.name, fw: d.fw, seen: d.seen });
export function recall(serial) { const d = serial && registry().devices[serial]; return d ? shown(serial, d) : null; }
export const devices = () => Object.entries(registry().devices).map(([k, d]) => shown(k, d)).sort((a, b) => (b.seen || '').localeCompare(a.seen || ''));
// The user's own names for the devices, the ones on their stickers: whose a name is, and the next free one for a board
export const named = (name) => devices().find((d) => d.name.toLowerCase() === name.trim().toLowerCase())?.serial || null;
export function nextName(board) {
  for (let n = 1; ; n++) { const name = `${board.replace(/_/g, '-')}-${n}`; if (!named(name)) return name; }
}
// The other devices a board is to the computer: the port its program shows, the loader it restarts into, its debugger.
// The browser gives leave for each on its own, so each is kept with the board: { role, usb, name, serial }
export function part(role, d) {
  const i = d.getInfo ? d.getInfo() : d, vid = i.usbVendorId ?? i.vendorId, pid = i.usbProductId ?? i.productId;
  if (vid == null) return null;
  return { role, usb: usbId(vid, pid), ...(d.productName ? { name: d.productName } : {}), ...(d.serialNumber ? { serial: d.serialNumber } : {}) };
}
// data: { board, project, name (the nickname), id (what parseId gave), probe, parts (of part()) }, any of them
export function remember(serial, { board, project, name, id, probe, parts = [] } = {}) {
  if (!serial) return;
  const r = registry(), d = (r.devices[serial] ||= { name: serial, serial, first: day() });
  if (id) { d.name = id.name; d.fw = `${id.fw} ${id.version}`; }
  if (board) d.ideBoard = board;
  if (probe) d.probe = probe;          // the debugger on it, by its USB serial number (probes.js, key)
  for (const p of parts) if (p) d.parts = [...(d.parts || []).filter((x) => x.role !== p.role || x.usb !== p.usb), p];
  if (project) d.project = project;
  if (name) d.nick = name;
  if (board || id || !d.seen) d.seen = day();     // a name or a project can be given while it is not plugged in
  localStorage.setItem(KEY, JSON.stringify(r));
}
export function forget(serial) { const r = registry(); delete r.devices[serial]; localStorage.setItem(KEY, JSON.stringify(r)); }

// What is known put together: the boards it can be, and the one it is when only one is left
export function identify({ usb = null, id = null, boards = null } = {}) {
  let can = boards ? [...boards] : null;
  const why = [];
  const narrow = (list, reason) => {
    if (!list || !list.length) return;
    const next = can ? can.filter((b) => list.includes(b)) : [...list];
    if (next.length) { can = next; why.push(reason); }
  };
  if (usb) narrow(usb.boards, usb.what);
  if (id) narrow(FW[id.fw], `${id.app} ${id.version} on ${id.fw} answered`);
  const device = id ? recall(id.serial) : null;
  if (device?.board && (!can || can.includes(device.board))) { can = [device.board]; why.push('known by its serial number'); }
  // the board its program was made for: most likely this one, though a program for one board may run on another like it
  const named = !(device?.board) && can?.length > 1 && can.includes(id?.target) ? id.target : null;
  return { named, board: can && can.length === 1 ? can[0] : null, boards: can || [], why, device };
}
