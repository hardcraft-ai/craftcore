// SPDX-License-Identifier: Apache-2.0
// Bringing up an i.MX 6 or i.MX 7 board from USB: what to do with the boot ROM (sdp.js) and then with U-Boot
// (fastboot.js), read from a file. Two kinds of file:
//
//   u-boot.imx (u-boot-dtb.imx)   as U-Boot's own build makes it for the board: memory settings and program in one
//   NAME.imxboard                 a board's package (JSON, made by tools/imx/pack.py): the same for boards that need more,
//                                 and how the board's storage is laid out and its system started
//
// Steps of a package's "restart" and "start" lists, each one key with what belongs to it:
//   { "write": "file" or [words], "at": address }    { "run": address }   a small program that returns to the ROM
//   { "dcd": "file" }     { "imx": "file" }           { "hold": ms }       stay, and keep asking the ROM
//   { "check": [words], "at": address, "error": "…" }                      { "jump": address }

const num = (x) => (typeof x === 'string' ? parseInt(x, 16) : x) >>> 0;
const words = (list) => { const v = new DataView(new ArrayBuffer(list.length * 4)); list.forEach((x, i) => v.setUint32(i * 4, num(x), true)); return new Uint8Array(v.buffer); };
const unbase64 = (s) => Uint8Array.from(atob(s), (c) => c.charCodeAt(0));
const wait = (ms) => new Promise((ok) => setTimeout(ok, ms));

// An image with its vector table (IVT), at the file's start or 1 kB into it (as on a card)
export function image(bytes) {
  const v = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  for (const o of [0, 0x400]) {
    if (bytes.length < o + 32 || v.getUint8(o) !== 0xd1 || v.getUint16(o + 1) !== 32 || v.getUint8(o + 3) >> 4 !== 4) continue;
    const word = (i) => v.getUint32(o + 4 * i, true), self = word(5), dcd = word(3), base = self - o;
    const img = { self, entry: word(1), at: self, bytes: bytes.slice(o), dcd: null };
    if (dcd) {
      const d = dcd - base;
      if (v.getUint8(d) !== 0xd2) throw new Error('this image\'s memory settings (DCD) are damaged');
      img.dcd = bytes.slice(d, d + v.getUint16(d + 1));
      img.bytes.fill(0, 12, 16);               // done over USB: not a second time
    }
    return img;
  }
  return null;
}

export function board(name, bytes) {
  if (image(bytes)) return { name: name.replace(/\.[^.]*$/, ''), files: { image: bytes }, start: [{ imx: 'image' }] };
  let b;
  try { b = JSON.parse(new TextDecoder().decode(bytes)); } catch { throw new Error(`${name} is neither U-Boot's .imx file nor a board's package`); }
  if (b.format !== 'imxboard/1') throw new Error(`${name}: not a board's package this page knows`);
  b.files = Object.fromEntries(Object.entries(b.files || {}).map(([k, s]) => [k, unbase64(s)]));
  return b;
}

export async function steps(rom, b, list, { log = () => {}, progress = () => {} } = {}) {
  const file = (n) => { if (!b.files[n]) throw new Error(`the package lacks ${n}`); return b.files[n]; };
  for (const s of list) {
    if (s.say) log(s.say);
    if (s.write) await rom.write(num(s.at), typeof s.write === 'string' ? file(s.write) : words(s.write), progress);
    else if (s.dcd) await rom.dcd(file(s.dcd));
    else if (s.run) await rom.run(num(s.run));
    else if (s.hold) for (const end = Date.now() + s.hold; Date.now() < end; await wait(50)) await rom.status();
    else if (s.check) {
      const want = words(s.check), got = await rom.read(num(s.at), want.length);
      if (got.some((x, i) => x !== want[i])) throw new Error(s.error || `memory at ${s.at} is not what it should be`);
    } else if (s.jump) await rom.jump(num(s.jump));
    else if (s.imx) {
      const img = image(file(s.imx));
      if (img.dcd) { log('Setting up the memory'); await rom.dcd(img.dcd); }
      log(`Loading U-Boot, ${Math.round(img.bytes.length / 1024)} kB`);
      await rom.write(img.at, img.bytes, progress);
      const tail = Math.min(4096, img.bytes.length), back = await rom.read(img.at + img.bytes.length - tail, tail);
      if (back.some((x, i) => x !== img.bytes[img.bytes.length - tail + i])) throw new Error('the board\'s memory does not hold what was written: wrong memory settings?');
      await rom.jump(img.self);
    }
  }
}

// Fills {uuid1}, {uuid2} … of a package's U-Boot commands: the same number is the same identifier through the list
export function fill(list) {
  const ids = {};
  return list.map((c) => c.replace(/\{uuid\d+\}/g, (k) => (ids[k] ||= crypto.randomUUID())));
}

// Before anything is written: what the storage holds, and whether the package forbids going over it
export async function survey(fb, b) {
  let out = '';
  for (const c of b.install.survey || []) out += await fb.shell(c) + '\n';
  if (b.install.expect && !out.includes(b.install.expect)) throw new Error('the board\'s storage could not be read: nothing is written');
  if (b.install.keep && out.includes(b.install.keep.text)) throw new Error(b.install.keep.why);
  return out.trim();
}

export async function install(fb, b, file, { log = () => {}, progress = () => {} } = {}) {
  await survey(fb, b);
  let out = '';
  for (const c of fill(b.install.layout || [])) out = await fb.shell(c);
  if (b.install.laid && !out.includes(b.install.laid)) throw new Error('the storage was not divided as it should have been');
  log(`Writing ${file.name || 'the image'} to ${b.install.part}`);
  return fb.flash(b.install.part, file, { progress });
}

// Reads what was written back from the storage into the board's memory, and compares checksums with the file. To be done
// before the system starts: it changes its file system.
export async function verify(fb, b, file, { progress = () => {}, step = 64 << 20 } = {}) {
  const v = b.install.verify;
  let out = '';
  for (const c of v.start) out = await fb.shell(c);
  const first = parseInt((out.match(/([0-9a-f]+)\s*$/i) || [])[1], 16);
  if (!Number.isFinite(first)) throw new Error('where the partition starts could not be read');
  for (let at = 0; at < file.size; at += step) {
    const n = Math.min(step, file.size - at);
    const read = v.read.replace('{block}', (first + at / 512).toString(16)).replace('{blocks}', Math.ceil(n / 512).toString(16));
    const [want, got] = await Promise.all([
      file.slice(at, at + n).arrayBuffer().then((x) => crc32(new Uint8Array(x))),
      fb.shell(read).then(() => fb.shell(`crc32 ${v.ram} ${n.toString(16)}`)),
    ]);
    if (parseInt((got.match(/==>\s*([0-9a-f]{8})/i) || [])[1], 16) !== want) throw new Error(`the storage does not hold what was written, near ${Math.round(at / 1e6)} MB: write it again`);
    progress(Math.min(1, (at + n) / file.size));
  }
}
let table;
export function crc32(bytes) {
  table ||= Uint32Array.from({ length: 256 }, (_, i) => { for (let k = 0; k < 8; k++) i = i & 1 ? (i >>> 1) ^ 0xedb88320 : i >>> 1; return i; });
  let c = -1;
  for (let i = 0; i < bytes.length; i++) c = table[(c ^ bytes[i]) & 255] ^ (c >>> 8);
  return ~c >>> 0;
}

export async function boot(fb, b) {
  const list = b.boot || ['boot'];
  for (const c of list.slice(0, -1)) await fb.shell(c);
  await fb.leave(list[list.length - 1]);
}
