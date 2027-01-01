// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 Hardcraft
//
// Tests of the console's project layout (project.js) and device identification (identify.js), in Node: a project
// in memory stands for the browser's storage.   node tests/console.mjs
import assert from 'node:assert/strict';

globalThis.localStorage = (() => {
  const m = new Map();
  return { getItem: (k) => (m.has(k) ? m.get(k) : null), setItem: (k, v) => m.set(k, String(v)), removeItem: (k) => m.delete(k) };
})();
const prj = await import('../console/project.js');
const ident = await import('../console/identify.js');

function memory(name, init = {}) {
  const f = new Map(Object.entries(init));
  return {
    name, files: f,
    list: async () => [...f.keys()].sort(),
    read: async (p) => { if (!f.has(p)) throw new Error(`${p}: no such file`); return f.get(p); },
    bytes: async (p) => f.get(p),
    write: async (p, t) => { f.set(p, t); },
    remove: async (p) => { f.delete(p); },
    rename: async (a, b) => { f.set(b, f.get(a)); f.delete(a); },
  };
}

let n = 0;
const test = async (what, fn) => { await fn(); n++; console.log('ok', what); };

await test('a project in Rust: main.rs and its modules, and no C with them', async () => {
  const { files } = prj.layout('thermo', 'pico', 'fn main() {}\n', {}, true);
  assert.deepEqual(Object.keys(files).sort(), ['app/main.rs', 'builds/pico/build.toml', 'craft.toml']);
  const p = memory('thermo', { ...files, 'app/sensor.rs': 'S', 'app/old.c': 'C', 'lib/drv.rs': 'D' });
  assert.ok(prj.isRust(await p.list()));
  const { files: src, from } = await prj.sources(p, await p.list(), 'pico');
  assert.deepEqual(src, { 'main.rs': 'fn main() {}\n', 'sensor.rs': 'S', 'lib/drv.rs': 'D' });
  assert.equal(from['sensor.rs'], 'app/sensor.rs');
});
await test('the lessons: a right answer passes, a wrong one says why', async () => {
  const { LESSONS, check, solve } = await import('../console/ide/lessons.js');
  const by = (id) => LESSONS.find((l) => l.id === id), board = (...a) => async () => a.shift() ?? null;
  const light = by('light'), start = 'Timer::after_millis(1000) Timer::after_millis(1000)';
  assert.equal((await check(light, start, board())).ok, false);
  assert.equal((await check(light, solve(light, start), board())).ok, true);
  assert.equal(solve(light, 'nothing of it left'), null);
  assert.equal((await check(by('memory'), '', board('0', '0'))).ok, false);
  assert.equal((await check(by('memory'), '', board('4', '5'))).ok, true);
  assert.equal((await check(by('nothing'), '', board('77 F', '32 F'))).ok, false);
  assert.equal((await check(by('command'), '', board('error: unknown command, ++help lists them'))).ok, false);
  assert.match((await check(by('compiler'), '', board())).why, /did not answer/);
});
await test('Rust is coloured and loses none of its text', async () => {
  const { renderRust } = await import('../console/cedit.js');
  const text = 'fn a<\'x>(s: &\'x str) -> u8 { let c = \'<\'; r#"a " b"#; println!("&{}", 1_000u32); b\'\\n\' } // end';
  const h = renderRust(text);
  assert.equal(h.replace(/<[^>]+>/g, '').replaceAll('&lt;', '<').replaceAll('&gt;', '>').replaceAll('&amp;', '&'), text + '\n');
  assert.match(h, /c-fn c-def">a</);
  assert.match(h, /c-str">r#"a " b"#</);
  assert.match(h, /c-pp">'x</);
  assert.match(h, /c-mac">println</);
});
await test('a new project in the layout', async () => {
  const { files, build } = prj.layout('thermo', 'pico_w', 'int main(void){}\n', { 'wiring.toml': 'w', 'board_pins.h': 'h' });
  assert.equal(build, 'pico_w');
  assert.deepEqual(Object.keys(files).sort(), ['app/main.c', 'builds/pico_w/board_pins.h', 'builds/pico_w/build.toml', 'builds/pico_w/wiring.toml', 'craft.toml']);
  const p = memory('thermo', files);
  const d = await prj.describe(p);
  assert.equal(d.layout, 'project');
  assert.equal(d.name, 'thermo');
  assert.equal(d.version, '0.1.0');
  assert.deepEqual(d.builds.map((b) => [b.id, b.board]), [['pico_w', 'pico_w']]);
});

await test('the old layout is converted, nothing lost', async () => {
  const p = memory('old', {
    'craft.json': '{ "board": "maker_esp32" }\n', 'main.c': 'M', 'sensor.c': 'S', 'sensor.h': 'H', 'lib/drv.c': 'D',
    'wiring.toml': '[build]\npins_header = "pins.h"\n', 'pins.h': 'P', 'README.md': 'R',
  });
  assert.equal((await prj.describe(p)).layout, 'flat');
  const r = await prj.convert(p);
  assert.equal(r.build, 'maker_esp32');
  assert.deepEqual(await p.list(), ['README.md', 'app/main.c', 'app/sensor.c', 'app/sensor.h', 'builds/maker_esp32/build.toml',
    'builds/maker_esp32/pins.h', 'builds/maker_esp32/wiring.toml', 'craft.toml', 'lib/drv.c']);
  const d = await prj.describe(p);
  assert.deepEqual(d.builds.map((b) => b.board), ['maker_esp32']);
});

await test('a build is app/ and its own folder laid over each other, lib/ beside', async () => {
  const p = memory('x', {
    'craft.toml': prj.craftToml({ name: 'x' }), 'app/main.c': 'MAIN', 'app/pins.h': 'APP PINS', 'app/sub/a.c': 'A',
    'lib/sht4x.c': 'L', 'builds/b1/build.toml': 'board = "pico"\n', 'builds/b1/pins.h': 'B1 PINS', 'builds/b2/build.toml': 'board = "pico_w"\n',
    'notes.txt': 'n',
  });
  const r1 = await prj.sources(p, await p.list(), 'b1');
  assert.deepEqual(r1.files, { 'main.c': 'MAIN', 'pins.h': 'B1 PINS', 'sub/a.c': 'A', 'lib/sht4x.c': 'L' });
  assert.equal(r1.from['pins.h'], 'builds/b1/pins.h');
  assert.equal(r1.from['main.c'], 'app/main.c');
  const r2 = await prj.sources(p, await p.list(), 'b2', new Map([['app/main.c', 'EDITED']]));
  assert.equal(r2.files['main.c'], 'EDITED');
  assert.equal(r2.files['pins.h'], 'APP PINS');
});

await test('builds: added with names of their own, board set in build.toml', async () => {
  const p = memory('x', prj.layout('x', 'pico_w', 'M').files);
  const id = await prj.addBuild(p, await p.list(), 'pico_w');
  assert.equal(id, 'pico_w-2');
  await prj.setBoard(p, id, 'nucleo_g071rb');
  const d = await prj.describe(p);
  assert.deepEqual(d.builds.map((b) => [b.id, b.board]), [['pico_w', 'pico_w'], ['pico_w-2', 'nucleo_g071rb']]);
});

await test('++id is read', async () => {
  assert.deepEqual(ident.parseId('hello-6e7ecb, serial 680947E3CF70, fw-esp32 0.1.0'),
    { name: 'hello-6e7ecb', app: 'hello', serial: '680947E3CF70', fw: 'fw-esp32', version: '0.1.0' });
  assert.equal(ident.parseId('error: unknown'), null);
});

await test('a board is found from its port and its answer', async () => {
  // a Maker ESP32: its CH9102 bridge alone says it
  const ch = ident.fromPort({ usbVendorId: 0x1a86, usbProductId: 0x55d4 });
  assert.equal(ident.identify({ usb: ch }).board, 'maker_esp32');
  // a Nucleo's ST-LINK could be either Nucleo; craftcore's answer tells which
  const st = ident.fromPort({ usbVendorId: 0x0483, usbProductId: 0x374b });
  assert.equal(ident.identify({ usb: st }).board, null);
  assert.deepEqual(ident.identify({ usb: st }).boards, ['nucleo_g071rb', 'nucleo_h563zi', 'nucleo_h563zi_net', 'nucleo_wba55cg', 'nucleo_wl33cc1']);
  assert.equal(ident.identify({ usb: st, id: ident.parseId('hello-1a2b3c, serial 0033001D3232, fw-stm32g0 0.1.0') }).board, 'nucleo_g071rb');
  // a Pico: which of the five is asked once, then known by its serial number
  const pico = ident.fromPort({ usbVendorId: 0x2e8a, usbProductId: 0x000a });
  const id = ident.parseId('hello-aa11bb, serial E665385447347D38, fw-pico 0.1.0');
  assert.equal(ident.identify({ usb: pico, id }).board, null);
  ident.remember(id.serial, { board: 'pico_w' });
  assert.equal(ident.identify({ usb: pico, id }).board, 'pico_w');
  // a program that says which board it was made for: that one is named, and the others stay possible
  const tiny = ident.parseId('hello-cc33dd, serial E661000000000001, fw-pico 0.2.0 (tiny2040)');
  assert.equal(tiny.version, '0.2.0'); assert.equal(tiny.target, 'tiny2040');
  const guess = ident.identify({ usb: pico, id: tiny });
  assert.equal(guess.named, 'tiny2040'); assert.equal(guess.board, null); assert.equal(guess.boards.length, 5);
  // the user's own word goes before the program's
  assert.equal(ident.identify({ usb: pico, id: { ...id, target: 'pico' } }).board, 'pico_w');
  assert.equal(ident.identify({ usb: pico, id: { ...id, target: 'pico' } }).named, null);
  assert.equal(ident.identify({ usb: pico, id: { ...tiny, target: 'esp32' } }).named, null);
  // a port the page does not know: no guess
  const odd = ident.fromPort({ usbVendorId: 0x1234, usbProductId: 1 });
  assert.equal(ident.identify({ usb: odd }).board, null);
});

await test('a device has a name of its own', async () => {
  assert.equal(ident.nextName('pico_w'), 'pico-w-1');
  ident.remember('AA01', { board: 'pico_w', name: 'pico-w-1' });
  assert.equal(ident.nextName('pico_w'), 'pico-w-2');
  assert.equal(ident.named(' Pico-W-1 '), 'AA01');
  assert.equal(ident.named('other'), null);
  ident.remember('AA01', { project: 'b:x' });
  assert.equal(ident.recall('AA01').name, 'pico-w-1');
  // the registry is the console's: its fields are left as they are, and it finds what it needs
  const at = () => JSON.parse(localStorage.getItem('craft-registry'));
  const r = at(); r.devices.BB02 = { name: 'hello-1', serial: 'BB02', board: 'Raspberry Pi Pico W', nick: 'attic', use: 'lent' }; r.usb.push('2e8a:000a');
  localStorage.setItem('craft-registry', JSON.stringify(r));
  assert.equal(ident.recall('BB02').name, 'attic');
  ident.remember('BB02', { board: 'pico_w' });
  assert.equal(at().devices.BB02.use, 'lent'); assert.equal(at().devices.BB02.board, 'Raspberry Pi Pico W'); assert.deepEqual(at().usb, ['2e8a:000a']);
  assert.ok(Object.values(at().devices).every((d) => d.name));
  // the IDE's own list of before is brought along once
  localStorage.setItem('craft-ide.devices', JSON.stringify({ CC03: { board: 'pico', project: 'b:y', seen: '2026-12-20' } }));
  assert.equal(ident.recall('CC03').board, 'pico'); assert.equal(localStorage.getItem('craft-ide.devices'), null);
  ident.forget('CC03'); assert.equal(ident.recall('CC03'), null);
});

await test('every board of the IDE is known by a port and by a program', async () => {
  const { readFileSync } = await import('node:fs');
  const page = readFileSync(new URL('../console/ide/index.html', import.meta.url), 'utf8');
  const list = page.slice(page.indexOf('const BOARDS = ['), page.indexOf('\n];', page.indexOf('const BOARDS = [')));
  const ids = [...list.matchAll(/\{ id: '([a-z0-9_]+)'/g)].map((m) => m[1]);
  assert.ok(ids.length > 20);
  const { ports, programs } = ident.known();
  assert.deepEqual(ids.filter((b) => !ports.includes(b)), []);
  assert.deepEqual(ids.filter((b) => !programs.includes(b)), []);
});

console.log(`${n} tests passed`);

// ide.hardcraft.ai serves the IDE's page at its root and console/ beside it, so the page asks for its files through '../'
{
  const page = (await import('node:fs')).readFileSync(new URL('../console/ide/index.html', import.meta.url), 'utf8');
  const near = [...page.matchAll(/(?:from|import\()\s*['"](\.\/[^'"]+)['"]/g)].map((m) => m[1]);
  if (near.length) throw new Error('the IDE imports next to itself, which its own address does not serve: ' + near.join(', '));
  console.log('the IDE\'s imports work at its own address too');
}
