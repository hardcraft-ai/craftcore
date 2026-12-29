// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 Hardcraft
//
// The layout of a project: one program, built for one or more pieces of hardware.
//
//   craft.toml                 the project: [project] name, version, what it is
//   app/                       the program, the same on every build (main.c, more .c and .h, folders; or, in Rust,
//                              main.rs and its modules)
//   lib/                       drivers and other code, kept by their path (#include "lib/sht4x.h")
//   modules/<id>/module.toml   the project's own modules and boards, read before ModuleCraft's
//   builds/<build>/build.toml  one way to make the device: board = "pico_w"
//   builds/<build>/wiring.toml the modules wired to that board, and board_pins.h made from it
//   builds/<build>/*.c, *.h    code of that build only (it takes the place of a file of app/ with the same name)
//
// A build is compiled from app/ and builds/<build>/ laid over each other in one folder, with lib/ beside them, so the
// program includes "board_pins.h" and "lib/x.h" whatever the build.
//
// A project made before this layout (files at the top, craft.json with the board) is converted by convert(): the
// program goes to app/, the wiring to builds/<board>/, and craft.json becomes craft.toml and build.toml.
//
//   const d = await describe(p)          // { layout: 'project' | 'flat' | 'empty', name, version, builds: [{ id, board }] }
//   const { files, from } = await sources(p, d, build, edited)   // what the compiler gets, and each file's own path
//   await convert(p) ; await addBuild(p, id, board) ; layout(name, board, mainC, more) -> files of a new project

import { parseToml } from './wiring.js';

const q = (s) => JSON.stringify(String(s));
export const CRAFT = 'craft.toml';
export const buildDir = (id) => `builds/${id}/`;
export const buildFile = (id) => `builds/${id}/build.toml`;
export const wiringFile = (id) => `builds/${id}/wiring.toml`;
const SOURCE = /\.(c|h)$/i, RUST = /\.rs$/i;
// The language of a project: Rust when its program is a main.rs
export const isRust = (list) => list.includes('app/main.rs');

export function craftToml({ name, version = '0.1.0', what = '' }) {
  return `# The project: one program (app/), built for each piece of hardware in builds/\n[project]\nname = ${q(name)}\nversion = ${q(version)}\n` +
    (what ? `what = ${q(what)}\n` : '');
}
export function buildToml({ board, what = '' }) {
  return `# One way to make the device: the board, and the modules wired to it in wiring.toml\nboard = ${q(board)}\n` + (what ? `what = ${q(what)}\n` : '');
}

// A build's name from a board's: the board's id, made unique among the builds there are
export function buildName(board, taken = []) {
  let id = board.replace(/[^a-z0-9_-]+/gi, '-').toLowerCase(), n = 2;
  const base = id;
  while (taken.includes(id)) id = `${base}-${n++}`;
  return id;
}

// What the project is. list: its files (p.list()), read: (path) -> text as the editor has it
export async function describe(p, list, read = (x) => p.read(x)) {
  list ??= await p.list();
  if (list.includes(CRAFT)) {
    let meta = {};
    try { meta = parseToml(await read(CRAFT), CRAFT).project || {}; } catch (e) { meta = { error: e.message }; }
    const builds = [];
    for (const f of list) {
      const m = f.match(/^builds\/([^/]+)\/build\.toml$/);
      if (!m) continue;
      let b = {};
      try { b = parseToml(await read(f), f); } catch (e) { b = { error: e.message }; }
      builds.push({ id: m[1], board: b.board || '', what: b.what || '', error: b.error });
    }
    builds.sort((a, b) => a.id.localeCompare(b.id));
    return { layout: 'project', name: meta.name || p.name, version: meta.version || '0.1.0', what: meta.what || '', error: meta.error, builds };
  }
  if (!list.length) return { layout: 'empty', name: p.name, builds: [] };
  return { layout: 'flat', name: p.name, builds: [] };
}

// The files the compiler gets for one build: { 'main.c': text, 'board_pins.h': text, 'lib/x.c': text, … }, and
// from: the project's path of each, to take an error back to the file it is in.
// edited: Map path -> text of the files open in the editor (changes not saved yet)
export async function sources(p, list, build, edited = new Map()) {
  const text = async (path) => (edited.has(path) ? edited.get(path) : p.read(path));
  const names = [...new Set([...list, ...edited.keys()])], all = names.filter((x) => (isRust(names) ? RUST : SOURCE).test(x));
  const files = {}, from = {};
  const put = async (name, path) => { files[name] = await text(path); from[name] = path; };
  for (const f of all) if (f.startsWith('app/')) await put(f.slice(4), f);
  for (const f of all) if (f.startsWith('lib/')) await put(f, f);
  const dir = buildDir(build);
  for (const f of all) if (f.startsWith(dir)) await put(f.slice(dir.length), f);   // a build's own file wins
  return { files, from };
}

// A new project's files, in the layout
export function layout(name, board, main, more = {}, rust = false) {
  const b = buildName(board);
  const files = { [CRAFT]: craftToml({ name }), [rust ? 'app/main.rs' : 'app/main.c']: main, [buildFile(b)]: buildToml({ board }) };
  for (const [path, t] of Object.entries(more)) files[buildDir(b) + path] = t;   // wiring.toml, board_pins.h
  return { files, build: b };
}

export async function addBuild(p, list, board, what = '') {
  const taken = list.map((f) => f.match(/^builds\/([^/]+)\//)?.[1]).filter(Boolean);
  const id = buildName(board, taken);
  await p.write(buildFile(id), buildToml({ board, what }));
  return id;
}

export async function setBoard(p, build, board, read = (x) => p.read(x)) {
  let t = '';
  try { t = await read(buildFile(build)); } catch {}
  const line = `board = ${q(board)}`;
  t = /^board\s*=.*$/m.test(t) ? t.replace(/^board\s*=.*$/m, line) : t ? `${line}\n${t}` : buildToml({ board });
  await p.write(buildFile(build), t);
  return t;
}

// A project in the old layout into this one. The files move; nothing is lost: what is not the program's source or
// its wiring stays where it is. Returns the build made.
export async function convert(p, list) {
  list ??= await p.list();
  let s = {};
  try { s = JSON.parse(await p.read('craft.json')); } catch {}
  const board = s.board || 'pico_w';
  const id = buildName(board);
  const moves = [];
  let header = 'board_pins.h';
  if (list.includes('wiring.toml')) {
    try { header = parseToml(await p.read('wiring.toml')).build?.pins_header || header; } catch {}
    moves.push(['wiring.toml', buildDir(id) + 'wiring.toml']);
  }
  for (const f of list) {
    if (f === header && list.includes('wiring.toml')) moves.push([f, buildDir(id) + f]);
    else if (SOURCE.test(f) && !/^(app|lib|builds|modules)\//.test(f)) moves.push([f, 'app/' + f]);
  }
  await p.write(CRAFT, craftToml({ name: p.name }));
  await p.write(buildFile(id), buildToml({ board }));
  for (const [a, b] of moves) await p.rename(a, b);
  if (list.includes('craft.json')) await p.remove('craft.json');
  return { build: id, moved: moves.length };
}
