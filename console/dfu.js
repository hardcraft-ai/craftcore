// SPDX-License-Identifier: Apache-2.0
// USB DFU with ST's extensions (DfuSe), as the boot ROM of an STM32 speaks it (USB 0483:df11), over WebUSB. The
// console loads this module when a .bin, .hex or .dfu file is to go onto a board in DFU mode; it runs as well on any
// object with WebUSB's USBDevice interface.
//
//   const dfu = await open(device);       // the flash's memory map, from the name of its DFU interface
//   await dfu.install(pieces, { progress });   // pieces: [[address, Uint8Array], ...]
//   await dfu.leave();                     // the board starts the program in flash
//
// A page is erased and written only when it differs from what it should hold; what a page held beyond the file
// (settings kept at the end of a page the program ends in) is read first and written back. Every page written is
// read back and compared.

const DETACH = 0, DNLOAD = 1, UPLOAD = 2, GETSTATUS = 3, CLRSTATUS = 4, ABORT = 6;
const S_IDLE = 2, S_DNLOAD_SYNC = 3, S_DNBUSY = 4, S_MANIFEST_SYNC = 6, S_MANIFEST = 7, S_ERROR = 10;
const STATUS = ['ok', 'target', 'file', 'write', 'erase', 'check erased', 'program', 'verify', 'address', 'not done',
  'firmware', 'vendor', 'usb reset', 'power-on reset', 'unknown', 'stalled packet'];

export const FILTERS = [{ vendorId: 0x0483, productId: 0xdf11 }];
const wait = (ms) => new Promise((ok) => setTimeout(ok, ms));
const le32 = (x) => [x & 255, (x >>> 8) & 255, (x >>> 16) & 255, (x >>> 24) & 255];
const hex = (x) => '0x' + (x >>> 0).toString(16).padStart(8, '0');

// "@Internal Flash  /0x08000000/064*0002Kg" -> { name, segments: [{ start, end, page, readable, erasable, writable }] }
// A name may list several areas ("/0x08000000/04*016Kg,01*064Kg,07*128Kg/0x...") and pages of several sizes.
export function memoryMap(text) {
  const parts = text.replace(/^@/, '').split('/');
  const map = { name: parts[0].trim(), segments: [] };
  for (let i = 1; i + 1 < parts.length; i += 2) {
    let at = parseInt(parts[i], 16);
    for (const spec of parts[i + 1].split(',')) {
      const m = spec.trim().match(/^(\d+)\*(\d+)\s*([ BKM]?)([a-g])/);
      if (!m) continue;
      const page = +m[2] * ({ K: 1024, M: 1024 * 1024 }[m[3]] || 1), kind = m[4].charCodeAt(0) - 0x60;
      map.segments.push({ start: at, end: at + +m[1] * page, page, readable: !!(kind & 1), erasable: !!(kind & 2), writable: !!(kind & 4) });
      at += +m[1] * page;
    }
  }
  return map;
}

// The configuration descriptor, read as it is: WebUSB does not give the DFU functional descriptor (its transfer size)
// nor, everywhere, the names of the interfaces
function descriptors(bytes) {
  const alts = [];
  let transferSize = 0;
  for (let o = 0; o + 2 <= bytes.length && bytes[o]; o += bytes[o]) {
    const type = bytes[o + 1];
    if (type === 4) alts.push({ iface: bytes[o + 2], alt: bytes[o + 3], cls: bytes[o + 5], sub: bytes[o + 6], string: bytes[o + 8] });
    if (type === 0x21) transferSize = bytes[o + 5] | (bytes[o + 6] << 8);
  }
  return { alts, transferSize };
}

export async function open(device) {
  await device.open();
  if (!device.configuration) await device.selectConfiguration(1);
  const std = { requestType: 'standard', recipient: 'device', request: 6 };
  const head = await device.controlTransferIn({ ...std, value: 0x0200, index: 0 }, 9);
  const total = new DataView(head.data.buffer).getUint16(2, true);
  const conf = await device.controlTransferIn({ ...std, value: 0x0200, index: 0 }, total);
  const { alts, transferSize } = descriptors(new Uint8Array(conf.data.buffer));
  const text = async (i) => {
    if (!i) return '';
    const r = await device.controlTransferIn({ ...std, value: 0x0300 | i, index: 0x0409 }, 255);
    const b = new Uint8Array(r.data.buffer);
    return new TextDecoder('utf-16le').decode(b.subarray(2, b[0]));
  };
  // The alternate setting of the internal flash (others are option bytes, OTP, device feature)
  let flash = null;
  for (const a of alts.filter((x) => x.cls === 0xfe && x.sub === 1)) {
    a.name = await text(a.string);
    if (!flash && /flash/i.test(a.name)) flash = a;
  }
  if (!flash) throw new Error('this DFU device shows no flash to write');
  const map = memoryMap(flash.name);
  if (!map.segments.length) throw new Error(`cannot read the memory map "${flash.name}"`);
  await device.claimInterface(flash.iface);
  await device.selectAlternateInterface(flash.iface, flash.alt);
  const xfer = transferSize || 1024;

  const ctl = { requestType: 'class', recipient: 'interface', index: flash.iface };
  const out = async (request, value, data = new Uint8Array(0)) => {
    const r = await device.controlTransferOut({ ...ctl, request, value }, data);
    if (r.status !== 'ok') throw new Error(`DFU request ${request}: ${r.status}`);
  };
  const status = async () => {
    const r = await device.controlTransferIn({ ...ctl, request: GETSTATUS, value: 0 }, 6);
    if (r.status !== 'ok') throw new Error(`DFU status: ${r.status}`);
    const d = new Uint8Array(r.data.buffer);
    return { status: d[0], poll: d[1] | (d[2] << 8) | (d[3] << 16), state: d[4] };
  };
  // After a download the device works while it answers "busy", for the time it gives each time
  const settle = async (what) => {
    for (;;) {
      const s = await status();
      if (s.status) { await out(CLRSTATUS, 0).catch(() => {}); throw new Error(`${what}: ${STATUS[s.status] || s.status} error`); }
      if (s.state !== S_DNBUSY && s.state !== S_DNLOAD_SYNC) return s;
      await wait(s.poll);
    }
  };
  const idle = async () => {
    let s = await status();
    if (s.state === S_ERROR) { await out(CLRSTATUS, 0); s = await status(); }
    if (s.state !== S_IDLE) { await out(ABORT, 0); s = await status(); }
    if (s.state !== S_IDLE) throw new Error(`the DFU device does not come to rest (state ${s.state})`);
  };
  const command = async (bytes, what) => { await out(DNLOAD, 0, new Uint8Array(bytes)); await settle(what); };
  const setAddress = (a) => command([0x21, ...le32(a)], `address ${hex(a)}`);
  const erase = (a) => command([0x41, ...le32(a)], `erase at ${hex(a)}`);

  async function read(addr, n) {
    await idle();
    await setAddress(addr);
    await idle();                               // an upload starts from rest
    const outb = new Uint8Array(n);
    for (let i = 0, block = 2; i < n; i += xfer, block++) {
      const r = await device.controlTransferIn({ ...ctl, request: UPLOAD, value: block }, Math.min(xfer, n - i));
      if (r.status !== 'ok') throw new Error(`read at ${hex(addr + i)}: ${r.status} (is the flash read-protected?)`);
      outb.set(new Uint8Array(r.data.buffer), i);
    }
    await idle();
    return outb;
  }
  async function write(addr, data) {
    await idle();
    for (let i = 0; i < data.length; i += xfer) {
      await setAddress(addr + i);
      await out(DNLOAD, 2, data.subarray(i, Math.min(i + xfer, data.length)));
      await settle(`write at ${hex(addr + i)}`);
    }
  }

  // The pages pieces touch, with what each should hold
  function plan(pieces) {
    const pages = new Map();
    for (const [at, data] of pieces) {
      for (let a = at; a < at + data.length;) {
        const seg = map.segments.find((s) => a >= s.start && a < s.end);
        if (!seg || !seg.writable) throw new Error(`${hex(a)} is outside the writable flash (${describe()})`);
        const page = a - ((a - seg.start) % seg.page);
        if (!pages.has(page)) pages.set(page, { size: seg.page, set: [] });
        const n = Math.min(at + data.length, page + seg.page) - a;
        pages.get(page).set.push([a - page, data.subarray(a - at, a - at + n)]);
        a += n;
      }
    }
    return [...pages].sort((x, y) => x[0] - y[0]);
  }
  function describe() {
    const s = map.segments, kb = (x) => (x >= 1024 ? `${x / 1024} kB` : `${x} B`);
    const size = s[s.length - 1].end - s[0].start, pages = [...new Set(s.map((x) => kb(x.page)))].join(', ');
    return `${map.name.trim()} ${kb(size)} at ${hex(s[0].start)}, pages of ${pages}`;
  }

  return {
    map, transferSize: xfer, describe, read, write, erase,
    product: device.productName || '', serial: device.serialNumber || '',
    async install(pieces, { progress = () => {}, skipSame = true } = {}) {
      const pages = plan(pieces);
      let written = 0, n = 0;
      const changed = [];
      for (const [page, { size, set }] of pages) {
        const whole = set.length === 1 && set[0][0] === 0 && set[0][1].length === size;
        const now = whole && !skipSame ? null : await read(page, size);
        const want = now ? now.slice() : new Uint8Array(size).fill(0xff);
        for (const [off, data] of set) want.set(data, off);
        if (!now || now.some((x, i) => x !== want[i])) {
          await erase(page);
          await write(page, want);
          const back = await read(page, size);
          if (back.some((x, i) => x !== want[i])) throw new Error(`flash at ${hex(page)} reads back otherwise than written`);
          written++;
          changed.push(page);
        }
        progress(++n / pages.length);
      }
      return { written, changed, pages: pages.length, kb: pages.reduce((t, [, p]) => t + p.size, 0) / 1024 };
    },
    // Starts the program in flash: the address of its vector table, then an empty download. The device leaves USB.
    async leave(addr = map.segments[0].start) {
      await idle();
      await setAddress(addr);
      await out(DNLOAD, 2).catch(() => {});
      await status().catch(() => {});           // starts the manifestation; the answer may not come back
      await device.close().catch(() => {});
    },
    close: () => device.close().catch(() => {}),
  };
}

// ---- files: what goes where

// Intel HEX: data records with their extended addresses
function fromHex(text) {
  const pieces = [];
  let base = 0, cur = null;
  for (const raw of text.split(/\r?\n/)) {
    const line = raw.trim();
    if (!line) continue;
    if (line[0] !== ':') throw new Error('not an Intel HEX file');
    const b = Uint8Array.from(line.slice(1).match(/../g).map((x) => parseInt(x, 16)));
    if (b.reduce((s, x) => s + x, 0) & 255) throw new Error(`HEX checksum: ${line}`);
    const n = b[0], addr = (b[1] << 8) | b[2], type = b[3], data = b.subarray(4, 4 + n);
    if (type === 0) {
      const at = base + addr;
      if (cur && cur.at + cur.bytes.length === at) cur.bytes.push(...data);
      else { cur = { at, bytes: [...data] }; pieces.push(cur); }
    } else if (type === 1) break;
    else if (type === 2) base = ((data[0] << 8) | data[1]) << 4;
    else if (type === 4) base = (((data[0] << 8) | data[1]) << 16) >>> 0;
  }
  return pieces.map((p) => [p.at, Uint8Array.from(p.bytes)]);
}

// ST's DfuSe file: a prefix, targets (one per alternate setting) of elements (address, size, bytes), a suffix
function fromDfuse(b) {
  const v = new DataView(b.buffer, b.byteOffset, b.byteLength), pieces = [];
  if (new TextDecoder().decode(b.subarray(0, 5)) !== 'DfuSe') throw new Error('not a DfuSe file');
  let o = 11;
  for (let t = 0; t < b[10]; t++) {
    if (new TextDecoder().decode(b.subarray(o, o + 6)) !== 'Target') throw new Error('DfuSe file: a target is damaged');
    const alt = b[o + 6], elements = v.getUint32(o + 270, true);
    o += 274;
    for (let e = 0; e < elements; e++) {
      const at = v.getUint32(o, true), size = v.getUint32(o + 4, true);
      if (alt === 0) pieces.push([at, b.slice(o + 8, o + 8 + size)]);
      o += 8 + size;
    }
  }
  return pieces;
}

// name, bytes -> [[address, bytes], ...]; a .bin goes to the start of flash unless an address is given
export function pieces(name, bytes, start = 0x08000000) {
  if (/\.hex$/i.test(name)) return fromHex(new TextDecoder().decode(bytes));
  if (/\.dfu$/i.test(name)) return fromDfuse(bytes);
  return [[start, bytes]];
}
