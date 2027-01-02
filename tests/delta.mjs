// SPDX-License-Identifier: Apache-2.0
// The difference between two programs (console/delta.js), sent to the Pico's own ++fw (fw-pico/src/fw.c) on a flash in
// memory: what lands in slot B is the new program, whatever gets lost or damaged on the way is not installed.
//
//     node tests/delta.mjs FW_PICO [OLD.fw NEW.fw ...]      (programs of one's own as well)
import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import { createHash } from 'node:crypto';
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { createInterface } from 'node:readline';
import { body, diff } from '../console/delta.js';

const dir = mkdtempSync(join(tmpdir(), 'delta-'));
let seed = 1;
const random = (n) => { seed ^= seed << 13; seed ^= seed >>> 17; seed ^= seed << 5; return (seed >>> 0) % n; };

function pack(image, version, target = 'test') {
  const b = Buffer.alloc(96);
  b.write('BCFW'); b.writeUInt32LE(96, 4); b.writeUInt32LE(image.length, 8);
  createHash('sha256').update(image).digest().copy(b, 12);
  b.write(version, 44); b.write(target, 68);
  return new Uint8Array(Buffer.concat([b, image]));
}
function board(old) {
  const at = join(dir, 'old.fw'), slot = join(dir, 'b.bin');
  writeFileSync(at, old);
  const p = spawn(process.argv[2], [at, slot], { stdio: ['pipe', 'pipe', 'inherit'] });
  const lines = createInterface(p.stdout)[Symbol.asyncIterator]();
  const ask = async (l) => { p.stdin.write(l + '\n'); const r = await lines.next(); assert.ok(!r.done, `the board fell at: ${l.slice(0, 60)}`); return r.value; };
  return { ask, slot: async () => { await ask('slot B'); return readFileSync(slot); }, end: () => p.stdin.end() };
}
const begin = (fw) => {
  const b = Buffer.from(fw), text = (a, n) => b.toString('latin1', a, a + n).replace(/\0.*/s, '');
  return `++fw begin ${b.readUInt32LE(8)} ${b.toString('hex', 12, 44)} ${text(68, 16)} ${text(44, 24)}`;
};
// The senders' loop. rough: now and then a piece of another size, or a reply lost and the piece sent again
async function send(ask, data, rough) {
  let lines = 0;
  for (let sent = 0; sent < data.length;) {
    const n = rough ? 1 + random(288) : 288, l = `++fw data ${sent} ${Buffer.from(data.subarray(sent, sent + n)).toString('base64')}`;
    if (rough && !random(5)) await ask(l);
    const r = await ask(l), m = /^(?:ok|error: fw expected) (\d+)$/.exec(r);
    if (!m) return r;
    sent = +m[1];
    assert.ok(++lines < 20000, 'no progress');
  }
  return lines;
}

async function update(what, old, now, { rough = false, whole = false } = {}) {
  const b = board(old);
  assert.equal(await b.ask(begin(now)), 'ok 0');
  const w = await body(b.ask, now, async (sha) => (sha === Buffer.from(old.subarray(12, 44)).toString('hex') ? old : null));
  assert.equal(w.delta, !whole, what);
  const lines = await send(b.ask, w.data, rough);
  assert.equal(await b.ask('++fw end'), 'ok staged', what);
  assert.ok((await b.slot()).subarray(0, now.length - 96).equals(Buffer.from(now.subarray(96))), what);
  b.end();
  console.log(`ok ${what}: ${w.data.length} bytes for ${now.length - 96}, ${lines} lines`);
}

// A program of sorts: not repeating itself, and the same program with pieces put in, taken out, moved and changed
const bytes = (n) => Buffer.from(Array.from({ length: n }, () => random(256)));
const a = bytes(200000), moved = Buffer.concat([a.subarray(0, 50000), bytes(300), a.subarray(50000, 120000), a.subarray(121000), a.subarray(3000, 9000)]);
for (let i = 7; i < moved.length; i += 20 + random(150)) moved[i] ^= 1 + random(255);
const A = pack(a, '1.0.0');
try {
  await update('changed here and there', A, pack(moved, '1.1.0'));
  await update('the same, over a bad line', A, pack(moved, '1.1.0'), { rough: true });
  await update('the same program again', A, pack(a, '1.0.1'));
  await update('shorter', A, pack(a.subarray(0, 77777), '1.0.1'));
  await update('longer, by nothing new', pack(a.subarray(0, 77777), '0.9.0'), pack(Buffer.alloc(150000, a.subarray(0, 50000)), '1.0.0'));
  await update('another program: sent whole', A, pack(bytes(100000), '2.0.0'), { whole: true });
  for (let i = 3; i < process.argv.length; i += 2) {
    const [o, n] = [0, 1].map((k) => new Uint8Array(readFileSync(process.argv[i + k])));
    o.fill(0, 68, 84); n.fill(0, 68, 84); o.set(Buffer.from('test'), 68); n.set(Buffer.from('test'), 68);
    await update(process.argv.slice(i, i + 2).map((f) => f.split('/').pop()).join(' to '), o, n, { rough: i % 4 === 1 });
  }

  // A difference from another program, and damaged ones, leave nothing to install and the board standing
  const now = pack(moved, '1.1.0'), good = diff(a, moved);
  let refused = 0, unfit = 0;
  const b = board(A);
  assert.equal(await b.ask('++fw delta 10'), 'error: fw begin first');
  const tries = 300;
  for (let n = 0; n < tries; n++) {
    const bad = Uint8Array.from(good);
    if (!n) bad.set(diff(bytes(200000), moved).subarray(0, bad.length));
    else for (let k = 1 + random(4); k; k--) bad[random(n % 2 ? 2000 : bad.length)] ^= 1 << random(8);
    if (Buffer.compare(bad, good) === 0) { refused++; continue; }
    assert.equal(await b.ask(begin(now)), 'ok 0');
    assert.equal(await b.ask(`++fw delta ${bad.length}`), 'ok 0');
    if (typeof await send(b.ask, bad, false) === 'string') unfit++;
    assert.match(await b.ask('++fw end'), /^error: fw (image incomplete|checksum)/);
    assert.equal(await b.ask('++fw install'), 'error: fw nothing staged');
    refused++;
  }
  assert.equal(refused, tries);
  assert.ok(unfit);
  // and the whole image still goes after them
  assert.equal(await b.ask(begin(now)), 'ok 0');
  await send(b.ask, now.subarray(96), false);
  assert.equal(await b.ask('++fw end'), 'ok staged');
  b.end();
  console.log(`ok ${tries} damaged differences refused, ${unfit} of them on the way`);

  // A board from before differences answers with its list of commands: the image goes whole
  const w = await body(async () => 'error: fw status | verify | begin | data | end | install | confirm', now, async () => A);
  assert.equal(w.delta, false);
  assert.equal(w.data.length, moved.length);
  console.log('ok a board that knows no differences');
} finally { rmSync(dir, { recursive: true }); }
