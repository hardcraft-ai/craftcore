// SPDX-License-Identifier: Apache-2.0
// node tests/rust.mjs CC [BOARD...]: the browser's Rust compiler with the bundles in the folder CC (tools/webrustc). Each board's
// own example is built, a mistake in it is told with its line, and a program of a board with Wi-Fi has the network. Then the IDE's lessons.
import fs from 'node:fs'; import zlib from 'node:zlib'; import assert from 'node:assert/strict';
import { createRequire } from 'node:module'; import os from 'node:os'; import path from 'node:path';
import { lessonsFor, solve } from '../console/ide/lessons.js';

const root = path.join(import.meta.dirname, '..'), [cc, ...only] = process.argv.slice(2);
// the worker's script is CommonJS here, and this folder's scripts are modules
const copy = path.join(fs.mkdtempSync(path.join(os.tmpdir(), 'webcc-')), 'webcc.cjs');
fs.copyFileSync(path.join(root, 'console/webcc.js'), copy);
const w = createRequire(import.meta.url)(copy);
const read = (n) => new Uint8Array(zlib.gunzipSync(fs.readFileSync(path.join(cc, n))));
const compilers = new Map();      // Arm's, and the ESP chips'
const compilerOf = async (name) => compilers.get(name) || compilers.set(name, await WebAssembly.compile(read(name))).get(name);

for (const board of JSON.parse(fs.readFileSync(path.join(cc, 'rust.json'))).filter((b) => !only.length || only.includes(b))) {
  const raw = read(board + '.rust.pack.gz'), bundle = w.unpack(raw, w.header(raw).meta.base.map(read));
  const compiler = await compilerOf(bundle.meta.compiler === 'esp' ? 'rustc-esp.wasm.gz' : 'rustc.wasm.gz');
  const main = new TextDecoder().decode(bundle.fs.get(bundle.meta.source));
  const build = async (text) => { const t = performance.now(), r = await w.buildRust(compiler, bundle, { 'main.rs': text }); return { ...r, s: ((performance.now() - t) / 1000).toFixed(1) }; };
  const good = await build(main);
  assert.ok(good.ok, `${board}: ${good.log}`);
  assert.equal(good.log.trim(), '', `${board}: warnings\n${good.log}`);
  if (bundle.meta.esp) assert.ok(good.fw.length === good.size + 96 && good.bin[bundle.meta.esp.app - good.base] === 0xe9 && good.bin[0] === 0xe9, board);      // the bootloader and the program
  else if (good.bin) assert.ok(good.bin.length === good.size && !!good.uf2 === (board === 'xiao_nrf52840'), board);      // as the C programs of these boards
  const wrong = await build(main.replace('led(!led_state())', 'led(!led_stat())'));
  assert.ok(!wrong.ok && /main\.rs:\d+:\d+: error: cannot find function `led_stat`|cannot find function `led_stat`/.test(wrong.log), wrong.log);
  let more = '';
  if (/^pico_w$|_net$|esp32/.test(board)) {
    const get = await build(fs.readFileSync(path.join(root, 'rust/craft/examples/get.rs'), 'utf8'));
    assert.ok(get.ok, get.log);
    more = `, get ${get.size} bytes`;
  }
  // the lessons of the IDE: each builds as it starts, or stops where it says, and its answer builds without a warning
  const steps = lessonsFor(board);
  for (const l of steps) {
    const start = fs.readFileSync(path.join(root, `console/ide/lessons/${l.id}.rs`), 'utf8'), a = await build(start);
    if (l.stops) assert.ok(!a.ok && a.log.includes(l.stops), `${board}, lesson ${l.id}: ${a.log}`);
    else assert.equal(a.log.trim(), '', `${board}, lesson ${l.id}: ${a.log}`);
    if (!l.answer.length) continue;
    const text = solve(l, start), b = await build(text);
    assert.ok(b.ok && !b.log.trim(), `${board}, the answer of ${l.id}: ${b.log}`);
    if (l.source) assert.ok(l.source(text) && !l.source(start), `${board}, lesson ${l.id}: its look at the text`);
  }
  more += `, ${steps.length} lessons`;
  console.log(`ok ${board}: ${good.size} bytes in ${good.s} s${more}`);
}
fs.rmSync(path.dirname(copy), { recursive: true });
