// SPDX-License-Identifier: Apache-2.0
// Writing a chip's flash through the debug port (swd.js): each family's flash controller, driven from its
// registers with the core halted, so no code of ours runs on the target.
//
//   await program(t, [[address, bytes], ...], { progress })   page by page: pages that already hold the bytes are
//                                     left alone, the rest erased, written and read back (a Series 3 chip: its
//                                     whole code region, when any page in it differs)
//   await erasePages(t, from, to)
//
// The writes go one after another through the memory access port; a flash that is busy holds the bus, which the
// probe sees as WAIT and waits out (swd.js).

const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

async function until(t, addr, mask, want, what, ms = 2000) {
  for (const t0 = Date.now(); Date.now() - t0 < ms;) if (((await t.read32(addr)) & mask) === want) return;
  throw new Error(`${what}: the flash stays busy`);
}

const words = (bytes) => {
  const padded = new Uint8Array((bytes.length + 3) & ~3).fill(0xff);
  padded.set(bytes);
  return Array.from(new Uint32Array(padded.buffer));
};

// nRF52: NVMC. CONFIG chooses read, write or erase; each word written holds the bus until it is in.
const NVMC = 0x4001e000;
const nrf52 = {
  async erase(t, page) {
    await t.write32(NVMC + 0x504, 2);
    await t.write32(NVMC + 0x508, page);
    await until(t, NVMC + 0x400, 1, 1, 'erase');
    await t.write32(NVMC + 0x504, 0);
  },
  async write(t, addr, data) {
    await t.write32(NVMC + 0x504, 1);
    await t.write(addr, words(data));
    await until(t, NVMC + 0x400, 1, 1, 'write');
    await t.write32(NVMC + 0x504, 0);
  },
};

// nRF5340, the application core's flash: the same controller by its secure address, but a page is erased by a word of ones
// written to its start
const NVMC53 = 0x50039000;
const nrf53 = {
  async erase(t, page) {
    await t.write32(NVMC53 + 0x504, 2);
    await t.write32(page, 0xffffffff);
    await until(t, NVMC53 + 0x400, 1, 1, 'erase');
    await t.write32(NVMC53 + 0x504, 0);
  },
  async write(t, addr, data) {
    await t.write32(NVMC53 + 0x504, 1);
    await t.write(addr, words(data));
    await until(t, NVMC53 + 0x400, 1, 1, 'write');
    await t.write32(NVMC53 + 0x504, 0);
  },
};

// STM32F0: FLASH. Unlocked with its two keys; pages erased one by one, the program written in half-words.
const FLASH = 0x40022000;
const stm32f0 = {
  async unlock(t) {
    if (!((await t.read32(FLASH + 0x10)) & 0x80)) return;
    await t.write32(FLASH + 0x04, 0x45670123);
    await t.write32(FLASH + 0x04, 0xcdef89ab);
    if ((await t.read32(FLASH + 0x10)) & 0x80) throw new Error('the flash stays locked');
  },
  async erase(t, page) {
    await this.unlock(t);
    await t.write32(FLASH + 0x0c, 0x34);                     // clear EOP and the errors
    await t.write32(FLASH + 0x10, 2);
    await t.write32(FLASH + 0x14, page);
    await t.write32(FLASH + 0x10, 0x42);
    await until(t, FLASH + 0x0c, 1, 0, 'erase');
    await t.write32(FLASH + 0x10, 0);
  },
  async write(t, addr, data) {
    await this.unlock(t);
    const padded = new Uint8Array((data.length + 1) & ~1).fill(0xff);
    padded.set(data);
    const half = Array.from(new Uint16Array(padded.buffer));
    await t.write32(FLASH + 0x0c, 0x34);
    await t.write32(FLASH + 0x10, 1);
    // A half-word takes the flash some 40-70 µs: idle clocks after each one (at 4 MHz) save a WAIT and its round trip
    await t.write(addr, half, 1, true, 240);
    await until(t, FLASH + 0x0c, 1, 0, 'write');
    await t.write32(FLASH + 0x10, 0);
    const sr = await t.read32(FLASH + 0x0c);
    if (sr & 0x14) throw new Error(`flash ${sr & 4 ? 'programming error' : 'write protected'} at 0x${addr.toString(16)}`);
  },
};

// EFR32 Series 2: MSC (the 0x5… alias). Its bus clock is off after a reset on xG22 and later (CMU CLKEN1: bit 17 on
// xG22, xG27 and xG29, bit 16 on xG23, xG24, xG26 and xG28, where the other of the two is the cache's or a watchdog's clock and does no harm;
// set through the register's SET alias; xG21 has no such register and its MSC is always clocked). Unlocked with its key, writing enabled; the address set once and each word
// put into WDATA, which counts the address on. A word that comes while the last is still being written is lost
// (the bus does not wait for it), so each one is followed by clocks enough for a word's write.
const MSC = 0x50030000, CMU = 0x50008000;
const efr32s2 = {
  async start(t) {
    await t.write32(CMU + 0x1000 + 0x068, 3 << 16).catch(() => {});   // CLKEN1_SET: MSC
    await t.write32(MSC + 0x3c, 0x1b71);                     // LOCK: unlock
    await t.write32(MSC + 0x0c, 1);                          // WRITECTRL: WREN
  },
  async erase(t, page) {
    await this.start(t);
    await t.write32(MSC + 0x14, page);                       // ADDRB
    await t.write32(MSC + 0x10, 2);                          // WRITECMD: ERASEPAGE
    await until(t, MSC + 0x1c, 1, 0, 'erase');
    await t.write32(MSC + 0x0c, 0);
  },
  async write(t, addr, data) {
    await this.start(t);
    await t.write32(MSC + 0x14, addr);
    const w = words(data);
    for (let i = 0; i < w.length; i += 64) {
      await until(t, MSC + 0x1c, 8, 8, 'write');             // WDATAREADY
      await t.write(MSC + 0x18, w.slice(i, i + 64), 2, false, 200);
    }
    await until(t, MSC + 0x1c, 1, 0, 'write');
    await t.write32(MSC + 0x10, 4);                          // WRITECMD: WRITEEND
    await t.write32(MSC + 0x0c, 0);
    const st = await t.read32(MSC + 0x1c);
    if (st & 6) throw new Error(`flash ${st & 2 ? 'locked' : 'address not valid'} at 0x${addr.toString(16)}`);
  },
};

// CC13x2 and CC26x2: the flash is written by functions in the chip's ROM, called with the core halted. The cache is
// off meanwhile, so that what is read back comes from the flash. The last 88 bytes of the flash are the chip's
// configuration (CCFG): a wrong one closes the debug port at the next reset, so a sector that holds it is written
// only with one that keeps the core's debug port open.
const VIMS = 0x40034000, TI_RAM = { trap: 0x20000000, sp: 0x20001000, data: 0x20001000 };
const cc26x2 = {
  chunk: 4096,
  check(t, pages) {
    const last = t.chip.flash + t.chip.flashSize - t.chip.page, p = pages.get(last);
    if (p && p[0x1fe4 + 2] !== 0xc5) throw new Error('the program has no chip configuration (CCFG) that keeps the debug port open: not written');
  },
  async rom(t, index, args) {
    await t.write32(VIMS + 4, ((await t.read32(VIMS + 4)) | 3) >>> 0);       // CTL: MODE off
    await until(t, VIMS, 0xb, 3, 'cache off');
    const table = await t.read32(0x10000180 + 10 * 4);
    return t.call(await t.read32(table + index * 4), args, TI_RAM);
  },
  async erase(t, page) {
    const r = await this.rom(t, 5, [page]);
    if (r) throw new Error(`the flash was not erased at 0x${page.toString(16)} (${r})`);
  },
  async write(t, addr, data) {
    const w = words(data);
    await t.write(TI_RAM.data, w);
    const r = await this.rom(t, 6, [TI_RAM.data, addr, w.length * 4]);
    if (r) throw new Error(`flash write error ${r} at 0x${addr.toString(16)}`);
  },
};

// Silicon Labs Series 3 (SiXG301): the flash is a chip of its own in the package, its code regions encrypted and
// authenticated by the Secure Engine, which alone writes them, asked through its mailbox. A region is erased whole,
// which takes a new encryption counter: one of some 65 000 one-time bits of the chip. So nothing is erased when the
// flash already holds the program, and regions are left open rather than closed (that takes another). Flash never
// written since its region was erased does not read as 0xFF but as a bus fault: its contents prove nothing.
const S3 = { clken1set: 0x50805068, box: 0x52800000, desc: 0x20000000, data: 0x20000100 };
const SE_ANSWER = { 1: 'command not known', 2: 'not allowed', 4: 'bus error', 7: 'parameter not valid' };
const efr32s3 = {
  // One command: parameters, bytes in (words at S3.data) or the number of bytes out
  async se(t, what, command, params, { send = 0, get = 0 } = {}, ms = 2000) {
    const M = S3.box, n = send || get;
    if (n) await t.write(S3.desc, [S3.data, 1, (n | 0x20000000) >>> 0]);                    // one descriptor, the last
    await t.write32(M + 0x50, 4 * (5 + params.length));                                     // TX_HEADER: the length
    for (const w of [0, command, send ? S3.desc : 0, get ? S3.desc : 0, ...params]) await t.write32(M, w >>> 0);
    await until(t, M + 0x44, 1 << 20, 1 << 20, what, ms);                                   // RX_STATUS: an answer
    const answer = ((await t.read32(M + 0x54)) >>> 16) & 15;
    await t.read32(M);
    if (answer) throw new Error(`${what}: the Secure Engine answers ${answer} (${SE_ANSWER[answer] ?? 'error'})`);
    return get ? t.read(S3.data, get / 4) : null;
  },
  // The code regions as the chip has them: [{ index, from, to }]
  async regions(t) {
    const w = new Uint16Array(new Uint32Array(await this.se(t, 'flash regions', 0xff530000, [], { get: 16 })).buffer);
    const out = [];
    let at = t.chip.flash;
    for (let i = 0; i < w.length; i++) {
      const size = (w[i] & 0xfff) * 32768;
      if (!size) break;
      out.push({ index: i, from: at, to: at += size });
    }
    return out;
  },
  async program(t, pages, progress) {
    const size = t.chip.page, order = [...pages.keys()].sort((a, b) => a - b);
    const same = async (p0) => {
      const have = await t.read(p0, size / 4).catch(() => null), want = words(pages.get(p0));
      return have !== null && want.every((w, i) => w === have[i]);
    };
    const differ = [];
    for (const p0 of order) if (!await same(p0)) differ.push(p0);
    if (!differ.length) return { written: 0, erased: false };
    // From a fresh reset: nothing of the old program's uses the mailbox or the memory meanwhile
    await t.resetHalt();
    await t.write32(S3.clken1set, 1 << 10);
    const all = await this.regions(t), of = (p0) => all.find((r) => p0 >= r.from && p0 < r.to);
    const lost = order.find((p0) => !of(p0));
    if (lost !== undefined) throw new Error(`0x${lost.toString(16)}: not in a code region of the flash`);
    const touched = new Set(differ.map(of)), todo = order.filter((p0) => touched.has(of(p0)));
    try {
      for (const r of touched) await this.se(t, 'erase', 0xff520000, [r.index], {}, 60000);
      let done = 0;
      for (const p0 of todo) {
        await t.write(S3.data, words(pages.get(p0)));
        const r = of(p0);
        await this.se(t, 'write', 0xff560000, [r.index, p0 - r.from, size], { send: size });
        progress(++done / todo.length * 0.8);
      }
      await t.resetHalt();                                   // the caches empty: what is read comes from the flash
      for (const p0 of todo) {
        if (!await same(p0)) throw new Error(`not what was written at 0x${p0.toString(16)}`);
        progress(0.6 + ++done / todo.length * 0.2);
      }
    } catch (e) { e.flashErased = true; throw e; }
    return { written: todo.length, erased: true };
  },
};

// Analog Devices MAX32657: FLC. Pages of 8 kB erased one by one, the program written 16 bytes at a time: the address,
// four words, and the write asked for. Its clock is 1 MHz, divided from the core's, which the last program may have
// changed. What is read afterwards may come from the cache or the flash's line buffer: both are emptied.
// The flash keeps error correction bits beside each 16 bytes, and an erased 16 does not match its own: it reads as ones
// but for one bit, 0xFD in the last byte. Writing ones there would make it read as ones, and use it up: nothing can be
// added to it before the next erase. So only the program's own bytes are written, its 0xFF too, and the rest stays blank.
const FLC = 0x50029000, GCR = 0x50000000;
const BLANK16 = [0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xfd];
const max32657 = {
  blank: BLANK16,                                            // what 16 erased bytes read as
  async start(t) {
    const clk = await t.read32(GCR + 0x08), hz = { 0: 50e6, 2: 32e6, 5: 7372800 }[(clk >>> 9) & 7];
    if (!hz) throw new Error('the chip runs from a clock too slow to write its flash');
    await until(t, FLC + 0x08, 7, 0, 'start');
    await t.write32(FLC + 0x04, Math.max(1, Math.floor(hz / 2 ** ((clk >>> 6) & 7) / 1e6)));
    await t.write32(FLC + 0x24, 0);                          // INTR: the flags cleared
    const ctrl = ((await t.read32(FLC + 0x08)) & 0x02000000) | 0x20000000;   // CTRL: unlocked, the low voltage bit as it was
    await t.write32(FLC + 0x08, ctrl);                       // before a write is asked for, not with it
    return ctrl;
  },
  async end(t, what, addr) {
    await until(t, FLC + 0x08, 7, 0, what);
    const flags = await t.read32(FLC + 0x24), ctrl = await t.read32(FLC + 0x08);
    await t.write32(FLC + 0x24, 0);
    await t.write32(FLC + 0x08, ((ctrl & 0x02000000) | 0x30000000) >>> 0);   // locked
    if (flags & 2) throw new Error(`flash write protected at 0x${addr.toString(16)}`);
    await t.write32(GCR, ((await t.read32(GCR)) | 0x40) >>> 0);              // SYSCTRL: ICC_FLUSH
    await until(t, GCR, 0x40, 0, 'cache');
    for (const page of [0, 1]) await t.read32(t.chip.flash + page * t.chip.page);
  },
  async erase(t, page) {
    const ctrl = await this.start(t);
    await t.write32(FLC, page - t.chip.flash);
    await t.write32(FLC + 0x08, ctrl | 0x5500);              // the page erase code
    await t.write32(FLC + 0x08, ctrl | 0x5504);
    await this.end(t, 'erase', page);
  },
  async write(t, addr, data) {
    const ctrl = await this.start(t), w = words(data), list = [];
    for (let i = 0; i < w.length; i += 4) {
      const four = w.slice(i, i + 4);
      if ((four[0] & four[1] & four[2]) === -1 && four[3] === 0xfdffffff) continue;       // blank
      // The write takes some microseconds: idle clocks for it, and the next one's registers are written after that
      list.push([FLC + 0x30, four], [FLC, [addr - t.chip.flash + i * 4]], [FLC + 0x08, [ctrl | 1], 500]);
    }
    if (list.length) await t.writes(list);
    await this.end(t, 'write', addr);
  },
};

// Microchip: NVMCTRL. Blocks (SAM D5x/E5x: 8 kB) or rows (PIC32CM MC: 256 bytes) erased one by one; a page is filled
// through its own addresses, and written when the command is given (the automatic write is turned off).
const NVMCTRL = 0x41004000;
const same5x = {
  chunk: 512,
  async ready(t, what, addr) {
    await until(t, NVMCTRL + 0x10, 0x10000, 0x10000, what);                  // STATUS.READY, above INTFLAG
    const bad = (await t.read32(NVMCTRL + 0x10)) & 0x4e;
    await t.write(NVMCTRL + 0x10, [0xffff], 1);
    if (bad) throw new Error(`flash ${bad & 8 ? 'write protected' : 'error'} at 0x${addr.toString(16)}`);
  },
  async start(t) {
    await until(t, NVMCTRL + 0x10, 0x10000, 0x10000, 'start');
    await t.write(NVMCTRL + 0x10, [0xffff], 1);
    const a = (await t.read32(NVMCTRL)) & 0xffff;
    if (a & 0x30) await t.write(NVMCTRL, [a & ~0x30], 1);                    // CTRLA.WMODE: by command
  },
  async erase(t, page) {
    await this.start(t);
    await t.write32(NVMCTRL + 0x14, page);
    await t.write(NVMCTRL + 4, [0xa501], 1);
    await this.ready(t, 'erase', page);
  },
  async write(t, addr, data) {
    await this.start(t);
    await t.write(NVMCTRL + 4, [0xa515], 1);                                 // the page buffer cleared
    await until(t, NVMCTRL + 0x10, 0x10000, 0x10000, 'write');
    await t.write(addr, words(data));
    await t.write32(NVMCTRL + 0x14, addr);
    await t.write(NVMCTRL + 4, [0xa503], 1);
    await this.ready(t, 'write', addr);
  },
};
const pic32cm = {
  chunk: 64,
  // The registers (and a page's words before them) in one go: the probe on these boards takes milliseconds a command
  async command(t, cmd, addr, what, data = []) {
    await t.writes([...data, [NVMCTRL + 0x1c, [addr >>> 1]], [NVMCTRL, [0xa500 | cmd]]]);
    await until(t, NVMCTRL + 0x14, 1, 1, what);
    const bad = (await t.read32(NVMCTRL + 0x18)) & 0x1c;
    if (!bad) return;
    await t.write32(NVMCTRL + 0x18, bad);
    throw new Error(`flash ${bad & 8 ? 'write protected' : 'error'} at 0x${addr.toString(16)}`);
  },
  async erase(t, page) {
    if (!((await t.read32(NVMCTRL + 4)) & 0x80)) {                           // the first time: CTRLB.MANW, old errors and the page buffer cleared
      await until(t, NVMCTRL + 0x14, 1, 1, 'start');
      await t.write32(NVMCTRL + 4, ((await t.read32(NVMCTRL + 4)) | 0x80) >>> 0);
      await t.write32(NVMCTRL + 0x18, 0x1c);
      await this.command(t, 0x44, page, 'start');
    }
    await this.command(t, 0x02, page, 'erase');
  },
  write(t, addr, data) { return this.command(t, 0x04, addr, 'write', [[addr, words(data)]]); },
};

// STM32H5: FLASH, its non-secure registers. Two banks of 8 kB sectors; what is written goes in by 16 bytes, once each
// between erases.
const stm32h5 = {
  async start(t) {
    await until(t, FLASH + 0x20, 0xb, 0, 'start');
    if ((await t.read32(FLASH + 0x50)) >>> 31) throw new Error('the banks of the flash are swapped (option SWAP_BANK): not written from here');
    if ((await t.read32(FLASH + 0x28)) & 1) {
      await t.write32(FLASH + 0x04, 0x45670123);
      await t.write32(FLASH + 0x04, 0xcdef89ab);
      if ((await t.read32(FLASH + 0x28)) & 1) throw new Error('the flash stays locked');
    }
    await t.write32(FLASH + 0x30, 0xff0000);                 // old errors cleared
  },
  async end(t, what, addr) {
    await until(t, FLASH + 0x20, 0xb, 0, what);
    const bad = (await t.read32(FLASH + 0x20)) & 0xfe0000;
    await t.write32(FLASH + 0x30, 0xff0000);
    await t.write32(FLASH + 0x28, 0);
    if (bad) throw new Error(`flash ${bad & 0x20000 ? 'write protected' : `error 0x${bad.toString(16)}`} at 0x${addr.toString(16)}`);
  },
  async erase(t, page) {
    const n = (page - t.chip.flash) / t.chip.page, bank = t.chip.flashSize / t.chip.page / 2;
    const cr = (4 | (n % bank) << 6 | (n >= bank ? 1 << 31 : 0)) >>> 0;
    await this.start(t);
    await t.write32(FLASH + 0x28, cr);
    await t.write32(FLASH + 0x28, (cr | 0x20) >>> 0);
    await this.end(t, 'erase', page);
  },
  async write(t, addr, data) {
    const w = words(data);
    while (w.length & 3) w.push(0xffffffff);
    await this.start(t);
    await t.write32(FLASH + 0x28, 2);
    await t.write(addr, w);
    await this.end(t, 'write', addr);
  },
};

// STM32G0: FLASH. Pages of 2 kB, written by 8 bytes, once each between erases. One bank: not for an STM32G0B1.
const stm32g0 = {
  async start(t) {
    await until(t, FLASH + 0x10, 0x50000, 0, 'start');
    if ((await t.read32(FLASH + 0x14)) >>> 31) {
      await t.write32(FLASH + 0x08, 0x45670123);
      await t.write32(FLASH + 0x08, 0xcdef89ab);
      if ((await t.read32(FLASH + 0x14)) >>> 31) throw new Error('the flash stays locked');
    }
    await t.write32(FLASH + 0x10, 0xc3fb);                   // old errors cleared
  },
  async end(t, what, addr) {
    await until(t, FLASH + 0x10, 0x50000, 0, what);
    const bad = (await t.read32(FLASH + 0x10)) & 0x3fa;
    await t.write32(FLASH + 0x10, 0xc3fb);
    await t.write32(FLASH + 0x14, 0);
    if (bad) throw new Error(`flash ${bad & 0x10 ? 'write protected' : `error 0x${bad.toString(16)}`} at 0x${addr.toString(16)}`);
  },
  async erase(t, page) {
    const cr = 2 | ((page - t.chip.flash) / t.chip.page) << 3;
    await this.start(t);
    await t.write32(FLASH + 0x14, cr);
    await t.write32(FLASH + 0x14, cr | 0x10000);
    await this.end(t, 'erase', page);
  },
  async write(t, addr, data) {
    const w = words(data);
    if (w.length & 1) w.push(0xffffffff);
    await this.start(t);
    await t.write32(FLASH + 0x14, 1);
    await t.write(addr, w, 2, true, 130);                    // 8 bytes take some 85 µs: idle clocks for them (at 4 MHz)
    await this.end(t, 'write', addr);
  },
  // A chip whose flash was empty when it got its power starts its ROM at a reset, until this says otherwise
  async done(t) {
    const acr = await t.read32(FLASH);
    if (acr & 0x10000) await t.write32(FLASH, (acr & ~0x10000) >>> 0);
  },
};

// STM32L41x to L46x: the STM32G0's controller, one bank. The core's caches would keep giving what was in the flash before:
// off and emptied first (the program turns them on again), and the flag for an empty flash is elsewhere.
const stm32l4 = {
  ...stm32g0,
  async start(t) {
    const acr = await t.read32(FLASH);
    if (acr & 0x600) {
      await t.write32(FLASH, (acr & ~0x600) >>> 0);
      await t.write32(FLASH, ((acr & ~0x600) | 0x1800) >>> 0);
      await t.write32(FLASH, (acr & ~0x1e00) >>> 0);
    }
    await stm32g0.start(t);
  },
  async done(t) {
    if ((await t.read32(FLASH + 0x10)) & 0x20000) await t.write32(FLASH + 0x10, 0x20000);    // PEMPTY: a 1 turns it over
  },
};

// STM32WBA: FLASH, its non-secure registers. One bank of 8 kB pages; what is written goes in by 16 bytes, once each
// between erases.
const stm32wba = {
  async start(t) {
    await until(t, FLASH + 0x20, 0x30000, 0, 'start');
    if ((await t.read32(FLASH + 0x28)) >>> 31) {
      await t.write32(FLASH + 0x08, 0x45670123);
      await t.write32(FLASH + 0x08, 0xcdef89ab);
      if ((await t.read32(FLASH + 0x28)) >>> 31) throw new Error('the flash stays locked');
    }
    await t.write32(FLASH + 0x20, 0x20fb);                   // old errors cleared
  },
  async end(t, what, addr) {
    await until(t, FLASH + 0x20, 0x30000, 0, what);
    const bad = (await t.read32(FLASH + 0x20)) & 0x20fa;
    await t.write32(FLASH + 0x20, 0x20fb);
    await t.write32(FLASH + 0x28, 0);
    if (bad) throw new Error(`flash ${bad & 0x10 ? 'write protected' : `error 0x${bad.toString(16)}`} at 0x${addr.toString(16)}`);
  },
  async erase(t, page) {
    const cr = 2 | ((page - t.chip.flash) / t.chip.page) << 3;
    await this.start(t);
    await t.write32(FLASH + 0x28, cr);
    await t.write32(FLASH + 0x28, cr | 0x10000);
    await this.end(t, 'erase', page);
  },
  async write(t, addr, data) {
    const w = words(data);
    while (w.length & 3) w.push(0xffffffff);
    await this.start(t);
    await t.write32(FLASH + 0x28, 1);
    await t.write(addr, w);
    await this.end(t, 'write', addr);
  },
};

// STM32WL3: its flash controller takes commands. ADDRESS is a word's number from the start of the flash; a page is
// erased whole (2 kB), and a write is a burst of four words from DATA0..3. IRQRAW bit 0 says a command ended, bits 2
// and 3 that it failed; all are cleared by writing them.
const WL3 = 0x40001000;
const stm32wl3 = {
  async command(t, cmd, addr, what) {
    await t.write32(WL3 + 0x10, 0x1f);
    await t.write32(WL3 + 0x18, (addr - t.chip.flash) >>> 2);
    await t.write32(WL3, cmd);
    await until(t, WL3 + 0x10, 1, 1, what);
    const raw = await t.read32(WL3 + 0x10);
    await t.write32(WL3 + 0x10, 0x1f);
    if (raw & 0xc) throw new Error(`flash ${what} failed (0x${raw.toString(16)}) at 0x${addr.toString(16)}`);
  },
  async erase(t, page) { await this.command(t, 0x11, page, 'erase'); },
  async write(t, addr, data) {
    const w = words(data);
    while (w.length & 3) w.push(0xffffffff);
    for (let i = 0; i < w.length; i += 4) {
      if (w[i] === 0xffffffff && w[i + 1] === 0xffffffff && w[i + 2] === 0xffffffff && w[i + 3] === 0xffffffff) continue;
      await t.write(WL3 + 0x40, w.slice(i, i + 4));
      await this.command(t, 0xcc, addr + i * 4, 'write');
    }
  },
};

export const DRIVERS = { nrf52, nrf53, stm32f0, stm32g0, stm32l4, stm32h5, stm32wba, stm32wl3, efr32s2, efr32s3, cc26x2, max32657, same5x, pic32cm };

export async function erasePages(t, from, to) {
  const d = DRIVERS[t.chip.family], page = t.chip.page;
  if (!d) throw new Error(`no flash writing for ${t.chip.name} yet`);
  if (!d.erase) throw new Error(`${t.chip.name}: its flash is erased a region at a time, as a program is written`);
  await t.halt();                                           // a program running from the flash would hold the bus
  for (let a = from & ~(page - 1); a < to; a += page) await d.erase(t, a);
}

// pieces: [[address, bytes], ...] (a .hex may have several). The flash is written page by page: a page's bytes
// outside the pieces become 0xFF (or stay blank, where the chip tells that apart), and a page that already holds what it should is left alone.
export async function program(t, pieces, { progress = () => {} } = {}) {
  const d = DRIVERS[t.chip.family], page = t.chip.page;
  if (!d) throw new Error(`no flash writing for ${t.chip.name} yet`);
  const pages = new Map();
  for (const [at, bytes] of pieces) {
    if (at < t.chip.flash || at + bytes.length > t.chip.flash + t.chip.flashSize) throw new Error(`0x${at.toString(16)}: not in the flash`);
    for (let i = 0; i < bytes.length;) {
      const a = at + i, p0 = a - (a % page), n = Math.min(bytes.length - i, p0 + page - a);
      if (!pages.has(p0)) pages.set(p0, new Uint8Array(page).map((_, k) => (d.blank ? d.blank[k % d.blank.length] : 0xff)));
      if (d.blank) {
        // The units the piece touches are the program's: ones where it leaves them open
        const m = d.blank.length, buf = pages.get(p0);
        for (let u = Math.floor((a - p0) / m) * m; u < a - p0 + n; u += m) if (d.blank.every((v, k) => buf[u + k] === v)) buf.fill(0xff, u, u + m);
      }
      pages.get(p0).set(bytes.subarray(i, i + n), a - p0);
      i += n;
    }
  }
  d.check?.(t, pages);
  const chunk = d.chunk ?? 1024;
  await t.halt();
  const t0 = Date.now(), order = [...pages.keys()].sort((a, b) => a - b);
  let written = 0, done = 0, erased = false;
  try {
    if (d.program) written = (await d.program(t, pages, progress)).written;
    else for (const p0 of order) {
      const want = words(pages.get(p0)), have = await t.read(p0, page / 4);
      if (!want.every((w, i) => w === have[i])) {
        erased = true;
        await d.erase(t, p0);
        // Only up to the last byte that is not 0xFF: an erased flash holds 0xFF already
        let end = want.length;
        while (!d.blank && end > 0 && want[end - 1] === 0xffffffff) end--;
        for (let c = 0; c < end * 4; c += chunk) await d.write(t, p0 + c, pages.get(p0).subarray(c, Math.min(c + chunk, end * 4)));
        const back = await t.read(p0, page / 4);
        const bad = want.findIndex((w, i) => w !== back[i]);
        if (bad >= 0) throw new Error(`not what was written at 0x${(p0 + bad * 4).toString(16)}`);
        written++;
      }
      progress(++done / order.length);
    }
    await d.done?.(t);
  } catch (e) {
    // Nothing erased yet: the program in the chip is whole, so it runs on. Otherwise the core stays stopped.
    if (!erased && !e.flashErased) { await t.run().catch(() => {}); e.message += ' (nothing was changed, the program runs on)'; }
    else e.message += ' (the flash is part written: the core is left stopped)';
    throw e;
  }
  return { pages: order.length, written, kb: Math.round(order.length * page / 1024), seconds: (Date.now() - t0) / 1000 };
}
