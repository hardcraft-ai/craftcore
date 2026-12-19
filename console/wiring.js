// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 Hardcraft
//
// Hardcraft wiring in the browser: the same wiring.toml as wiring/wiring.py reads (see wiring/README.md), drawn as
// the same wiring map, checked the same way, and the controller's pins written out as board_pins.h. On top of that
// it wires a module on by itself: it picks free controller pins so that the module's wires run side by side, and
// writes the part and its nets into wiring.toml as text (the file's own comments and order stay).
//
//   const w = await wiring.load(text, { module })     // module(id) -> module data (ModuleCraft, or the project's own)
//   w.svg, w.header, w.checks = { errors, warnings, infos }, w.table (Markdown)
//   text = wiring.add(text, w, moduleData, { label })   // the module wired on
//   text = wiring.remove(text, partId)                  // a part and every net to it taken away
//   text = wiring.start(controllerModuleId, { title })  // a new wiring.toml with only the controller

export const VERSION = '1';
// Where modules come from: ModuleCraft, or an organisation's own registry of the same form (set in this browser)
export const MODULECRAFT = (typeof localStorage !== 'undefined' && localStorage.getItem('craftcore.modulecraft')) || 'https://modulecraft.hardcraft.ai';

// The controller module of each board the IDE builds for, where ModuleCraft has one
export const CONTROLLER = { pico: 'raspberrypi-pico', pico_w: 'raspberrypi-pico-w', nrf52dk: 'nordic-nrf52-dk' };

// Ready-made sets to start a project from: the controller, then the modules wired on one by one
export const TEMPLATES = [
  { id: 'ir-display', title: 'Infrared remote with a display', boards: ['pico', 'pico_w'],
    what: 'IR transmitter, IR receiver and a 0.96" OLED',
    modules: [['hardcraft-ir-tx', 'IR out'], ['vishay-tsop38238', 'IR in'], ['unbranded-ssd1306-096', 'Display']] },
  { id: 'climate', title: 'Room climate', boards: ['pico', 'pico_w'],
    what: 'temperature, humidity, pressure and light',
    modules: [['seeed-grove-sht40', 'SHT40'], ['gy-bme280', 'BME280'], ['adafruit-bh1750', 'BH1750']] },
  { id: 'presence', title: 'Presence and light', boards: ['pico', 'pico_w'],
    what: 'mm-wave radar and a light sensor',
    modules: [['hilink-ld2410c', 'Radar'], ['adafruit-bh1750', 'BH1750']] },
];

// ------------------------------------------------------------------------------------------------ TOML (a subset)
// Enough TOML for wiring.toml and module.toml: tables, arrays of tables, dotted keys, strings, numbers, booleans,
// arrays over several lines, inline tables, comments.
export function parseToml(src, name = 'wiring.toml') {
  const root = {}, n = src.length;
  let cur = root, i = 0;
  const fail = (m) => { throw new Error(`${name} line ${src.slice(0, i).split('\n').length}: ${m}`); };
  const ws = () => { while (i < n && (src[i] === ' ' || src[i] === '\t')) i++; };
  const comment = () => { if (src[i] === '#') while (i < n && src[i] !== '\n') i++; };
  const wsnl = () => { for (;;) { ws(); comment(); if (src[i] === '\n' || src[i] === '\r') { i++; continue; } return; } };
  function str() {
    const q = src[i];
    if (src.startsWith(q.repeat(3), i)) {
      i += 3; if (src[i] === '\n') i++;
      const end = src.indexOf(q.repeat(3), i); if (end < 0) fail('a string is not closed');
      const s = src.slice(i, end); i = end + 3; return s;
    }
    i++; let s = '';
    while (src[i] !== q) {
      if (i >= n || src[i] === '\n') fail('a string ends at the line end');
      if (q === '"' && src[i] === '\\') {
        const c = src[++i];
        if (c === 'u' || c === 'U') { const k = c === 'u' ? 4 : 8; s += String.fromCodePoint(parseInt(src.substr(i + 1, k), 16)); i += k + 1; continue; }
        s += { n: '\n', t: '\t', r: '\r', b: '\b', f: '\f', '"': '"', '\\': '\\' }[c] ?? c; i++; continue;
      }
      s += src[i++];
    }
    i++; return s;
  }
  function key() {
    ws();
    if (src[i] === '"' || src[i] === "'") return str();
    const m = /^[A-Za-z0-9_-]+/.exec(src.slice(i, i + 200)); if (!m) fail('a key expected');
    i += m[0].length; return m[0];
  }
  function dotted() { const ks = [key()]; ws(); while (src[i] === '.') { i++; ks.push(key()); ws(); } return ks; }
  const put = (o, ks, v) => { let x = o; for (const k of ks.slice(0, -1)) x = (x[k] ??= {}); if (ks.at(-1) in x) fail(`${ks.join('.')} twice`); x[ks.at(-1)] = v; };
  function value() {
    ws();
    const c = src[i];
    if (c === '"' || c === "'") return str();
    if (c === '[') {
      i++; const a = [];
      for (;;) { wsnl(); if (src[i] === ']') { i++; return a; } a.push(value()); wsnl(); if (src[i] === ',') { i++; continue; } if (src[i] === ']') { i++; return a; } fail('"," or "]" expected'); }
    }
    if (c === '{') {
      i++; const o = {}; ws(); if (src[i] === '}') { i++; return o; }
      for (;;) { const ks = dotted(); ws(); if (src[i] !== '=') fail('"=" expected'); i++; put(o, ks, value()); ws(); if (src[i] === ',') { i++; continue; } if (src[i] === '}') { i++; return o; } fail('"," or "}" expected'); }
    }
    const m = /^(true|false|[+-]?(inf|nan)|[+-]?0x[0-9a-fA-F_]+|[+-]?[0-9_]+(\.[0-9_]+)?([eE][+-]?[0-9_]+)?)/.exec(src.slice(i, i + 64));
    if (!m) fail('a value expected');
    i += m[0].length;
    const t = m[0].replace(/_/g, '');
    if (t === 'true' || t === 'false') return t === 'true';
    if (/0x/i.test(t)) return parseInt(t, 16);
    return Number(t.replace(/inf/, 'Infinity').replace(/nan/, 'NaN'));
  }
  for (;;) {
    wsnl();
    if (i >= n) return root;
    if (src[i] === '[') {
      const arr = src[i + 1] === '['; i += arr ? 2 : 1;
      const ks = dotted(); ws();
      if (src[i] !== ']' || (arr && src[i + 1] !== ']')) fail('"]" expected');
      i += arr ? 2 : 1;
      let x = root;
      for (const k of ks.slice(0, -1)) { x = (x[k] ??= {}); if (Array.isArray(x)) x = x.at(-1); }
      const last = ks.at(-1);
      if (arr) { (x[last] ??= []).push((cur = {})); } else { cur = (x[last] ??= {}); }
    } else {
      const ks = dotted(); ws();
      if (src[i] !== '=') fail('"=" expected');
      i++; put(cur, ks, value());
    }
    ws(); comment();
    if (i < n && src[i] !== '\n' && src[i] !== '\r') fail('the line goes on after the value');
  }
}
const tomlStr = (s) => JSON.stringify(String(s));

// ------------------------------------------------------------------------------------------------ the data
// The colours of a rainbow jumper ribbon, each with one meaning
export const WIRE = {
  brown: '#8a5a2b', red: '#d7263d', orange: '#f08a24', yellow: '#efbe1d', green: '#24945a',
  blue: '#2f6fdf', purple: '#8e44ad', grey: '#8d949b', white: '#ffffff', black: '#22262b',
};
export const KIND_WIRE = { '5v': 'red', '3v3': 'orange', gnd: 'black', clock: 'yellow', data: 'blue', tx: 'green',
  rx: 'white', out: 'purple', in: 'grey', select: 'brown' };
const KIND_TEXT = { '5v': '5 V', '3v3': '3.3 V', gnd: 'ground', clock: 'clock', data: 'two-way data',
  tx: 'out of the controller', rx: 'into the controller', out: 'output', in: 'input', select: 'select / word clock' };
const PAPER = '#f7f3ea', INK = '#22262b', FAINT = '#8b8578';
const SANS = "'Inter','Helvetica Neue',Helvetica,Arial,sans-serif";
const MONO = "'JetBrains Mono','SF Mono',Menlo,Consolas,monospace";
const S = 7.0, P = 2.54 * S, LANE = 15, CARD_H = 124;

// A module as wiring needs it: its pins in order, each with its connector's facts
export function prepare(m) {
  if (m._pins) return m;
  m._pins = (m.connector || []).flatMap((c) => c.pins.map((p) => ({ ...p, connector: c.name, cable: !!c.cable,
    ctype: c.type || 'header', edge: c.edge })));
  return m;
}

// Modules come from ModuleCraft unless the project has its own (modules/ID/module.toml in it)
const cache = new Map();
export async function moduleFrom(id, { read } = {}) {
  if (read) {
    for (const f of [`modules/${id}/module.toml`, `modules/${id}.toml`]) {
      let text = null;
      try { text = await read(f); } catch {}
      if (text != null) return prepare(parseToml(text, f));
    }
  }
  if (!cache.has(id)) {
    cache.set(id, fetch(`${MODULECRAFT}/modules/${encodeURIComponent(id)}/module.json`).then((r) => {
      if (!r.ok) throw new Error(`module ${id}: not in ModuleCraft (${r.status})`);
      return r.json();
    }).catch((e) => { cache.delete(id); throw e; }));
  }
  return prepare(structuredClone(await cache.get(id)));
}
let index = null;
export async function catalogue() {
  index ??= fetch(`${MODULECRAFT}/modules.json`).then((r) => r.json()).catch((e) => { index = null; throw e; });
  return (await index).modules;
}

function netKind(net) {
  if (net.kind) return net.kind;
  const fn = (net.fn || '').toLowerCase();
  if (fn.endsWith('.tx')) return 'tx';
  if (fn.endsWith('.rx')) return 'rx';
  if (fn.endsWith('.scl') || fn.endsWith('.sck')) return 'clock';
  if (fn.endsWith('.sda')) return 'data';
  if (fn.startsWith('pwm')) return 'out';
  const n = net.name.toUpperCase();
  if (n.includes('GND')) return 'gnd';
  if (['3V3', '+3V3', '3.3V', 'VDD'].includes(n)) return '3v3';
  if (['5V', '+5V', 'VBUS', 'VSYS', 'VIN'].includes(n)) return '5v';
  if (/SCL|SCK|BCLK|CLK/.test(n)) return 'clock';
  if (/SDA|DQ|1WIRE|DIO/.test(n)) return 'data';
  if (/(_TX|MOSI|TXD)$/.test(n)) return 'tx';
  if (/(_RX|MISO|RXD)$/.test(n)) return 'rx';
  if (/LRCL|WS|CS|SEL|ADDR/.test(n)) return 'select';
  if (/PWM|LED|IR_TX|DRIVE/.test(n)) return 'out';
  return 'in';
}
function netWire(net) {
  if (net.ends.length === 2) for (const [, q] of net.ends) if (q.cable && q.wire) return [q.wire, q.ctype];
  return [net.wire, null];
}
const nameOf = (p) => p.label || p.m.name;

// Reads a wiring.toml and its modules: { build, parts, ctrl, nets }
export async function resolve(text, { module = moduleFrom } = {}) {
  const build = parseToml(text);
  const parts = {};
  for (const [pid, p] of Object.entries(build.part || {})) {
    if (!p.module) throw new Error(`part ${pid}: no module`);
    parts[pid] = { ...p, id: pid, m: await module(p.module) };
  }
  const ctrl = build.controller || Object.keys(parts).find((k) => parts[k].m.controller);
  if (!ctrl || !parts[ctrl]) throw new Error(ctrl ? `controller ${ctrl} is not among the parts` : 'no controller among the parts');
  const nets = [];
  for (const net of build.net || []) {
    const ends = [];
    for (const ref of net.pins || []) {
      const dot = ref.indexOf('.'), pid = ref.slice(0, dot), pin = ref.slice(dot + 1);
      if (!parts[pid]) throw new Error(`net ${net.name}: no part ${pid}`);
      const pins = parts[pid].m._pins;
      let hit = pins.filter((q) => String(q.n) === pin);
      if (!hit.length) hit = pins.filter((q) => q.name.toUpperCase() === pin.toUpperCase());
      if (!hit.length) throw new Error(`net ${net.name}: ${parts[pid].m.name} has no pin ${pin}`);
      if (hit.length > 1) throw new Error(`net ${net.name}: ${pid}.${pin} is ${hit.length} pins (${hit.map((q) => q.n).join(', ')}): name one by its number`);
      ends.push([pid, hit[0]]);
    }
    const kind = netKind(net);
    if (!KIND_WIRE[kind]) throw new Error(`net ${net.name}: kind ${kind} (one of ${Object.keys(KIND_WIRE).join(', ')})`);
    const x = { ...net, ends, kind, wire: KIND_WIRE[kind] };
    [x.colour_name, x.cable] = netWire(x);
    nets.push(x);
  }
  return { build, parts, ctrl, nets };
}

// ------------------------------------------------------------------------------------------------ checks
// A net's voltage: the controller pin's own, or, for a pin driven high, the controller's logic level (cio). The kind
// '3v3' is the controller's low supply, whatever its voltage (3.0 V on an nRF52 DK).
function voltsOf(net, ctrl, cio = 3.3) {
  for (const [pid, q] of net.ends) if (pid === ctrl && q.volts) return q.volts;
  return { '5v': 5.0, '3v3': cio }[net.kind];
}
export function check({ parts, ctrl, nets }) {
  const errors = [], warnings = [], infos = [];
  const used = new Map(), key = (pid, q) => `${pid}\u0000${q.n}`;
  for (const net of nets) for (const [pid, q] of net.ends) {
    const k = key(pid, q);
    if (used.has(k)) errors.push(`${parts[pid].m.name} pin ${q.n} ${q.name} is on ${used.get(k)} and ${net.name}`);
    used.set(k, net.name);
  }
  const cm = parts[ctrl].m, ctrlIo = cm.io ?? 3.3, supplyOf = {};
  for (const net of nets) {
    const v = voltsOf(net, ctrl, ctrlIo);
    for (const [pid, q] of net.ends) {
      if (pid === ctrl) {
        if (net.fn && !(q.fn || []).includes(net.fn)) errors.push(`${net.name}: ${q.name} cannot be ${net.fn} (it can be ${(q.fn || []).join(', ') || 'nothing'})`);
        continue;
      }
      const m = parts[pid].m;
      if (q.kind === 'supply') {
        const src = net.ends.find(([e]) => e === ctrl)?.[1];
        const ma = m.supply_ma ?? 5;
        if (src && src.kind === 'io' && ma > 12) errors.push(`${m.name} draws about ${ma} mA, more than a GPIO pin gives (12 mA)`);
        const [lo, hi] = m.supply || [0, 99];
        if (v == null) warnings.push(`${net.name} feeds ${m.name} but its voltage is unknown`);
        else if (!(lo <= v && v <= hi)) errors.push(`${m.name} takes ${lo}-${hi} V but ${net.name} is ${v} V`);
        else supplyOf[pid] = v;
      }
      if (q.kind === 'ground' && net.kind !== 'gnd') errors.push(`${m.name} ${q.name} is a ground pin on ${net.name}`);
    }
  }
  for (const [pid, p] of Object.entries(parts)) {
    if (pid === ctrl) continue;
    const m = p.m;
    let io = m.io ?? 3.3;
    if (io === 'supply') io = supplyOf[pid];
    // A board with a supply of its own (own_supply = true: its USB) needs no supply wire, only a ground; and one of
    // its ground pins wired is enough, they are one ground on the board
    const own = !!p.own_supply;
    const grounded = m._pins.some((q) => q.kind === 'ground' && used.has(key(pid, q)));
    for (const q of m._pins) {
      if (!used.has(key(pid, q))) {
        if ((q.kind === 'supply' && own) || (q.kind === 'ground' && grounded)) infos.push(`${m.name} ${q.name} is left open`);
        else if (q.kind === 'supply' || q.kind === 'ground') errors.push(`${m.name} ${q.name} is not connected`);
        else if (q.kind !== 'nc') infos.push(`${m.name} ${q.name} is left open`);
      } else if (q.kind !== 'supply' && q.kind !== 'ground' && io && io > ctrlIo + 0.3) {
        warnings.push(`${m.name} ${q.name} works at ${io} V logic, the controller at ${ctrlIo} V`);
      }
    }
    if ((m.verified || 'no') === 'no') warnings.push(`${nameOf(p)}: pin order not checked against a real module (${m.verified_note || 'no source'}). Check the print, then set verified`);
  }
  for (const net of nets) for (const [pid, q] of net.ends) {
    if (pid === ctrl && q.max_ma) {
      const ma = net.ends.filter(([e, qq]) => e !== ctrl && qq.kind === 'supply').reduce((s, [e]) => s + (parts[e].m.supply_ma ?? 5), 0);
      (ma > q.max_ma ? warnings : infos).push(`${net.name}: about ${ma} mA of ${q.max_ma} mA the controller's ${q.name} gives`);
    }
  }
  for (const net of nets) {
    if (net.kind === 'data' && (net.fn || net.name.toLowerCase()).includes('i2c')) {
      const seen = {};
      for (const [pid] of net.ends) for (const a of (parts[pid].m.i2c || []).slice(0, 1)) {
        if (seen[a]) errors.push(`${net.name}: ${seen[a]} and ${parts[pid].m.name} both answer at ${a}`);
        seen[a] = parts[pid].m.name;
      }
    }
  }
  return { errors, warnings, infos };
}

// ------------------------------------------------------------------------------------------------ drawing
const esc = (s) => String(s).replace(/[&<>"]/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' })[c]);
const f1 = (v) => v.toFixed(1);
function t(x, y, s, size = 11, w = 400, fill = INK, anchor = 'start', font = SANS, rot = null, extra = '') {
  const tr = rot != null ? ` transform="rotate(${rot} ${f1(x)} ${f1(y)})"` : '';
  return `<text x="${f1(x)}" y="${f1(y)}" font-family="${font}" font-size="${size}" font-weight="${w}" fill="${fill}" text-anchor="${anchor}"${tr}${extra}>${esc(s)}</text>`;
}
function rounded(pts, r = 8) {
  let d = `M${f1(pts[0][0])},${f1(pts[0][1])}`;
  for (let i = 1; i < pts.length - 1; i++) {
    const [x0, y0] = pts[i - 1], [x1, y1] = pts[i], [x2, y2] = pts[i + 1];
    const l1 = Math.abs(x1 - x0) + Math.abs(y1 - y0), l2 = Math.abs(x2 - x1) + Math.abs(y2 - y1);
    const rr = Math.min(r, l1 / 2, l2 / 2);
    const ax = x1 - (x1 - x0) / (l1 || 1) * rr, ay = y1 - (y1 - y0) / (l1 || 1) * rr;
    const bx = x1 + (x2 - x1) / (l2 || 1) * rr, by = y1 + (y2 - y1) / (l2 || 1) * rr;
    d += ` L${f1(ax)},${f1(ay)} Q${f1(x1)},${f1(y1)} ${f1(bx)},${f1(by)}`;
  }
  return d + ` L${f1(pts.at(-1)[0])},${f1(pts.at(-1)[1])}`;
}
function stroke(d, colour, under = PAPER, cls = '') {
  const c = cls ? ` class="${cls}"` : '';
  let out = `<path${c} d="${d}" fill="none" stroke="${under}" stroke-width="11" stroke-linecap="round" stroke-linejoin="round"/>`;
  if (colour === WIRE.white) {
    out += `<path${c} d="${d}" fill="none" stroke="#8d949b" stroke-width="7" stroke-linecap="round" stroke-linejoin="round"/>`;
    return out + `<path${c} d="${d}" fill="none" stroke="#ffffff" stroke-width="4.2" stroke-linecap="round" stroke-linejoin="round"/>`;
  }
  return out + `<path${c} d="${d}" fill="none" stroke="${colour}" stroke-width="5.5" stroke-linecap="round" stroke-linejoin="round"/>`;
}
function station(x, y, colour, big = false) {
  const ring = colour === WIRE.white ? '#8d949b' : colour;
  return `<circle cx="${f1(x)}" cy="${f1(y)}" r="${big ? 5.5 : 4.2}" fill="#fff" stroke="${ring}" stroke-width="${big ? 3 : 2.6}"/>`;
}
function drawController(m, x0, y0, used, netcol) {
  const w = m.size[0] * S, h = m.size[1] * S;
  const o = [`<g class="controller">`,
    `<rect x="${f1(x0)}" y="${f1(y0)}" width="${f1(w)}" height="${f1(h)}" rx="7" fill="${m.colour || '#1d6b45'}"/>`,
    `<rect x="${f1(x0 + 3)}" y="${f1(y0 + 3)}" width="${f1(w - 6)}" height="${f1(h - 6)}" rx="5" fill="none" stroke="#ffffff" stroke-opacity=".12"/>`];
  o.push(`<rect x="${f1(x0 - 20)}" y="${f1(y0 + h / 2 - 28)}" width="26" height="56" rx="3" fill="#c9ccd1" stroke="#9aa0a6"/>`);
  o.push(t(x0 - 4, y0 + h / 2 + 3.5, 'USB', 9, 700, '#4b5157', 'middle', SANS, -90));
  const cy0 = y0 + h / 2;
  o.push(`<rect x="${f1(x0 + 0.40 * w)}" y="${f1(cy0 - 13)}" width="48" height="26" rx="2" fill="#17191c"/>`);
  o.push(t(x0 + 0.40 * w + 24, cy0 + 3.5, m.chip || 'RP2040', 8.5, 700, '#9aa0a6', 'middle', MONO));
  o.push(`<rect x="${f1(x0 + 0.60 * w)}" y="${f1(cy0 - 13)}" width="70" height="26" rx="3" fill="#d6d9dd" stroke="#a7adb3"/>`);
  o.push(t(x0 + 0.60 * w + 35, cy0 + 4.5, m.name, 11, 800, '#5c636a', 'middle'));
  const pos = {};
  for (const c of m.connector || []) {
    const pins = c.pins, top = (c.edge || 'top') === 'top', span = (pins.length - 1) * P;
    const cy = y0 + (top ? 1.61 * S : h - 1.61 * S);
    pins.forEach((q, i) => {
      const cx = x0 + (w - span) / 2 + i * P;
      pos[q.n] = [cx, cy];
      const on = used.has(q.n);
      o.push(`<circle cx="${f1(cx)}" cy="${f1(cy)}" r="4.6" fill="#d9b44a"/><circle cx="${f1(cx)}" cy="${f1(cy)}" r="2" fill="#5c4a14"/>`);
      o.push(`<g class="cpin" data-pin="${q.n}">` + t(cx + 3.5, cy + (top ? 11 : -11), `${q.n} ${q.name}`, on ? 8.6 : 8, on ? 700 : 400, '#ffffff',
        top ? 'end' : 'start', MONO, -90, on ? '' : ' fill-opacity=".45"') + '</g>');
    });
  }
  o.push('</g>');
  return [o.join(''), pos];
}
const cardWidth = (m) => (isBoard(m) ? m.size[0] * S : Math.max(m._pins.length * P + 30, 132));
function fit(s, px, size) { const n = Math.floor(px / (size * 0.58)); return s.length <= n ? s : s.slice(0, Math.max(1, n - 1)).replace(/[ ,·]+$/, '') + '…'; }
export function cardPins(m, below) {
  // a connector whose pin 1 is at the right runs backwards; a card below the controller is turned round
  const pins = [...m._pins];
  if ((m.connector || []).some((c) => c.dir === '-x')) pins.reverse();
  return below ? pins.reverse() : pins;
}
const pinDx = (m, i) => (cardWidth(m) - (m._pins.length - 1) * P) / 2 + i * P;
// A board with a row of pins along each long edge (a Pico, a LoRa-E5 mini) is drawn as it is, to the controller's
// scale, and not as a card with all its pins in one row
function isBoard(m) {
  const conns = m.connector || [], edges = conns.map((c) => c.edge);
  return edges.includes('top') && edges.includes('bottom') && conns.every((c) => ['x', '-x'].includes(c.dir || 'x'));
}
const cardH = (m) => (isBoard(m) ? m.size[1] * S : CARD_H);
// The row with the wires (m._near, set when the sides are known) faces the controller: the board is turned half a
// turn when that is not the row at that edge already
function boardFlipped(m, below) {
  const near = m._near || (below ? 'top' : 'bottom');
  return (near === 'top') !== below;
}
// A board's pins where they are on its card: [pin, x, y, near], x and y from the card's top left corner
function boardPins(m, below) {
  const w = m.size[0] * S, h = m.size[1] * S, flip = boardFlipped(m, below), out = [];
  for (const c of m.connector) {
    const top = c.edge === 'top', n = c.pins.length, pitch = (c.pitch || 2.54) * S * (c.dir === '-x' ? -1 : 1);
    const [x1, y1] = c.pos ? [c.pos[0] * S, h - c.pos[1] * S] : [(w - (n - 1) * pitch) / 2, top ? 1.61 * S : h - 1.61 * S];
    c.pins.forEach((q, i) => {
      let x = x1 + i * pitch, y = y1;
      if (flip) { x = w - x; y = h - y; }
      out.push([q, x, y, (y < h / 2) === below]);
    });
  }
  return out;
}
// Where each pin's wire leaves the card: [pin, x from the card's left edge]. On a board the far row's wires leave
// between the pins of the near row
function cardSlots(m, below) {
  if (isBoard(m)) return boardPins(m, below).map(([q, x, , near]) => [q, near ? x : x + P / 2]);
  return cardPins(m, below).map((q, i) => [q, pinDx(m, i)]);
}
// A two-row board as a part: drawn as the controller is, seen from the top, the wired row towards the controller
function drawBoardCard(p, x0, y0, wired, below, netcol) {
  const m = p.m, w = m.size[0] * S, h = m.size[1] * S, unchecked = (m.verified || 'no') === 'no';
  const edge = unchecked ? ' stroke="#e0a020" stroke-width="2.5" stroke-dasharray="7 5"' : '';
  const flip = boardFlipped(m, below), colour = m.colour || '#333';
  const o = [`<g class="module" data-part="${esc(p.id)}">`,
    `<rect x="${f1(x0)}" y="${f1(y0)}" width="${f1(w)}" height="${f1(h)}" rx="7" fill="${colour}"${edge}/>`,
    `<rect x="${f1(x0 + 3)}" y="${f1(y0 + 3)}" width="${f1(w - 6)}" height="${f1(h - 6)}" rx="5" fill="none" stroke="#ffffff" stroke-opacity=".12"/>`];
  if (m.usb === 'left' || m.usb === 'right') {
    const ux = (m.usb === 'left') !== flip ? x0 - 20 : x0 + w - 6;
    o.push(`<rect x="${f1(ux)}" y="${f1(y0 + h / 2 - 28)}" width="26" height="56" rx="3" fill="#c9ccd1" stroke="#9aa0a6"/>`);
    o.push(t(ux + 16, y0 + h / 2 + 3.5, 'USB', 9, 700, '#4b5157', 'middle', SANS, -90));
  }
  // the texts are drawn last and with an edge of the board's colour: a wire to the far row may pass under them
  const halo = ` paint-order="stroke" stroke="${colour}" stroke-width="3.5" stroke-linejoin="round"`;
  const texts = [t(x0 + w / 2, y0 + h / 2 + 1, fit(nameOf(p), w - 60, 13), 13, 700, '#ffffff', 'middle', SANS, null, halo),
    t(x0 + w / 2, y0 + h / 2 + 16, fit(m.what || '', w - 60, 9.5), 9.5, 400, '#e3ece6', 'middle', SANS, null, halo)];
  if (unchecked) {
    const by = below ? y0 + h - 8 : y0 - 9;
    o.push(`<rect x="${f1(x0 + w - 74)}" y="${f1(by)}" width="66" height="17" rx="8.5" fill="#e0a020"/>`);
    o.push(t(x0 + w - 41, by + 12, 'check pins', 9, 700, '#22262b', 'middle'));
  }
  const pos = {}, far = [], yEdge = below ? y0 : y0 + h;
  for (const [q, x, y, near] of boardPins(m, below)) {
    const cx = x0 + x, cy = y0 + y, on = wired.has(q.n), upper = y < h / 2;
    o.push(`<circle cx="${f1(cx)}" cy="${f1(cy)}" r="4.6" fill="#d9b44a"/><circle cx="${f1(cx)}" cy="${f1(cy)}" r="2" fill="#5c4a14"/>`);
    texts.push(t(cx + 3.5, cy + (upper ? 11 : -11), q.name, on ? 8.6 : 8, on ? 700 : 400, on ? '#ffffff' : '#a9c4b4',
      upper ? 'end' : 'start', MONO, -90, halo));
    if (near || !on) pos[q.n] = [cx, cy];
    else {
      // a wire to the far row crosses the board, between the pins of the near row
      const xo = cx + P / 2, turn = cy + (below ? -9 : 9), col = netcol[q.n] || WIRE.grey;
      pos[q.n] = [xo, yEdge];
      far.push(stroke(rounded([[cx, cy], [cx, turn], [xo, turn], [xo, yEdge]], 5), col, colour) + station(cx, cy, col));
    }
  }
  o.push(...far, ...texts, '</g>');
  return [o.join(''), pos, w];
}
function drawCard(p, x0, y0, wired, below, netcol = {}) {
  if (isBoard(p.m)) return drawBoardCard(p, x0, y0, wired, below, netcol);
  const m = p.m, w = cardWidth(m), unchecked = (m.verified || 'no') === 'no';
  const edge = unchecked ? ' stroke="#e0a020" stroke-width="2.5" stroke-dasharray="7 5"' : '';
  const o = [`<g class="module" data-part="${esc(p.id)}">`,
    `<rect x="${f1(x0)}" y="${f1(y0)}" width="${f1(w)}" height="${CARD_H}" rx="10" fill="${m.colour || '#333'}"${edge}/>`];
  const ty = y0 + (below ? 58 : 0);
  o.push(t(x0 + 13, ty + 23, nameOf(p), 14, 700, '#ffffff'),
    t(x0 + 13, ty + 39, fit(m.what || '', w - 22, 10.5), 10.5, 400, '#ffffff', 'start', SANS, null, ' fill-opacity=".8"'));
  const meta = [];
  if (m.i2c) meta.push('I²C ' + m.i2c.join('/'));
  if (m.supply) meta.push(`${m.supply[0]}–${m.supply[1]} V`);
  o.push(t(x0 + 13, ty + 54, fit(meta.join(' · '), w - 22, 9.5 * 1.08), 9.5, 400, '#ffffff', 'start', MONO, null, ' fill-opacity=".7"'));
  if (unchecked) {
    const by = below ? y0 + CARD_H - 8 : y0 - 9;
    o.push(`<rect x="${f1(x0 + w - 74)}" y="${f1(by)}" width="66" height="17" rx="8.5" fill="#e0a020"/>`);
    o.push(t(x0 + w - 41, by + 12, 'check pins', 9, 700, '#22262b', 'middle'));
  }
  const pins = cardPins(m, below), span = (pins.length - 1) * P;
  const bandY = below ? y0 + 10 : y0 + CARD_H - 32;
  o.push(`<rect x="${f1(x0 + (w - span) / 2 - 11)}" y="${f1(bandY)}" width="${f1(span + 22)}" height="22" rx="4" fill="#000" fill-opacity=".28"/>`);
  const pos = {};
  pins.forEach((q, i) => {
    const cx = x0 + (w - span) / 2 + i * P, cy = below ? y0 : y0 + CARD_H;
    pos[q.n] = [cx, cy];
    o.push(below ? t(cx + 3.5, bandY + 26, q.name, 9, 700, '#ffffff', 'end', MONO, -90) : t(cx + 3.5, bandY - 4, q.name, 9, 700, '#ffffff', 'start', MONO, -90));
    if (!wired.has(q.n)) o.push(`<circle cx="${f1(cx)}" cy="${f1(cy)}" r="3.4" fill="none" stroke="#ffffff" stroke-opacity=".5" stroke-width="1.5"/>`);
  });
  o.push('</g>');
  return [o.join(''), pos, w];
}

export function draw(w, checks, { src = 'wiring.toml', date = new Date().toLocaleDateString('sv') } = {}) {
  const { build, parts, ctrl } = w, nets = w.nets.map((n) => ({ ...n }));
  const cm = parts[ctrl].m, ch = cm.size[1] * S;
  const usedCtrl = new Set(nets.flatMap((n) => n.ends.filter(([e]) => e === ctrl).map(([, q]) => q.n)));
  const [, cpos0] = drawController(cm, 0, 0, usedCtrl, {});
  const topPins = new Set((cm.connector || []).filter((c) => (c.edge || 'top') === 'top').flatMap((c) => c.pins.map((q) => q.n)));
  const side = {};
  for (const pid of Object.keys(parts)) {
    if (pid === ctrl) continue;
    const cn = nets.filter((n) => n.ends.some(([e]) => e === pid)).flatMap((n) => n.ends.filter(([e]) => e === ctrl).map(([, q]) => q.n));
    const up = cn.filter((n) => topPins.has(n)).length;
    side[pid] = parts[pid].side || (up >= cn.length - up ? 'above' : 'below');
  }
  // A two-row board turns the row with most of its wires towards the controller
  for (const pid of Object.keys(side)) {
    const m = parts[pid].m;
    if (!isBoard(m)) continue;
    const nEdge = { top: 0, bottom: 0 };
    for (const net of nets) for (const [e, q] of net.ends) if (e === pid && q.edge in nEdge) nEdge[q.edge]++;
    const natural = side[pid] === 'below' ? 'top' : 'bottom', other = natural === 'top' ? 'bottom' : 'top';
    // a copy: two parts of one module share the module, and each turns its own way
    parts[pid] = { ...parts[pid], m: { ...m, _near: nEdge[other] > nEdge[natural] ? other : natural } };
  }
  for (const net of nets) {
    const s = new Set([...net.ends.filter(([e]) => e !== ctrl).map(([e]) => side[e]),
      ...net.ends.filter(([e]) => e === ctrl).map(([, q]) => (topPins.has(q.n) ? 'above' : 'below'))]);
    if (s.size > 1) {
      // a supply or ground taken from the controller's other row: one module and one controller pin, drawn around
      // the controller's right end
      const mods = net.ends.filter(([e]) => e !== ctrl);
      if (net.ends.length !== 2 || mods.length !== 1) throw new Error(`net ${net.name} has ends on both sides of the controller: give each side its own net`);
      net.cross = true;
      net.side = side[mods[0][0]];
      continue;
    }
    net.side = [...s][0] || 'above';
  }
  // Cards: each where most of its wires drop straight onto the controller pin they go to
  const cardX = {};
  for (const sd of ['above', 'below']) {
    const mods = Object.keys(parts).filter((p) => p !== ctrl && side[p] === sd), want = {};
    for (const pid of mods) {
      const m = parts[pid].m, slot = new Map(cardSlots(m, sd === 'below').map(([q, dx]) => [q.n, dx])), votes = new Map();
      for (const net of nets) {
        if (net.ends.length !== 2) continue;
        const [[a, qa], [b, qb]] = net.ends;
        if (!((a === pid && b === ctrl) || (a === ctrl && b === pid))) continue;
        const [qm, qc] = a === pid ? [qa, qb] : [qb, qa];
        const off = Math.round((cpos0[qc.n][0] - slot.get(qm.n)) * 10) / 10;
        votes.set(off, (votes.get(off) || 0) + 1);
      }
      want[pid] = votes.size ? [...votes].sort((x, y) => y[1] - x[1] || x[0] - y[0])[0][0] : 0;
    }
    let xEnd = -1e9;
    for (const pid of [...mods].sort((a, b) => want[a] - want[b])) {
      const x = Math.max(want[pid], xEnd + 18);
      cardX[pid] = x; xEnd = x + cardWidth(parts[pid].m);
    }
    if (mods.length) {
      const shift = mods.reduce((s, p) => s + want[p] - cardX[p], 0) / mods.length;
      for (const p of mods) cardX[p] += shift;
    }
  }
  const ox = 70 - Math.min(0, ...Object.values(cardX));
  const px = new Map(), pk = (e, n) => `${e}\u0000${n}`;
  for (const [pid, x] of Object.entries(cardX)) {
    const m = parts[pid].m;
    for (const [q, dx] of cardSlots(m, side[pid] === 'below')) px.set(pk(pid, q.n), x + ox + dx);
  }
  for (const n of Object.keys(cpos0)) px.set(pk(ctrl, n), cpos0[n][0] + ox);
  const laneOf = {}, nLanes = {};
  for (const sd of ['above', 'below']) {
    const idx = nets.map((n, i) => i).filter((i) => nets[i].side === sd), bent = [];
    for (const i of idx) {
      const xs = nets[i].ends.map(([e, q]) => px.get(pk(e, q.n)));
      nets[i].straight = !nets[i].cross && xs.length === 2 && Math.abs(xs[0] - xs[1]) < 0.6;
      if (!nets[i].straight) bent.push(i);
    }
    const cardEnd = (i) => {
      const e = nets[i].ends.filter(([e_]) => e_ !== ctrl).map(([e_, q]) => px.get(pk(e_, q.n)));
      const c = nets[i].ends.filter(([e_]) => e_ === ctrl).map(([e_, q]) => px.get(pk(e_, q.n)));
      return [e.length ? e[0] : Math.min(...c), c.length ? c[0] : Math.max(...e)];
    };
    const right = bent.filter((i) => cardEnd(i)[1] >= cardEnd(i)[0]).sort((a, b) => cardEnd(a)[0] - cardEnd(b)[0]);
    const left = bent.filter((i) => cardEnd(i)[1] < cardEnd(i)[0]).sort((a, b) => cardEnd(b)[0] - cardEnd(a)[0]);
    const span = (i) => [Math.min(...cardEnd(i)), Math.max(...cardEnd(i))];
    const clash = right.some((a) => left.some((b) => span(a)[0] <= span(b)[1] + 14 && span(b)[0] <= span(a)[1] + 14));
    right.forEach((i, k) => (laneOf[i] = k));
    left.forEach((i, k) => (laneOf[i] = k + (clash ? right.length : 0)));
    nLanes[sd] = Math.max(0, ...bent.map((i) => laneOf[i] + 1));
  }
  // the wires around the controller: a lane of their own on the controller's other side, and a column to its right
  const laneFar = {}, colOf = {};
  nets.forEach((net, i) => {
    if (!net.cross) return;
    const far = net.side === 'above' ? 'below' : 'above';
    laneFar[i] = nLanes[far]++;
    colOf[i] = Object.keys(colOf).length;
  });
  const ctrlRight = ox + cm.size[0] * S + 24;      // just past the controller's right end
  const has = { above: Object.values(side).includes('above'), below: Object.values(side).includes('below') };
  const chan = { above: Math.max(64, 40 + nLanes.above * LANE), below: Math.max(64, 40 + nLanes.below * LANE) };
  let y = 110;
  const cardY = {}, high = {};
  for (const sd of ['above', 'below']) high[sd] = Math.max(...Object.keys(side).filter((q) => side[q] === sd).map((q) => cardH(parts[q].m)), 0) || CARD_H;
  if (has.above) { cardY.above = y; y += high.above + chan.above; } else if (nLanes.above) y += chan.above;
  const ctrlY = y;
  y += ch;
  if (has.below) { y += chan.below; cardY.below = y; y += high.below; } else if (nLanes.below) y += chan.below;
  const bottom = y;

  const body = [], ctrlCol = {};
  for (const net of nets) for (const [e, q] of net.ends) if (e === ctrl) ctrlCol[q.n] = WIRE[net.colour_name];
  const [csvg, cpos] = drawController(cm, ox, ctrlY, usedCtrl, ctrlCol);
  body.push(csvg);
  const pos = new Map(Object.entries(cpos).map(([n, v]) => [pk(ctrl, n), v]));
  for (const [pid, x] of Object.entries(cardX)) {
    const wired = new Set(nets.flatMap((n) => n.ends.filter(([e]) => e === pid).map(([, q]) => q.n)));
    const netcol = {};
    for (const n of nets) for (const [e, q] of n.ends) if (e === pid) netcol[q.n] = WIRE[n.colour_name];
    // cards above the controller stand on the channel, whatever their height
    const cy = cardY[side[pid]] + (side[pid] === 'above' ? high.above - cardH(parts[pid].m) : 0);
    const [g, pp] = drawCard(parts[pid], x + ox, cy, wired, side[pid] === 'below', netcol);
    body.push(g);
    for (const [k, v] of Object.entries(pp)) pos.set(pk(pid, k), v);
  }
  const lines = [], stations = [];
  nets.forEach((net, i) => {
    const col = WIRE[net.colour_name], cls = 'net n-' + net.name.replace(/[^A-Za-z0-9_-]/g, '_');
    const ends = [...net.ends].sort((a, b) => pos.get(pk(a[0], a[1].n))[0] - pos.get(pk(b[0], b[1].n))[0]);
    const pts = ends.map(([e, q]) => pos.get(pk(e, q.n)));
    if (net.cross) {
      const at = (want) => { const [e, q] = net.ends.find(([e_]) => (e_ === ctrl) === want); return pos.get(pk(e, q.n)); };
      const pm = at(false), pc = at(true);
      const far = net.side === 'above' ? 'below' : 'above', xr = ctrlRight + colOf[i] * LANE;
      const ly = net.side === 'above' ? ctrlY - 22 - laneOf[i] * LANE : ctrlY + ch + 22 + laneOf[i] * LANE;
      const lf = far === 'above' ? ctrlY - 22 - laneFar[i] * LANE : ctrlY + ch + 22 + laneFar[i] * LANE;
      lines.push(stroke(rounded([pm, [pm[0], ly], [xr, ly], [xr, lf], [pc[0], lf], pc]), col, PAPER, cls));
    } else if (net.straight) lines.push(stroke(`M${f1(pts[0][0])},${f1(pts[0][1])} L${f1(pts[1][0])},${f1(pts[1][1])}`, col, PAPER, cls));
    else {
      const ly = net.side === 'above' ? ctrlY - 22 - laneOf[i] * LANE : ctrlY + ch + 22 + laneOf[i] * LANE;
      lines.push(stroke(rounded([pts[0], [pts[0][0], ly], [pts.at(-1)[0], ly], pts.at(-1)]), col, PAPER, cls));
      for (const [x_, y_] of pts.slice(1, -1)) {
        lines.push(stroke(`M${f1(x_)},${f1(y_)} L${f1(x_)},${f1(ly)}`, col, PAPER, cls));
        stations.push(station(x_, ly, col, true));
      }
    }
    for (const p_ of pts) stations.push(station(p_[0], p_[1], col));
  });
  body.push(...lines, ...stations);
  const right = Math.max(...[...pos.values()].map((v) => v[0]), ctrlRight + Object.keys(colOf).length * LANE, ...Object.keys(cardX).map((p) => cardX[p] + ox + cardWidth(parts[p].m))) + 30;

  // The wiring list: module by module, wire by wire, in the order of the module's pins
  const ix = right + 60;
  let iy = 110;
  const idx = [t(ix, iy - 14, 'WIRE BY WIRE', 10, 800, FAINT, 'start', SANS, null, ' letter-spacing="2"')];
  iy += 8;
  for (const pid of Object.keys(cardX).sort((a, b) => (side[a] !== 'above') - (side[b] !== 'above') || cardX[a] - cardX[b])) {
    const p = parts[pid], m = p.m;
    idx.push(t(ix, iy + 12, nameOf(p), 12.5, 800, INK));
    const cab = m._pins[0]?.cable && m._pins[0]?.ctype;
    if (cab) idx.push(t(ix + 7.6 * nameOf(p).length + 10, iy + 12, `${cab[0].toUpperCase()}${cab.slice(1)} cable`, 10, 600, FAINT));
    iy += 22;
    for (const q of m._pins) {
      const net = nets.find((n) => n.ends.some(([e, qq]) => e === pid && qq.n === q.n));
      if (!net) {
        idx.push(t(ix + 6, iy + 4, q.name.padEnd(5), 10.5, 400, FAINT, 'start', MONO), t(ix + 70, iy + 4, 'open', 10.5, 400, FAINT));
        iy += 18; continue;
      }
      idx.push(t(ix + 6, iy + 4, q.name, 10.5, 700, INK, 'start', MONO));
      idx.push(stroke(`M${f1(ix + 56)},${f1(iy)} L${f1(ix + 104)},${f1(iy)}`, WIRE[net.colour_name]).replace('stroke-width="11"', 'stroke-width="0"'));
      const to = net.ends.filter(([e, qq]) => !(e === pid && qq.n === q.n)).map(([e, qq]) => (e === ctrl ? `${qq.n} ${qq.name}` : `${nameOf(parts[e])} ${qq.name}`));
      idx.push(t(ix + 116, iy + 4, to.join(' · '), 10.5, 400, INK, 'start', MONO));
      idx.push(t(ix + 250, iy + 4, net.colour_name, 10, 600, FAINT));
      iy += 18;
    }
    iy += 12;
  }
  let width = ix + 330;
  const { errors, warnings, infos } = checks;
  let ny = Math.max(bottom, iy) + 44;
  const notes = [t(70, ny, 'BEFORE WIRING', 10, 800, FAINT, 'start', SANS, null, ' letter-spacing="2"')];
  ny += 22;
  const items = [...errors.map((e) => ['#c0392b', '✕', e]), ...warnings.map((x) => ['#c98a0b', '!', x]),
    ...(build.notes || []).map((s) => ['#4b5157', '·', s]), ...infos.map((s) => [FAINT, '·', s])];
  for (const [colr, mark, s] of items) {
    notes.push(t(76, ny, mark, 12, 800, colr, 'middle'), t(90, ny, s, 11.5, 400, colr !== FAINT ? INK : FAINT));
    ny += 19;
  }
  const ky = ny + 22;
  notes.push(t(70, ky, 'WIRE COLOURS', 10, 800, FAINT, 'start', SANS, null, ' letter-spacing="2"'));
  let kx = 70;
  for (const [kind, wname] of Object.entries(KIND_WIRE)) {
    notes.push(`<rect x="${f1(kx)}" y="${f1(ky + 12)}" width="26" height="7" rx="3.5" fill="${WIRE[wname]}"${wname === 'white' ? ' stroke="#8d949b"' : ''}/>`);
    notes.push(t(kx, ky + 34, wname, 9.5, 700, INK), t(kx, ky + 47, KIND_TEXT[kind], 9, 400, FAINT));
    kx += Math.max(80, 5.4 * KIND_TEXT[kind].length + 14);
  }
  notes.push(t(70, ky + 68, "A module with its own cable (Grove, Qwiic) keeps the cable's colours.", 9.5, 400, FAINT));
  const height = ky + 100;
  width = Math.max(width, kx + 40);
  const head = [t(70, 50, build.title || 'Wiring', 24, 800, INK, 'start', SANS, null, ' letter-spacing="-.3"'),
    t(70, 74, build.subtitle || '', 12.5, 400, FAINT)];
  head.push(t(width - 40, height - 18, `Hardcraft wiring ${VERSION} · ${src} · ${date}`, 9.5, 400, FAINT, 'end', MONO));
  if (errors.length) {
    head.push(`<rect x="${f1(width - 260)}" y="30" width="220" height="28" rx="14" fill="#c0392b"/>`);
    head.push(t(width - 150, 49, `${errors.length} error${errors.length > 1 ? 's' : ''}: do not wire yet`, 11, 700, '#fff', 'middle'));
  }
  const grid = `<defs><pattern id="holes" width="${P.toFixed(2)}" height="${P.toFixed(2)}" patternUnits="userSpaceOnUse">` +
    `<circle cx="${(P / 2).toFixed(2)}" cy="${(P / 2).toFixed(2)}" r="1.1" fill="#ddd5c4"/></pattern></defs>` +
    `<rect width="100%" height="100%" fill="${PAPER}"/><rect width="100%" height="100%" fill="url(#holes)"/>`;
  return `<svg xmlns="http://www.w3.org/2000/svg" width="${width.toFixed(0)}" height="${height.toFixed(0)}" viewBox="0 0 ${width.toFixed(0)} ${height.toFixed(0)}">` +
    grid + [...head, ...body, ...idx, ...notes].join('') + '</svg>\n';
}

// ------------------------------------------------------------------------------------------------ table and header
export function table({ build, parts, ctrl, nets }, { errors, warnings, infos }) {
  const o = [`# ${build.title || 'Wiring'}: connections`, '', '| Net | Wire | Controller | Modules |', '|---|---|---|---|'];
  for (const net of nets) {
    const c = net.ends.filter(([p]) => p === ctrl).map(([, q]) => `${q.n} ${q.name}`);
    const mods = net.ends.filter(([p]) => p !== ctrl).map(([p, q]) => `${nameOf(parts[p])} ${q.name}` + (q.cable ? ` (${q.wire} in its ${q.ctype} cable)` : ''));
    o.push(`| ${net.name} | ${net.colour_name}${net.cable ? ` (${net.cable} cable)` : ''} | ${c.join(', ')} | ${mods.join(', ')} |`);
  }
  o.push('', '## Parts', '', '| Part | Module | Pin order |', '|---|---|---|');
  for (const p of Object.values(parts)) {
    const m = p.m, who = [m.maker, m.part].filter((x) => x && x !== 'own').join(' ');
    const ver = { maker: "maker's documentation", module: 'checked on a module', no: '**not checked**' }[m.verified || 'no'];
    o.push(`| ${nameOf(p)} | ${m.name}${who ? ` (${who})` : ''} (\`${p.module}\`) | ${ver} |`);
  }
  if (errors.length || warnings.length || infos.length || build.notes?.length) {
    o.push('', '## Checks', '', ...errors.map((e) => `- **Error:** ${e}`), ...warnings.map((x) => `- **Check:** ${x}`),
      ...(build.notes || []).map((s) => `- ${s}`), ...infos.map((s) => `- ${s}`));
  }
  return o.join('\n') + '\n';
}
const cname = (s) => s.toUpperCase().replace(/[^A-Z0-9]/g, '_');
export function header({ parts, ctrl, nets }, src = 'wiring.toml') {
  const o = ['// SPDX-License-Identifier: Apache-2.0',
    `// Made from ${src} by Hardcraft wiring ${VERSION}. Do not edit: change ${src}, and this file follows.`, '#pragma once', ''];
  for (const net of nets) for (const [pid, q] of net.ends) {
    const g = pid === ctrl && /^(?:GP|P0\.)(\d+)$/.exec(q.name);     // a Pico's GP26, an nRF52's P0.26
    if (!g) continue;
    const ends = net.ends.filter(([e]) => e !== ctrl).map(([e, qq]) => `${nameOf(parts[e])} ${qq.name}`).join(', ');
    let line = `#define PIN_${cname(net.name).padEnd(14)} ${String(+g[1]).padStart(2)}   // pin ${q.n}, to ${ends}`;   // no leading 0: C reads 08 as a bad octal
    if (net.kind === '3v3' && q.kind === 'io') line += ': drive it high to power the module';
    o.push(line);
  }
  return o.join('\n') + '\n';
}

// Everything at once: the drawing, the checks, the table and the header. A wiring.toml that cannot be read gives
// { error } and nothing else.
export async function load(text, opts = {}) {
  let w;
  try { w = await resolve(text, opts); } catch (e) { return { error: e.message }; }
  const checks = check(w);
  let svg = null, error = null;
  try { svg = draw(w, checks, opts); } catch (e) { error = e.message; }
  return { ...w, checks, svg, error, table: table(w, checks), header: header(w) };
}

// ------------------------------------------------------------------------------------------------ wiring a module on
// Net kinds for a module pin, as seen from the controller
const PIN_NET = { clock: 'clock', data: 'data', out: 'rx', tx: 'rx', in: 'tx', rx: 'tx', select: 'select', io: 'data', special: 'data' };

// Which controller pins a module pin may go to, best first: { pin, kind, cost }
function choices(q, m, cm, taken) {
  const [lo, hi] = m.supply || [3.3, 5], ma = m.supply_ma ?? 5, cio = cm.io ?? 3.3;
  const ok33 = lo <= cio && cio <= hi, ok5 = lo <= 5 && 5 <= hi;     // ok33: the controller's own logic level
  const out = [];
  for (const c of cm.connector || []) c.pins.forEach((p, i) => {
    if (taken.has(p.n)) return;
    const at = { pin: p, conn: c.name, i };
    // the ADC's own ground (AGND) only when no other is left
    if (q.kind === 'ground') { if (p.kind === 'ground') out.push({ ...at, kind: 'gnd', cost: /^AGND/i.test(p.name) ? 4 : 0 }); return; }
    if (q.kind === 'supply') {
      // a small module runs from a GPIO pin driven high; the regulator's pins stay for those that need more
      if (p.kind === 'io' && ok33 && ma <= 12) out.push({ ...at, kind: '3v3', cost: 0 });
      else if (p.kind === 'supply-out' && Math.abs(p.volts - cio) < 0.2 && ok33) out.push({ ...at, kind: '3v3', cost: ma <= 12 ? 3 : 0 });
      else if (p.kind === 'supply-out' && p.volts >= 5 && ok5) out.push({ ...at, kind: '5v', cost: ok33 ? 1 : 0 });
      return;
    }
    if (q.kind === 'nc' || q.kind === 'supply-out') return;
    if (p.kind === 'io') out.push({ ...at, kind: PIN_NET[q.kind] || 'data', cost: 0 });
  });
  return out;
}

// The best way to wire module m on: its pins side by side on one row of the controller's header where they can be,
// each other pin on the nearest free one of that row. Returns [{ q, pin, kind, fn }] or null when it does not fit.
export function plan(w, m) {
  prepare(m);
  const cm = w.parts[w.ctrl].m;
  const taken = new Set(w.nets.flatMap((n) => n.ends.filter(([e]) => e === w.ctrl).map(([, q]) => q.n)));
  const want = m._pins.filter((q) => q.kind !== 'nc' && q.kind !== 'supply-out');
  let best = null;
  for (const c of cm.connector || []) {
    const below = (c.edge || 'top') !== 'top';
    const order = cardPins(m, below).filter((q) => want.includes(q));
    for (let s = -order.length + 1; s < c.pins.length; s++) {
      const used = new Set(taken), got = new Map();
      let cost = 0, ok = true;
      // first the pins that land where the ribbon puts them, then the others on the nearest free pin of this row
      const rest = [];
      order.forEach((q, j) => {
        const p = c.pins[s + j];
        const hit = p && choices(q, m, cm, used).find((x) => x.pin === p);
        if (hit) { got.set(q, hit); used.add(p.n); cost += hit.cost; } else rest.push([q, s + j]);
      });
      for (const [q, at] of rest) {
        const all = choices(q, m, cm, used), opts = all.filter((x) => x.conn === c.name);
        if (!opts.length) {
          // the supply and ground may come from another row when this one has none left (a longer wire)
          const far = q.kind === 'supply' || q.kind === 'ground' ? all : [];
          if (!far.length) { ok = false; break; }
          const x = far.reduce((a, b) => (b.cost < a.cost ? b : a));
          got.set(q, x); used.add(x.pin.n); cost += 30 + x.cost;    // a last resort: any wiring on one row is better
          continue;
        }
        const x = opts.reduce((a, b) => (Math.abs(b.i - at) + b.cost < Math.abs(a.i - at) + a.cost ? b : a));
        got.set(q, x); used.add(x.pin.n); cost += 2 + Math.abs(x.i - at) * 0.5 + x.cost;
      }
      if (!ok) continue;
      // I2C on pins the processor's own I2C can drive is a small plus: the firmware may use either
      const scl = order.find((q) => q.kind === 'clock'), sda = order.find((q) => q.kind === 'data');
      let fns = null;
      if (m.i2c && scl && sda) {
        const fs = (q) => got.get(q)?.pin.fn || [];
        const bus = fs(scl).map((f) => /^(i2c\d+)\.scl$/.exec(f)?.[1]).find((b) => b && fs(sda).includes(`${b}.sda`));
        if (bus) { cost -= 1.5; fns = { scl: `${bus}.scl`, sda: `${bus}.sda` }; }
      }
      if (!best || cost < best.cost) best = { cost, got, fns, scl, sda };
    }
  }
  if (!best) return null;
  return [...best.got].map(([q, x]) => ({ q, pin: x.pin, kind: x.kind,
    fn: best.fns ? (q === best.scl ? best.fns.scl : q === best.sda ? best.fns.sda : undefined) : undefined }));
}

const slug = (s) => s.toLowerCase().replace(/[^a-z0-9]+/g, '').slice(0, 12) || 'part';

// wiring.toml with module m wired on: its [part] and a [[net]] per wire, added at the end as text
export function add(text, w, m, { label } = {}) {
  prepare(m);
  const p = plan(w, m);
  if (!p) throw new Error(`no room on ${w.parts[w.ctrl].m.name} for ${m.name}: take a module away, or wire it by hand`);
  label ||= m.name;
  let pid = slug(label), k = 2;
  while (w.parts[pid] || pid === w.ctrl) pid = slug(label) + k++;
  const netNames = new Set(w.nets.map((n) => n.name));
  const ref = (q) => (m._pins.filter((x) => x.name.toUpperCase() === q.name.toUpperCase()).length > 1 ? String(q.n) : q.name);
  const o = ['', `# ${label}: ${m.name}${m.what ? `, ${m.what}` : ''}. Pins chosen by the IDE so that its wires run side by side.`,
    `[part.${pid}]`, `module = ${tomlStr(m.id)}`];
  if (label !== m.name) o.push(`label = ${tomlStr(label)}`);
  for (const x of p.sort((a, b) => m._pins.indexOf(a.q) - m._pins.indexOf(b.q))) {
    let name = `${cname(label)}_${cname(x.q.name)}`, j = 2;
    while (netNames.has(name)) name = `${cname(label)}_${cname(x.q.name)}${j++}`;
    netNames.add(name);
    o.push('[[net]]', `name = ${tomlStr(name)}`);
    if (x.kind !== 'gnd') o.push(`kind = ${tomlStr(x.kind)}`);
    if (x.fn) o.push(`fn = ${tomlStr(x.fn)}`);
    o.push(`pins = [${tomlStr(`${w.ctrl}.${x.pin.n}`)}, ${tomlStr(`${pid}.${ref(x.q)}`)}]`);
  }
  return text.replace(/\s*$/, '\n') + o.join('\n') + '\n';
}

// wiring.toml without part pid and its nets. A net with other ends keeps them; the comment lines right above a block
// that goes, go with it.
export function remove(text, pid) {
  const lines = text.split('\n'), heads = [];
  lines.forEach((l, i) => { if (/^\s*\[/.test(l)) heads.push(i); });
  const blocks = heads.map((h, k) => {
    let start = h;
    while (start > 0 && /^\s*#/.test(lines[start - 1]) && !(k > 0 && start - 1 <= heads[k - 1])) start--;
    return { start, head: h, end: heads[k + 1] ?? lines.length };
  });
  // the next block's comments are not part of this one
  blocks.forEach((b, k) => { if (blocks[k + 1]) b.end = blocks[k + 1].start; });
  const drop = new Set(), edits = new Map();
  for (const b of blocks) {
    const body = lines.slice(b.head, b.end).join('\n');
    if (new RegExp(`^\\s*\\[part\\.${pid}\\]`).test(lines[b.head])) { drop.add(b); continue; }
    if (/^\s*\[\[net\]\]/.test(lines[b.head])) {
      const m = /pins\s*=\s*\[([^\]]*)\]/s.exec(body);
      if (!m) continue;
      const pins = [...m[1].matchAll(/"([^"]*)"/g)].map((x) => x[1]);
      const keep = pins.filter((x) => x.split('.')[0] !== pid);
      if (keep.length === pins.length) continue;
      if (keep.length < 2) drop.add(b);
      else edits.set(b, body.replace(m[0], `pins = [${keep.map(tomlStr).join(', ')}]`));
    }
  }
  const out = [];
  let i = 0;
  for (const b of blocks) {
    out.push(...lines.slice(i, b.start));
    if (!drop.has(b)) out.push(...lines.slice(b.start, b.head), ...(edits.has(b) ? edits.get(b).split('\n') : lines.slice(b.head, b.end)));
    i = b.end;
  }
  out.push(...lines.slice(i));
  return out.join('\n').replace(/\n{3,}/g, '\n\n').replace(/\s*$/, '\n');
}

// A new wiring.toml with only the controller on it
export function start(controller, { title = 'Wiring', subtitle = '' } = {}) {
  return [`# How the modules are wired to the board: the IDE draws it (wiring.svg view), checks it and writes board_pins.h`,
    `# from it. Add modules with "+ module" in the wiring view, or by hand: see https://github.com/hardcraft-ai/craftcore/tree/main/wiring`,
    `title = ${tomlStr(title)}`, `subtitle = ${tomlStr(subtitle)}`, `controller = "board"`, `pins_header = "board_pins.h"`, '',
    '[part.board]', `module = ${tomlStr(controller)}`, ''].join('\n');
}
