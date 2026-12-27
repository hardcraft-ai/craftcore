// SPDX-License-Identifier: Apache-2.0
// The i.MX page's modules without a board: images in pieces put back together, U-Boot's .imx read, the boot ROM's
// protocol against a small chip in memory, U-Boot's fastboot against a small U-Boot.
import assert from 'node:assert/strict';
import { split, open as openFastboot } from '../console/fastboot.js';
import { open as openRom } from '../console/sdp.js';
import * as imx from '../console/imx.js';

const B = 4096;
// Writes a sparse piece on a disk the way a bootloader does
function apply(disk, bytes) {
  const v = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  assert.equal(v.getUint32(0, true), 0xed26ff3a);
  assert.equal(v.getUint32(16, true) * B, disk.length);
  let o = 28, at = 0;
  for (let n = v.getUint32(20, true); n; n--) {
    const type = v.getUint16(o, true), blocks = v.getUint32(o + 4, true), size = v.getUint32(o + 8, true);
    if (type === 0xcac1) { assert.equal(size, 12 + blocks * B); disk.set(bytes.subarray(o + 12, o + size), at); }
    else if (type === 0xcac2) { assert.equal(size, 16); assert.equal(v.getUint32(o + 12, true), 0); disk.fill(0, at, at + blocks * B); }
    else { assert.equal(type, 0xcac3); assert.equal(size, 12); }
    at += blocks * B; o += size;
  }
  assert.equal(o, bytes.length); assert.equal(at, disk.length);
}
function sample(blocks, extra, seed) {
  const x = new Uint8Array(blocks * B + extra);
  let r = seed;
  for (let i = 0; i < x.length; i += B) {
    r = (r * 1103515245 + 12345) & 0x7fffffff;
    if ((r >> 8) % 3) x.fill(1 + (r >> 12) % 255, i, i + B);
  }
  if (extra) x[x.length - 1] = 7;
  return x;
}
for (const [blocks, extra, max] of [[1, 0, 1 << 20], [0, 5, 1 << 20], [2500, 0, 1 << 20], [2500, 123, 300001], [700, 1, 3 * B], [1200, 0, 64 << 20]]) {
  const image = sample(blocks, extra, blocks + max), disk = new Uint8Array(Math.ceil(image.length / B) * B).fill(0xaa);
  let end = 0;
  for await (const p of split(new Blob([image]), max)) {
    assert.ok(p.bytes.length <= max, `${p.bytes.length} > ${max}`);
    assert.equal(p.from, end); end = p.to;
    apply(disk, p.bytes);
  }
  assert.equal(end, image.length);
  assert.ok(Buffer.from(disk.buffer, 0, image.length).equals(Buffer.from(image)));
  assert.ok(disk.subarray(image.length).every((x) => x === 0));
}

// U-Boot's .imx: at the file's start, and 1 kB in
function dotImx(pad) {
  const f = new Uint8Array(pad + 0x2000), v = new DataView(f.buffer), self = 0x877ff400;
  f.fill(0x5a, pad + 0x100);
  [0x402000d1, 0x87800000, 0, self + 0x2c, self + 0x20, self, 0, 0, self - 0x400, 0x3000, 0].forEach((x, i) => v.setUint32(pad + 4 * i, x, true));
  f.set([0xd2, 0, 16, 0x40, 0xcc, 0, 12, 4, 0x30, 0x34, 0, 4, 0, 0, 0, 1], pad + 0x2c);
  return f;
}
for (const pad of [0, 0x400]) {
  const i = imx.image(dotImx(pad));
  assert.equal(i.at, 0x877ff400); assert.equal(i.entry, 0x87800000); assert.equal(i.dcd.length, 16); assert.equal(i.bytes.length, 0x2000);
  assert.ok(i.bytes.subarray(12, 16).every((x) => !x));
}
assert.equal(imx.crc32(new TextEncoder().encode('123456789')), 0xcbf43926);
assert.equal(imx.image(new Uint8Array(9000)), null);
assert.throws(() => imx.board('x.bin', new Uint8Array(9000)), /neither/);

// A chip that keeps what it is given
class Chip extends EventTarget {
  memory = new Map(); opened = false; productId = 0x80; productName = 'ROM'; jumped = 0; dcds = 0;
  async open() { this.opened = true; }
  async close() { this.opened = false; }
  tell(id, bytes) { const e = new Event('inputreport'); e.reportId = id; e.data = new DataView(Uint8Array.from(bytes).buffer); queueMicrotask(() => this.dispatchEvent(e)); }
  async sendReport(id, data) {
    const b = new Uint8Array(data.buffer ?? data, data.byteOffset ?? 0, data.byteLength), OPEN = [0x56, 0x78, 0x78, 0x56];
    if (id === 1) {
      const v = new DataView(b.buffer), op = v.getUint16(0), at = v.getUint32(2), n = v.getUint32(7);
      if (op === 0x0101) { this.tell(3, OPEN); for (let i = 0; i < n; i += 64) this.tell(4, Array.from({ length: 64 }, (_, k) => this.memory.get(at + i + k) ?? 0)); }
      else if (op === 0x0505) { this.tell(3, OPEN); this.tell(4, [0xf0, 0xf0, 0xf0, 0xf0]); }
      else if (op === 0x0b0b) { this.jumped = at; this.tell(3, OPEN); }
      else this.wait = { op, at, left: n };
    } else {
      assert.ok(b.length <= 1024);
      const w = this.wait;
      if (w.op === 0x0404) b.forEach((x, i) => this.memory.set(w.at + i, x));
      w.at += b.length; w.left -= b.length;
      if (!w.left) { this.tell(3, OPEN); if (w.op === 0x0a0a) this.dcds++; this.tell(4, w.op === 0x0a0a ? [0x12, 0x8a, 0x8a, 0x12] : [0x88, 0x88, 0x88, 0x88]); }
    }
  }
}
{
  const chip = new Chip(), rom = await openRom(chip), b = imx.board('u-boot.imx', dotImx(0));
  assert.equal(rom.chip, 'i.MX 6ULL'); assert.equal((await rom.status()).open, true);
  await imx.steps(rom, b, b.start);
  assert.equal(chip.dcds, 1); assert.equal(chip.jumped, 0x877ff400); assert.equal(chip.memory.get(0x87800000), 0x5a);
  await assert.rejects(imx.steps(rom, b, [{ check: [1], at: '100', error: 'no memory' }]), /no memory/);
}

// A U-Boot with one partition
class UBoot {
  opened = false; out = []; disk = new Uint8Array(900 * B).fill(0xee); printed = ''; ran = []; table = '"rootfs"';
  configuration = { interfaces: [{ interfaceNumber: 0, alternates: [{ interfaceClass: 255, interfaceSubclass: 0x42, interfaceProtocol: 3,
    endpoints: [{ direction: 'in', type: 'bulk', endpointNumber: 1 }, { direction: 'out', type: 'bulk', endpointNumber: 2 }] }] }] };
  async open() { this.opened = true; } async close() { this.opened = false; } async claimInterface() {}
  say(s) { if (this.asking) { const a = this.asking; this.asking = null; a(s); } else this.out.push(s); }
  async transferIn() {
    const s = this.out.shift() ?? await new Promise((ok, no) => { this.asking = ok; this.drop = no; });
    return { status: 'ok', data: new DataView(new TextEncoder().encode(s).buffer) };
  }
  async transferOut(ep, bytes) {
    if (this.left) {
      this.buffer.set(bytes, this.buffer.length - this.left); this.left -= bytes.length;
      if (!this.left) this.say('OKAY');
      return { status: 'ok' };
    }
    const c = new TextDecoder().decode(bytes);
    if (c.startsWith('getvar:max')) this.say('OKAY0x00100000');
    else if (c.startsWith('download:')) { this.left = parseInt(c.slice(9), 16); this.buffer = new Uint8Array(this.left); this.say('DATA' + c.slice(9)); }
    else if (c === 'flash:rootfs') { apply(this.disk, this.buffer); this.say('OKAY'); }
    else if (c === 'oem console') { if (this.printed) { for (const l of this.printed.split('\n')) this.say('INFO' + l); this.say('OKAY'); } else this.say('FAILEmpty console'); this.printed = ''; }
    else if (c === 'oem run:sysboot') setTimeout(() => this.drop(new Error('gone')), 5);
    else if (c.startsWith('oem run:printenv s')) { this.printed = 's=2000'; this.say('OKAY'); }
    else if (c.startsWith('oem run:mmc read')) { const [, , , , at, n] = c.split(' ').map((x) => parseInt(x, 16)); this.ram = this.disk.subarray((at - 0x2000) * 512, (at - 0x2000 + n) * 512); this.printed = 'OK'; this.say('OKAY'); }
    else if (c.startsWith('oem run:crc32')) { this.printed = `crc32 for 90 ... 99 ==> ${imx.crc32(this.ram.subarray(0, parseInt(c.split(' ')[3], 16))).toString(16).padStart(8, '0')}`; this.say('OKAY'); }
    else if (c.startsWith('oem run:')) { this.ran.push(c.slice(8)); this.printed = c.includes('part list') ? `mmc0 is current device\n${this.table}` : c.slice(8); this.say(c.includes('bad') ? 'FAIL' : 'OKAY'); }
    else this.say('FAILunknown');
    return { status: 'ok' };
  }
}
{
  const u = new UBoot(), fb = await openFastboot(u);
  const b = { install: { part: 'rootfs', survey: ['part list'], expect: 'current device', keep: { text: '"factory"', why: 'keep it' }, layout: ['setenv d {uuid1}', 'setenv e {uuid1}', 'setenv r {uuid2}', 'part list'], laid: '"rootfs"', verify: { start: ['part start', 'printenv s'], read: 'mmc read 90 {block} {blocks}', ram: '90' } }, boot: ['setenv x', 'sysboot'] };
  const image = sample(900, 0, 5);
  const r = await imx.install(fb, b, new Blob([image]));
  assert.ok(r.pieces > 1); assert.ok(Buffer.from(u.disk).equals(Buffer.from(image)));
  await imx.verify(fb, b, new Blob([image]), { step: 1 << 20 });
  u.disk[2000000] ^= 1; await assert.rejects(imx.verify(fb, b, new Blob([image]), { step: 1 << 20 }), /near 1 MB/); u.disk[2000000] ^= 1;
  const ids = u.ran.slice(1, 4).map((c) => c.split(' ')[2]); assert.equal(ids[0], ids[1]); assert.notEqual(ids[0], ids[2]);
  await assert.rejects(fb.shell('bad'), (e) => e.output === 'bad');
  await assert.rejects(fb.command('x'.repeat(65)), /64 characters/);
  u.table = '"factory"'; const before = u.ran.length;
  await assert.rejects(imx.install(fb, b, new Blob([image])), /keep it/);
  assert.equal(u.ran.length, before + 1);
  await imx.boot(fb, b);
}
console.log('imx: images in pieces, .imx, the boot ROM and fastboot agree');
