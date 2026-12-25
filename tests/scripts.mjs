// SPDX-License-Identifier: Apache-2.0
// Every script of the console and its IDE parses: its .js files, and the scripts written inside its pages. A browser
// drops a whole script for one bad character, and the page then stands there doing nothing.
//
//     node tests/scripts.mjs [FILE ...]      (all of console/ without arguments)
import { spawnSync } from 'node:child_process';
import { readdirSync, readFileSync, statSync } from 'node:fs';
import { dirname, join, relative } from 'node:path';
import { fileURLToPath } from 'node:url';

const ROOT = join(dirname(fileURLToPath(import.meta.url)), '..');
const under = (dir) => readdirSync(dir).flatMap((n) => {
  const p = join(dir, n);
  return n === 'node_modules' ? [] : statSync(p).isDirectory() ? under(p) : /\.(m?js|html)$/.test(n) ? [p] : [];
});

function parses(name, text, module) {
  const r = spawnSync(process.execPath, ['--check', `--input-type=${module ? 'module' : 'commonjs'}`, '-'], { input: text, encoding: 'utf8' });
  if (r.status === 0) return true;
  // the message without the line itself, which may be a page long
  console.error(`${name}: ${r.stderr.split('\n').map((l) => l.slice(0, 160)).filter((l) => l.trim() && !l.startsWith('    at ')).join('\n  ')}`);
  return false;
}

let count = 0, bad = 0;
for (const file of process.argv.length > 2 ? process.argv.slice(2) : under(join(ROOT, 'console'))) {
  const name = relative(ROOT, file), text = readFileSync(file, 'utf8');
  if (!file.endsWith('.html')) {
    const module = file.endsWith('.mjs') || /^\s*(import|export)\b/m.test(text);
    count++; bad += !parses(name, text, module);
    continue;
  }
  for (const m of text.matchAll(/<script\b([^>]*)>([\s\S]*?)<\/script>/g)) {
    if (/\bsrc=/.test(m[1]) || (/\btype=/.test(m[1]) && !/type="?(module|text\/javascript)/.test(m[1])) || !m[2].trim()) continue;
    const above = text.slice(0, m.index).split('\n').length - 1;              // so that a message's line is the page's
    count++; bad += !parses(name, '\n'.repeat(above) + m[2], /type="?module/.test(m[1]));
  }
}
if (bad || !count) { console.error(`scripts: ${bad} of ${count} do not parse`); process.exit(1); }
console.log(`scripts: ${count} of the console's parse`);
