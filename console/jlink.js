// SPDX-License-Identifier: Apache-2.0
// A SEGGER J-Link as an SWD probe over WebUSB: the commands of its USB protocol that SWD needs, and the SWD
// transactions packed into its bit-level SWD command. Gives the probe interface swd.js uses:
//   probe.transfer(list)  list of { ap, read, addr (0, 4, 8 or 0xC), value?, idle? } →
//                         { done, values, ack }: how many went through, what the reads returned (in order),
//                         and the acknowledgement that stopped the rest (1 OK, 2 WAIT, 4 FAULT, other: no answer)
//   probe.connect()       the line reset and the switch from JTAG to SWD; probe.reset(low); probe.close()
// The J-Link works on bits: each call sends how many bits, which of them it drives (the rest it reads) and what it
// drives, and gets back what it read. Transactions after one that was not OK are clocked out but not used: swd.js
// enables overrun detection, so the target ignores them, and starts again from the first one that failed.

export const FILTERS = [{ vendorId: 0x1366 }];

const CMD = { VERSION: 0x01, SPEED: 0x05, STATE: 0x07, CAPS: 0xe8, SELECT_IF: 0xc7, SWD_IO: 0xcf, RESET0: 0xdc, RESET1: 0xdd };
const IF_SWD = 1;
const MAX_BITS = 8192;              // one SWD_IO call: 1 kB each way, within every J-Link's buffer

class Bits {
  constructor() { this.n = 0; this.dir = []; this.out = []; }
  push(count, drive, value = 0) {   // count bits, driven (true) or read; value LSB first
    for (let i = 0; i < count; i++, this.n++) {
      const byte = this.n >> 3, bit = 1 << (this.n & 7);
      if (byte >= this.dir.length) { this.dir.push(0); this.out.push(0); }
      if (drive) this.dir[byte] |= bit;
      if (drive && (typeof value === 'bigint' ? (value >> BigInt(i)) & 1n : (value >>> i) & 1)) this.out[byte] |= bit;
    }
    return this;
  }
}

const bit = (buf, i) => (buf[i >> 3] >> (i & 7)) & 1;
const word = (buf, at) => { let v = 0; for (let i = 31; i >= 0; i--) v = (v << 1) | bit(buf, at + i); return v >>> 0; };
const parity = (v) => { v ^= v >>> 16; v ^= v >>> 8; v ^= v >>> 4; v ^= v >>> 2; v ^= v >>> 1; return v & 1; };

function request(t) {
  const a = (t.addr >> 2) & 3;
  const p = (t.ap ? 1 : 0) ^ (t.read ? 1 : 0) ^ (a & 1) ^ (a >> 1);
  return 1 | (t.ap ? 2 : 0) | (t.read ? 4 : 0) | (a << 3) | (p << 5) | 0x80;
}

export async function open(device) {
  await device.open();
  if (device.configuration === null) await device.selectConfiguration(1);
  // The interface of SEGGER's own protocol: vendor class, a bulk endpoint each way
  let itf, inEp, outEp;
  for (const i of device.configuration.interfaces) {
    const a = i.alternates[0];
    if (a.interfaceClass !== 0xff) continue;
    const ein = a.endpoints.find((e) => e.direction === 'in' && e.type === 'bulk');
    const eout = a.endpoints.find((e) => e.direction === 'out' && e.type === 'bulk');
    if (ein && eout) { itf = i.interfaceNumber; inEp = ein; outEp = eout; break; }
  }
  if (itf === undefined) throw new Error('no J-Link interface on this device');
  // a USB interface goes to one page or program at a time: name the likely holder rather than the browser's words
  await device.claimInterface(itf).catch((e) => {
    throw new Error(`the probe is in use by another page or program (another tab with a console or IDE, or the probe maker's own tools): close it there, or unplug the probe and plug it in again (${e.message})`);
  });

  let pending = new Uint8Array(0);  // bytes read past what was asked for
  const send = (bytes) => device.transferOut(outEp.endpointNumber, new Uint8Array(bytes));
  async function recv(n) {
    while (pending.length < n) {
      const r = await device.transferIn(inEp.endpointNumber, Math.max(inEp.packetSize, n - pending.length + inEp.packetSize));
      const got = new Uint8Array(r.data.buffer, r.data.byteOffset, r.data.byteLength);
      const all = new Uint8Array(pending.length + got.length);
      all.set(pending); all.set(got, pending.length);
      pending = all;
    }
    const out = pending.slice(0, n);
    pending = pending.slice(n);
    return out;
  }
  const u16 = (b, i) => b[i] | (b[i + 1] << 8);
  const u32 = (b, i) => (b[i] | (b[i + 1] << 8) | (b[i + 2] << 16) | (b[i + 3] << 24)) >>> 0;

  await send([CMD.VERSION]);
  const len = u16(await recv(2), 0);
  const version = new TextDecoder().decode(await recv(len)).replace(/\0.*$/s, '').trim();
  await send([CMD.CAPS]);
  const caps = u32(await recv(4), 0);
  await send([CMD.SELECT_IF, IF_SWD]);
  await recv(4);

  async function io(bits) {
    const nb = (bits.n + 7) >> 3;
    await send([CMD.SWD_IO, 0, bits.n & 0xff, bits.n >> 8, ...bits.dir.slice(0, nb), ...bits.out.slice(0, nb)]);
    const r = await recv(nb + 1);
    if (r[nb] !== 0) throw new Error(`J-Link SWD error ${r[nb]}`);
    return r;
  }

  const probe = {
    kind: 'J-Link', name: device.productName, serial: String(device.serialNumber ?? '').replace(/^0+/, ''), version, caps,
    async state() {
      await send([CMD.STATE]);
      const s = await recv(8);
      return { vtref: u16(s, 0) / 1000 };
    },
    async speed(khz) { await send([CMD.SPEED, khz & 0xff, khz >> 8]); },
    async reset(low) { await send([low ? CMD.RESET0 : CMD.RESET1]); },
    // Line reset, the JTAG-to-SWD sequence, line reset, idle
    async connect() {
      const b = new Bits();
      b.push(56, true, 0xffffffffffffffn).push(16, true, 0xe79e).push(56, true, 0xffffffffffffffn).push(8, true, 0);
      await io(b);
    },
    // Dormant to SWD (SWJ-DP v2 and targets that start dormant): the selection alert and the SWD activation code
    async wake() {
      const b = new Bits();
      b.push(8, true, 0xff);
      const alert = [0x6209f392, 0x86852d95, 0xe3ddafe9, 0x19bc0ea2];
      for (const w of alert) b.push(32, true, w);
      b.push(4, true, 0).push(8, true, 0x1a).push(56, true, 0xffffffffffffffn).push(8, true, 0);
      await io(b);
    },
    // Multi-drop SWD: the write to TARGETSEL that selects one target; nobody answers it
    async targetsel(id) {
      await io(new Bits().push(8, true, 0x99).push(5, false).push(32, true, id >>> 0).push(1, true, parity(id >>> 0)).push(8, true, 0));
    },
    async transfer(list) {
      const values = [];
      let done = 0;
      while (done < list.length) {
        // As many transactions as fit in one call
        const b = new Bits(), at = [];
        let i = done;
        for (; i < list.length; i++) {
          const t = list[i], idle = t.idle ?? 0;
          if (i > done && b.n + 46 + idle > MAX_BITS) break;
          at.push(b.n);
          b.push(8, true, request(t)).push(1, false).push(3, false);
          if (t.read) b.push(33, false).push(1, false);
          else b.push(1, false).push(32, true, t.value >>> 0).push(1, true, parity(t.value >>> 0));
          b.push(idle || 2, true, 0);
        }
        const r = await io(b);
        for (let k = 0; k < at.length; k++) {
          // The J-Link hands back each bit one clock early: what the line held at bit i is at i - 1
          const p = at[k] + 8, ack = bit(r, p) | (bit(r, p + 1) << 1) | (bit(r, p + 2) << 2);
          if (ack !== 1) return { done, values, ack };
          const t = list[done];
          if (t.read) {
            const v = word(r, p + 3);
            if (bit(r, p + 35) !== parity(v)) return { done, values, ack: 'parity' };
            values.push(v);
          }
          done++;
        }
      }
      return { done, values, ack: 1 };
    },
    // The bits of a sequence of { n, drive, value }, as read back: for looking at the line when nothing answers
    async raw(parts) {
      const b = new Bits();
      for (const x of parts) b.push(x.n, x.drive, x.value ?? 0);
      const r = await io(b);
      return Array.from({ length: b.n }, (_, i) => bit(r, i)).join('');
    },
    async close() { try { await device.close(); } catch { /* gone already */ } },
  };
  return probe;
}
