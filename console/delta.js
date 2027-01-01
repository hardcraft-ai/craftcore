// SPDX-License-Identifier: Apache-2.0
// A new program as its difference from the one the board runs (common/delta.h says how it is written): what is sent
// over ++fw instead of the whole image when the board can take it and the program it runs is known here.

// The new image told from the old one. Steps along the new image; where it stops matching, the old one is searched
// for the longest piece that goes on from there, a wrong byte here and there allowed.
export function diff(old, now) {
  const BITS = 18, TRIES = 24, LEAST = 8, GIVE_UP = 12;
  const first = new Int32Array(1 << BITS).fill(-1), next = new Int32Array(old.length);
  const hash = (b, i) => Math.imul(b[i] | b[i + 1] << 8 | b[i + 2] << 16 | b[i + 3] << 24, 0x9E3779B1) >>> (32 - BITS);
  for (let i = old.length - 4; i >= 0; i--) { const h = hash(old, i); next[i] = first[h]; first[h] = i; }
  const out = [];
  const number = (v) => { for (; v > 127; v >>>= 7) out.push(v & 127 | 128); out.push(v); };
  const bytes = (from, to) => { for (let k = from; k < to; k++) out.push(now[k]); };
  // How well the old image from j goes on as the new one from i: a right byte is worth one, a wrong one costs two
  const along = (j, i) => {
    let score = 0, best = 0, length = 0;
    for (let k = 0; i + k < now.length && j + k < old.length; k++) {
      if (old[j + k] === now[i + k]) { if (++score > best) { best = score; length = k + 1; } }
      else if ((score -= 2) < best - GIVE_UP) break;
    }
    return [best, length];
  };
  let i = 0, done = 0, end = 0;         // in the new image: here, told so far; in the old: where the last copy ended
  while (i < now.length) {
    let from = end + i - done, [best, length] = from < old.length ? along(from, i) : [0, 0];
    if (best) best += 3;                // going straight on costs the least to tell
    if (i + 4 <= now.length && length < 4096) {
      for (let j = first[hash(now, i)], n = TRIES; j >= 0 && n; j = next[j], n--) {
        const [b, l] = along(j, i);
        if (b > best) { best = b; length = l; from = j; }
      }
    }
    if (best < LEAST) { i++; continue; }
    while (i > done && from > 0 && old[from - 1] === now[i - 1]) { i--; from--; length++; }
    number(i - done); bytes(done, i);
    number(length);
    const far = from - end - (i - done);
    number(far < 0 ? -2 * far - 1 : 2 * far);
    for (let k = 0; k < length;) {
      const a = k;
      while (k < length && old[from + k] === now[i + k]) k++;
      number(k - a);
      if (k === length) break;
      const w = k;
      while (k < length && old[from + k] !== now[i + k]) k++;
      number(k - w); bytes(i + w, i + k);
    }
    i += length; done = i; end = from + length;
  }
  if (done < now.length) { number(now.length - done); bytes(done, now.length); }
  return Uint8Array.from(out);
}

// The .fw files this browser has sent, by the SHA-256 of their image: the last few
const KEEP = 12;
const hex = (b) => [...b].map((x) => x.toString(16).padStart(2, '0')).join('');
const settled = (r) => new Promise((ok, no) => { r.onsuccess = () => ok(r.result); r.onerror = () => no(r.error); });
async function shelf(mode) {
  const open = indexedDB.open('craftcore-sent', 1);
  open.onupgradeneeded = () => open.result.createObjectStore('fw', { keyPath: 'sha' }).createIndex('at', 'at');
  const db = await settled(open);
  const t = db.transaction('fw', mode);
  t.oncomplete = t.onabort = () => db.close();
  return t.objectStore('fw');
}

// After a board took a program: kept for the next difference. A browser that keeps nothing sends whole images.
export async function remember(fw) {
  try {
    const s = await shelf('readwrite');
    await settled(s.put({ sha: hex(fw.subarray(12, 44)), at: Date.now(), fw: fw.slice() }));
    const keys = await settled(s.index('at').getAllKeys());
    for (const k of keys.slice(0, -KEEP)) s.delete(k);
  } catch { /* nothing kept */ }
}
export async function recall(sha) {
  try { return (await settled((await shelf('readonly')).get(sha)))?.fw ?? null; } catch { return null; }
}
// After an update that failed: the next try sends the whole image
export async function forget() { try { (await shelf('readwrite')).clear(); } catch { /* nothing kept */ } }

const image = (fw) => fw.subarray(new DataView(fw.buffer, fw.byteOffset, fw.byteLength).getUint32(4, true));

// Between ++fw begin and the first ++fw data: what to send, the difference when the board and this browser can, or
// else the image itself. reply(line) asks the board and gives its "ok" or "error" line, null when none came.
export async function body(reply, fw, known = recall) {
  const whole = { data: image(fw), delta: false };
  const r = /^ok (\d+) ([0-9a-f]{64})$/.exec(await reply('++fw base') || '');
  if (!r) return whole;                 // a craftcore from before differences
  const old = await known(r[2]);
  if (!old || image(old).length !== +r[1]) return whole;
  const data = diff(image(old), whole.data);
  if (data.length > whole.data.length * 0.8) return whole;
  let a = null;
  for (let n = 0; n < 3 && !a; n++) a = await reply(`++fw delta ${data.length}`);
  if (!a) throw new Error('no answer to ++fw delta');
  return a.startsWith('ok') ? { data, delta: true } : whole;
}
