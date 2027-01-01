// SPDX-License-Identifier: Apache-2.0
// The console's compiler, as a Web Worker: clang and ld.lld for Arm (one WebAssembly program, cc/llvm.wasm.gz, made
// by tools/webcc/build.sh; for the ESP32 chips, RISC-V and Xtensa, cc/llvm-esp.wasm.gz, its ESP=1 build) run on a
// board's bundle (cc/BOARD.pack.gz, made by tools/webcc/bundle.py): its headers, the objects of the rest of the
// firmware, the libraries and the linker script. The user's main.c is compiled and linked against them as the
// device's own build does, and the program is packed the way tools/fwimage.py packs it (an ESP32's as esptool makes
// its image and fw-esp32/tools/pack.py packs that).
//
// A program with a main.rs is Rust: cc/rustc.wasm.gz, on the board's bundle for it (cc/BOARD.rust.pack.gz, made by
// tools/webrustc/bundle.py).
//
// To the page: postMessage({ build: { board, files } }) -> { progress: text } ..., then   (files: { 'main.c': text, … },
//   or source: main.c's text alone)
//   { result: { ok, log, times, size, fw, uf2, bin, base, chip } }  (fw, uf2 and bin are Uint8Arrays, missing when it
//   failed; an STM32's is bin, for DFU at base, an EFR32's bin at base for a debug probe; an nRF52's bin at base and its uf2, or only the bin when
//   it starts at 0, for a debug probe; an ESP32's fw for ++fw over its serial port, and bin its -full.bin at base,
//   for its ROM's loader)
//   postMessage({ example: board, rust }) -> { example: text }   (the board's main.c, or main.rs, as the device's build has it)
//   postMessage({ ls: { board, dir } }) -> { ls: [names, a folder's ending in /] }   (the bundle's files, to read)
//   postMessage({ cat: { board, path } }) -> { cat: text or null }
'use strict';

// ---------------------------------------------------------------- a WASI (preview 1) of files in memory
// Enough of it for clang and lld: files and folders, the clock, random bytes, stdout and stderr as text.
const E = { OK: 0, BADF: 8, EXIST: 20, INVAL: 28, ISDIR: 31, NOENT: 44, NOSYS: 52, NOTDIR: 54, NOTEMPTY: 55, NOTSUP: 58 };
class Exit { constructor(code) { this.code = code; } }

class Files {
  constructor() { this.files = new Map(); this.dirs = new Set(['/']); this.inodes = new Map(); }
  // clang tells files and folders apart by their inode: each path has its own
  inode(path) { if (!this.inodes.has(path)) this.inodes.set(path, this.inodes.size + 1); return this.inodes.get(path); }
  put(path, data, readOnly = false) {
    this.files.set(path, { data, size: data.length, readOnly });
    for (let p = path; (p = p.slice(0, p.lastIndexOf('/')) || '/') !== '/';) this.dirs.add(p);
  }
  get(path) { const f = this.files.get(path); return f && f.data.subarray(0, f.size); }
  children(dir) {
    const pre = dir === '/' ? '/' : dir + '/', names = new Map();
    for (const p of [...this.files.keys(), ...this.dirs]) {
      if (p.startsWith(pre) && p !== dir) { const rest = p.slice(pre.length), n = rest.split('/')[0]; if (n) names.set(n, rest.includes('/') || this.dirs.has(pre + n) ? 3 : 4); }
    }
    return [...names];
  }
}

function normal(path) {
  const out = [];
  for (const part of path.split('/')) {
    if (part === '' || part === '.') continue;
    if (part === '..') out.pop(); else out.push(part);
  }
  return '/' + out.join('/');
}

// Runs one tool of the program (clang, ld.lld, llvm-objcopy) to its end: { code, out, err }
async function run(module, fs, args, more = {}) {
  let memory;
  const dv = () => new DataView(memory.buffer), u8 = () => new Uint8Array(memory.buffer);
  const text = (p, n) => new TextDecoder().decode(u8().subarray(p, p + n));
  const dec = [new TextDecoder(), new TextDecoder()], out = ['', ''];
  const fds = new Map([[3, { dir: '/' }]]);
  let next = 4;
  const env = ['PWD=/', ...Object.entries(more).map(([k, v]) => `${k}=${v}`)];
  const enc = new TextEncoder();
  const strings = (list, ptrs, buf) => {
    let at = buf;
    list.forEach((s, i) => { const b = enc.encode(s + '\0'); dv().setUint32(ptrs + 4 * i, at, true); u8().set(b, at); at += b.length; });
    return E.OK;
  };
  const sizes = (list, nPtr, sizePtr) => {
    dv().setUint32(nPtr, list.length, true);
    dv().setUint32(sizePtr, list.reduce((n, s) => n + enc.encode(s).length + 1, 0), true);
    return E.OK;
  };
  const at = (fd, p, n) => { const d = fds.get(fd); return d && d.dir ? normal(d.dir + '/' + text(p, n)) : null; };
  const stat = (ptr, type, size, path) => {
    u8().fill(0, ptr, ptr + 64);
    const v = dv();
    v.setBigUint64(ptr + 8, BigInt(fs.inode(path)), true);
    v.setUint8(ptr + 16, type);
    v.setBigUint64(ptr + 24, 1n, true);
    v.setBigUint64(ptr + 32, BigInt(size), true);
    return E.OK;
  };
  const iovs = (ptr, n) => { const v = dv(), list = []; for (let i = 0; i < n; i++) list.push([v.getUint32(ptr + 8 * i, true), v.getUint32(ptr + 8 * i + 4, true)]); return list; };
  const writable = (f) => { if (f.readOnly) { f.data = f.data.slice(0, f.size); f.readOnly = false; } };
  const grow = (f, size) => {
    writable(f);
    if (size > f.data.length) { const d = new Uint8Array(Math.max(size, f.data.length * 2, 4096)); d.set(f.data.subarray(0, f.size)); f.data = d; }
    if (size > f.size) { f.data.fill(0, f.size, size); f.size = size; }
  };
  const ALL = 0xffffffffffffffffn;

  const wasi = {
    args_get: (p, b) => strings(args, p, b),
    args_sizes_get: (n, s) => sizes(args, n, s),
    environ_get: (p, b) => strings(env, p, b),
    environ_sizes_get: (n, s) => sizes(env, n, s),
    clock_time_get: (id, prec, ptr) => { dv().setBigUint64(ptr, BigInt(Math.round((performance.timeOrigin + performance.now()) * 1e6)), true); return E.OK; },
    random_get: (ptr, n) => { for (let i = 0; i < n; i += 65536) crypto.getRandomValues(u8().subarray(ptr + i, ptr + Math.min(n, i + 65536))); return E.OK; },
    poll_oneoff: () => E.NOSYS,
    proc_exit: (code) => { throw new Exit(code); },
    fd_prestat_get: (fd, ptr) => { if (fd !== 3) return E.BADF; dv().setUint32(ptr, 0, true); dv().setUint32(ptr + 4, 1, true); return E.OK; },
    fd_prestat_dir_name: (fd, ptr) => { if (fd !== 3) return E.BADF; u8()[ptr] = 0x2f; return E.OK; },
    fd_fdstat_get: (fd, ptr) => {
      const d = fds.get(fd);
      if (fd > 2 && !d) return E.BADF;
      u8().fill(0, ptr, ptr + 24);
      dv().setUint8(ptr, fd <= 2 ? 2 : d.dir ? 3 : 4);
      dv().setUint16(ptr + 2, d && d.append ? 1 : 0, true);
      dv().setBigUint64(ptr + 8, ALL, true); dv().setBigUint64(ptr + 16, ALL, true);
      return E.OK;
    },
    fd_filestat_get: (fd, ptr) => {
      if (fd <= 2) return stat(ptr, 2, 0, '<std>');
      const d = fds.get(fd); if (!d) return E.BADF;
      return d.dir ? stat(ptr, 3, 0, d.dir) : stat(ptr, 4, d.file.size, d.path);
    },
    fd_filestat_set_size: (fd, size) => {
      const d = fds.get(fd); if (!d || d.dir) return E.BADF;
      size = Number(size); grow(d.file, size); d.file.size = size; return E.OK;
    },
    fd_filestat_set_times: () => E.OK,
    // what rustc asks for and clang does not
    fd_fdstat_set_flags: () => E.OK,
    fd_sync: () => E.OK,
    fd_datasync: () => E.OK,
    fd_advise: () => E.OK,
    fd_allocate: () => E.OK,
    fd_tell: (fd, ptr) => { const d = fds.get(fd); if (!d || d.dir) return E.BADF; dv().setBigUint64(ptr, BigInt(d.pos), true); return E.OK; },
    fd_pwrite: (fd, list, n, off, ptr) => {
      const d = fds.get(fd); if (!d || d.dir) return E.BADF;
      let pos = Number(off), put = 0;
      for (const [p, len] of iovs(list, n)) { grow(d.file, pos + len); d.file.data.set(u8().subarray(p, p + len), pos); pos += len; put += len; }
      dv().setUint32(ptr, put, true); return E.OK;
    },
    fd_renumber: (from, to) => { const d = fds.get(from); if (!d) return E.BADF; fds.delete(from); fds.set(to, d); return E.OK; },
    path_filestat_set_times: () => E.OK,
    clock_res_get: (id, ptr) => { dv().setBigUint64(ptr, 1000n, true); return E.OK; },
    sched_yield: () => E.OK,
    fd_close: (fd) => { if (fd > 2) { if (!fds.has(fd)) return E.BADF; fds.delete(fd); } return E.OK; },
    fd_seek: (fd, off, whence, ptr) => {
      const d = fds.get(fd); if (!d || d.dir) return fd <= 2 ? E.INVAL : E.BADF;
      const to = [0, d.pos, d.file.size][whence] + Number(off);
      if (to < 0) return E.INVAL;
      d.pos = to; dv().setBigUint64(ptr, BigInt(to), true); return E.OK;
    },
    fd_read: (fd, list, n, ptr) => {
      if (fd === 0) { dv().setUint32(ptr, 0, true); return E.OK; }
      const d = fds.get(fd); if (!d || d.dir) return E.BADF;
      let got = 0;
      for (const [p, len] of iovs(list, n)) {
        const piece = d.file.data.subarray(d.pos, Math.min(d.file.size, d.pos + len));
        u8().set(piece, p); d.pos += piece.length; got += piece.length;
        if (piece.length < len) break;
      }
      dv().setUint32(ptr, got, true); return E.OK;
    },
    fd_pread: (fd, list, n, off, ptr) => {
      const d = fds.get(fd); if (!d || d.dir) return E.BADF;
      let pos = Number(off), got = 0;
      for (const [p, len] of iovs(list, n)) {
        const piece = d.file.data.subarray(pos, Math.min(d.file.size, pos + len));
        u8().set(piece, p); pos += piece.length; got += piece.length;
        if (piece.length < len) break;
      }
      dv().setUint32(ptr, got, true); return E.OK;
    },
    fd_write: (fd, list, n, ptr) => {
      let put = 0;
      if (fd === 1 || fd === 2) {
        for (const [p, len] of iovs(list, n)) { out[fd - 1] += dec[fd - 1].decode(u8().slice(p, p + len), { stream: true }); put += len; }
      } else {
        const d = fds.get(fd); if (!d || d.dir) return E.BADF;
        if (d.append) d.pos = d.file.size;
        for (const [p, len] of iovs(list, n)) {
          grow(d.file, d.pos + len);
          d.file.data.set(u8().subarray(p, p + len), d.pos); d.pos += len; put += len;
        }
      }
      dv().setUint32(ptr, put, true); return E.OK;
    },
    fd_readdir: (fd, buf, len, cookie, ptr) => {
      const d = fds.get(fd); if (!d || !d.dir) return E.BADF;
      let used = 0;
      const list = fs.children(d.dir);
      for (let i = Number(cookie); i < list.length && used < len; i++) {
        const [name, type] = list[i], nb = enc.encode(name), entry = new Uint8Array(24 + nb.length), v = new DataView(entry.buffer);
        v.setBigUint64(0, BigInt(i + 1), true); v.setBigUint64(8, BigInt(i + 1), true);
        v.setUint32(16, nb.length, true); v.setUint8(20, type); entry.set(nb, 24);
        const take = Math.min(entry.length, len - used);
        u8().set(entry.subarray(0, take), buf + used); used += take;
      }
      dv().setUint32(ptr, used, true); return E.OK;
    },
    path_open: (fd, dirflags, p, n, oflags, rights, inherit, fdflags, ptr) => {
      const path = at(fd, p, n); if (!path) return E.BADF;
      const CREAT = 1, DIRECTORY = 2, EXCL = 4, TRUNC = 8;
      let file = fs.files.get(path);
      if (fs.dirs.has(path)) {
        if (oflags & (CREAT | TRUNC) && !(oflags & DIRECTORY)) return E.ISDIR;
        fds.set(next, { dir: path });
      } else {
        if (oflags & DIRECTORY) return file ? E.NOTDIR : E.NOENT;
        if (file && oflags & CREAT && oflags & EXCL) return E.EXIST;
        if (!file) {
          if (!(oflags & CREAT)) return E.NOENT;
          if (!fs.dirs.has(path.slice(0, path.lastIndexOf('/')) || '/')) return E.NOENT;
          fs.put(path, new Uint8Array(0)); file = fs.files.get(path);
        }
        if (oflags & TRUNC) { writable(file); file.size = 0; }
        fds.set(next, { file, path, pos: 0, append: !!(fdflags & 1) });
      }
      dv().setUint32(ptr, next++, true); return E.OK;
    },
    path_filestat_get: (fd, flags, p, n, ptr) => {
      const path = at(fd, p, n); if (!path) return E.BADF;
      if (fs.dirs.has(path)) return stat(ptr, 3, 0, path);
      const f = fs.files.get(path); return f ? stat(ptr, 4, f.size, path) : E.NOENT;
    },
    path_create_directory: (fd, p, n) => { const path = at(fd, p, n); if (fs.dirs.has(path) || fs.files.has(path)) return E.EXIST; fs.dirs.add(path); return E.OK; },
    path_remove_directory: (fd, p, n) => { const path = at(fd, p, n); if (!fs.dirs.has(path)) return E.NOENT; if (fs.children(path).length) return E.NOTEMPTY; fs.dirs.delete(path); return E.OK; },
    path_unlink_file: (fd, p, n) => { const path = at(fd, p, n); if (!fs.files.delete(path)) return fs.dirs.has(path) ? E.ISDIR : E.NOENT; return E.OK; },
    path_rename: (fd, p, n, fd2, p2, n2) => {
      const from = at(fd, p, n), to = at(fd2, p2, n2), f = fs.files.get(from);
      if (!f) return E.NOENT;
      fs.files.delete(from); fs.files.set(to, f); return E.OK;
    },
    path_readlink: () => E.INVAL,                          // nothing here is a link
    path_link: () => E.NOTSUP,
    path_symlink: () => E.NOTSUP,
  };
  const inst = await WebAssembly.instantiate(module, { wasi_snapshot_preview1: wasi });
  memory = inst.exports.memory;
  let code = 0;
  try { inst.exports._start(); } catch (e) { if (e instanceof Exit) code = e.code; else { out[1] += `\n${args[0]} stopped: ${e.message}\n`; code = 70; } }
  return { code, out: out[0] + dec[0].decode(), err: out[1] + dec[1].decode() };
}

// ---------------------------------------------------------------- a board's bundle
async function gunzip(bytes) {
  return new Uint8Array(await new Response(new Blob([bytes]).stream().pipeThrough(new DecompressionStream('gzip'))).arrayBuffer());
}
// A bundle may leave to another, its base, what the boards of its kind have alike: `base` gets that one's bytes by its name
function header(raw) {
  const n = new DataView(raw.buffer, raw.byteOffset).getUint32(0, true);
  const meta = JSON.parse(new TextDecoder().decode(raw.subarray(4, 4 + n)));
  return { meta, blob: raw.subarray(4 + n) };
}
// bases: the files that boards have in common, each a pack of its own
function unpack(raw, bases = []) {
  const { meta, blob } = header(raw), fs = new Files();
  for (const [m, b] of [...bases.map(header), { meta, blob }].map((x) => [x.meta, x.blob]))
    for (const [path, [off, len]] of Object.entries(m.files)) fs.put(path, b.subarray(off, off + len), true);
  delete meta.files;
  return { meta, fs };
}

// ---------------------------------------------------------------- the program out of the ELF file
// What objcopy -O binary gives: every section that is loaded and has contents, at its load address (from the segment
// it is in), from the lowest; gaps are zeros. Sections, not segments: lld may give a segment of RAM-only sections
// file bytes.
function elfToBin(elf, wanted = () => true) {
  const v = new DataView(elf.buffer, elf.byteOffset, elf.byteLength);
  if (v.getUint32(0) !== 0x7f454c46 || elf[4] !== 1) throw new Error('not a 32-bit ELF file');
  const phoff = v.getUint32(28, true), shoff = v.getUint32(32, true);
  const phsize = v.getUint16(42, true), phnum = v.getUint16(44, true), shsize = v.getUint16(46, true), shnum = v.getUint16(48, true);
  const loads = [];
  for (let i = 0; i < phnum; i++) {
    const o = phoff + i * phsize;
    if (v.getUint32(o, true) === 1) loads.push({ off: v.getUint32(o + 4, true), paddr: v.getUint32(o + 12, true), filesz: v.getUint32(o + 16, true) });
  }
  const parts = [];
  for (let i = 0; i < shnum; i++) {
    const o = shoff + i * shsize;
    const type = v.getUint32(o + 4, true), flags = v.getUint32(o + 8, true), off = v.getUint32(o + 16, true), size = v.getUint32(o + 20, true);
    if (!(flags & 2) || type === 8 || !size) continue;                      // not SHF_ALLOC, SHT_NOBITS, empty
    const seg = loads.find((p) => off >= p.off && off + size <= p.off + p.filesz);
    if (seg && wanted(seg.paddr + off - seg.off)) parts.push([seg.paddr + off - seg.off, elf.subarray(off, off + size)]);
  }
  if (!parts.length) throw new Error('nothing to load in the ELF file');
  const base = Math.min(...parts.map((p) => p[0])), end = Math.max(...parts.map(([a, d]) => a + d.length));
  const bin = new Uint8Array(end - base);
  for (const [a, d] of parts) bin.set(d, a - base);
  return { base, bin, parts };
}

// ---------------------------------------------------------------- an ESP32's program, as esptool's elf2image makes it
// The image ESP-IDF's bootloader loads: a header, then segments (address, length, bytes), a checksum and a SHA-256.
// Segments in flash are mapped by the cache in pages of 64 kB, so each stands in the file at its address's offset in
// a page: the gaps are filled with the start of a RAM segment, or with an empty one.
const ESP_PAGE = 0x10000;
// Each chip's address map (from its technical reference manual): where flash is mapped (code, data) and the kinds of
// memory, by which sections next to each other are taken as one segment
const ESP_MAP = {
  esp32: { flash: [[0x400d0000, 0x40400000], [0x3f400000, 0x3f800000]], kinds: [[0, 0x10000, 'pad'], [0x3f400000, 0x3f800000, 'drom'], [0x3f800000, 0x3fc00000, 'extram'], [0x3ff80000, 0x3ff82000, 'rtcdram'], [0x3ff90000, 0x40000000, 'byte'], [0x3ffae000, 0x40000000, 'dram'], [0x3ffe0000, 0x3ffffffc, 'didram'], [0x40000000, 0x40070000, 'irom'], [0x40070000, 0x40078000, 'cachepro'], [0x40078000, 0x40080000, 'cacheapp'], [0x40080000, 0x400a0000, 'iram'], [0x400a0000, 0x400bfffc, 'diiram'], [0x400c0000, 0x400c2000, 'rtciram'], [0x400d0000, 0x40400000, 'irom'], [0x50000000, 0x50002000, 'rtcdata']] },
  esp32s3: { flash: [[0x42000000, 0x44000000], [0x3c000000, 0x3e000000]], kinds: [[0, 0x10000, 'pad'], [0x3c000000, 0x3d000000, 'drom'], [0x3d000000, 0x3e000000, 'extram'], [0x600fe000, 0x60100000, 'rtcdram'], [0x3fc88000, 0x3fd00000, 'byte'], [0x3fc88000, 0x403e2000, 'internal'], [0x3fc88000, 0x3fd00000, 'dram'], [0x40000000, 0x4001a100, 'iromrom'], [0x40370000, 0x403e0000, 'iram'], [0x600fe000, 0x60100000, 'rtciram'], [0x42000000, 0x42800000, 'irom'], [0x50000000, 0x50002000, 'rtcdata']] },
  esp32c3: { flash: [[0x42000000, 0x42800000], [0x3c000000, 0x3c800000]], kinds: [[0, 0x10000, 'pad'], [0x3c000000, 0x3c800000, 'drom'], [0x3fc80000, 0x3fce0000, 'dram'], [0x3fc88000, 0x3fd00000, 'byte'], [0x3ff00000, 0x3ff20000, 'dromrom'], [0x40000000, 0x40060000, 'iromrom'], [0x42000000, 0x42800000, 'irom'], [0x4037c000, 0x403e0000, 'iram'], [0x50000000, 0x50002000, 'rtciram'], [0x50000000, 0x50002000, 'rtcdram'], [0x600fe000, 0x60100000, 'internal2']] },
  esp32c6: { flash: [[0x42000000, 0x42800000], [0x42800000, 0x43000000]], kinds: [[0, 0x10000, 'pad'], [0x42000000, 0x43000000, 'drom'], [0x40800000, 0x40880000, 'dram'], [0x40800000, 0x40880000, 'byte'], [0x4004ac00, 0x40050000, 'dromrom'], [0x40000000, 0x4004ac00, 'iromrom'], [0x42000000, 0x43000000, 'irom'], [0x40800000, 0x40880000, 'iram'], [0x50000000, 0x50004000, 'rtciram'], [0x50000000, 0x50004000, 'rtcdram'], [0x600fe000, 0x60100000, 'internal2']] },
};
const fromHex = (h) => Uint8Array.from(h.match(/../g), (x) => parseInt(x, 16));
async function espImage(elf, chip, esp) {
  const map = ESP_MAP[chip], v = new DataView(elf.buffer, elf.byteOffset, elf.byteLength);
  const inFlash = (a) => map.flash.some(([s, e]) => a >= s && a < e);
  const kinds = (a) => map.kinds.filter(([s, e]) => a >= s && a < e).map((k) => k[2]).join();
  const pad4 = (d) => { if (!(d.length & 3)) return d; const p = new Uint8Array((d.length + 3) & ~3); p.set(d); return p; };
  // the sections with contents and an address (programs, init and fini arrays), in the ELF file's order
  const shoff = v.getUint32(32, true), shsize = v.getUint16(46, true), shnum = v.getUint16(48, true), shstr = v.getUint16(50, true);
  const strOff = v.getUint32(shoff + shstr * shsize + 16, true);
  const nameAt = (o) => { let e = strOff + o; while (elf[e]) e++; return new TextDecoder().decode(elf.subarray(strOff + o, e)); };
  let segs = [];
  for (let i = 0; i < shnum; i++) {
    const o = shoff + i * shsize, type = v.getUint32(o + 4, true), addr = v.getUint32(o + 12, true), off = v.getUint32(o + 16, true), size = v.getUint32(o + 20, true);
    if (!addr || !size || ![1, 14, 15, 16].includes(type)) continue;
    segs.push({ name: nameAt(v.getUint32(o, true)), addr, data: elf.subarray(off, off + size) });
  }
  // a section that starts where the one before it ends (to a whole word), in memory of the same kind, joins it; in flash
  // also one on the page where that ends: the Bluetooth library's code for the C6 is many sections, some of an odd length
  const page = (a) => Math.floor(a / ESP_PAGE);
  const joined = [];
  for (let i = segs.length - 1; i > 0; i--) {
    const a = segs[i - 1], b = segs[i], end = a.addr + a.data.length;
    if (kinds(a.addr) === kinds(b.addr) && b.addr >= end && (b.addr <= ((end + 3) & ~3) >>> 0 || (inFlash(a.addr) && page(b.addr) === page(end - 1)))) {
      const d = new Uint8Array(b.addr - a.addr + b.data.length); d.set(a.data); d.set(b.data, b.addr - a.addr); a.data = d;
    } else joined.unshift(b);
  }
  if (segs.length) joined.unshift(segs[0]);
  segs = joined;
  for (const s of segs) s.data = pad4(s.data);
  const byAddr = (x, y) => x.addr - y.addr;
  const flash = segs.filter((s) => inFlash(s.addr)).sort(byAddr), ram = segs.filter((s) => !inFlash(s.addr)).sort(byAddr);
  const desc = flash.findIndex((s) => s.name === '.flash.appdesc');   // the program's description first (a C6 maps code before data)
  if (desc > 0) flash.unshift(...flash.splice(desc, 1));
  for (let i = 1; i < flash.length; i++) {
    if (page(flash[i].addr) === page(flash[i - 1].addr)) throw new Error(`two parts of the program in flash share the 64 kB page of 0x${flash[i].addr.toString(16)}`);
  }
  const sha = esp.elfSha256At ? new Uint8Array(await crypto.subtle.digest('SHA-256', elf)) : null;
  let out = new Uint8Array(Math.max(elf.length, 0x10000)), pos = 0, count = 0, sum = 0xef;
  const put = (d) => {
    if (pos + d.length > out.length) { const n = new Uint8Array(Math.max(out.length * 2, pos + d.length)); n.set(out.subarray(0, pos)); out = n; }
    out.set(d, pos); pos += d.length;
  };
  const head = fromHex(esp.header); new DataView(head.buffer).setUint32(4, v.getUint32(24, true), true);   // the entry point
  put(head);
  const save = (addr, data) => {
    if (sha && esp.elfSha256At >= pos && esp.elfSha256At < pos + data.length) {   // the ELF file's SHA-256 in the description
      const at = esp.elfSha256At - pos - 8;
      data = Uint8Array.from(data); data.set(sha, at);
    }
    const h = new Uint8Array(8), hv = new DataView(h.buffer); hv.setUint32(0, addr, true); hv.setUint32(4, data.length, true);
    put(h); put(data); count++;
    for (const x of data) sum ^= x;
  };
  while (flash.length) {
    const s = flash[0];
    let pad = ESP_PAGE - (pos % ESP_PAGE) + (s.addr % ESP_PAGE) - 8;
    if (pad === 0 || pad === ESP_PAGE) pad = 0;
    else { pad -= 8; if (pad < 0) pad += ESP_PAGE; }
    if (pad > 0) {
      if (ram.length && pad > 8) {
        const r = ram[0];
        save(r.addr, r.data.subarray(0, pad));
        r.data = r.data.subarray(pad); r.addr += pad;
        if (!r.data.length) ram.shift();
      } else save(0, new Uint8Array(pad));
      continue;
    }
    let data = s.data;
    if (chip === 'esp32') {        // the ESP32's bootloader maps a last page only when more than 0x24 bytes of it are used
      const rest = (pos + data.length + 8) % ESP_PAGE;
      if (rest < 0x24) { const d = new Uint8Array(data.length + 0x24 - rest); d.set(data); data = d; }
    }
    save(s.addr, data);
    flash.shift();
  }
  for (const r of ram) save(r.addr, r.data);
  put(new Uint8Array(15 - (pos % 16)));
  put(Uint8Array.of(sum));
  out[1] = count;
  if (head[23]) put(new Uint8Array(await crypto.subtle.digest('SHA-256', out.subarray(0, pos))));
  return out.slice(0, pos);
}
// The program for ++fw, and the -full.bin of fw-esp32/tools/pack.py: the bootloader, the partition table, which
// program starts and the program, from the bootloader's address
async function espPack(meta, fs, elf) {
  const app = await espImage(elf, meta.chip, meta.esp);
  if (app.length > 0x1C0000) throw new Error(`the program is ${app.length} bytes, the limit is ${0x1C0000}`);
  const header = new Uint8Array(96); header.set(await described(app, meta.version, meta.craftTarget, 'BCFW'));
  const fw = new Uint8Array(96 + app.length); fw.set(header); fw.set(app, 96);
  const parts = [...meta.esp.flash.map(([at, path]) => [at, fs.get(path)]), [meta.esp.app, app]], base = parts[0][0];
  const end = Math.max(...parts.map(([at, d]) => at + d.length)), bin = new Uint8Array(end - base).fill(0xff);
  for (const [at, d] of parts) bin.set(d, at - base);
  return { fw, bin, base, size: app.length };
}

// ---------------------------------------------------------------- packing, as tools/fwimage.py does
const XIP = 0x10000000, BOOT_SIZE = 0x8000, SLOT_SIZE = 0xEF000, SLOT_A = BOOT_SIZE, MANIFEST_OFFSET = SLOT_SIZE - 0x1000;
const JOURNAL = SLOT_A + 2 * SLOT_SIZE, BOOT_VERSION_AT = BOOT_SIZE - 16, MANIFEST_MAGIC = 0x464D4342;
const FAMILY = { rp2040: 0xe48bff56, rp2350: 0xe48bff59, nrf52: 0xada52840 };
function crc32(b) {
  let c, crc = 0xffffffff;
  for (let i = 0; i < b.length; i++) { c = (crc ^ b[i]) & 0xff; for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1; crc = (crc >>> 8) ^ c; }
  return (crc ^ 0xffffffff) >>> 0;
}
const ascii = (s, n) => { const b = new Uint8Array(n); b.set(new TextEncoder().encode(s).subarray(0, n)); return b; };
async function described(app, version, target, magic) {
  // magic, (header size), image size, sha256, version, target
  const head = magic === 'BCFW' ? 8 : 4, b = new Uint8Array(head + 4 + 32 + 24 + 16), v = new DataView(b.buffer);
  if (magic === 'BCFW') { b.set(ascii('BCFW', 4)); v.setUint32(4, 96, true); } else v.setUint32(0, MANIFEST_MAGIC, true);
  v.setUint32(head, app.length, true);
  b.set(new Uint8Array(await crypto.subtle.digest('SHA-256', app)), head + 4);
  b.set(ascii(version, 24), head + 36); b.set(ascii(target, 16), head + 60);
  const out = new Uint8Array(b.length + 4); out.set(b); new DataView(out.buffer).setUint32(b.length, crc32(b), true);
  return out;
}
function uf2(pieces, family, origin = XIP) {
  const blocks = [];
  for (let [offset, data] of pieces) {
    const padded = new Uint8Array(Math.ceil(data.length / 4096) * 4096).fill(0xff); padded.set(data);
    for (let i = 0; i < padded.length; i += 256) blocks.push([origin + offset + i, padded.subarray(i, i + 256)]);
  }
  const out = new Uint8Array(blocks.length * 512), v = new DataView(out.buffer);
  blocks.forEach(([addr, data], n) => {
    const o = n * 512;
    [0x0A324655, 0x9E5D5157, 0x2000, addr, 256, n, blocks.length, family].forEach((x, i) => v.setUint32(o + 4 * i, x >>> 0, true));
    out.set(data, o + 32); v.setUint32(o + 508, 0x0AB16F30, true);
  });
  return out;
}
// For an RP2350, a block before the image as the SDK's own .uf2 has it: the RP2350's erratum E10 (a drive copy may
// otherwise land in a partition instead of where its addresses say). A block of its own family, at the top of flash,
// with 0xef bytes and an extension tag, as tools/fwimage.py writes it; the console's own writing over USB leaves it
// out (another family).
function absolute() {
  const b = new Uint8Array(512).fill(0), v = new DataView(b.buffer);
  [0x0A324655, 0x9E5D5157, 0xa000, 0x10ffff00, 256, 0, 2, 0xe48bff57].forEach((x, i) => v.setUint32(4 * i, x >>> 0, true));
  b.fill(0xef, 32, 288); b.set([0x04, 0xe3, 0x57, 0x99], 288); v.setUint32(508, 0x0AB16F30, true);
  return b;
}
function withAbsolute(u) { const out = new Uint8Array(512 + u.length); out.set(absolute()); out.set(u, 512); return out; }
// A program whose parts lie far apart (the CC26x2's configuration is at the end of its flash): the pieces where they
// go, and as an Intel HEX file to keep
function apart(parts) {
  const pieces = [];
  for (const [at, data] of [...parts].sort((a, b) => a[0] - b[0])) {
    const last = pieces[pieces.length - 1], end = last && last[0] + last[1].length;
    if (last && at - end < 256) {
      const joined = new Uint8Array(at - last[0] + data.length).fill(0xff);
      joined.set(last[1]); joined.set(data, at - last[0]); last[1] = joined;
    } else pieces.push([at, Uint8Array.from(data)]);
  }
  let hex = '';
  const rec = (type, addr, data) => {
    const b = [data.length, (addr >> 8) & 255, addr & 255, type, ...data];
    b.push(-b.reduce((s, x) => s + x, 0) & 255);
    hex += ':' + b.map((x) => x.toString(16).toUpperCase().padStart(2, '0')).join('') + '\n';
  };
  let high = 0;
  for (const [at, data] of pieces) {
    for (let i = 0; i < data.length;) {
      const a = at + i, n = Math.min(16 - (a & 15), data.length - i);
      if (a >>> 16 !== high) { high = a >>> 16; rec(4, 0, [high >> 8, high & 255]); }
      rec(0, a & 0xffff, data.subarray(i, i + n));
      i += n;
    }
  }
  rec(1, 0, []);
  return { pieces, hex: new TextEncoder().encode(hex), size: pieces.reduce((s, p) => s + p[1].length, 0) };
}
async function pack(meta, fs, app, base, parts) {
  if (meta.chip === 'cc26x2') return { base, ...apart(parts) };
  if (meta.chip === 'stm32' || meta.chip === 'stm32l4') return { bin: app, base };   // for DFU: the program and where it goes
  if (meta.chip === 'efr32' || meta.chip === 'max32' || meta.chip === 'sam' || meta.chip === 'stm32h5' || meta.chip === 'stm32g0' || meta.chip === 'stm32wba' || meta.chip === 'stm32wl3') return { bin: app, base };   // for the debug probe: the same
  if (meta.chip === 'nrf52') return base ? { bin: app, base, uf2: uf2([[base, app]], FAMILY.nrf52, 0) }  // the bootloader's serial DFU, or its drive
                                         : { bin: app, base };     // from 0, no bootloader (the nRF52 DK): for the debug probe
  // a board without the update bootloader: the program alone
  if (!meta.boot) { const u = uf2([[0, app]], FAMILY[meta.chip]); return { uf2: meta.chip === 'rp2350' ? withAbsolute(u) : u }; }
  if (app.length > MANIFEST_OFFSET) throw new Error(`the program is ${app.length} bytes, the limit is ${MANIFEST_OFFSET}`);
  const bootFile = fs.get(meta.boot), boot = new Uint8Array(BOOT_SIZE).fill(0xff);
  boot.set(bootFile); boot.set(ascii(meta.bootVersion || '1', 16), BOOT_VERSION_AT);
  const manifest = await described(app, meta.version, meta.craftTarget, 'BCMF');
  const header = new Uint8Array(96); header.set(await described(app, meta.version, meta.craftTarget, 'BCFW'));
  const fw = new Uint8Array(96 + app.length); fw.set(header); fw.set(app, 96);
  const u = uf2([[0, boot], [SLOT_A, app], [SLOT_A + MANIFEST_OFFSET, manifest], [JOURNAL, new Uint8Array(4096).fill(0xff)]], FAMILY[meta.chip]);
  return { fw, uf2: meta.chip === 'rp2350' ? withAbsolute(u) : u };
}

// ---------------------------------------------------------------- to run from RAM
// The chips a debug probe can start a program in RAM on: an interrupt table that can be moved there (VTOR)
const RAM_CHIPS = ['efr32', 'cc26x2', 'nrf52', 'max32', 'sam', 'stm32h5', 'stm32g0', 'stm32l4', 'stm32wba', 'stm32wl3'];
// The linker script with the program in the first three quarters of the RAM, its data and stack in the last, as
// common/ramrun.cmake does it
function ramScript(text) {
  const m = /^\s*RAM\s+\(rwx\)\s*:\s*ORIGIN = ([^,\n]+), LENGTH = ([^\n]+)$/m.exec(text);
  if (!m) throw new Error('this board\'s program cannot be linked for RAM');
  const at = `(${m[1]})`, all = `(${m[2]})`;
  return text.replace(/^(\s*)FLASH\s+\(rx\)\s*:.*$/m, (_, s) => `${s}FLASH (rx) : ORIGIN = ${at}, LENGTH = ${all} / 4 * 3`)
    .replace(/^(\s*)RAM\s+\(rwx\)\s*:.*$/m, (_, s) => `${s}RAM (rwx) : ORIGIN = ${at} + ${all} / 4 * 3, LENGTH = ${all} / 4`);
}

// ---------------------------------------------------------------- compile and link
// files: { 'main.c': text, 'lib/x.c': text, 'x.h': text, … } (or main.c's text alone). Every .c is compiled, each
// header is there to include (the project's folder is on the include path), and the objects are linked together.
// ram: linked to run from RAM; the result is then { ram: true, base, bin } for the probe's t.runFromRam() (swd.js).
async function build(module, bundle, files, progress = () => {}, { ram = false } = {}) {
  const { meta, fs } = bundle, times = {}, logs = [];
  if (ram && !RAM_CHIPS.includes(meta.chip)) return { ok: false, log: 'running from RAM is not there for this board yet\n', times };
  if (typeof files === 'string') files = { 'main.c': files };
  for (const p of [...fs.files.keys()]) if (p.startsWith('/work/')) fs.files.delete(p);
  const enc = new TextEncoder(), objects = [];
  fs.dirs.add('/work'); fs.dirs.add('/work/.o');
  for (const [name, text] of Object.entries(files)) {
    const path = normal('/work/' + name);
    if (!path.startsWith('/work/')) return { ok: false, log: `${name}: not a path inside the project\n`, times };
    fs.put(path, typeof text === 'string' ? enc.encode(text) : text);
  }
  const sources = Object.keys(files).filter((n) => /\.c$/i.test(n)).sort();
  if (!sources.length) return { ok: false, log: 'no .c file to build\n', times };
  let t = performance.now();
  for (const [i, name] of sources.entries()) {
    progress(`compiling ${name}…`);
    const obj = `/work/.o/${i}.o`;
    const cc = await run(module, fs, ['clang', ...meta.cflags, '-I/work', '-c', normal('/work/' + name), '-o', obj]);
    logs.push(cc.err.replaceAll('/work/', ''));
    if (cc.code) { times.compile = performance.now() - t; return { ok: false, log: logs.join(''), times }; }
    objects.push(obj);
  }
  times.compile = performance.now() - t;
  t = performance.now();
  progress('linking…');
  const flags = meta.ldflags.map((x) => {
    if (!ram || !x.startsWith('--script=')) return x;
    fs.put('/work/.o/ram.ld', enc.encode(ramScript(new TextDecoder().decode(fs.get(x.slice(9))))));
    return '--script=/work/.o/ram.ld';
  });
  const ld = await run(module, fs, ['ld.lld', '-o', '/work/.o/out.elf', ...flags.flatMap((x) => (x === '{main}' ? objects : [x]))]);
  times.link = performance.now() - t;
  logs.push(ld.err.replaceAll('/work/', ''));
  if (ld.code) return { ok: false, log: logs.join('') + (ram && /FLASH/.test(ld.err) ? 'error: the program does not fit in the RAM: write it to the flash instead\n' : ''), times };
  t = performance.now();
  const elf = fs.get('/work/.o/out.elf');
  if (meta.esp) {
    const packed = await espPack(meta, fs, elf);
    times.pack = performance.now() - t;
    return { ok: true, log: logs.join(''), times, chip: meta.chip, ...packed };
  }
  if (ram) {                                                // what goes into RAM; a CC26x2's CCFG stays the flash's own
    const { base, bin } = elfToBin(elf, (at) => at >= 0x20000000);
    times.pack = performance.now() - t;
    return { ok: true, log: logs.join(''), times, size: bin.length, chip: meta.chip, ram: true, base, bin };
  }
  const { base, bin, parts } = elfToBin(elf);
  const packed = await pack(meta, fs, bin, base, parts);
  times.pack = performance.now() - t;
  return { ok: true, log: logs.join(''), times, size: bin.length, chip: meta.chip, ...packed };
}

// ---------------------------------------------------------------- a program in Rust
// files: { 'main.rs': text, 'x.rs': text, … }. rustc compiles main.rs with its modules and links it (it has lld in it)
// with the board's libraries, which were compiled beforehand (tools/webrustc/bundle.py). A panic ends rustc.wasm where
// a native one unwinds, so an error in the program ends with a trap: its line is left out of the log.
async function buildRust(module, bundle, files, progress = () => {}) {
  const { meta, fs } = bundle, times = {}, enc = new TextEncoder();
  for (const p of [...fs.files.keys()]) if (p.startsWith('/work/') || p.startsWith('/out/')) fs.files.delete(p);
  for (const d of ['/work', '/out', '/tmp']) fs.dirs.add(d);
  for (const [name, text] of Object.entries(files)) {
    const path = normal('/work/' + name);
    if (!path.startsWith('/work/')) return { ok: false, log: `${name}: not a path inside the project\n`, times };
    fs.put(path, typeof text === 'string' ? enc.encode(text) : text);
  }
  if (!fs.files.has('/work/main.rs')) return { ok: false, log: 'no main.rs to build\n', times };
  let t = performance.now();
  progress('compiling main.rs…');
  const r = await run(module, fs, ['rustc', '--sysroot', '/sysroot', '/work/main.rs', '--crate-name', 'main', '--crate-type', 'bin',
    ...meta.rustflags, '--color', 'never', '-Zunstable-options', '--jobs-backend=1', '--out-dir', '/out'], { RUST_BACKTRACE: '0' });
  const log = (r.out + r.err).replaceAll('/work/', '').replace(/\n*rustc stopped: unreachable\s*$/, '\n');
  times.compile = performance.now() - t;
  const elf = fs.get('/out/main');
  if (r.code || !elf) return { ok: false, log, times };
  t = performance.now();
  if (meta.esp) {                                            // with ESP-IDF's bootloader and partitions, as a program in C is
    const packed = await espPack(meta, fs, elf);
    times.pack = performance.now() - t;
    return { ok: true, log, times, chip: meta.chip, ...packed };
  }
  const { base, bin, parts } = elfToBin(elf);
  if (!meta.flash) {                                         // no update bootloader: as a program in C is
    const packed = await pack(meta, fs, bin, base, parts);
    times.pack = performance.now() - t;
    return { ok: true, log, times, size: bin.length, chip: meta.chip, ...packed };
  }
  const at = base - XIP, [slot, max] = meta.flash.program;
  if (at !== slot) throw new Error(`the program starts at 0x${base.toString(16)}, not in its slot`);
  if (bin.length > max) return { ok: false, log: `${log}error: the program is ${bin.length} bytes, the limit is ${max}\n`, times };
  // the bootloader; its notes empty (an update that was on trial is over); the program, and what describes it
  const manifest = await described(bin, meta.version, meta.craftTarget, 'BCMF');
  const header = await described(bin, meta.version, meta.craftTarget, 'BCFW');
  const fw = new Uint8Array(96 + bin.length); fw.set(header); fw.set(bin, 96);
  const u = uf2([[0, fs.get('/boot.bin')], [meta.flash.state[0], new Uint8Array(meta.flash.state[1]).fill(0xff)], [slot, bin], [meta.flash.manifest, manifest]], FAMILY[meta.chip]);
  times.pack = performance.now() - t;
  return { ok: true, log, times, size: bin.length, chip: meta.chip, fw, uf2: meta.chip === 'rp2350' ? withAbsolute(u) : u };
}

// ---------------------------------------------------------------- as a worker
if (typeof WorkerGlobalScope !== 'undefined' && self instanceof WorkerGlobalScope) {
  const modules = new Map();
  const bundles = new Map(), bases = new Map();
  const fetched = async (url, what) => {
    // the browser asks whether its copy is still the newest: a program is not made with last week's libraries
    const r = await fetch(url, { cache: 'no-cache' }).catch(() => fetch(url));
    if (!r.ok) throw new Error(`${url}: ${r.status}`);
    const total = +r.headers.get('content-length') || 0, reader = r.body.getReader(), parts = [];
    let got = 0, shown = 0;
    for (;;) {
      const { value, done } = await reader.read();
      if (done) break;
      parts.push(value); got += value.length;
      if (total && got - shown > total / 50) { shown = got; postMessage({ progress: `${what}: ${Math.round((100 * got) / total)} %` }); }
    }
    const all = new Uint8Array(got); let o = 0; for (const p of parts) { all.set(p, o); o += p.length; }
    return gunzip(all);
  };
  // The board's bundle, and the compiler it names (Arm's, or the ESP chips'; for C or for Rust), each loaded once
  // share: the page keeps the compiler for its other workers, and hands it to them (modules)
  const ready = async (board, share) => {
    if (!bundles.has(board)) {
      postMessage({ progress: `loading ${board}'s libraries…` });
      const raw = await fetched(`cc/${board}.pack.gz`, board), { base = [] } = header(raw).meta;
      for (const b of base) if (!bases.has(b)) bases.set(b, await fetched(`cc/${b}`, 'libraries'));
      bundles.set(board, unpack(raw, base.map((b) => bases.get(b))));
    }
    const bundle = bundles.get(board), arch = bundle.meta.compiler || 'arm';
    const which = bundle.meta.language !== 'rust' ? arch : arch === 'esp' ? 'rust-esp' : 'rust';
    if (!modules.has(which)) {
      const t = performance.now();
      postMessage({ progress: `loading the compiler (once, about ${{ rust: 30, 'rust-esp': 30, esp: 25 }[which] || 20} MB)…` });
      modules.set(which, await WebAssembly.compile(await fetched(`cc/${{ rust: 'rustc', 'rust-esp': 'rustc-esp', esp: 'llvm-esp' }[which] || 'llvm'}.wasm.gz`, 'compiler')));
      if (share) postMessage({ module: [which, modules.get(which)] });
      postMessage({ progress: `compiler ready in ${((performance.now() - t) / 1000).toFixed(1)} s` });
    }
    return { ...bundle, module: modules.get(which) };
  };
  self.onmessage = async ({ data }) => {
    try {
      for (const [which, m] of data.modules || []) modules.set(which, m);
      if (data.example) {
        const { meta, fs } = await ready(data.example + (data.rust ? '.rust' : ''), data.share);
        postMessage({ example: new TextDecoder().decode(fs.get(meta.source)) });
      } else if (data.ls) {
        const { fs } = await ready(data.ls.board, data.share), dir = normal(data.ls.dir || '/');
        postMessage({ ls: fs.dirs.has(dir) ? fs.children(dir).map(([n, t]) => (t === 3 ? n + '/' : n)).sort() : null });
      } else if (data.cat) {
        const { fs } = await ready(data.cat.board, data.share), b = fs.get(normal(data.cat.path));
        postMessage({ cat: b ? new TextDecoder().decode(b) : null });
      } else if (data.build) {
        const rust = typeof data.build.files === 'object' && 'main.rs' in data.build.files;
        const bundle = await ready(data.build.board + (rust ? '.rust' : ''), data.share);
        const r = rust ? await buildRust(bundle.module, bundle, data.build.files, (text) => postMessage({ progress: text })) : await build(bundle.module, bundle, data.build.files || data.build.source, (text) => postMessage({ progress: text }), { ram: data.build.ram });
        postMessage({ result: r }, [r.fw, r.uf2, r.bin].filter(Boolean).map((b) => b.buffer));
      }
    } catch (e) { postMessage({ result: { ok: false, log: e.message, times: {} } }); }
  };
}
if (typeof module !== 'undefined' && module.exports) module.exports = { run, header, unpack, gunzip, build, buildRust, elfToBin, pack, espImage, Files };
