// SPDX-License-Identifier: Apache-2.0
// The serial download protocol of the boot ROM in an NXP i.MX 6 or i.MX 7 (what the chip waits in when its boot switch
// says USB, or when it finds nothing to start), over WebHID. The ROM reads and writes memory, runs a table of register
// writes (DCD) and jumps to a program; nothing it does touches what the board has stored. It runs as well on any object
// with WebHID's HIDDevice interface.
//
//   const rom = await open(device);
//   await rom.write(0x00910000, bytes);  await rom.read(0x00910000, 64);
//   await rom.jump(address);              // address of an image vector table (IVT)
//
// Reports: 1 a command, 2 data to the chip (up to 1024 bytes), 3 whether the chip is open or closed, 4 data and status.

const CHIPS = { 0x0054: 'i.MX 6Dual/6Quad', 0x0061: 'i.MX 6Solo/6DualLite', 0x0063: 'i.MX 6SoloLite', 0x0071: 'i.MX 6SoloX',
  0x007d: 'i.MX 6UltraLite', 0x0080: 'i.MX 6ULL', 0x0128: 'i.MX 6SLL', 0x0076: 'i.MX 7Solo/7Dual' };
export const FILTERS = Object.keys(CHIPS).map((p) => ({ vendorId: 0x15a2, productId: +p }));

const READ = 0x0101, WRITE = 0x0404, STATUS = 0x0505, DCD = 0x0a0a, JUMP = 0x0b0b;
const OPEN = 0x56787856, WRITTEN = 0x88888888, DCD_DONE = 0x128a8a12;
const hex = (x) => '0x' + (x >>> 0).toString(16).padStart(8, '0');

export async function open(device) {
  if (!device.opened) await device.open();
  const queue = [], waiting = [];
  let gone = false;
  const got = (r) => { const w = waiting.shift(); if (w) w(r); else queue.push(r); };
  const onreport = (e) => got({ id: e.reportId, data: new DataView(e.data.buffer.slice(e.data.byteOffset, e.data.byteOffset + e.data.byteLength)) });
  device.addEventListener('inputreport', onreport);

  function report(ms = 2000) {
    if (queue.length) return Promise.resolve(queue.shift());
    if (gone) return Promise.reject(new Error('the chip left USB'));
    return new Promise((ok, no) => {
      const w = (r) => { clearTimeout(timer); r ? ok(r) : no(new Error('the chip left USB')); };
      const timer = setTimeout(() => {
        waiting.splice(waiting.indexOf(w), 1);
        no(Object.assign(new Error('the boot ROM does not answer: switch the board off and on'), { silent: true }));
      }, ms);
      waiting.push(w);
    });
  }
  async function command(op, address = 0, count = 0, format = 0) {
    const v = new DataView(new ArrayBuffer(16));
    v.setUint16(0, op); v.setUint32(2, address); v.setUint8(6, format); v.setUint32(7, count);
    try { await device.sendReport(1, v.buffer); } catch (e) { throw new Error(`the chip does not take a command (${e.message})`); }
  }
  const word = (r, id) => {
    if (r.id !== id) throw new Error(`the boot ROM answered out of turn (report ${r.id})`);
    return r.data.getUint32(0);
  };
  const security = async (ms) => word(await report(ms), 3);
  async function send(bytes, progress) {
    for (let i = 0; i < bytes.length; i += 1024) {
      await device.sendReport(2, bytes.slice(i, i + 1024));
      if (progress && !(i & 0x3fff)) progress(i / bytes.length);
    }
  }

  const rom = {
    device, chip: CHIPS[device.productId] || 'i.MX', name: device.productName || '',
    dcdAt: 0x00910000,                         // on-chip RAM the ROM itself does not use
    async status() {
      await command(STATUS);
      const open = await security() === OPEN;
      return { open, status: word(await report(), 4) };
    },
    async read(address, count) {
      const out = new Uint8Array(count);
      for (let at = 0; at < count;) {          // in small pieces: the system keeps only some tens of unread reports
        const n = Math.min(1024, count - at);
        await command(READ, address + at, n, 0x20);
        await security();
        for (let got = 0; got < n;) {
          const r = await report();
          if (r.id !== 4) throw new Error(`the boot ROM answered out of turn (report ${r.id})`);
          const b = new Uint8Array(r.data.buffer).subarray(0, n - got);
          out.set(b, at + got);
          got += b.length;
        }
        at += n;
      }
      return out;
    },
    async write(address, bytes, progress) {
      await command(WRITE, address, bytes.length);
      await send(bytes, progress);
      await security();
      const s = word(await report(), 4);
      if (s !== WRITTEN) throw new Error(`the chip did not take what was written at ${hex(address)} (${hex(s)})`);
    },
    // A table of register writes, as U-Boot's .imx file carries it: this is what makes the board's memory work
    async dcd(bytes) {
      await command(DCD, rom.dcdAt, bytes.length);
      await send(bytes);
      await security();
      const s = word(await report(5000), 4);
      if (s !== DCD_DONE) throw new Error(`the memory settings (DCD) were refused (${hex(s)})`);
    },
    // Jumps to an IVT. A plugin (a small program that returns to the ROM) reports when it is back: run() waits for that.
    async jump(address) {
      await command(JUMP, address);
      await security();
      let s;
      try { s = word(await report(500), 4); } catch { return; }      // silence: the program runs
      throw new Error(`the chip refused to start the program (${hex(s)})`);
    },
    async run(address, ms = 15000) {
      await command(JUMP, address);
      await security();
      return word(await report(ms), 4);
    },
    lost() { gone = true; for (const w of waiting.splice(0)) w(null); },
    async close() { device.removeEventListener('inputreport', onreport); await device.close().catch(() => {}); },
  };
  return rom;
}
