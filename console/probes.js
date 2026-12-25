// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 Hardcraft
//
// The debug probes a page may use, told in plain words. The browser's own chooser shows a probe's USB name, which says
// little ("J-Link OB"), and two of a kind look alike there. Here each probe is named by what it is, what chip it was
// found on the last time it was connected, and a name of the user's own; a probe the user marks "not to be used" (one
// that serves something else) is shown as such and not connected. Kept in this browser (localStorage), shared by the
// pages of one site.
//
//   const list = await probes.fill(select, { prefer: /^EFR32MG22/, reset }); // the options; the one to use first chosen
//   const d = list[+select.value];                                        // undefined: "Another probe…"
//   const d = await probes.choose({ board, pick: select.value });         // the browser's own chooser, from a click
//   const probe = await probes.open(d);                                   // by what it speaks: for swd.js
//   probes.watch(refresh);                                                // called when a probe comes or goes
//   probes.info(d) -> { key, serial, kind, chip, name, hidden, label }
//   probes.remember(d, { chip, runs }); probes.setName(d, name, hidden); probes.used(d)

import { FILTERS as JLINK } from './jlink.js';
import { FILTERS as DAP, HID_FILTERS } from './cmsisdap.js';
import { FILTERS as STLINK } from './stlink.js';

export const FILTERS = [...JLINK, ...DAP, ...STLINK];
const STORE = 'craftcore.devices', LAST = 'craftcore.probe';

const all = () => { try { return JSON.parse(localStorage.getItem(STORE) || '{}'); } catch { return {}; } };
const keep = (m) => localStorage.setItem(STORE, JSON.stringify(m));

export const serialOf = (d) => (d.vendorId === 0x1366 ? String(d.serialNumber ?? '').replace(/^0+/, '') : String(d.serialNumber ?? ''));
// A HID probe's serial number is not told by the browser: all of a kind are one here
const isHid = (d) => 'collections' in d;
const keyOf = (d) => `${d.vendorId.toString(16)}:${isHid(d) ? `hid-${d.productId.toString(16)}` : serialOf(d)}`;

// What the probe is, from what it tells over USB: the first row whose vendor (and product id or name, when given) fits.
// A J-Link built onto a dev kit names itself "J-Link OB", or (Nordic's DKs) plain "J-Link" with product id 0x0105, the
// one with a serial port; a J-Link of its own in a box is 0x0101.
export const KINDS = [
  { vid: 0x1366, product: /OB/i, kind: 'J-Link on a dev kit' },
  { vid: 0x1366, pid: 0x0105, kind: 'J-Link on a dev kit' },
  { vid: 0x1366, kind: 'SEGGER J-Link' },
  { vid: 0x2e8a, product: /Debug ?Probe/i, kind: 'Raspberry Pi Debug Probe' },
  { vid: 0x2e8a, kind: 'Pico as a probe' },
  { vid: 0x0d28, kind: 'DAPLink probe' },
  { vid: 0x03eb, pid: 0x2175, kind: 'Curiosity Nano' },
  { vid: 0x03eb, kind: 'Microchip probe' },
  { vid: 0x1fc9, kind: 'NXP probe' },
  { vid: 0x0483, kind: 'ST-LINK on a Nucleo or Discovery' },
  { vid: 0x0451, kind: 'XDS110 on a LaunchPad' },
  { vid: 0x1209, kind: 'open-hardware probe' },
];
export function kindOf(d) {
  const k = KINDS.find((r) => r.vid === d.vendorId && (r.pid === undefined || r.pid === d.productId) && (!r.product || r.product.test(d.productName || '')));
  return k ? k.kind : d.productName || 'CMSIS-DAP probe';
}

// What to pick in the browser's own chooser. The page sees no device before one is picked there, and the chooser
// shows only USB names: a dev kit's own probe is told by its name, by the board chosen on the page.
export const KIT_PROBE = { efr32mg22: 'J-Link OB', efr32mg24: 'J-Link Pro OB', simg301: 'J-Link OB', nrf52dk: 'J-Link', cc2652: 'XDS110', max32657: 'J-Link',
  same51_cnano: 'nEDBG CMSIS-DAP', pic32cm_cnano: 'nEDBG CMSIS-DAP', nucleo_h563zi: 'STLINK-V3', nucleo_h563zi_net: 'STLINK-V3', nucleo_g071rb: 'STM32 STLink', nucleo_wba55cg: 'STLINK-V3', nucleo_wl33cc1: 'STLINK-V3' };
const OVER_HID = ['same51_cnano', 'pic32cm_cnano'];            // kits whose probe is reached over HID, in a chooser of its own
const KIT_MORE = {
  nrf52dk: ' Other J-Links show as “J-Link” too: when there are several, pick one, and the page says which chip it found.',
};
// Said when a probe picked for a dev kit finds no chip: it may be another probe of the same name
export function notTheKit(board, d) {
  if (!KIT_PROBE[board] || /on a (dev kit|LaunchPad|Nucleo)|^Curiosity/.test(kindOf(d))) return '';
  return ` This ${d.productName || 'probe'} (${serialOf(d)}) is a probe of its own, not the kit's: choose “Another probe…” and pick another “${KIT_PROBE[board]}” in the browser's list.`;
}
export function chooserHint(board) {
  const name = KIT_PROBE[board];
  return name
    ? `In the browser's list pick “${name}”: the kit's own probe. Other names there are other probes or boards.${KIT_MORE[board] || ''}`
    : `In the browser's list pick your probe: a J-Link, an ST-LINK, or a CMSIS-DAP probe (a Debug Probe, a Pico as a probe).`;
}

export function info(d) {
  const m = all()[keyOf(d)] || {};
  const serial = serialOf(d), kind = kindOf(d);
  // what is on it: the user's own name, or the chip it was found on and the program that answered on its serial port
  const what = m.name || (m.chip ? `${m.chip}${m.runs ? ` running ${m.runs}` : ''}` : 'chip not known yet');
  const label = `${m.hidden ? '⛔ ' : ''}${what} · ${kind}${serial && ` · ${serial}`}${m.hidden ? ' (not to be used)' : ''}`;
  return { key: keyOf(d), serial, kind, chip: m.chip || null, runs: m.runs || null, name: m.name || '', hidden: !!m.hidden, label };
}
function change(d, f) { const m = all(), k = keyOf(d); m[k] = f(m[k] || {}); m[k].seen = new Date().toISOString().slice(0, 10); keep(m); }
// What was found behind the probe: { chip }, and { runs } (the program that answered ++id on the board's serial port)
export const remember = (d, found) => change(d, (x) => ({ ...x, ...found }));
// The user's own name for it, and whether it is not to be used from these pages
export const setName = (d, name, hidden) => change(d, (x) => ({ ...x, name: name.trim(), hidden: !!hidden }));
export const used = (d) => localStorage.setItem(LAST, serialOf(d));

// The probes this page may use, its own first: the one whose chip fits `prefer`, then the one used last
export async function list({ prefer } = {}) {
  if (!navigator.usb) return [];
  const hid = navigator.hid ? await navigator.hid.getDevices() : [];
  const last = localStorage.getItem(LAST);
  const score = (d) => { const i = info(d); return (i.hidden ? -4 : 0) + (prefer && i.chip && prefer.test(i.chip) ? 2 : 0) + (i.serial === last ? 1 : 0); };
  return (await navigator.usb.getDevices())
    .filter((d) => FILTERS.some((f) => d.vendorId === f.vendorId))
    .filter((d) => !HID_FILTERS.some((f) => d.vendorId === f.vendorId && d.productId === f.productId))
    .filter((d) => d.vendorId === 0x1366 || /CMSIS-DAP|DAPLink|XDS110|ST-?LINK|probe/i.test(d.productName ?? ''))   // not a Pico board
    .concat(hid.filter((d) => HID_FILTERS.some((f) => d.vendorId === f.vendorId && d.productId === f.productId)))
    .sort((a, b) => score(b) - score(a));
}

// Fills a <select>: one option a probe (its index in the list as the value), and "Another probe…" ('')
export async function fill(select, opts = {}) {
  const was = select.selectedOptions[0]?.dataset.key, devices = await list(opts);
  select.replaceChildren(...devices.map((d, i) => {
    const o = new Option(info(d).label, String(i));
    o.title = `${d.productName || ''} ${serialOf(d)}`.trim();
    o.dataset.key = keyOf(d);
    return o;
  }), new Option(devices.length ? 'Another probe…' : 'Choose a probe…', ''), ...(navigator.hid ? [new Option('A Curiosity Nano…', 'hid')] : []));
  // keep the user's choice across a refresh (the order may change); reset (another board) takes the first again
  const same = [...select.options].find((o) => was && o.dataset.key === was);
  if (!opts.reset && same) select.value = same.value;
  else select.value = devices.length && !info(devices[0]).hidden ? '0' : '';
  return devices;
}

// The browser's own chooser, which opens only from a click. A kit whose probe speaks HID has another chooser: the board
// on the page says which, or the last option of the list. Throws when nothing is picked.
export async function choose({ board, pick } = {}) {
  if (pick !== 'hid' && !(OVER_HID.includes(board) && navigator.hid)) return navigator.usb.requestDevice({ filters: FILTERS });
  const [d] = await navigator.hid.requestDevice({ filters: HID_FILTERS });
  if (!d) throw new DOMException('no device chosen', 'NotFoundError');
  return d;
}

export async function open(d) {
  const m = await (d.vendorId === 0x1366 ? import('./jlink.js') : d.vendorId === 0x0483 ? import('./stlink.js') : import('./cmsisdap.js'));
  return m.open(d);
}

// How to write to a board's serial port. The one of an ST-LINK/V2-1 (found with its program V2J31M21) passes nothing on any
// more after a multiple of 16 bytes sent at once, or some 300 or more, until its USB is plugged in anew: there the bytes
// go in pieces, each a moment after the one before.
export function writing(port, writer) {
  const { usbVendorId, usbProductId } = port.getInfo();
  if (usbVendorId !== 0x0483 || ![0x374b, 0x3752].includes(usbProductId)) return (bytes) => writer.write(bytes);
  let last = Promise.resolve();
  return (bytes) => (last = last.catch(() => {}).then(async () => {
    for (let at = 0; at < bytes.length;) {
      let n = Math.min(bytes.length - at, 255);
      if (n % 16 === 0) n--;
      await writer.write(bytes.subarray(at, at + n));
      at += n;
      await new Promise((ok) => setTimeout(ok, 8 + n / 11.52));       // as long as they take at 115200 baud
    }
  }));
}

export function watch(refresh) {
  for (const bus of [navigator.usb, navigator.hid]) for (const e of ['connect', 'disconnect']) bus?.addEventListener(e, () => refresh());
}
