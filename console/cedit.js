// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 Hardcraft
//
// A C editor that colours by meaning, not only by spelling: a plain <textarea> with a coloured copy of the text
// behind it. Every name is sorted by what it is in this program: a function defined here or one it calls, a type,
// a macro or constant, a peripheral (GPIO->), a struct member, a global, a parameter or a local of the function the
// cursor of the reader is in. Names learned from headers (learn()) count as the library's own.
//
//   const ed = cedit(textarea);       // the textarea keeps working as before: value, events, undo
//   ed.learn(headerText);              // types, functions, macros and constants of a header
//   ed.language('rust');              // or 'c': how the text is read from here on
//   ed.refresh();                      // after something changed the value (setting .value does it by itself)

const CONTROL = new Set(('if else for while do switch case default break continue return goto sizeof typeof ' +
  'static const volatile extern inline register restrict struct union enum typedef auto _Static_assert ' +
  'static_assert __attribute__ asm __asm__ _Alignof alignof').split(' '));
const TYPES = new Set(('void char short int long unsigned signed float double bool _Bool size_t ssize_t ' +
  'int8_t int16_t int32_t int64_t uint8_t uint16_t uint32_t uint64_t intptr_t uintptr_t ptrdiff_t').split(' '));
const VALUES = new Set(['true', 'false', 'NULL']);

const LEX = /(\/\*[\s\S]*?(?:\*\/|$))|(\/\/[^\n]*)|("(?:\\.|[^"\\\n])*"?)|('(?:\\.|[^'\\\n])*'?)|(0[xX][\da-fA-F]+[uUlL]*|\d+(?:\.\d*)?(?:[eE][+-]?\d+)?[uUlLfF]*|\.\d+[fF]?)|([A-Za-z_]\w*)|(\s+)|(->|\+\+|--|<<=?|>>=?|[<>=!]=|&&|\|\||.)/y;

function lex(text) {
  const out = [];
  let m, lineStart = true, pp = null;
  LEX.lastIndex = 0;
  while (LEX.lastIndex < text.length && (m = LEX.exec(text))) {
    const s = m[0];
    let kind = m[1] || m[2] ? 'com' : m[3] || m[4] ? 'str' : m[5] ? 'num' : m[6] ? 'id' : m[7] ? 'ws' : 'p';
    if (kind === 'p' && s === '#' && lineStart) {
      // a preprocessor line: the directive, then its words as code (#include's <file> as a string)
      const d = /\s*(\w+)/y; d.lastIndex = LEX.lastIndex;
      const dm = d.exec(text);
      out.push({ s, kind: 'pp' });
      if (dm) { out.push({ s: dm[0], kind: 'pp', dir: dm[1] }); LEX.lastIndex = d.lastIndex; pp = dm[1]; }
      if (pp === 'include') {
        const f = /(\s*)(<[^>\n]*>?)/y; f.lastIndex = LEX.lastIndex;
        const fm = f.exec(text);
        if (fm) { if (fm[1]) out.push({ s: fm[1], kind: 'ws' }); out.push({ s: fm[2], kind: 'str' }); LEX.lastIndex = f.lastIndex; }
      }
      lineStart = false;
      continue;
    }
    if (kind === 'ws' && s.includes('\n')) { lineStart = true; pp = null; }
    else if (kind !== 'ws' && kind !== 'com') lineStart = false;
    out.push({ s, kind, pp });
  }
  return out;
}

const isCaps = (s) => /^[A-Z][A-Z0-9_]*$/.test(s) && /[A-Z]/.test(s) && s.length > 1;

// What a piece of C declares: types, functions, macros, constants; with the program's own also globals, each
// function's parameters and locals, and where each function's body runs.
// int a = 1, *b, c[4];  the names after the first: right after a ',' (and '*'s) at the declaration's own level
function more(code, i, add) {
  for (let j = i + 1, d = 0; j < code.length; j++) {
    const c = code[j];
    if (c.s === '(' || c.s === '[' || c.s === '{') d++;
    else if (c.s === ')' || c.s === ']' || c.s === '}') { if (--d < 0) return; }
    else if (c.s === ';' && d === 0) return;
    else if (c.s === ',' && d === 0) {
      let x = j + 1;
      while (/^(\*|const|volatile|restrict)$/.test(code[x]?.s || '')) x++;
      if (code[x]?.kind === 'id' && /^[=;,\[)]$/.test(code[x + 1]?.s || '')) { add(code[x]); j = x; }
    }
  }
}

function study(toks) {
  const code = toks.filter((t) => t.kind !== 'ws' && t.kind !== 'com');
  const k = { types: new Set(), funcs: new Set(), macros: new Set(), consts: new Set(), globals: new Set(), bodies: [] };
  const typeish = (j) => {
    // is the token at j the end of a type (so the name after it is being declared)?
    while (j >= 0 && /^(\*|const|volatile|restrict)$/.test(code[j].s)) j--;
    if (j < 0) return false;
    const t = code[j];
    return t.kind === 'id' && (TYPES.has(t.s) || k.types.has(t.s) || /_t$|_TypeDef$/.test(t.s) || (code[j - 1] && /^(struct|union|enum)$/.test(code[j - 1].s)));
  };
  let depth = 0, paren = 0;
  for (let i = 0; i < code.length; i++) {
    const t = code[i], n = code[i + 1], p = code[i - 1];
    if (t.kind === 'pp' && t.dir === 'define' && n && n.kind === 'id') { k.macros.add(n.s); n.def = true; i++; continue; }
    if (t.pp) continue;
    if (t.s === '{') depth++;
    else if (t.s === '}') depth = Math.max(0, depth - 1);
    else if (t.s === '(') paren++;
    else if (t.s === ')') paren = Math.max(0, paren - 1);
    if (t.kind !== 'id') continue;
    if (/^(struct|union|enum)$/.test(t.s) && n && n.kind === 'id') k.types.add(n.s);
    if (t.s === 'enum') {
      // enum { A, B = 2, C }: the names that start each item are constants
      let j = i + 1;
      while (j < code.length && code[j].s !== '{' && code[j].s !== ';') j++;
      if (code[j] && code[j].s === '{') {
        for (let d = 0, start = true; ++j < code.length;) {
          const c = code[j];
          if (c.s === '(' || c.s === '{') d++;
          else if (c.s === ')') d--;
          else if (c.s === '}') { if (d === 0) break; d--; }
          else if (c.s === ',' && d === 0) start = true;
          else if (start && c.kind === 'id') { k.consts.add(c.s); c.def = true; start = false; }
          else start = false;
        }
      }
    }
    if (t.s === 'typedef') {
      // the typedef's name: the last name before its ';', or the one in ( *name ) for a function pointer
      let j = i, d = 0, b = 0, name = null, fp = null;
      for (; ++j < code.length;) {
        const c = code[j];
        if (c.s === '{') { d++; b++; }
        else if (c.s === '}') { d--; b--; }
        else if (c.s === '(') { if (b === 0 && !fp && code[j + 1]?.s === '*' && code[j + 2]?.kind === 'id') fp = code[j + 2]; d++; }
        else if (c.s === ')') d--;
        else if (c.s === ';' && d === 0) break;
        else if (d === 0 && c.kind === 'id') name = c;
      }
      if (fp) name = fp;
      if (name) { k.types.add(name.s); name.def = true; }
      i = j;
      continue;
    }
    if (n && n.s === '(' && depth === 0 && paren === 0 && !CONTROL.has(t.s) && !TYPES.has(t.s)) {
      // a function at file level: find its ')' and see whether a body follows
      let j = i + 1, d = 0;
      const params = [];
      for (; j < code.length; j++) {
        const c = code[j];
        if (c.s === '(') d++;
        else if (c.s === ')') { if (--d === 0) break; }
        else if (c.kind === 'id' && d === 1 && /^[,)\[]$/.test(code[j + 1]?.s || '') && typeish(j - 1)) params.push(c.s);
      }
      if (!typeish(i - 1) && !(p && p.kind === 'id' && !CONTROL.has(p.s)) && !(p && p.s === '*')) continue;
      k.funcs.add(t.s); t.def = true;
      if (code[j + 1] && code[j + 1].s === '{') {
        let e = j + 1, b = 0;
        for (; e < code.length; e++) { if (code[e].s === '{') b++; else if (code[e].s === '}' && --b === 0) break; }
        const locals = new Set();
        for (let x = j + 2; x < e; x++) {
          const c = code[x];
          if (c.kind === 'id' && !c.pp && /^[=;,\[)]$/.test(code[x + 1]?.s || '') && typeish(x - 1) && !CONTROL.has(c.s)) { locals.add(c.s); c.def = true; more(code, x, (m) => { locals.add(m.s); m.def = true; }); }
        }
        k.bodies.push({ from: code[j + 1], to: code[e], params: new Set(params), locals });
      }
      continue;
    }
    if (depth === 0 && paren === 0 && n && /^[=;,\[]$/.test(n.s) && typeish(i - 1) && !CONTROL.has(t.s)) { k.globals.add(t.s); t.def = true; more(code, i, (m) => { k.globals.add(m.s); m.def = true; }); }
  }
  return k;
}

function classify(toks, own, lib) {
  let body = null, bi = 0;
  const code = toks.filter((t) => t.kind !== 'ws' && t.kind !== 'com');
  const bodies = own.bodies;
  for (let i = 0; i < code.length; i++) {
    const t = code[i];
    if (bodies[bi] && t === bodies[bi].from) body = bodies[bi];
    if (body && t === body.to) { body = null; bi++; }
    if (t.kind !== 'id') continue;
    const p = code[i - 1], n = code[i + 1], s = t.s;
    let c = '';
    if (t.pp === 'define' && t.def) c = 'mac';
    else if (VALUES.has(s)) c = 'num';
    else if (TYPES.has(s)) c = 'typ';
    else if (CONTROL.has(s)) c = 'kw';
    else if (p && (p.s === '->' || p.s === '.')) c = 'mem';
    else if (body && body.params.has(s)) c = 'par';
    else if (body && body.locals.has(s)) c = 'loc';
    else if (own.types.has(s) || lib.types.has(s) || /_t$|_TypeDef$/.test(s)) c = 'typ';
    else if (own.funcs.has(s)) c = 'fn';
    else if (lib.funcs.has(s) || (/^craft_/.test(s) && n && n.s === '(')) c = 'api';
    else if (own.macros.has(s) || lib.macros.has(s) || own.consts.has(s) || lib.consts.has(s)) c = n && n.s === '->' ? 'per' : 'mac';
    else if (own.globals.has(s)) c = 'glo';
    else if (isCaps(s)) c = n && n.s === '->' ? 'per' : 'mac';
    else if (n && n.s === '(') c = 'call';
    t.c = c + (t.def ? ' def' : '');
  }
}

const esc = (s) => s.replace(/[&<>]/g, (c) => (c === '&' ? '&amp;' : c === '<' ? '&lt;' : '&gt;'));

export function render(text, lib) {
  const toks = lex(text);
  const own = study(toks);
  classify(toks, own, lib);
  let h = '';
  for (const t of toks) {
    const c = t.kind === 'id' ? t.c : t.kind === 'ws' || t.kind === 'p' ? '' : t.kind;
    h += c ? `<span class="c-${c.replace(' ', ' c-')}">${esc(t.s)}</span>` : esc(t.s);
  }
  return h + '\n';
}

// Rust, coloured by spelling and by what stands beside a name: keywords, types (a capital, or a number's), macros
// (name!), functions where they are declared and called, members, constants
const RUST_KW = new Set(('as async await break const continue crate dyn else enum extern fn for if impl in let loop match mod ' +
  'move mut pub ref return self Self static struct super trait type unsafe use where while').split(' '));
const RUST_TYPE = /^([iu](8|16|32|64|128|size)|f32|f64|bool|char|str)$/;
const RUST_LEX = /(\/\*[\s\S]*?(?:\*\/|$)|\/\/[^\n]*)|(b?r(#*)"[\s\S]*?(?:"\3|$)|b?"(?:\\[\s\S]|[^"\\])*"?|b?'(?:\\(?:x[\da-fA-F]{2}|u\{[\da-fA-F]+\}|.)|[^'\\\n])')|(#!?\[[^\]\n]*\]?|'[a-z_]\w*)|(0[xob][\da-fA-F_]+(?:[iu]\w+)?|\d[\d_]*(?:\.\d[\d_]*)?(?:[eE][+-]?\d+)?(?:[iuf]\w+)?)|([A-Za-z_]\w*)|(\s+)|([\s\S])/g;
export function renderRust(text) {
  let h = '', before = '', word = '';
  for (const m of text.matchAll(RUST_LEX)) {
    const s = m[0], rest = text.slice(m.index + s.length, m.index + s.length + 3);
    let c = m[1] ? 'com' : m[2] ? 'str' : m[4] ? 'pp' : m[5] ? 'num' : '';
    if (m[6]) {
      if (s === 'true' || s === 'false') c = 'num';
      else if (RUST_KW.has(s)) c = 'kw';
      else if (RUST_TYPE.test(s)) c = 'typ';
      else if (word === 'fn') c = 'fn def';
      else if (/^![^=]/.test(rest)) c = 'mac';
      else if (isCaps(s)) c = 'mac';
      else if (/^[A-Z]/.test(s)) c = 'typ';
      else if (/^(\(|::<)/.test(rest)) c = 'call';
      else if (before === '.') c = 'mem';
      else c = 'loc';
      word = s;
    }
    if (!m[7]) before = s;
    h += c ? `<span class="c-${c.replace(' ', ' c-')}">${esc(s)}</span>` : esc(s);
  }
  return h + '\n';
}

// options.gutter: line numbers beside the text, and marks on lines (marks()), for the IDE
export function cedit(area, options = {}) {
  const lib = { types: new Set(), funcs: new Set(), macros: new Set(), consts: new Set(), globals: new Set(), bodies: [] };
  const box = document.createElement('div');
  box.className = 'cedit';
  const pre = document.createElement('pre');
  pre.setAttribute('aria-hidden', 'true');
  area.replaceWith(box);
  let gutter = null, bands = null, inner = box, marked = [];
  if (options.gutter) {
    box.classList.add('cedit-g');
    gutter = document.createElement('pre'); gutter.className = 'cedit-n'; gutter.setAttribute('aria-hidden', 'true');
    inner = document.createElement('div'); inner.className = 'cedit-in';
    bands = document.createElement('div'); bands.className = 'cedit-bands'; bands.setAttribute('aria-hidden', 'true');
    inner.append(bands);
    box.append(gutter, inner);
  }
  inner.append(pre, area);
  const metric = () => {
    const cs = getComputedStyle(area);
    return { lh: parseFloat(cs.lineHeight) || 20, top: parseFloat(cs.paddingTop) || 0 };
  };
  let queued = false, lines = 0, language = 'c';
  const draw = () => {
    queued = false;
    pre.innerHTML = language === 'rust' ? renderRust(area.value) : render(area.value, lib);
    if (gutter) {
      const n = area.value.split('\n').length;
      if (n !== lines || gutter.dataset.m !== String(marked.length)) {
        lines = n; gutter.dataset.m = String(marked.length);
        const kind = new Map(marked.map((m) => [m.line, m.kind]));
        let h = '';
        for (let i = 1; i <= n; i++) h += kind.has(i) ? `<span class="m-${kind.get(i)}">${i}</span>\n` : i + '\n';
        gutter.innerHTML = h + '\n';
      }
    }
    sync();
  };
  const refresh = () => { if (!queued) { queued = true; requestAnimationFrame(draw); } };
  const sync = () => {
    pre.scrollTop = area.scrollTop; pre.scrollLeft = area.scrollLeft;
    if (gutter) {
      gutter.scrollTop = area.scrollTop;
      const { lh, top } = metric();
      bands.replaceChildren(...marked.map((m) => {
        const d = document.createElement('div');
        d.className = 'm-' + m.kind;
        d.style.top = `${top + (m.line - 1) * lh - area.scrollTop}px`; d.style.height = `${lh}px`;
        return d;
      }));
    }
  };
  // setting .value from code (the example, Claude's edits) draws again too
  const own = Object.getOwnPropertyDescriptor(HTMLTextAreaElement.prototype, 'value');
  Object.defineProperty(area, 'value', { configurable: true, get() { return own.get.call(this); }, set(v) { own.set.call(this, v); refresh(); } });
  area.addEventListener('input', refresh);
  area.addEventListener('scroll', sync);
  new ResizeObserver(sync).observe(area);
  refresh();
  return {
    refresh,
    language(l) { if (l !== language) { language = l; refresh(); } },
    learn(text) {
      const k = study(lex(text));
      for (const key of ['types', 'funcs', 'macros', 'consts']) for (const x of k[key]) lib[key].add(x);
      refresh();
    },
    // [{ line, kind: 'error' | 'warning' }]: the line numbers coloured, a band behind each line
    marks(list) { marked = list || []; lines = -1; refresh(); },
    // put the cursor at a line (and column, from 1) and bring it into view
    goto(line, col = 1) {
      const v = area.value.split('\n'), l = Math.max(1, Math.min(line, v.length));
      let at = 0;
      for (let i = 0; i < l - 1; i++) at += v[i].length + 1;
      at += Math.min(Math.max(col - 1, 0), v[l - 1].length);
      area.focus();
      area.setSelectionRange(at, at);
      const { lh } = metric();
      area.scrollTop = Math.max(0, (l - 1) * lh - area.clientHeight / 3);
      sync();
    },
  };
}
