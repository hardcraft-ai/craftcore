// SPDX-License-Identifier: Apache-2.0
// ST's STLINK-V3 and ST-LINK/V2-1, as on the Nucleo and Discovery boards, over WebUSB: the few commands of their USB
// protocol that SWD needs. Gives the probe interface swd.js uses (see jlink.js), and memory in whole blocks:
//   probe.transfer(list)                 DP and AP registers one by one
//   probe.memory.read(ap, addr, words), probe.memory.write(ap, addr, words, size)
//   probe.connect(), probe.speed(khz), probe.reset(low), probe.state(), probe.close()
//
// An ST-LINK does not send what it is told bit by bit: it keeps the debug port itself, retries a WAIT, and reads and
// writes memory by blocks. Its registers come back at once, where swd.js expects a posted read (an AP read returns the
// one before, RDBUFF the last): transfer() gives them in that form.
//
// Every command is 16 bytes; what follows is the answer, or the data and then a question how it went. One page or program
// has the probe at a time. Its drive and its serial port go on meanwhile.

const VID = 0x0483;
const V3 = [0x374e, 0x374f, 0x3753, 0x3754], V21 = [0x374b, 0x3752];
export const FILTERS = [...V3, ...V21].map((productId) => ({ vendorId: VID, productId }));

const DEBUG = 0xf2;
const CMD = { READ32: 0x07, WRITE32: 0x08, EXIT: 0x21, ENTER: 0x30, STATUS: 0x3e, NRST: 0x3c, READ_REG: 0x45, WRITE_REG: 0x46,
  SPEED_V2: 0x43, WRITE16: 0x48, INIT_AP: 0x4b, CLOSE_AP: 0x4c, SET_FREQ: 0x61, GET_FREQ: 0x62 };
const SWD = 0xa3;                               // ENTER: SWD, without a reset
const DP_PORT = 0xffff;
const OK = 0x80, WAITS = [0x10, 0x14], FAULTS = [0x11, 0x12, 0x15, 0x16, 0x18];
const WHY = { 0x04: 'no chip answers', 0x09: 'no chip answers', 0x10: 'the chip keeps it waiting', 0x11: 'the bus refused an access',
  0x12: 'an access port error', 0x18: 'the bus refused an access', 0x14: 'the chip keeps it waiting', 0x15: 'a debug port fault', 0x16: 'a debug port error' };
// CSW 31..8 of the memory accesses: privileged data, past the chip's cache (which refuses the factory's data beside the flash)
const PROT = [0x00, 0x00, 0x23];
// A V2-1's speeds: kHz and the number that asks for each
const SPEEDS_V2 = [[4000, 0], [1800, 1], [1200, 2], [950, 3], [480, 7], [240, 15], [125, 31], [100, 40]];
const BLOCK = 1024;                             // bytes: within the stretch the chip's address counter covers

const le16 = (v) => [v & 0xff, (v >>> 8) & 0xff];
const le32 = (v) => [...le16(v), ...le16(v >>> 16)];

export async function open(device) {
  await device.open();
  if (device.configuration === null) await device.selectConfiguration(1);
  let itf, inEp, outEp;
  for (const i of device.configuration.interfaces) {          // the first of its own class with a bulk endpoint each way
    const a = i.alternates[0];
    if (a.interfaceClass !== 0xff) continue;
    const ein = a.endpoints.find((e) => e.direction === 'in' && e.type === 'bulk');
    const eout = a.endpoints.find((e) => e.direction === 'out' && e.type === 'bulk');
    if (ein && eout) { itf = i.interfaceNumber; inEp = ein.endpointNumber; outEp = eout.endpointNumber; break; }
  }
  if (itf === undefined) throw new Error('no ST-LINK interface on this device');
  await device.claimInterface(itf).catch((e) => {
    throw new Error(`the probe is in use by another page or program (another tab with a console or IDE, or the probe maker's own tools): close it there, or unplug the probe and plug it in again (${e.message})`);
  });

  async function send(bytes) {
    const b = new Uint8Array(16);
    b.set(bytes);
    const r = await device.transferOut(outEp, b);
    if (r.status !== 'ok') throw new Error(`the ST-LINK does not take a command (${r.status})`);
  }
  async function recv(n) {
    const r = await device.transferIn(inEp, n);
    if (r.status !== 'ok') throw new Error(`the ST-LINK does not answer (${r.status})`);
    return new DataView(r.data.buffer, r.data.byteOffset, r.data.byteLength);
  }
  const ask = async (bytes, n) => { await send(bytes); return recv(n); };
  const debug = (cmd, args, n) => ask([DEBUG, cmd, ...args], n);
  async function sure(cmd, args, what) {
    const s = (await debug(cmd, args, 2)).getUint8(0);
    if (s !== OK) throw new Error(`${what}: ${WHY[s] ?? `ST-LINK status 0x${s.toString(16)}`}`);
  }

  // Which ST-LINK: in an update or a drive mode it takes no debug commands before it has left that
  const v3 = V3.includes(device.productId);
  let version, prot = PROT;
  if (v3) {
    const v = await ask([0xfb], 12);
    version = `STLINK-V${v.getUint8(0)}J${v.getUint8(2)}M${v.getUint8(3)}`;
  } else {                                      // one number: 4 bits, 6 and 6
    const v = (await ask([0xf1], 6)).getUint16(0), j = v >> 6 & 63;
    version = `ST-LINK V${v >> 12}J${j}M${v & 63}`;
    if (j < 28) { await device.close(); throw new Error(`${version}: too old a program in the ST-LINK; ST's STSW-LINK007 updates it`); }
    if (j < 32) prot = [];                      // it does not choose the kind of access yet
  }
  const mode = (await ask([0xf5], 2)).getUint8(0);
  if (mode === 0) await send([0xf3, 0x07]);

  const aps = new Set();                        // the access ports opened in the ST-LINK
  async function openAp(ap) {
    if (aps.has(ap)) return;
    await sure(CMD.INIT_AP, [ap], `access port ${ap}`);
    aps.add(ap);
  }

  let select = 0, last = 0, fault = false;
  async function register(t) {
    const port = t.ap ? select >>> 24 : DP_PORT, addr = t.ap ? (select & 0xf0) | t.addr : t.addr;
    if (!t.ap && t.addr === 8 && !t.read) { select = t.value >>> 0; return {}; }      // SELECT is the ST-LINK's own business
    if (!t.ap && t.addr === 0xc && t.read) return { value: last };
    if (t.ap) await openAp(port);
    if (t.read) {
      const r = await debug(CMD.READ_REG, [...le16(port), ...le16(addr)], 8), s = r.getUint8(0);
      if (s !== OK) return { s };
      let value = r.getUint32(4, true);
      if (t.ap) [value, last] = [last, value];
      else if (t.addr === 4 && fault) { value = (value | 0x20) >>> 0; fault = false; }    // it has cleared the error already
      return { value };
    }
    // without the overrun detection swd.js asks for: the ST-LINK's own way of waiting does not go with it
    const value = !t.ap && t.addr === 4 ? (t.value & ~1) >>> 0 : t.value;
    const s = (await debug(CMD.WRITE_REG, [...le16(port), ...le16(addr), ...le32(value)], 2)).getUint8(0);
    return s === OK ? {} : { s };
  }

  async function settled(addr) {                // how the last block went
    const s = (await debug(CMD.STATUS, [], 12)).getUint8(0);
    if (s === OK) return;
    const e = new Error(`${WHY[s] ?? `ST-LINK status 0x${s.toString(16)}`} (near 0x${(addr >>> 0).toString(16)})`);
    e.bus = FAULTS.includes(s);
    throw e;
  }
  const memory = {
    async read(ap, addr, words) {
      await openAp(ap);
      const out = [];
      while (out.length < words) {
        const a = addr + out.length * 4, n = Math.min(words - out.length, (BLOCK - (a & (BLOCK - 1))) >> 2);
        const d = await debug(CMD.READ32, [...le32(a), ...le16(n * 4), ap, ...prot], n * 4);
        await settled(a);
        if (d.byteLength !== n * 4) throw new Error('the ST-LINK gave less than was asked');
        for (let i = 0; i < n; i++) out.push(d.getUint32(i * 4, true));
      }
      return out;
    },
    async write(ap, addr, words, size = 2) {    // size 2: words, 1: half-words
      await openAp(ap);
      const step = size === 2 ? 4 : 2, most = size === 2 ? BLOCK : 512;
      for (let i = 0; i < words.length;) {
        const a = addr + i * step, n = Math.min(words.length - i, (most - (a & (most - 1))) / step);
        const some = words.slice(i, i + n), data = size === 2 ? new Uint32Array(some) : new Uint16Array(some);
        await send([DEBUG, size === 2 ? CMD.WRITE32 : CMD.WRITE16, ...le32(a), ...le16(n * step), ap, ...prot]);
        await device.transferOut(outEp, data.buffer);
        await settled(a);
        i += n;
      }
    },
  };

  return {
    device, name: device.productName || 'ST-LINK', serial: device.serialNumber ?? '', version, memory,
    async connect() {
      aps.clear(); select = 0; fault = false;
      await debug(CMD.ENTER, [SWD], 2);         // no chip: the register read that follows tells it
    },
    async wake() { await this.connect(); },
    async speed(khz) {                          // the fastest it has that is no faster
      if (!v3) {
        const [, n] = SPEEDS_V2.find(([f]) => f <= khz) ?? SPEEDS_V2.at(-1);
        await debug(CMD.SPEED_V2, le16(n), 2);
        return;
      }
      const r = await debug(CMD.GET_FREQ, [0], 52), all = [];
      for (let i = 0; i < Math.min(r.getUint8(8), 10); i++) all.push(r.getUint32(12 + 4 * i, true));
      const fits = all.filter((f) => f <= khz);
      await debug(CMD.SET_FREQ, [0, 0, ...le32(fits.length ? Math.max(...fits) : Math.min(...all))], 8);
    },
    async state() {
      const r = await ask([0xf7], 8), ref = r.getUint32(0, true);
      return { vtref: ref ? (2 * r.getUint32(4, true) * 1.2) / ref : NaN };
    },
    async transfer(list) {
      const values = [];
      for (let i = 0; i < list.length; i++) {
        const r = await register(list[i]);
        if (r.s !== undefined) {
          fault = FAULTS.includes(r.s);
          return { done: i, values, ack: WAITS.includes(r.s) ? 2 : fault ? 4 : 7 };
        }
        if (list[i].read) values.push(r.value);
      }
      return { done: list.length, values, ack: 1 };
    },
    async reset(low) { await sure(CMD.NRST, [low ? 0 : 1], 'the reset line'); },
    async close() {
      try { for (const ap of aps) await debug(CMD.CLOSE_AP, [ap], 2); await send([DEBUG, CMD.EXIT]); } catch { /* it went away */ }
      await device.close().catch(() => {});
    },
  };
}
