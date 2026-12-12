// SPDX-License-Identifier: Apache-2.0
// Installing a program on an nRF52840 board through its Adafruit nRF52 bootloader's serial port (Seeed XIAO
// nRF52840, Adafruit Feather nRF52840 and the like), from the browser with Web Serial. The bootloader is the one that
// also shows a UF2 drive; on its serial port it speaks Nordic's older serial DFU:
//
//   - each packet is framed with SLIP (0xC0 at both ends, 0xC0 and 0xDB escaped), and carries a 4-byte header (its
//     sequence number, the number it expects back, "reliable" and "checked" flags, type 14, the payload's length, and
//     a checksum byte) and a CRC-16 (CCITT, from 0xFFFF) of header and payload; the bootloader acknowledges each one
//   - the payload starts with a 32-bit packet type: 3 start (mode 4 = a program, and the sizes of SoftDevice,
//     bootloader and program), 1 init (device type, revision, program version, accepted SoftDevices, the program's
//     CRC-16), 4 data (up to 512 bytes), 5 stop; then the bootloader checks the CRC, marks the program valid and
//     starts it
//   - erasing and writing take the bootloader's time: the sender waits, as Nordic's tool does
//
//   install(port, program, { progress }) -> { kb, seconds }   port: a Web Serial port, open; program: the bytes from 0x27000
//
// The bootloader's serial port has its own USB ID (the board maker's), which the page is allowed to open once.

export const FILTERS = [{ usbVendorId: 0x2886 }, { usbVendorId: 0x239a }];  // Seeed's and Adafruit's bootloaders

export function crc16(bytes, crc = 0xffff) {
  for (const b of bytes) {
    crc = ((crc >> 8) & 0xff) | ((crc << 8) & 0xff00);
    crc ^= b;
    crc ^= (crc & 0xff) >> 4;
    crc ^= (crc << 12) & 0xffff;
    crc ^= ((crc & 0xff) << 5) & 0xffff;
  }
  return crc & 0xffff;
}

const u32 = (...xs) => { const b = new Uint8Array(4 * xs.length), v = new DataView(b.buffer); xs.forEach((x, i) => v.setUint32(4 * i, x >>> 0, true)); return b; };
const cat = (...parts) => { const out = new Uint8Array(parts.reduce((n, p) => n + p.length, 0)); let o = 0; for (const p of parts) { out.set(p, o); o += p.length; } return out; };
const sleep = (ms) => new Promise((ok) => setTimeout(ok, ms));

// One packet as it goes on the wire
export function frame(seq, payload) {
  const n = payload.length;
  const h = [seq | (((seq + 1) % 8) << 3) | (1 << 6) | (1 << 7), 14 | ((n & 0xf) << 4), (n >> 4) & 0xff];
  h.push((-(h[0] + h[1] + h[2])) & 0xff);
  const body = cat(new Uint8Array(h), payload);
  const crc = crc16(body);
  const raw = cat(body, new Uint8Array([crc & 0xff, crc >> 8]));
  const out = [0xc0];
  for (const b of raw) {
    if (b === 0xc0) out.push(0xdb, 0xdc);
    else if (b === 0xdb) out.push(0xdb, 0xdd);
    else out.push(b);
  }
  out.push(0xc0);
  return new Uint8Array(out);
}

// What the program needs from the init packet: any device (type 0x0052, Nordic's nRF52), any revision and version,
// any SoftDevice (0xFFFE), and the program's CRC-16
function initPacket(program) {
  const b = new Uint8Array(14), v = new DataView(b.buffer);
  v.setUint16(0, 0x0052, true); v.setUint16(2, 0xffff, true); v.setUint32(4, 0xffffffff, true);
  v.setUint16(8, 1, true); v.setUint16(10, 0xfffe, true); v.setUint16(12, crc16(program), true);
  return b;
}

const PAGE = 4096, ERASE_MS = 89.7, PAGE_WRITE_MS = 102.4, CHUNK = 512;

export async function install(port, program, { progress = () => {} } = {}) {
  const t0 = performance.now();
  const writer = port.writable.getWriter(), reader = port.readable.getReader();
  let seq = 0, pending = new Uint8Array(0), reading = null;
  // Reads until a whole frame from the bootloader (its acknowledgement), or the time is up
  async function ack(ms) {
    const end = performance.now() + ms;
    for (;;) {
      const first = pending.indexOf(0xc0), second = first < 0 ? -1 : pending.indexOf(0xc0, first + 1);
      if (second > first + 1) { pending = pending.slice(second + 1); return true; }
      if (second === first + 1) { pending = pending.slice(second); continue; }   // two ends together: an empty one
      const left = end - performance.now();
      if (left <= 0) return false;
      reading = reading || reader.read();
      const got = await Promise.race([reading, sleep(left).then(() => null)]);
      if (!got) return false;
      reading = null;
      if (got.done) throw new Error('the bootloader\'s port closed');
      pending = cat(pending, got.value);
    }
  }
  async function send(payload, what) {
    seq = (seq + 1) % 8;
    const f = frame(seq, payload);
    for (let attempt = 0; attempt < 3; attempt++) {
      await writer.write(f);
      if (await ack(1000)) return;
    }
    throw new Error(`the bootloader did not answer (${what})`);
  }
  try {
    await send(cat(u32(3, 4, 0, 0, program.length)), 'start');
    await sleep(Math.max(500, (Math.floor(program.length / PAGE) + 1) * ERASE_MS));     // it erases the pages first
    await send(cat(u32(1), initPacket(program), new Uint8Array(2)), 'init');
    const n = Math.ceil(program.length / CHUNK);
    for (let i = 0; i < n; i++) {
      await send(cat(u32(4), program.subarray(i * CHUNK, (i + 1) * CHUNK)), 'data');
      if (i % 8 === 0) await sleep(PAGE_WRITE_MS);                                   // a page is written now and then
      progress((i + 1) / n);
    }
    await sleep(PAGE_WRITE_MS);
    await send(u32(5), 'stop');
  } finally {
    try { await reader.cancel(); } catch {}
    reader.releaseLock(); writer.releaseLock();
  }
  return { kb: Math.ceil(program.length / 1024), seconds: (performance.now() - t0) / 1000 };
}

// A .uf2 for an nRF52840 (family 0xADA52840) as one piece of flash: { base, program }, or null for another family
export function fromUf2(bytes) {
  const v = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength), blocks = [];
  for (let o = 0; o + 512 <= bytes.length; o += 512) {
    if (v.getUint32(o, true) !== 0x0a324655 || v.getUint32(o + 4, true) !== 0x9e5d5157) continue;
    if (!(v.getUint32(o + 8, true) & 0x2000) || v.getUint32(o + 28, true) !== 0xada52840) return null;
    blocks.push([v.getUint32(o + 12, true), bytes.subarray(o + 32, o + 32 + v.getUint32(o + 16, true))]);
  }
  if (!blocks.length) return null;
  const base = Math.min(...blocks.map((b) => b[0])), end = Math.max(...blocks.map(([a, d]) => a + d.length));
  const program = new Uint8Array(end - base).fill(0xff);
  for (const [a, d] of blocks) program.set(d, a - base);
  return { base, program };
}
