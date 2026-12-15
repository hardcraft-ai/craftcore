// SPDX-License-Identifier: Apache-2.0
// Writing a chip's flash through the debug port (swd.js): each family's flash controller, driven from its
// registers with the core halted, so no code of ours runs on the target.
//
//   await program(t, [[address, bytes], ...], { progress })   page by page: pages that already hold the bytes are
//                                     left alone, the rest erased, written and read back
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

// EFR32 Series 2: MSC (the 0x5… alias). Its bus clock is off after a reset on xG22 and later (CMU CLKEN1 bit 17,
// set through the register's SET alias; xG21 has no such register and its MSC is always clocked). Unlocked with its key, writing enabled; the address set once and each word
// put into WDATA, which counts the address on. A word that comes while the last is still being written is lost
// (the bus does not wait for it), so each one is followed by clocks enough for a word's write.
const MSC = 0x50030000, CMU = 0x50008000;
const efr32s2 = {
  async start(t) {
    await t.write32(CMU + 0x1000 + 0x068, 1 << 17).catch(() => {});   // CLKEN1_SET: MSC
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

export const DRIVERS = { nrf52, stm32f0, efr32s2, cc26x2 };

export async function erasePages(t, from, to) {
  const d = DRIVERS[t.chip.family], page = t.chip.page;
  if (!d) throw new Error(`no flash writing for ${t.chip.name} yet`);
  for (let a = from & ~(page - 1); a < to; a += page) await d.erase(t, a);
}

// pieces: [[address, bytes], ...] (a .hex may have several). The flash is written page by page: a page's bytes
// outside the pieces become 0xFF, and a page that already holds what it should is left alone.
export async function program(t, pieces, { progress = () => {} } = {}) {
  const d = DRIVERS[t.chip.family], page = t.chip.page;
  if (!d) throw new Error(`no flash writing for ${t.chip.name} yet`);
  const pages = new Map();
  for (const [at, bytes] of pieces) {
    if (at < t.chip.flash || at + bytes.length > t.chip.flash + t.chip.flashSize) throw new Error(`0x${at.toString(16)}: not in the flash`);
    for (let i = 0; i < bytes.length;) {
      const a = at + i, p0 = a - (a % page), n = Math.min(bytes.length - i, p0 + page - a);
      if (!pages.has(p0)) pages.set(p0, new Uint8Array(page).fill(0xff));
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
    for (const p0 of order) {
      const want = words(pages.get(p0)), have = await t.read(p0, page / 4);
      if (!want.every((w, i) => w === have[i])) {
        erased = true;
        await d.erase(t, p0);
        // Only up to the last byte that is not 0xFF: an erased flash holds 0xFF already
        let end = want.length;
        while (end > 0 && want[end - 1] === 0xffffffff) end--;
        for (let c = 0; c < end * 4; c += chunk) await d.write(t, p0 + c, pages.get(p0).subarray(c, Math.min(c + chunk, end * 4)));
        const back = await t.read(p0, page / 4);
        const bad = want.findIndex((w, i) => w !== back[i]);
        if (bad >= 0) throw new Error(`not what was written at 0x${(p0 + bad * 4).toString(16)}`);
        written++;
      }
      progress(++done / order.length);
    }
  } catch (e) {
    // Nothing erased yet: the program in the chip is whole, so it runs on. Otherwise the core stays stopped.
    if (!erased) { await t.run().catch(() => {}); e.message += ' (nothing was changed, the program runs on)'; }
    else e.message += ' (the flash is part written: the core is left stopped)';
    throw e;
  }
  return { pages: order.length, written, kb: Math.round(order.length * page / 1024), seconds: (Date.now() - t0) / 1000 };
}
