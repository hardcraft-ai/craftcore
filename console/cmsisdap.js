// SPDX-License-Identifier: Apache-2.0
// A CMSIS-DAP probe, version 2 (bulk endpoints) over WebUSB or version 1 (HID) over WebHID, with the same probe
// interface as jlink.js:
//   probe.transfer(list)  list of { ap, read, addr, value?, idle? } → { done, values, ack }
//   probe.connect(), probe.wake(), probe.targetsel(id), probe.speed(khz), probe.reset(low), probe.close()
//
// CMSIS-DAP works on whole transactions: the probe sends them, retries a WAIT itself, and collects the value of
// each posted AP read for the host. swd.js is written for a probe that hands back what the line carried, where an
// AP read returns the previous AP read's value and RDBUFF the last one: transfer() gives the values in that form.
// probe.jtag() moves a probe that has JTAG over to it, for a chip that has no SWD (TI's CC13x2 and CC26x2).
// Commands go out up to the probe's packet count at a time, before their answers are read.

import { jtag, icepick } from './icepick.js';

// Probe makers whose CMSIS-DAP probes are common. A CMSIS-DAP v2 probe talks over an interface of the vendor's own
// class (0xff): asking for it keeps the makers' other devices (boards with only a serial port) out of the chooser.
const VENDOR_CLASS = 0xff;
export const FILTERS = [
  0x2e8a,   // Raspberry Pi (a Pico with a CMSIS-DAP firmware, the Debug Probe)
  0x0d28,   // Arm (DAPLink)
  0xc251,   // Keil
  0x1209,   // pid.codes (open hardware)
  0x03eb,   // Microchip
  0x1fc9,   // NXP
  0x0451,   // Texas Instruments (XDS110, on the LaunchPads)
].map((vendorId) => ({ vendorId, classCode: VENDOR_CLASS }));
// Version 1 probes, which a page reaches through navigator.hid
export const HID_FILTERS = [
  { vendorId: 0x03eb, productId: 0x2175 },   // Microchip's nEDBG, on the Curiosity Nano boards
];

const CMD = { INFO: 0x00, HOST_STATUS: 0x01, CONNECT: 0x02, DISCONNECT: 0x03, TRANSFER_CONFIGURE: 0x04, TRANSFER: 0x05,
  WRITE_ABORT: 0x08, SWJ_PINS: 0x10, SWJ_CLOCK: 0x11, SWJ_SEQUENCE: 0x12, SWD_CONFIGURE: 0x13, JTAG_SEQUENCE: 0x14,
  JTAG_CONFIGURE: 0x15, JTAG_IDCODE: 0x16, SWD_SEQUENCE: 0x1d };
const INFO = { VENDOR: 0x01, PRODUCT: 0x02, SERIAL: 0x03, PROTOCOL: 0x04, FIRMWARE: 0x09, CAPS: 0xf0, COUNT: 0xfe, SIZE: 0xff };

const u32 = (b, i) => (b[i] | (b[i + 1] << 8) | (b[i + 2] << 16) | (b[i + 3] << 24)) >>> 0;
const le32 = (v) => [v & 0xff, (v >>> 8) & 0xff, (v >>> 16) & 0xff, (v >>> 24) & 0xff];

// A bit sequence (LSB first) as bytes: [count, value] pairs, value a number or a BigInt
function bits(parts) {
  const out = [];
  let n = 0;
  for (const [count, value] of parts) {
    for (let i = 0; i < count; i++, n++) {
      if ((n & 7) === 0) out.push(0);
      const b = typeof value === 'bigint' ? Number((value >> BigInt(i)) & 1n) : (value >>> i) & 1;
      out[out.length - 1] |= b << (n & 7);
    }
  }
  return { n, bytes: out };
}

// The way to the probe: { packet, send(bytes), recv(), close() }
async function overHid(device) {
  if (!device.opened) await device.open();
  const out = device.collections.flatMap((c) => c.outputReports ?? [])[0];
  if (!out) throw new Error('no CMSIS-DAP on this HID device');
  const packet = out.items.reduce((n, i) => n + i.reportSize * i.reportCount, 0) / 8 || 64, got = [];
  let waiting = null;
  device.oninputreport = ({ data }) => {
    const b = new Uint8Array(data.buffer, data.byteOffset, data.byteLength);
    if (waiting) { const w = waiting; waiting = null; w(b); } else got.push(b);
  };
  return {
    packet,
    send(bytes) { const b = new Uint8Array(packet); b.set(bytes); return device.sendReport(out.reportId, b); },
    recv: () => (got.length ? Promise.resolve(got.shift()) : new Promise((ok, no) => {
      const t = setTimeout(() => { waiting = null; no(new Error('the probe does not answer')); }, 5000);
      waiting = (b) => { clearTimeout(t); ok(b); };
    })),
    close: () => { device.oninputreport = null; return device.close(); },
  };
}

async function overUsb(device) {
  await device.open();
  if (device.configuration === null) await device.selectConfiguration(1);
  // The CMSIS-DAP v2 interface: named so, vendor class, a bulk endpoint each way
  let itf, inEp, outEp;
  for (const i of device.configuration.interfaces) {
    const a = i.alternates[0];
    if (a.interfaceClass !== 0xff) continue;
    if (a.interfaceName && !/CMSIS-DAP/i.test(a.interfaceName)) continue;
    const ein = a.endpoints.find((e) => e.direction === 'in' && e.type === 'bulk');
    const eout = a.endpoints.find((e) => e.direction === 'out' && e.type === 'bulk');
    if (ein && eout) { itf = i.interfaceNumber; inEp = ein; outEp = eout; break; }
  }
  if (itf === undefined) throw new Error('no CMSIS-DAP v2 interface on this device (a Microchip Curiosity Nano: choose “A Curiosity Nano…” in the list of probes instead)');
  // a USB interface goes to one page or program at a time: name the likely holder rather than the browser's words
  await device.claimInterface(itf).catch((e) => {
    throw new Error(`the probe is in use by another page or program (another tab with a console or IDE, or the probe maker's own tools): close it there, or unplug the probe and plug it in again (${e.message})`);
  });

  const pad = (bytes) => { const b = new Uint8Array(Math.max(bytes.length, 1)); b.set(bytes); return b; };
  return {
    packet: inEp.packetSize,
    send: (bytes) => device.transferOut(outEp.endpointNumber, pad(bytes)),
    async recv(size) {
      for (;;) {
        const r = await device.transferIn(inEp.endpointNumber, size);
        // A reply that fills whole packets may be followed by an empty one that ends the transfer
        if (r.data.byteLength) return new Uint8Array(r.data.buffer, r.data.byteOffset, r.data.byteLength);
      }
    },
    close: () => device.close(),
  };
}

export async function open(device) {
  const hid = 'collections' in device, way = await (hid ? overHid : overUsb)(device);
  let size = way.packet, count = 1;
  const { send } = way, recv = () => way.recv(size);
  async function cmd(bytes) {
    await send(bytes);
    const r = await recv();
    if (r[0] !== bytes[0]) throw new Error(`CMSIS-DAP: command 0x${bytes[0].toString(16)} answered with 0x${r[0].toString(16)}`);
    return r;
  }
  // Several commands at once: up to `count` in flight
  async function many(list) {
    const out = [];
    let sent = 0;
    while (out.length < list.length) {
      while (sent < list.length && sent - out.length < count) await send(list[sent++]);
      out.push(await recv());
    }
    return out;
  }
  async function info(id) {
    const r = await cmd([CMD.INFO, id]);
    return r.subarray(2, 2 + r[1]);
  }
  const text = (b) => new TextDecoder().decode(b).replace(/\0.*$/, '');

  const raw = await info(INFO.SIZE);
  size = (raw[0] | (raw[1] << 8)) || way.packet;
  if (hid) size = Math.min(size, way.packet);
  count = (await info(INFO.COUNT))[0] || 1;
  const caps = (await info(INFO.CAPS))[0] ?? 0;
  if (!(caps & 1)) throw new Error('this CMSIS-DAP probe has no SWD');
  const firmware = text(await info(INFO.FIRMWARE));
  const protocol = text(await info(INFO.PROTOCOL));
  const serial = device.serialNumber ?? text(await info(INFO.SERIAL));      // the browser does not tell a HID device's

  if ((await cmd([CMD.CONNECT, 1]))[1] !== 1) throw new Error('CMSIS-DAP: the probe does not switch to SWD');
  let idleNow = -1;
  async function configure(idle) {
    if (idle === idleNow) return;
    // idle cycles, WAIT retries, match retries
    await cmd([CMD.TRANSFER_CONFIGURE, Math.min(idle, 255), 0xff, 0x00, 0, 0]);
    idleNow = idle;
  }
  await configure(8);
  // One turnaround clock; data phase after WAIT and FAULT, as swd.js turns overrun detection on
  await cmd([CMD.SWD_CONFIGURE, 0x04]);
  await cmd([CMD.HOST_STATUS, 0, 1]);

  async function sequence(parts) {
    const { n, bytes } = bits(parts);
    for (let at = 0; at < n; at += 256) {
      const k = Math.min(256, n - at);
      await cmd([CMD.SWJ_SEQUENCE, k & 0xff, ...bytes.slice(at / 8, (at + k + 7) / 8)]);
    }
  }

  // JTAG clocks: [{ n, tms, tdi, capture }], n up to 32 → the bits captured, one number for each capture
  async function sequenceJtag(list) {
    const out = [];
    for (let i = 0; i < list.length;) {
      const req = [CMD.JTAG_SEQUENCE, 0], got = [];
      for (; i < list.length && req[1] < 255 && req.length + 5 <= size; i++, req[1]++) {
        const s = list[i], bytes = (s.n + 7) >> 3;
        req.push(s.n | (s.tms ? 0x40 : 0) | (s.capture ? 0x80 : 0), ...le32(s.tdi >>> 0).slice(0, bytes));
        if (s.capture) got.push(s.n);
      }
      const r = await cmd(req);
      if (r[1] !== 0) throw new Error('CMSIS-DAP: the probe does not clock JTAG');
      let at = 2;
      for (const n of got) {
        let v = 0;
        for (let k = 0; k < (n + 7) >> 3; k++) v |= r[at++] << (8 * k);
        out.push((n < 32 ? v & ((1 << n) - 1) : v) >>> 0);
      }
    }
    return out;
  }
  // On JTAG the debug port differs from SWD's: its errors are cleared by writing their bits to CTRL/STAT and not
  // through ABORT, overrun detection stays off (the probe repeats what met a WAIT), and RDBUFF reads as zero
  let onJtag = false;
  const DP_ERRORS = 0x32;
  const forJtag = (t) => {
    if (t.ap || t.read) return t;
    if ((t.addr & 0xc) === 0) return { ...t, addr: 4, value: 0x50000000 | DP_ERRORS };
    if ((t.addr & 0xc) === 4) return { ...t, value: (t.value & ~1) >>> 0 };
    return t;
  };

  // The values as a line-level probe would give them: an AP read carries the previous AP read's value
  let lastAp = 0;
  const ACK_OK = 1;

  const probe = {
    kind: 'CMSIS-DAP', name: device.productName || 'CMSIS-DAP', serial,
    version: [firmware && `firmware ${firmware}`, protocol && `CMSIS-DAP ${protocol}`].filter(Boolean).join(', '),
    async state() { return { vtref: NaN }; },               // most CMSIS-DAP probes do not measure the target supply
    async speed(khz) { await cmd([CMD.SWJ_CLOCK, ...le32(khz * 1000)]); },
    async reset(low) { await cmd([CMD.SWJ_PINS, low ? 0 : 0x80, 0x80, 0, 0, 0, 0]); },
    async connect() {
      await sequence([[56, 0xffffffffffffffn], [16, 0xe79e], [56, 0xffffffffffffffn], [8, 0]]);
    },
    async wake() {
      await sequence([[8, 0xff], [32, 0x6209f392], [32, 0x86852d95], [32, 0xe3ddafe9], [32, 0x19bc0ea2],
        [4, 0], [8, 0x1a], [56, 0xffffffffffffffn], [8, 0]]);
    },
    // Multi-drop SWD: select one target on a shared line. The write to TARGETSEL is not answered, so it goes as
    // a plain sequence: the request, five clocks not driven (turnaround, acknowledge, turnaround), data and parity
    async targetsel(id) {
      const p = id.toString(2).split('').filter((c) => c === '1').length & 1;
      await cmd([CMD.SWD_SEQUENCE, 3, 8, 0x99, 0x80 | 5, 33, ...le32(id), p]);
    },
    // JTAG, for a chip behind an ICEPick: the debug port's identity, or undefined when none answers
    async jtag() {
      if (!(caps & 2)) return undefined;
      await cmd([CMD.DISCONNECT]);
      let id;
      if ((await cmd([CMD.CONNECT, 2]))[1] === 2 && await icepick(jtag(sequenceJtag))) {
        await cmd([CMD.JTAG_CONFIGURE, 2, 4, 6]);
        const r = await cmd([CMD.JTAG_IDCODE, 0]);
        if (r[1] === 0) id = u32(r, 2);
      }
      onJtag = !!id && id !== 0xffffffff;
      if (onJtag) return id;
      await cmd([CMD.DISCONNECT]);
      await cmd([CMD.CONNECT, 1]);
    },
    async transfer(list) {
      // Microchip's nEDBG clears the errors only by the command made for it, not by a transfer
      if (hid && list.length === 1 && !list[0].ap && !list[0].read && list[0].addr === 0) {
        await cmd([CMD.WRITE_ABORT, 0, ...le32(list[0].value)]);
        return { done: 1, values: [], ack: ACK_OK };
      }
      if (!onJtag) return probe.lines(list);
      const r = await probe.lines(list.map(forJtag));
      if (r.ack !== ACK_OK || !list.some((t) => t.ap)) return r;
      // JTAG has no FAULT answer: what the bus refused shows in CTRL/STAT
      const st = await probe.lines([{ ap: false, read: true, addr: 4 }]);
      return st.ack === ACK_OK && st.values[0] & 0x20 ? { done: 0, values: [], ack: 4 } : r;
    },
    async lines(list) {
      // Groups of the same idle, each split into commands that fit a packet both ways
      const values = [];
      let done = 0;
      while (done < list.length) {
        const idle = list[done].idle ?? 0;
        let end = done;
        while (end < list.length && (list[end].idle ?? 0) === idle) end++;
        await configure(Math.max(idle, 2));
        const cmds = [], spans = [];
        for (let i = done; i < end;) {
          const req = [CMD.TRANSFER, 0, 0];
          let reads = 0, n = 0;
          for (; i < end; i++, n++) {
            const t = list[i];
            const add = t.read ? 1 : 5;
            if (n === 255 || req.length + add > size || 3 + 4 * (reads + (t.read ? 1 : 0)) > size) break;
            req.push((t.ap ? 1 : 0) | (t.read ? 2 : 0) | (t.addr & 0xc));
            if (t.read) reads++; else req.push(...le32(t.value >>> 0));
          }
          req[2] = n;
          cmds.push(req);
          spans.push(n);
        }
        const replies = await many(cmds);
        let at = done;
        for (let c = 0; c < replies.length; c++) {
          const r = replies[c], ok = r[1], ack = r[2];
          let v = 3;
          for (let k = 0; k < ok; k++, at++) {
            const t = list[at];
            if (!t.read) continue;
            const value = u32(r, v); v += 4;
            if (t.ap) { values.push(lastAp); lastAp = value; }
            else values.push((onJtag || hid) && (t.addr & 0xc) === 0xc ? lastAp : value);      // the nEDBG has read RDBUFF itself: again it may be 0
          }
          if (ack !== ACK_OK || ok !== spans[c]) {
            return { done: at, values, ack: ack & 0x08 ? 'parity' : ack & 7 };
          }
        }
        done = end;
      }
      return { done, values, ack: 1 };
    },
    // This page's own probe firmware (probe-pico) can swap its SWCLK and SWDIO pins, and restart for an update
    ...(/^Hardcraft/.test(device.productName ?? '') && {
      async swap(on) { await cmd([0x80, on ? 1 : 0]); probe.swapped = on; },
      async bootsel() { await send([0x81]); },
      // The target's supply, measured through a divider on GP26
      async state() { const r = await cmd([0x82]); return { vtref: (r[1] | (r[2] << 8)) / 1000 }; },
    }),
    async close() {
      try { await cmd([CMD.HOST_STATUS, 0, 0]); await cmd([CMD.DISCONNECT]); } catch { /* gone already */ }
      try { await way.close(); } catch { /* gone already */ }
    },
  };
  return probe;
}
