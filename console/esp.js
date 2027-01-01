// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 Hardcraft
//
// Writing the flash of an ESP32, S3, C3 or C6 over its serial port (Web Serial), through the loader in the chip's own ROM.
// The protocol is the one Espressif documents: packets in SLIP frames, the image compressed, its MD5 asked back. Nothing
// of ours or Espressif's is loaded into the chip for it.
//
//   const e = await connect(port)          restarts the chip into its ROM's loader; e.chip: 'esp32', 'esp32s3', 'esp32c3' or 'esp32c6'
//   await e.write(parsed, progress)        { written, pieces, kb }: pieces that are there already are left alone
//   await e.run()                          restarts it into its program
//   await e.close()
//   parse(bytes)                           craftcore's -full.bin: { chip, at, pieces: [[address, bytes], ...] }, or null

const wait = (ms) => new Promise((ok) => setTimeout(ok, ms));
const CHIP_ID = { 0: 'esp32', 5: 'esp32c3', 9: 'esp32s3', 13: 'esp32c6' };
const named = (chip) => chip.toUpperCase().replace(/^ESP32(?=.)/, 'ESP32-');
// The two watchdogs that go on after a reset through the chip's own USB port. The first's configuration and its lock; the
// second's configuration, its lock and key, and the bit with which it feeds itself
const WATCHDOGS = {
  esp32s3: [0x60008098, 0x600080b0, 0x600080b4, 0x600080b8, 0x8f1d312a, 0x80000000],
  esp32c3: [0x60008090, 0x600080a8, 0x600080ac, 0x600080b0, 0x8f1d312a, 0x80000000],
  esp32c6: [0x600b1c00, 0x600b1c18, 0x600b1c1c, 0x600b1c20, 0x50d83aa1, 0x00040000],
};
const BLOCK = 0x400;                    // what the ROM takes at a time
const FAST = 460800;                    // the line's speed through a bridge, once the loader answers
const ESPRESSIF = 0x303a, SERIAL_JTAG = 0x1001;

// The bridges boards commonly have in front of an ESP32 (Silicon Labs, WCH, FTDI), the newer chips' own port, and Adafruit's
export const FILTERS = [0x303a, 0x10c4, 0x1a86, 0x0403, 0x239a].map((usbVendorId) => ({ usbVendorId }));

// ---------------------------------------------------------------- the image

export function parse(b) {
  if (b.length < 0x9000 || b[0] !== 0xe9 || b[1] > 16) return null;
  const chip = CHIP_ID[b[12] | b[13] << 8], at = chip === 'esp32' ? 0x1000 : 0;
  if (!chip || b[0x8000 - at] !== 0xaa || b[0x8001 - at] !== 0x50) return null;      // the partition table
  // In pieces of 64 kB at most; a blank stretch before the programs is room for settings, and is left as it is. The two
  // sectors at 0xe000 say which program starts: blank too, but written.
  const pieces = [];
  const add = (from, to) => {
    for (let a = from; a < to;) { const n = Math.min(to, (a & ~0xffff) + 0x10000); pieces.push([a, b.slice(a - at, n - at)]); a = n; }
  };
  const end = at + b.length, nvs = [0x9000, 0xe000];
  if (end > nvs[1] && b.subarray(nvs[0] - at, nvs[1] - at).every((x) => x === 0xff)) { add(at, nvs[0]); add(nvs[1], end); } else add(at, end);
  return { chip, at, pieces };
}

// MD5, which the ROM answers in and the browser's own crypto does not have
const K = Array.from({ length: 64 }, (_, i) => Math.floor(Math.abs(Math.sin(i + 1)) * 2 ** 32) >>> 0);
const R = [[7, 12, 17, 22], [5, 9, 14, 20], [4, 11, 16, 23], [6, 10, 15, 21]];
export function md5(bytes) {
  const n = bytes.length, all = new Uint8Array((n + 8 >> 6) * 64 + 64);
  all.set(bytes); all[n] = 0x80;
  const v = new DataView(all.buffer);
  v.setUint32(all.length - 8, n * 8 >>> 0, true); v.setUint32(all.length - 4, Math.floor(n / 2 ** 29), true);
  const s = [0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476];
  for (let p = 0; p < all.length; p += 64) {
    let [a, b, c, d] = s;
    for (let i = 0; i < 64; i++) {
      const q = i >> 4;
      const f = q === 0 ? (b & c) | (~b & d) : q === 1 ? (d & b) | (~d & c) : q === 2 ? b ^ c ^ d : c ^ (b | ~d);
      const g = q === 0 ? i : q === 1 ? (5 * i + 1) % 16 : q === 2 ? (3 * i + 5) % 16 : (7 * i) % 16;
      const x = (a + f + K[i] + v.getUint32(p + 4 * g, true)) >>> 0, r = R[q][i % 4];
      a = d; d = c; c = b; b = (b + (x << r | x >>> 32 - r)) >>> 0;
    }
    s[0] = (s[0] + a) >>> 0; s[1] = (s[1] + b) >>> 0; s[2] = (s[2] + c) >>> 0; s[3] = (s[3] + d) >>> 0;
  }
  const out = new DataView(new ArrayBuffer(16));
  s.forEach((x, i) => out.setUint32(4 * i, x, true));
  return [...new Uint8Array(out.buffer)].map((x) => x.toString(16).padStart(2, '0')).join('');
}

async function deflate(bytes) {
  return new Uint8Array(await new Response(new Blob([bytes]).stream().pipeThrough(new CompressionStream('deflate'))).arrayBuffer());
}

// ---------------------------------------------------------------- the line: packets in SLIP frames

const u32 = (...v) => { const b = new DataView(new ArrayBuffer(4 * v.length)); v.forEach((x, i) => b.setUint32(4 * i, x >>> 0, true)); return new Uint8Array(b.buffer); };

async function openLine(port, baudRate = 115200) {
  await port.open({ baudRate, bufferSize: 65536 });
  const writer = port.writable.getWriter(), reader = port.readable.getReader();
  let frames = [], cur = null, esc = false, wake = null, gone = null;
  const pump = (async () => {
    try {
      for (;;) {
        const { value, done } = await reader.read();
        if (done) break;
        for (const c of value) {
          if (c === 0xc0) { if (cur && cur.length) { frames.push(Uint8Array.from(cur)); cur = null; } else cur = []; esc = false; continue; }
          if (!cur) continue;                       // the ROM's and programs' own text between frames
          if (esc) { cur.push(c === 0xdc ? 0xc0 : c === 0xdd ? 0xdb : c); esc = false; } else if (c === 0xdb) esc = true; else cur.push(c);
        }
        if (wake) wake();
      }
      gone = new Error('the port was closed');
    } catch (e) { gone = e; }
    if (wake) wake();
  })();
  return {
    clear() { frames = []; cur = null; },
    async send(b) {
      const out = [0xc0];
      for (const c of b) { if (c === 0xc0) out.push(0xdb, 0xdc); else if (c === 0xdb) out.push(0xdb, 0xdd); else out.push(c); }
      out.push(0xc0);
      await writer.write(Uint8Array.from(out));
    },
    async frame(ms) {                               // the next one, or null
      const end = performance.now() + ms;
      for (;;) {
        if (frames.length) return frames.shift();
        if (gone) throw new Error('the board went away: ' + gone.message);
        const left = end - performance.now();
        if (left <= 0) return null;
        await new Promise((ok) => { const t = setTimeout(ok, left); wake = () => { clearTimeout(t); ok(); }; });
        wake = null;
      }
    },
    async close() {
      try { await reader.cancel(); } catch {}
      await pump;
      try { reader.releaseLock(); } catch {}
      try { writer.releaseLock(); } catch {}
      try { await port.close(); } catch {}
    },
  };
}

// ---------------------------------------------------------------- the ROM's loader

const CMD = { FLASH_BEGIN: 0x02, FLASH_DATA: 0x03, SYNC: 0x08, WRITE_REG: 0x09, READ_REG: 0x0a, SPI_PARAMS: 0x0b, SPI_ATTACH: 0x0d, BAUD: 0x0f, DEFL_BEGIN: 0x10, DEFL_DATA: 0x11, MD5: 0x13, SECURITY: 0x14 };

export async function connect(port) {
  const info = port.getInfo ? port.getInfo() : {};
  const own = info.usbVendorId === ESPRESSIF && info.usbProductId === SERIAL_JTAG;
  let line = await openLine(port);
  const signals = async (dtr, rts, ms) => { await port.setSignals({ dataTerminalReady: dtr, requestToSend: rts }); if (ms) await wait(ms); };

  // One command and its answer: { value, data }. `size`: the bytes of data before the two of status
  async function cmd(op, data, { ms = 3000, sum = 0, size = 0 } = {}) {
    const p = new Uint8Array(8 + data.length);
    p.set([0, op, data.length & 255, data.length >> 8]); p.set(u32(sum), 4); p.set(data, 8);
    await line.send(p);
    const end = performance.now() + ms;
    for (;;) {
      const f = await line.frame(Math.max(0, end - performance.now()));
      if (!f) throw Object.assign(new Error(`the loader does not answer (0x${op.toString(16)})`), { silent: true });
      if (f.length < 10 || f[0] !== 1 || f[1] !== op) continue;         // late answers to the first greetings
      const d = f.subarray(8);
      const st = d.length >= size + 2 ? size : 0;
      if (d[st]) throw Object.assign(new Error(`the loader refuses command 0x${op.toString(16)} (error 0x${d[st + 1].toString(16)})`), { refused: true });
      return { value: new DataView(f.buffer, f.byteOffset).getUint32(4, true), data: d };
    }
  }
  const readReg = async (a) => (await cmd(CMD.READ_REG, u32(a))).value;
  const writeReg = (a, v) => cmd(CMD.WRITE_REG, u32(a, v, 0xffffffff, 0));

  async function greet() {
    const hello = new Uint8Array(36).fill(0x55); hello.set([7, 7, 0x12, 0x20]);
    for (let i = 0; i < 6; i++) {
      line.clear();
      try { await cmd(CMD.SYNC, hello, { ms: 150 }); } catch (e) { if (e.silent || e.refused) continue; throw e; }
      while (await line.frame(60));                 // it answers each greeting several times
      return true;
    }
    return false;
  }

  async function enter() {
    for (let i = 0; i < 4; i++) {
      if (own) {                                    // DTR stands for BOOT and RTS for RESET, inside the chip
        await signals(false, false, 100); await signals(true, false, 100);
        await signals(true, true); await signals(false, true, 100); await signals(false, false, 50);
      } else {                                      // the two transistors of most boards: the same, both at once is neither
        await signals(false, true, 100); await signals(true, false, i % 2 ? 500 : 50); await signals(false, false, 50);
      }
      if (await greet()) return true;
    }
    return false;
  }

  let chip = null;
  try {
    const there = await enter();
    if (!there) throw new Error('no answer from the chip\'s loader. Hold BOOT, press RESET, let go of both, and try again; the board may then show under another name');
    // An ESP32 is known by a number in its ROM; its loader leaves the question the others answer unanswered
    if ((await readReg(0x40001000)) === 0x00f01d83) chip = 'esp32';
    else {
      const { data } = await cmd(CMD.SECURITY, new Uint8Array(0), { size: 20 });
      const id = new DataView(data.buffer, data.byteOffset).getUint32(12, true);
      chip = CHIP_ID[id];
      if (!chip) throw new Error(`this is another chip of the family (number ${id}): an ESP32, ESP32-S3, ESP32-C3 or ESP32-C6 is what this page knows`);
    }
    if (WATCHDOGS[chip] && own) {
      // Reset through its own USB port leaves the watchdogs of the last program running: stop one, let the other feed itself
      const [dog, lock, superDog, superLock, key, feeds] = WATCHDOGS[chip];
      await writeReg(lock, 0x50d83aa1); await writeReg(dog, 0); await writeReg(lock, 0);
      await writeReg(superLock, key); await writeReg(superDog, ((await readReg(superDog)) | feeds) >>> 0); await writeReg(superLock, 0);
    }
    if (!own) {                                     // through a bridge the line's speed is what takes the time
      await cmd(CMD.BAUD, u32(FAST, 0));
      await line.close(); line = await openLine(port, FAST);
      await wait(50);
      if (!(await greet())) {                       // a bridge that cannot, or opening the port restarted the board
        await line.close(); line = await openLine(port);
        if (!(await enter())) throw new Error('the board stopped answering; try again');
      }
    }
    await cmd(CMD.SPI_ATTACH, u32(0, 0));
  } catch (e) { await line.close(); throw e; }

  const same = async ([at, b]) => {
    const { data } = await cmd(CMD.MD5, u32(at, b.length, 0, 0), { ms: 10000, size: 32 });
    return new TextDecoder().decode(data.subarray(0, 32)).toLowerCase() === md5(b);
  };

  return {
    chip,
    async write({ chip: forChip, pieces }, progress = () => {}) {
      if (forChip !== chip) throw new Error(`this board has an ${named(chip)}; the program is for an ${named(forChip)}`);
      const end = Math.max(...pieces.map(([a, b]) => a + b.length)), all = pieces.reduce((t, [, b]) => t + b.length, 0);
      await cmd(CMD.SPI_PARAMS, u32(0, end > 0x400000 ? 0x1000000 : 0x400000, 0x10000, 0x1000, 0x100, 0xffff));
      let done = 0, written = 0;
      for (const piece of pieces) {
        const [at, b] = piece;
        if (!(await same(piece))) {
          // An ESP32's ROM ends a compressed piece with the whole of its 32 kB buffer, over what follows the piece (the
          // stored settings, after the bootloader): there the pieces go as they are
          const packed = chip !== 'esp32', z = packed ? await deflate(b) : b, n = Math.ceil(z.length / BLOCK);
          const begin = [Math.ceil(b.length / BLOCK) * BLOCK, n, BLOCK, at];
          if (packed) begin.push(0);                // not encrypted
          await cmd(packed ? CMD.DEFL_BEGIN : CMD.FLASH_BEGIN, u32(...begin), { ms: 20000 });
          for (let i = 0; i < n; i++) {
            let part = z.subarray(i * BLOCK, (i + 1) * BLOCK);
            if (!packed && part.length < BLOCK) { const full = new Uint8Array(BLOCK).fill(0xff); full.set(part); part = full; }
            const d = new Uint8Array(16 + part.length);
            d.set(u32(part.length, i, 0, 0)); d.set(part, 16);
            await cmd(packed ? CMD.DEFL_DATA : CMD.FLASH_DATA, d, { ms: 10000, sum: part.reduce((x, c) => x ^ c, 0xef) });
            progress((done + b.length * (i + 1) / n) / all);
          }
          if (!(await same(piece))) throw new Error(`flash at 0x${at.toString(16)} reads back otherwise than written`);
          written++;
        }
        done += b.length;
        progress(done / all);
      }
      return { written, pieces: pieces.length, kb: Math.round(all / 1024) };
    },
    async run() {
      if (chip === 'esp32s3') await writeReg(0x6000812c, (await readReg(0x6000812c) & ~1) >>> 0);     // not into the loader again
      await signals(false, true, 100);
      await signals(false, false, 50);
    },
    close: () => line.close(),
  };
}
