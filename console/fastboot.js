// SPDX-License-Identifier: Apache-2.0
// Fastboot, as U-Boot (and Android bootloaders) speak it over USB, with WebUSB: variables, U-Boot commands with their
// output, and images of any size written to a partition. It runs as well on any object with WebUSB's USBDevice interface.
//
//   const fb = await open(device);
//   await fb.getvar('version');
//   await fb.shell('part list mmc 0');              // U-Boot: CONFIG_FASTBOOT_OEM_RUN and _CMD_OEM_CONSOLE
//   await fb.flash('rootfs', file, { progress });   // file: a File or Blob
//   await fb.leave('boot command');                 // the board goes on and leaves USB

export const FILTERS = [{ classCode: 0xff, subclassCode: 0x42, protocolCode: 0x03 }];
const MAX_COMMAND = 64, BLOCK = 4096;
const wait = (ms) => new Promise((ok) => setTimeout(ok, ms));

export async function open(device) {
  if (!device.opened) await device.open();
  if (!device.configuration) await device.selectConfiguration(1);
  let iface, alt;
  for (const i of device.configuration.interfaces) for (const a of i.alternates)
    if (a.interfaceClass === 0xff && a.interfaceSubclass === 0x42 && a.interfaceProtocol === 3) { iface = i; alt = a; }
  if (!alt) throw new Error('this device does not speak fastboot');
  await device.claimInterface(iface.interfaceNumber);
  const inEp = alt.endpoints.find((e) => e.direction === 'in' && e.type === 'bulk').endpointNumber;
  const outEp = alt.endpoints.find((e) => e.direction === 'out' && e.type === 'bulk').endpointNumber;

  let last = Promise.resolve();                 // one command at a time
  const alone = (f) => { const p = last.then(f); last = p.catch(() => {}); return p; };
  async function put(bytes) {
    const r = await device.transferOut(outEp, bytes);
    if (r.status !== 'ok') throw new Error(`USB: ${r.status}`);
  }
  const say = (text) => {
    const b = new TextEncoder().encode(text);
    if (b.length > MAX_COMMAND) throw new Error(`a fastboot command holds ${MAX_COMMAND} characters: "${text}" has ${b.length}`);
    return put(b);
  };
  async function answer(info = () => {}) {
    for (;;) {
      const r = await device.transferIn(inEp, 512);
      if (r.status !== 'ok') throw new Error(`USB: ${r.status}`);
      const text = new TextDecoder().decode(r.data), kind = text.slice(0, 4), rest = text.slice(4);
      if (kind === 'INFO' || kind === 'TEXT') info(rest);
      else if (kind === 'OKAY') return rest;
      else if (kind === 'DATA') return parseInt(rest, 16);
      else if (kind === 'FAIL') throw Object.assign(new Error(rest || 'the board says no'), { refused: true });
      else throw new Error(`an answer that is not fastboot: "${text.slice(0, 40)}"`);
    }
  }
  const command = (text, info) => alone(async () => { await say(text); return answer(info); });
  const getvar = (name) => command(`getvar:${name}`);
  async function download(bytes, progress = () => {}) {
    return alone(async () => {
      await say(`download:${bytes.length.toString(16).padStart(8, '0')}`);
      if (await answer() !== bytes.length) throw new Error('the board has no room for this piece');
      for (let i = 0; i < bytes.length; i += 1 << 20) {
        await put(bytes.subarray(i, i + (1 << 20)));
        progress(Math.min(1, (i + (1 << 20)) / bytes.length));
      }
      return answer();
    });
  }
  const console = async () => {
    const lines = [];
    await command('oem console', (l) => lines.push(l)).catch((e) => { if (!/empty/i.test(e.message)) throw e; });
    return lines.join('\n');
  };

  return {
    device, name: [device.manufacturerName, device.productName].filter(Boolean).join(' ') || 'fastboot',
    command, getvar, download, console,
    // A U-Boot command, and what it printed. Failing, the error carries the output.
    async shell(text) {
      await console().catch(() => {});          // what was printed before is not this command's
      let failed;
      try { await command(`oem run:${text}`); } catch (e) { failed = e; }
      const out = (await console()).trim();
      if (failed) throw Object.assign(new Error(`${text}: ${out.split('\n').pop() || failed.message}`), { output: out });
      return out;
    },
    // Writes an image into a partition, in pieces the board's memory holds. Runs of zeros travel as a number.
    async flash(part, file, { progress = () => {}, max = 64 << 20 } = {}) {
      const room = Number(await getvar('max-download-size').catch(() => 0)) || max;
      const size = Math.min(max, room);
      let sent = 0, pieces = 0;
      for await (const p of split(file, size)) {
        const at = (f) => progress((p.from + (p.to - p.from) * f) / file.size);
        await download(p.bytes, (f) => at(f * .5));
        await command(`flash:${part}`);
        at(1);
        sent += p.bytes.length; pieces++;
      }
      return { bytes: file.size, sent, pieces };
    },
    // A command that does not come back: the board starts something else. Done when it leaves USB; asked again once if it stays.
    async leave(text, ms = 8000) {
      return alone(async () => {
        let away = false, failed;
        await say(`oem run:${text}`);
        const reply = answer().then(() => {}, (e) => { if (e.refused) failed = e; else away = true; });
        for (let turn = 0; turn < 2; turn++) {
          await Promise.race([reply, wait(ms)]);
          if (failed) throw failed;
          if (away) return;
          if (!turn) await say(`oem run:${text}`).catch(() => { away = true; });
        }
        if (!away) throw new Error(`the board did not go on from "${text}"`);
      });
    },
    async close() { await device.close().catch(() => {}); },
  };
}

// ---- Android's sparse image: a file in pieces, each of which says where in the partition it goes

function zero(words) { for (let i = 0; i < words.length; i++) if (words[i]) return false; return true; }

export async function* split(file, max) {
  const head = new DataView(await file.slice(0, 28).arrayBuffer());
  if (head.byteLength === 28 && head.getUint32(0, true) === 0xed26ff3a) {
    if (file.size > max) throw new Error('this image is already in the sparse form and too big for the board in one piece: give the raw image');
    yield { bytes: new Uint8Array(await file.arrayBuffer()), from: 0, to: file.size };
    return;
  }
  const total = Math.ceil(file.size / BLOCK), READ = 4 << 20;
  let chunks = [], bytes = 28 + 12, first = 0, at = 0;       // chunks: { zeros } or { data: [Uint8Array], blocks }
  const piece = () => {
    const out = new Uint8Array(bytes + 12), v = new DataView(out.buffer);
    let o = 28, n = 0;
    const chunk = (type, blocks, body) => { v.setUint16(o, type, true); v.setUint32(o + 4, blocks, true); v.setUint32(o + 8, 12 + body, true); o += 12; n++; };
    if (first) chunk(0xcac3, first, 0);
    for (const c of chunks) {
      if (c.zeros) { chunk(0xcac2, c.zeros, 4); o += 4; continue; }
      chunk(0xcac1, c.blocks, c.blocks * BLOCK);
      for (const d of c.data) { out.set(d, o); o += d.length; }
      if (o % 4) throw new Error('sparse image: alignment');
    }
    if (at < total) chunk(0xcac3, total - at, 0);
    v.setUint32(0, 0xed26ff3a, true); v.setUint16(4, 1, true); v.setUint16(8, 28, true); v.setUint16(10, 12, true);
    v.setUint32(12, BLOCK, true); v.setUint32(16, total, true); v.setUint32(20, n, true);
    const p = { bytes: out.subarray(0, o), from: first * BLOCK, to: Math.min(at * BLOCK, file.size) };
    chunks = []; bytes = 28 + 12; first = at;
    return p;
  };
  for (let pos = 0; pos < file.size; pos += READ) {
    const raw = new Uint8Array(await file.slice(pos, pos + READ).arrayBuffer());
    let buf = raw;
    if (raw.length % BLOCK) { buf = new Uint8Array(Math.ceil(raw.length / BLOCK) * BLOCK); buf.set(raw); }
    for (let i = 0; i < buf.length; i += BLOCK) {
      const end = chunks[chunks.length - 1], empty = zero(new Uint32Array(buf.buffer, buf.byteOffset + i, BLOCK / 4));
      if (bytes + 12 + BLOCK + 12 > max) { yield piece(); i -= BLOCK; continue; }
      if (empty) { if (end?.zeros) end.zeros++; else { chunks.push({ zeros: 1 }); bytes += 16; } }
      else {
        const d = buf.subarray(i, i + BLOCK);
        if (end?.data) { end.data.push(d); end.blocks++; bytes += BLOCK; } else { chunks.push({ data: [d], blocks: 1 }); bytes += 12 + BLOCK; }
      }
      at++;
    }
  }
  if (chunks.length) yield piece();
}
