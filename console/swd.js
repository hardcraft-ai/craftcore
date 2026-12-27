// SPDX-License-Identifier: Apache-2.0
// A Cortex-M target through an SWD probe (jlink.js, cmsisdap.js or stlink.js): the debug port and the memory access port
// (ADIv5), the core (halt, run, reset, registers), which chip it is, and writing its flash. Works the same in the
// browser (WebUSB) and in Node (the usb package's WebUSB).
//
//   const t = await attach(probe)      → { dpidr, core, chip, ... }; attach(probe, { underReset: true }) for a sleeping one
//   await t.read32(a), t.write32(a, v), t.read(a, words), t.write(a, words)
//   await t.halt(), t.run(), t.resetHalt(), t.reset(), t.regs()
//   await t.runFromRam(base, bytes)         a program linked for RAM: loaded and started, the flash untouched
//   await t.program(base, bytes, progress)   erases and writes, for the chips flash.js knows
//
// The probe sends lists of DP and AP transactions. Overrun detection is on, so after a WAIT or FAULT the target
// ignores the rest of a list: the errors are cleared and the list goes on from where it stopped. AP reads are
// posted (each returns the one before), so a block read ends with a read of RDBUFF. A probe that moves blocks of memory
// itself (an ST-LINK: probe.memory) is asked for them instead.

const DP = { ABORT: 0x0, CTRL: 0x4, SELECT: 0x8, RDBUFF: 0xc, DPIDR: 0x0 };
const AP = { CSW: 0x00, TAR: 0x04, DRW: 0x0c, IDR: 0xfc };
const CLEAR = 0x1e;                         // ABORT: every sticky error and the overrun
const DHCSR = 0xe000edf0, DCRSR = 0xe000edf4, DCRDR = 0xe000edf8, DEMCR = 0xe000edfc, AIRCR = 0xe000ed0c, CPUID = 0xe000ed00;
const KEY = 0xa05f0000;
const CORES = { 0xc20: 'Cortex-M0', 0xc60: 'Cortex-M0+', 0xc23: 'Cortex-M3', 0xc24: 'Cortex-M4', 0xc27: 'Cortex-M7',
  0xd20: 'Cortex-M23', 0xd21: 'Cortex-M33', 0xd22: 'Cortex-M55' };
import { FAMILIES as STM32_FAMILIES, CHIPS as STM32_CHIPS } from './stm32.js';

export const REGS = ['r0', 'r1', 'r2', 'r3', 'r4', 'r5', 'r6', 'r7', 'r8', 'r9', 'r10', 'r11', 'r12', 'sp', 'lr', 'pc', 'xpsr', 'msp', 'psp'];

export class BusError extends Error {}
// TARGETSEL values of multi-drop targets: the RP2040's first core
const MULTIDROP = [0x01002927];
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const hex = (v, n = 8) => '0x' + (v >>> 0).toString(16).padStart(n, '0');

// underReset: the reset pin is held low while the debug port is found, and the core is stopped at its first instruction
// when it is let go. For a program that sleeps with the debug port off, or that takes the port's pins: it never runs.
export async function attach(probe, { ap = 0, underReset = false } = {}) {
  if (!underReset) return attached(probe, ap, false);
  await probe.reset(true);
  await sleep(20);
  try { return await attached(probe, ap, true); } finally { await probe.reset(false).catch(() => {}); }
}

async function attached(probe, ap, underReset) {
  let select = -1, csw = 0, cswBase = 0;

  // One go at a list. After a WAIT or FAULT the errors are cleared and what got through is told, for the caller
  // to go on from there; SELECT and CSW are sent again, as the list may have stopped before them.
  // Idle clocks after each transaction give the access port time to finish on the target's bus; a WAIT doubles them
  let stuck = 0, idle = 8;
  let away = null;                              // a target let go by its reset: how to find it again, when next asked for
  async function run(list) {
    if (away) { const back = away; away = null; await back(); }
    const r = await probe.transfer(list.map((t) => (t.idle ? t : { ...t, idle })));
    if (r.ack === 1) { stuck = 0; return r; }
    if (r.ack === 2) idle = Math.min(idle * 2, 512);
    if (r.ack !== 2 && r.ack !== 4) throw new Error(`SWD: no answer from the target (ack ${r.ack})`);
    // STICKYERR: the bus refused an access (no memory there, or it is locked): no use trying again
    const st = await probe.transfer([{ ap: false, read: true, addr: DP.CTRL }]);
    await probe.transfer([{ ap: false, read: false, addr: DP.ABORT, value: CLEAR }]);
    select = -1; csw = -1;
    if (st.ack === 1 && st.values[0] & 0x20) throw new BusError('the bus refused an access');
    if (++stuck > 500) {                        // an access that never ends (no such register, its clock off): given up
      await probe.transfer([{ ap: false, read: false, addr: DP.ABORT, value: CLEAR | 1 }]);
      stuck = 0;
      throw new BusError('the target keeps answering WAIT');
    }
    return r;
  }
  // Runs a list in full, going on after a WAIT from the transaction that met it
  async function all(list) {
    const values = [];
    for (let at = 0; at < list.length;) {
      const r = await run(list.slice(at));
      values.push(...r.values);
      at += r.done;
    }
    return values;
  }
  const sel = (bank) => {
    const v = ((ap & 0xff) << 24) | (bank & 0xf0);
    if (v === select) return [];
    select = v;
    return [{ ap: false, read: false, addr: DP.SELECT, value: v }];
  };
  const apw = (addr, value) => [...sel(addr), { ap: true, read: false, addr: addr & 0xc, value }];
  const setCsw = (size, inc = true) => {
    // The size, the address counting up by one transfer, and on Armv8-M a secure access (HNONSEC 0): with TrustZone
    // the flash and RAM a program starts in are secure, and debugging may reach them
    const v = ((cswBase & ~0x40000037) | size | (inc ? 0x10 : 0)) >>> 0;
    if (v === csw) return [];
    csw = v;
    return apw(AP.CSW, v);
  };

  // Line reset into SWD, and the debug port's identity; a target that starts dormant wakes with the selection alert
  let dpidr;
  async function find() {
    for (const how of ['connect', 'wake']) {
      await probe[how]();
      const r = await probe.transfer([{ ap: false, read: true, addr: DP.DPIDR }]);
      if (r.ack === 1) return r.values[0];
    }
    // A chip with JTAG only (TI's CC13x2 and CC26x2)
    if (probe.jtag) { const id = await probe.jtag(); if (id !== undefined) return id; }
    // Multi-drop SWD (several debug ports on one line, as on the RP2040): nothing answers until one is selected
    if (probe.targetsel) {
      for (const id of MULTIDROP) {
        await probe.wake();
        await probe.targetsel(id);
        const r = await probe.transfer([{ ap: false, read: true, addr: DP.DPIDR }]);
        if (r.ack === 1) return r.values[0];
      }
    }
  }
  dpidr = await find();
  // A probe that can swap its SWCLK and SWDIO pins tries them the other way round, for wires put on either way
  if (dpidr === undefined && probe.swap) {
    await probe.swap(true);
    dpidr = await find();
    if (dpidr === undefined) await probe.swap(false);
  }
  if (dpidr === undefined) throw new Error('no SWD target answers: is it powered, and are SWDIO and SWCLK on it?');
  async function powerUp() {
    await probe.transfer([{ ap: false, read: false, addr: DP.ABORT, value: CLEAR }]);
    select = -1; csw = -1;
    await all([...sel(0), { ap: false, read: false, addr: DP.CTRL, value: 0x50000001 }]);  // power up debug and system, overrun detection
    for (let i = 0; ; i++) {
      const [s] = await all([{ ap: false, read: true, addr: DP.CTRL }]);
      if (((s & 0xa0000000) >>> 0) === 0xa0000000) break;
      if (i > 50) throw new Error('the debug port does not power up');
      await sleep(2);
    }
  }
  await powerUp();
  const idr = async () => (await all([...sel(AP.IDR), { ap: true, read: true, addr: AP.IDR & 0xc }, { ap: false, read: true, addr: DP.RDBUFF }]))[1];
  let apIdr = await idr();
  if (ap === 0 && (apIdr & 0x1e00f) === 0x10002) {             // an APB port, for the debug parts alone: the core is behind the next (STM32H5)
    ap = 1;
    apIdr = await idr();
  }
  if (!apIdr) throw new Error(`no access port ${ap}`);
  cswBase = (await all([...sel(0), { ap: true, read: true, addr: AP.CSW }, { ap: false, read: true, addr: DP.RDBUFF }]))[1];
  csw = cswBase;

  // Memory: blocks stay within the 1 kB the address counter covers
  const refused = (e) => { throw e.bus ? new BusError(e.message) : e; };
  async function read(addr, words) {
    if (probe.memory) return probe.memory.read(ap, addr, words).catch(refused);
    const out = [];
    while (out.length < words) {
      const a = addr + out.length * 4;
      const n = Math.min(words - out.length, (0x400 - (a & 0x3ff)) >> 2, 256);
      const pre = [...setCsw(2), ...apw(AP.TAR, a)];
      const list = [...pre, ...Array.from({ length: n }, () => ({ ap: true, read: true, addr: AP.DRW })),
        { ap: false, read: true, addr: DP.RDBUFF }];
      const r = await run(list);
      if (r.ack === 1) { out.push(...r.values.slice(1)); continue; }
      const reads = Math.max(0, r.done - pre.length);         // the AP reads that went through
      out.push(...r.values.slice(1, reads));                   // all but the last one's answer came back
    }
    return out;
  }
  // size 2: words, 1: half-words; inc false: every one to the same address (a register that takes a stream);
  // idle: clocks after each write, for a target that takes the next one only when the last is done
  async function write(addr, words, size = 2, inc = true, idle = 0) {
    if (probe.memory) {
      if (inc) return probe.memory.write(ap, addr, words, size).catch(refused);
      for (const w of words) await probe.memory.write(ap, addr, [w], size).catch(refused);
      return;
    }
    const step = !inc ? 0 : size === 2 ? 4 : 2;
    for (let i = 0; i < words.length;) {
      const a = addr + i * step;
      const n = Math.min(words.length - i, inc ? (0x400 - (a & 0x3ff)) / step : 256, 256);
      const pre = [...setCsw(size, inc), ...apw(AP.TAR, a)];
      const list = [...pre, ...words.slice(i, i + n).map((v, k) => ({ ap: true, read: false, addr: AP.DRW, idle,
        value: size === 2 ? v : ((v & 0xffff) << (((a + k * step) & 2) * 8)) >>> 0 }))];
      const r = await run(list);
      i += r.ack === 1 ? n : Math.max(0, r.done - pre.length);
    }
    const [s] = await all([{ ap: false, read: true, addr: DP.CTRL }]);
    if (s & 0x20) {                                             // STICKYERR: a write the bus refused
      await probe.transfer([{ ap: false, read: false, addr: DP.ABORT, value: CLEAR }]);
      throw new Error(`a write at ${hex(addr)} was refused by the bus`);
    }
  }
  // Writes to several places in one go, each [address, words, idle clocks after its last]: a peripheral's registers in
  // their order, over and over, without a round trip of the probe between them
  async function writes(list) {
    if (probe.memory) {
      for (const [addr, words] of list) await probe.memory.write(ap, addr, words).catch(refused);
      return;
    }
    for (let i = 0; i < list.length; i += 96) {
      await all([...setCsw(2), ...list.slice(i, i + 96).flatMap(([addr, words, idle = 0]) => [...apw(AP.TAR, addr),
        ...words.map((v, k) => ({ ap: true, read: false, addr: AP.DRW, value: v >>> 0, idle: k === words.length - 1 ? idle : 0 }))])]);
    }
    const [s] = await all([{ ap: false, read: true, addr: DP.CTRL }]);
    if (s & 0x20) {
      await probe.transfer([{ ap: false, read: false, addr: DP.ABORT, value: CLEAR }]);
      throw new Error('a write was refused by the bus');
    }
  }
  const read32 = async (a) => (await read(a, 1))[0];
  const write32 = (a, v) => write(a, [v]);

  async function waitHalted(ms = 500) {
    for (const t0 = Date.now(); Date.now() - t0 < ms;) if ((await read32(DHCSR)) & 0x20000) return true;
    return false;
  }

  const t = {
    probe, dpidr, apIdr, read, write, writes, read32, write32, hex,
    async halt() { await write32(DHCSR, KEY | 3); if (!await waitHalted()) throw new Error('the core does not halt'); },
    async run() { await write32(DHCSR, KEY | 1); },
    async step() { await write32(DHCSR, KEY | 5 | 8); },
    async halted() { return !!((await read32(DHCSR)) & 0x20000); },
    // Reset, the core stopped at its first instruction
    async resetHalt() {
      await write32(DHCSR, KEY | 3);
      await write32(DEMCR, (await read32(DEMCR)) | 1);
      await write32(AIRCR, 0x05fa0004).catch(() => {});
      await sleep(20);
      await waitHalted(1000);
      await write32(DEMCR, (await read32(DEMCR)) & ~1);
    },
    async reset() {
      await write32(DEMCR, (await read32(DEMCR)) & ~1);
      await write32(DHCSR, KEY | 1);
      await write32(AIRCR, 0x05fa0004).catch(() => {});
      await sleep(20);
      await write32(DHCSR, KEY).catch(() => {});                // debug off: the program runs as without a probe
    },
    // A program linked to run from RAM (its vector table first, at base): loaded and started, the flash untouched.
    // From a fresh reset, so that the peripherals are as a program expects them; the debugger lets go at the end. The
    // next restart, the program's own or the watchdog's, starts the program in the flash again.
    async runFromRam(base, bytes) {
      const all = new Uint8Array((bytes.length + 3) & ~3);
      all.set(bytes);
      const w = Array.from(new Uint32Array(all.buffer));
      await t.resetHalt();
      for (let i = 0; i < w.length; i += 1024) await t.write(base + i * 4, w.slice(i, i + 1024));
      const back = await t.read(base, w.length), bad = w.findIndex((x, i) => x !== back[i]);
      if (bad >= 0) throw new Error(`the RAM does not hold what was written at ${hex(base + bad * 4)}`);
      await write32(0xe000ed08, base);                          // VTOR
      await t.setReg(17, w[0]);                                 // MSP
      await t.setReg(16, 0x01000000);
      await t.setReg(15, w[1] & ~1);
      await write32(DHCSR, KEY);
    },
    async reg(i) {
      await write32(DCRSR, i);
      for (let k = 0; k < 50 && !((await read32(DHCSR)) & 0x10000); k++);
      return read32(DCRDR);
    },
    async setReg(i, v) {
      await write32(DCRDR, v);
      await write32(DCRSR, 0x10000 | i);
      for (let k = 0; k < 50 && !((await read32(DHCSR)) & 0x10000); k++);
    },
    // Calls a function in the halted chip (one in its ROM), interrupts held off: up to four arguments, a stack that
    // ends at sp, a word of RAM at trap where it returns to → r0. What the registers held is lost.
    async call(fn, args, { sp, trap, ms = 2000 }) {
      await write32(trap, 0xbe00be00);                          // BKPT
      for (let i = 0; i < args.length; i++) await t.setReg(i, args[i] >>> 0);
      await t.setReg(13, sp);
      await t.setReg(14, trap | 1);
      await t.setReg(15, fn & ~1);
      await t.setReg(16, 0x01000000);
      await write32(DHCSR, KEY | 0xb);
      await write32(DHCSR, KEY | 0x9);
      const back = await waitHalted(ms);
      await write32(DHCSR, KEY | 3);
      const pc = await t.reg(15);
      if (!back || pc !== trap) throw new Error(`the call to ${hex(fn)} did not return (pc ${hex(pc)})`);
      return t.reg(0);
    },
    async regs() {
      const out = {};
      for (let i = 0; i < REGS.length; i++) out[REGS[i]] = await t.reg(i);
      return out;
    },
  };

  if (underReset) {
    await write32(DHCSR, KEY | 3);
    await write32(DEMCR, (await read32(DEMCR)) | 1);
    await probe.reset(false);
    await sleep(20);
    if (!await waitHalted(1000)) throw new Error('the core does not stop at its reset: is the probe\'s reset wire on the chip\'s reset pin?');
    await write32(DEMCR, (await read32(DEMCR)) & ~1);
  }

  const cpuid = await read32(CPUID);
  t.core = CORES[(cpuid >> 4) & 0xfff] ?? `core ${hex(cpuid)}`;
  t.chip = await identify(t);
  if (t.chip.family === 'cc26x2') {
    // With JTAG powered the boot ROM waits for the debugger after a reset from the core, and no program starts. The
    // reset pin takes JTAG down too, and the program starts as without a probe. JTAG is left off until something is
    // next asked of the chip, so that the program's own restarts (and its watchdog's) work too.
    const again = async () => {
      if (await find() === undefined) throw new Error('the chip does not answer after its reset');
      await powerUp();
    };
    t.reset = async () => {
      await probe.reset(true); await sleep(50); await probe.reset(false);
      await sleep(200);
      select = -1; csw = -1; away = again;
    };
    // The ROM's wait is the place to stop: from there to the program's first instruction, by its vector table
    t.resetHalt = async () => {
      await write32(AIRCR, 0x05fa0004).catch(() => {});                    // the chip leaves the JTAG chain here
      await sleep(50);
      await again();
      await t.halt();
      const base = await read32(t.chip.flash + t.chip.flashSize - 20);     // CCFG IMAGE_VALID
      if (base >= t.chip.flashSize) throw new Error('no valid program in the flash');
      const [sp, pc] = await read(base, 2);
      await write32(0xe000ed08, base);
      await t.setReg(17, sp);                                              // MSP
      await t.setReg(16, 0x01000000);
      await t.setReg(15, pc & ~1);
    };
  }
  if (t.chip.family === 'max32657') {
    // Its watchdog counts on while the core is stopped, and would restart the chip under the debugger: it is off while
    // the core is held, and back on when the core runs on
    const WDT = 0x50003000, halt = t.halt, run = t.run;
    let dog = false;
    t.halt = async () => {
      await halt();
      if (!((await read32(WDT)) & 0x100)) return;
      await writes([[WDT + 4, [0xde]], [WDT + 4, [0xad]]]);
      await write32(WDT, ((await read32(WDT)) & ~0x100) >>> 0);
      dog = true;
    };
    t.run = async () => {
      if (dog) {
        await writes([[WDT + 4, [0xa5]], [WDT + 4, [0x5a]], [WDT + 4, [0xfe]], [WDT + 4, [0xed]]]);
        await write32(WDT, ((await read32(WDT)) | 0x100) >>> 0);
        dog = false;
      }
      await run();
    };
  }
  if (t.chip.family === 'stm32wl3') {
    // The same for the STM32WL3, whose DBGMCU is on APB0 and needs its clock; the watchdog also keeps running through a reset
    const halt = t.halt;
    t.halt = async () => {
      await write32(0x48400054, ((await read32(0x48400054)) | 0x8000) >>> 0);    // RCC APB0ENR: DBGMCU's clock
      await write32(0x40008004, ((await read32(0x40008004)) | 0x4000) >>> 0);    // DBGMCU DBG_APB0_FZ: the IWDG
      await halt();
    };
  }
  if (t.chip.family === 'stm32h5' || t.chip.family === 'stm32g0' || t.chip.family === 'stm32l4' || t.chip.family === 'stm32wba') {
    // Its watchdog, once started, counts on while the core is stopped, unless it is told to wait for the debugger
    const halt = t.halt, g0 = t.chip.family === 'stm32g0', freeze = g0 ? 0x40015808 : t.chip.family === 'stm32l4' ? 0xe0042008 : t.chip.family === 'stm32wba' ? 0xe0044008 : 0x44024008;
    t.halt = async () => {
      if (g0) await write32(0x4002103c, ((await read32(0x4002103c)) | 0x08000000) >>> 0);      // RCC: that register's clock
      await write32(freeze, ((await read32(freeze)) | 0x1000) >>> 0);       // DBGMCU, the IWDG
      await halt();
    };
  }
  return t;
}

// Which chip, from the identity registers each family keeps at its own address
async function identify(t) {
  const safe = (a) => t.read32(a).catch(() => null);
  if (t.dpidr === 0x0bc12477) {                                 // RP2040: SYSINFO CHIP_ID; the flash is outside the chip
    const id = await safe(0x40000000);
    if (id !== null && ((id >>> 12) & 0xffff) === 2) return { family: 'rp2040', name: `RP2040-B${id >>> 28}`, flash: 0x10000000 };
  }
  // Analog Devices MAX32657: the part number in the ROM table, with Maxim's maker code
  const [pid4, pid0, pid1, pid2] = [await safe(0xe00fffd0), await safe(0xe00fffe0), await safe(0xe00fffe4), await safe(0xe00fffe8)];
  if (pid4 !== null && (pid4 & 15) === 1 && pid0 === 0x1e && pid1 === 0xb0 && (pid2 & 0xf) === 0xc) {
    // The flash by its secure address, where the chip starts a program
    return { family: 'max32657', name: 'MAX32657', flash: 0x11000000, flashSize: 0x100000, page: 8192 };
  }
  const part = await safe(0x10000100);                         // nRF52: FICR INFO.PART
  if (part && (part >>> 16) === 0x5) {
    const pages = await safe(0x10000014), size = await safe(0x10000010);
    return { family: 'nrf52', name: `nRF${part.toString(16).toUpperCase()}`, flash: 0, flashSize: pages * size, page: size };
  }
  if (/M33/.test(t.core ?? '') && (await safe(0x00ff020c)) === 0x5340) {      // nRF5340, its application core: FICR INFO.PART
    const pages = await safe(0x00ff0224), size = await safe(0x00ff0220);
    return { family: 'nrf53', name: 'nRF5340', flash: 0, flashSize: pages * size, page: size };
  }
  // STM32WL3: no DBGMCU IDCODE; SYSCFG JTAG_ID has the part (0x2027) with ST's maker code, FLASH SIZE the last word of
  // the flash. The flash at 0x10040000 in 2 kB pages; the 64-bit unique number at 0x10001EF0
  const wl3 = await safe(0x40000004);
  if (wl3 !== null && (wl3 & 0x0ffffffe) === 0x02027040) {
    const size = await safe(0x40001014);
    return { family: 'stm32wl3', name: (size >>> 17) & 1 ? 'STM32WL33' : 'STM32WL30/31', flash: 0x10040000,
      flashSize: (((size ?? 0) & 0xffff) + 1) * 4, page: 2048 };
  }
  const did = await safe(0x41002018);                          // Microchip SAM D5x/E5x and PIC32CM MC: the DSU's DID (before the
                                                               // STM32s: a read at their 0xE0042000 hangs its bus)
  const sam = did !== null && { 0x6006: 'SAM D51', 0x6181: 'SAM E51', 0x6183: 'SAM E53', 0x6184: 'SAM E54', 0x1107: 'PIC32CM MC' }[did >>> 16];
  if (sam) {                                                   // the flash's size and its pages from NVMCTRL PARAM
    const param = await safe(0x41004008), page = 8 << ((param >>> 16) & 7), m0 = did >>> 28 === 1;
    return { family: m0 ? 'pic32cm' : 'same5x', name: sam, flash: 0, flashSize: (param & 0xffff) * page, page: page * (m0 ? 4 : 16) };
  }
  for (const [reg, sizeAt] of [[0x40015800, 0x1ffff7cc], [0xe0042000, 0x1fff7a22], [0xe0042000, 0x1fff75e0]]) {
    const id = await safe(reg);                                // STM32: DBGMCU IDCODE, the flash size in kB
    const dev = id & 0xfff;
    const f0 = { 0x440: 'STM32F05x/F030x8', 0x444: 'STM32F03x', 0x445: 'STM32F04x', 0x448: 'STM32F07x', 0x442: 'STM32F09x' };
    const f1 = { 0x412: ['STM32F10x low-density', 1024], 0x410: ['STM32F10x medium-density', 1024],
      0x414: ['STM32F10x high-density', 2048], 0x418: ['STM32F105/F107', 2048], 0x420: ['STM32F100 value line', 1024] };
    if (reg === 0xe0042000 && sizeAt === 0x1fff7a22 && f1[dev]) {    // STM32F1: the flash size is at 0x1FFFF7E0
      const kb = ((await safe(0x1ffff7e0)) ?? 0) & 0xffff;
      return { family: 'stm32f0', name: f1[dev][0], flash: 0x08000000, flashSize: kb * 1024, page: f1[dev][1], uid: 0x1ffff7e8 };
    }
    if (reg === 0x40015800 && f0[dev]) {
      const kb = ((await safe(sizeAt)) ?? 0) & 0xffff;
      return { family: 'stm32f0', name: f0[dev], flash: 0x08000000, flashSize: kb * 1024, page: dev === 0x448 || dev === 0x442 ? 2048 : 1024, uid: 0x1ffff7ac };
    }
  }
  // Other STM32s, by the chip table (stm32.js): named, with their flash and unique id, but no flash driver here yet
  for (const reg of new Set(Object.values(STM32_FAMILIES).map((f) => f.idcode).filter(Boolean))) {
    const id = await safe(reg), c = id !== null && STM32_CHIPS[id & 0xfff];
    if (!c || STM32_FAMILIES[c[0]].idcode !== reg) continue;
    const fam = STM32_FAMILIES[c[0]], kb = ((await safe(fam.flashSize)) ?? 0) & 0xffff;
    if (c[0] === 'H5') return { family: 'stm32h5', name: c[1], flash: 0x08000000, flashSize: kb * 1024, page: 8192, uid: fam.uid };
    if (c[0] === 'WBA') return { family: 'stm32wba', name: c[1], flash: 0x08000000, flashSize: kb * 1024, page: 8192, uid: fam.uid };
    if ([0x460, 0x466, 0x456].includes(id & 0xfff)) return { family: 'stm32g0', name: c[1], flash: 0x08000000, flashSize: kb * 1024, page: 2048, uid: fam.uid };
    if ([0x435, 0x464, 0x462].includes(id & 0xfff)) return { family: 'stm32l4', name: c[1], flash: 0x08000000, flashSize: kb * 1024, page: 2048, uid: fam.uid };
    return { family: 'stm32', series: c[0], name: c[1], flash: fam.flashStart ?? 0x08000000, flashSize: kb * 1024, uid: fam.uid };
  }
  const ti = await safe(0x50001318);                           // CC13x2, CC26x2: FCFG1 ICEPICK_DEVICE_ID, USER_ID
  if (ti !== null && (ti & 0x0fffffff) === 0x0bb4102f) {
    const user = (await safe(0x50001294)) ?? 0, pa = user & 0x02000000 ? 'P' : 'R', protocol = (user >>> 12) & 15;
    const name = protocol === 15 ? `CC${user & 0x00800000 ? '1352' : '2652'}${pa}` : protocol === 9 ? 'CC2642R' : protocol === 8 ? 'CC1312R' : 'CC13x2/CC26x2';
    return { family: 'cc26x2', name, flash: 0, flashSize: 0x58000, page: 8192 };
  }
  const s3 = await t.read(0x0fe08120, 3).catch(() => null);    // Silicon Labs Series 3: DEVINFO PART0..2, the part's name as text
  const s3name = s3 && String.fromCharCode(...new Uint8Array(new Uint32Array(s3).buffer)).replace(/\0.*$/, '');
  if (s3name && /^[A-Z]G3\d\d[A-Z0-9]{4,8}$/.test(s3name)) {
    const kb = ((await safe(0x0fe08108)) ?? 0) & 0xffff;       // STACKMSIZE: the flash beside the chip, in its package
    return { family: 'efr32s3', name: `Si${s3name}`, flash: 0x01000000, flashSize: kb * 1024, page: 4096 };
  }
  const efr = await safe(0x0fe08004);                         // EFR32 Series 2: DEVINFO PART and MSIZE
  if (efr !== null && ((efr >>> 16) & 0x3f) >= 20 && ((efr >>> 16) & 0x3f) < 40) {
    const num = efr & 0xffff, msize = await safe(0x0fe0800c);
    const kind = { 0: 'FG', 1: 'MG', 2: 'BG', 3: 'ZG', 5: 'PG' }[(efr >>> 24) & 0x3f] ?? 'xG', series = (efr >>> 16) & 0x3f;
    // xG21 and xG22 keep their flash at 0; the later ones (xG23, xG24 …) at 0x08000000
    return { family: 'efr32s2', name: `EFR32${kind}${series}${String.fromCharCode(65 + Math.floor(num / 1000))}${num % 1000}`,
      flash: series <= 22 ? 0 : 0x08000000, flashSize: (msize & 0xffff) * 1024, page: 8192 };
  }
  return { family: null, name: 'unknown chip' };
}

// The serial number a craftcore program gives in its ++id, read from the chip itself: the same bytes as the
// firmware's craft_platform_uid(), as hex. Lets a page tell which serial port belongs to the chip on the probe.
// null for a chip whose number is not in its own memory (an RP2040's is in the flash chip).
export async function deviceSerial(t) {
  const c = t.chip, be = (w) => (w >>> 0).toString(16).toUpperCase().padStart(8, '0');
  const le = (w) => [0, 8, 16, 24].map((s) => ((w >>> s) & 0xff).toString(16).toUpperCase().padStart(2, '0')).join('');
  if (c.family === 'efr32s2') return be(await t.read32(0x0fe0804c)) + be(await t.read32(0x0fe08048));   // DEVINFO EUI64H, EUI64L
  if (c.family === 'efr32s3') return be(await t.read32(0x0fe0811c)) + be(await t.read32(0x0fe08118));
  if (c.family === 'nrf52') return be(await t.read32(0x10000064)) + be(await t.read32(0x10000060));      // FICR DEVICEID[1], [0]
  if (c.family === 'nrf53') return be(await t.read32(0x00ff0208)) + be(await t.read32(0x00ff0204));
  if (c.family === 'cc26x2') return be(await t.read32(0x500012f4)) + be(await t.read32(0x500012f0));   // FCFG1 MAC_15_4_1, _0
  if (c.family === 'max32657') {                               // the information block: 48 bits in each pair of words, the last eight a checksum
    for (const k of [0x1234, 0x55bcbe69, 0x7688c189, 0x82306612]) await t.write32(0x50029040, k);
    const w = await t.read(0x12000000, 4);
    await t.write32(0x50029040, 0xdeadbeef);
    return [0, 2].map((i) => {
      const v = (BigInt(w[i]) >> 15n) | (BigInt(w[i + 1] & 0x7fffffff) << 17n);
      return [0n, 8n, 16n, 24n, 32n, 40n].map((s) => Number((v >> s) & 255n).toString(16).toUpperCase().padStart(2, '0')).join('');
    }).join('').slice(0, 22);
  }
  if (c.family === 'same5x') return be(await t.read32(0x008061fc)) + (await t.read(0x00806010, 3)).map(be).join('');
  if (c.family === 'pic32cm') return be(await t.read32(0x0080a00c)) + (await t.read(0x0080a040, 3)).map(be).join('');
  if (c.family === 'stm32wl3') return (await t.read(0x10001ef0, 2)).map(le).join('');                  // UID64 as stored
  if (c.uid) return (await t.read(c.uid, 3)).map(le).join('');                                         // STM32: UID, 96 bits as stored
  return null;
}

// How the chip is now, read without stopping it: the core stopped by a debugger, its SysTick counting (a program
// that runs), and whether the flash holds a program (a stack pointer and a reset vector, not erased flash).
export async function look(t) {
  const safe = (a) => t.read32(a).catch(() => null);
  const dhcsr = await safe(0xe000edf0), a = await safe(0xe000e018), b = await safe(0xe000e018);
  const words = await t.read(t.chip.flash ?? 0, 2).catch(() => null);
  const empty = words && ((words[0] === 0xffffffff && words[1] === 0xffffffff) || (words[0] === 0 && words[1] === 0));
  return { halted: dhcsr === null ? null : !!(dhcsr & 0x20000), ticking: a !== null && b !== null && a !== b, program: words ? !empty : null };
}
// The same in words, for a page to show
export function lookText(s) {
  if (s.halted) return 'the core is stopped';
  if (s.program === false) return 'the flash is empty';
  return s.ticking ? 'its program runs' : 'its program runs, or sleeps';
}
