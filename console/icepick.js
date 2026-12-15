// SPDX-License-Identifier: Apache-2.0
// JTAG through a probe that clocks raw sequences (cmsisdap.js), and TI's ICEPick: the TAP that stands first on the
// JTAG port of a SimpleLink chip (CC13x2, CC26x2) and puts the core's debug port on the chain when asked.
//
//   const j = jtag(sequence)            sequence([{ n, tms, tdi, capture }]) → the captured bits of each capture
//   const idcode = await icepick(j)     0 when no ICEPick answers; after it the chain is the DAP (next to TDO, a
//                                       4-bit instruction register) and the ICEPick (6 bits)
//
// The chip starts with its port in two-wire cJTAG (IEEE 1149.7). Scans that move no bits raise the port's control
// level, and the two scans after them, by their lengths, are a command: the one here asks for all four wires.

export function jtag(sequence) {
  let paused = false;                                       // where the last scan ended: Pause, or Run-Test/Idle
  const tms = (bits) => [...bits].map((b) => ({ n: 1, tms: +b, tdi: 0 }));
  // One scan of n bits (up to 32), ending in Run-Test/Idle or in Pause. A scan that starts from Pause goes by Update
  // and not by Run-Test/Idle.
  async function scan(ir, n, value = 0, pause = false) {
    const list = tms((paused ? '11' : '') + '1' + (ir ? '1' : '') + '0');
    if (n) {
      list.push(...tms('0'));
      if (n > 1) list.push({ n: n - 1, tms: 0, tdi: value >>> 0, capture: true });
      list.push({ n: 1, tms: 1, tdi: (value >>> (n - 1)) & 1, capture: true });
    } else list.push(...tms('1'));
    list.push(...tms(pause ? '0' : '10'));
    paused = pause;
    const got = await sequence(list);
    if (!n) return 0;
    return n > 1 ? (got[0] | (got[1] << (n - 1))) >>> 0 : got[0];
  }
  return {
    ir: (n, value, pause) => scan(true, n, value, pause),
    dr: (n, value, pause) => scan(false, n, value, pause),
    async reset() { await sequence([{ n: 8, tms: 1, tdi: 0 }, { n: 1, tms: 0, tdi: 0 }]); paused = false; },
    async idle(n) { await sequence([{ n, tms: 0, tdi: 0 }]); },
  };
}

const IR = { ROUTER: 0x02, IDCODE: 0x04, CONNECT: 0x07, BYPASS: 0x3f };

export async function icepick(j) {
  await j.reset();
  await j.ir(6, IR.BYPASS);
  await j.dr(0); await j.dr(0);                              // two scans without bits
  await j.dr(1);                                             // one bit: the control level stays at two
  await j.dr(2); await j.dr(9);                              // the command: four-wire scan format
  await j.ir(6, IR.BYPASS);
  await j.ir(6, IR.IDCODE);
  const id = await j.dr(32);
  if ((id & 0xfff) !== 0x02f) return 0;                      // not Texas Instruments

  // The router's registers: a write bit, a block, a register and 24 bits. From here to the end no Run-Test/Idle.
  const route = async (block, reg, value) => {
    await j.ir(6, IR.ROUTER, true);
    await j.dr(32, (0x80000000 | (block << 28) | (reg << 24) | value) >>> 0, true);
  };
  await j.ir(6, IR.CONNECT, true);
  await j.dr(8, 0x89, true);                                 // the connect key, with its write bit
  await route(0, 1, 0x001000);                               // system control: the TAPs stay on through a TAP reset
  await route(2, 0, 0x110048);                               // debug TAP 0, the core's: power and clock
  await route(2, 0, 0x112048);                               // debug mode
  await route(2, 0, 0x112148);                               // on the chain, from the next Run-Test/Idle
  await j.ir(6, IR.BYPASS);
  await j.idle(10);
  return id;
}
