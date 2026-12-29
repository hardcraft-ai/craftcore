// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 Hardcraft
//
// Projects for the browser IDE, in one of two places, behind the same few calls:
//   - the browser's own file system (OPFS): nothing to set up, stays in this browser on this computer;
//   - a folder on the disk, opened with the File System Access API: the files are the project's real files, so git,
//     VS Code and the device's own build work on them alongside the page. The page remembers the folder and asks
//     again for leave to use it when it is opened next time.
//
// A project is a folder: its files (main.c, more .c and .h, anything else) and craft.json, the project's settings
// ({ "board": "efr32mg22" }), so the board goes with the project wherever it is kept.
//
//   const all = await projects();                    // [{ id, name, where: 'browser' | 'disk' }]
//   const p = await open(id) | await create(name) | await openFolder();
//   await p.list() -> ['main.c', 'lib/x.c', …]; p.read(path); p.write(path, text); p.remove(path); p.rename(a, b)

const SKIP = /^(\.git|\.vscode|\.idea|node_modules|build|_deps|\.DS_Store)$/;
const DB = 'craft-ide', STORE = 'folders';

// ---------------------------------------------------------------- the remembered disk folders, in IndexedDB
function db() {
  return new Promise((ok, fail) => {
    const r = indexedDB.open(DB, 1);
    r.onupgradeneeded = () => r.result.createObjectStore(STORE);
    r.onsuccess = () => ok(r.result);
    r.onerror = () => fail(r.error);
  });
}
async function tx(mode, f) {
  const d = await db();
  return new Promise((ok, fail) => {
    const t = d.transaction(STORE, mode), s = t.objectStore(STORE);
    const r = f(s);
    t.oncomplete = () => ok(r && r.result);
    t.onerror = () => fail(t.error);
  });
}
const folders = async () => {
  const out = [];
  await tx('readonly', (s) => {
    const c = s.openCursor();
    c.onsuccess = () => { if (c.result) { out.push({ id: c.result.key, handle: c.result.value }); c.result.continue(); } };
  });
  return out;
};

// ---------------------------------------------------------------- a project over a directory handle
// Chrome now and then finds that a file changed under the handle it has just given (InvalidStateError), or cannot read
// it that moment (NotReadableError), with nobody else at it. Done anew from the start, handle and all, it goes through
async function steady(f) {
  for (let n = 0; ; n++) {
    try { return await f(); } catch (e) {
      if (n >= 5 || !['InvalidStateError', 'NotReadableError'].includes(e.name)) throw e;
      await new Promise((ok) => setTimeout(ok, 20 << n));
    }
  }
}
function project(id, name, where, root) {
  const parts = (path) => {
    const p = path.split('/').filter((x) => x && x !== '.');
    if (!p.length || p.includes('..')) throw new Error(`${path}: not a path inside the project`);
    return p;
  };
  const dir = async (p, create = false) => {
    let d = root;
    for (const x of p) d = await d.getDirectoryHandle(x, { create });
    return d;
  };
  const self = {
    id, name, where,
    async list() {
      const out = [];
      const walk = async (d, pre) => {
        for await (const [n, h] of d.entries()) {
          if (SKIP.test(n)) continue;
          if (h.kind === 'directory') await walk(h, pre + n + '/');
          else out.push(pre + n);
        }
      };
      await walk(root, '');
      return out.sort((a, b) => a.localeCompare(b));
    },
    async read(path) {
      const p = parts(path);
      return steady(async () => (await (await (await dir(p.slice(0, -1))).getFileHandle(p.at(-1))).getFile()).text());
    },
    async bytes(path) {
      const p = parts(path);
      return steady(async () => new Uint8Array(await (await (await (await dir(p.slice(0, -1))).getFileHandle(p.at(-1))).getFile()).arrayBuffer()));
    },
    async write(path, data) {
      const p = parts(path);
      await steady(async () => {
        const f = await (await dir(p.slice(0, -1), true)).getFileHandle(p.at(-1), { create: true });
        const w = await f.createWritable();
        await w.write(data);
        await w.close();
      });
    },
    async remove(path) {
      const p = parts(path);
      await (await dir(p.slice(0, -1))).removeEntry(p.at(-1), { recursive: true });
    },
    async rename(from, to) {
      if (from === to) return;
      await self.write(to, await self.bytes(from));
      await self.remove(from);
    },
    async settings() {
      try { return JSON.parse(await self.read('craft.json')); } catch { return {}; }
    },
    async setSettings(s) { await self.write('craft.json', JSON.stringify(s, null, 2) + '\n'); },
  };
  return self;
}

// ---------------------------------------------------------------- the projects there are
const opfs = async () => (await navigator.storage.getDirectory()).getDirectoryHandle('projects', { create: true });
export const canOpenFolders = typeof window !== 'undefined' && 'showDirectoryPicker' in window;

export async function projects() {
  const out = [];
  for await (const [n, h] of (await opfs()).entries()) if (h.kind === 'directory') out.push({ id: 'b:' + n, name: n, where: 'browser' });
  for (const f of await folders()) out.push({ id: f.id, name: f.handle.name, where: 'disk' });
  return out.sort((a, b) => a.name.localeCompare(b.name));
}

// A disk folder needs the user's leave again after the page is opened anew: call open() from a click.
export async function open(id) {
  if (id.startsWith('b:')) {
    const name = id.slice(2);
    return project(id, name, 'browser', await (await opfs()).getDirectoryHandle(name));
  }
  const f = (await folders()).find((x) => x.id === id);
  if (!f) throw new Error('that folder is no longer remembered');
  const opts = { mode: 'readwrite' };
  if ((await f.handle.queryPermission(opts)) !== 'granted' && (await f.handle.requestPermission(opts)) !== 'granted') {
    throw new Error(`no leave to use the folder ${f.handle.name}`);
  }
  return project(id, f.handle.name, 'disk', f.handle);
}

export async function create(name, files = {}) {
  name = name.trim().replace(/[\/\\:*?"<>|]/g, '-');
  if (!name) throw new Error('the project needs a name');
  const root = await opfs();
  try { await root.getDirectoryHandle(name); throw new Error(`there is a project ${name} already`); } catch (e) { if (e.name !== 'NotFoundError') throw e; }
  const p = project('b:' + name, name, 'browser', await root.getDirectoryHandle(name, { create: true }));
  for (const [path, text] of Object.entries(files)) await p.write(path, text);
  return p;
}

export async function openFolder() {
  const handle = await window.showDirectoryPicker({ id: 'craft-project', mode: 'readwrite' });
  // the same folder picked again is the same project
  for (const f of await folders()) if (await f.handle.isSameEntry(handle)) return open(f.id);
  const id = 'd:' + Date.now().toString(36);
  await tx('readwrite', (s) => s.put(handle, id));
  return project(id, handle.name, 'disk', handle);
}

// Takes the project out of the list; a browser project's files go with it, a disk folder stays where it is.
export async function forget(id) {
  if (id.startsWith('b:')) await (await opfs()).removeEntry(id.slice(2), { recursive: true });
  else await tx('readwrite', (s) => s.delete(id));
}

// Every file as a zip (stored, no compression), to take a browser project elsewhere.
export async function zip(p) {
  const enc = new TextEncoder(), parts = [], central = [];
  let offset = 0;
  const crcTable = Array.from({ length: 256 }, (_, n) => { let c = n; for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1; return c >>> 0; });
  const crc = (b) => { let c = 0xffffffff; for (const x of b) c = crcTable[(c ^ x) & 0xff] ^ (c >>> 8); return (c ^ 0xffffffff) >>> 0; };
  for (const path of await p.list()) {
    const data = await p.bytes(path), name = enc.encode(p.name + '/' + path), c = crc(data);
    const head = new DataView(new ArrayBuffer(30));
    head.setUint32(0, 0x04034b50, true); head.setUint16(4, 20, true); head.setUint16(6, 0x800, true);
    head.setUint32(14, c, true); head.setUint32(18, data.length, true); head.setUint32(22, data.length, true); head.setUint16(26, name.length, true);
    parts.push(new Uint8Array(head.buffer), name, data);
    const cd = new DataView(new ArrayBuffer(46));
    cd.setUint32(0, 0x02014b50, true); cd.setUint16(4, 20, true); cd.setUint16(6, 20, true); cd.setUint16(8, 0x800, true);
    cd.setUint32(16, c, true); cd.setUint32(20, data.length, true); cd.setUint32(24, data.length, true); cd.setUint16(28, name.length, true);
    cd.setUint32(42, offset, true);
    central.push(new Uint8Array(cd.buffer), name);
    offset += 30 + name.length + data.length;
  }
  const size = central.reduce((n, x) => n + x.length, 0), count = central.length / 2;
  const end = new DataView(new ArrayBuffer(22));
  end.setUint32(0, 0x06054b50, true); end.setUint16(8, count, true); end.setUint16(10, count, true);
  end.setUint32(12, size, true); end.setUint32(16, offset, true);
  return new Blob([...parts, ...central, new Uint8Array(end.buffer)], { type: 'application/zip' });
}
