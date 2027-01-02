// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 Hardcraft
//
// Putting a program built in the browser (webcc.js's result) onto its board, the way each kind of board takes it:
//   - a Pico (RP2040, RP2350): restarted into BOOTSEL, then its boot ROM's PICOBOOT interface writes the flash
//     sectors that changed;
//   - an STM32: ++dfu restarts it into its ROM's DFU bootloader, dfu.js writes the pages that changed;
//   - an nRF52840 with the Adafruit bootloader: a 1200 baud touch, then nrfdfu.js over the bootloader's port;
//   - an ESP32 that runs craftcore: ++fw over its serial port, as tools/update.py does (the previous program comes
//     back by itself if the new one does not answer); one that does not: its ROM's loader (esp.js) writes the
//     -full.bin;
//   - any chip on a debug probe (an EFR32 or SiXG301 always): flash.js through the probe's SWD.
// No page of its own: the page gives a context with what it shows and how it talks to the board.
//
//   await install(ctx, result)
//   ctx = {
//     log(text, kind),        // kind 'i' a note, 'e' an error, 'd' a detail of what went well
//     status(text),           // the short line beside the build buttons
//     progress(fraction),     // 0..1, or null when done
//     choose(label),          // show a button with this label; resolves true when clicked, false if given up.
//                             // The browser's device chooser opens only from a click, hence the button.
//     pick(what, settle, found), // optional, instead of choose: shows how to pick the board in the browser's list and
//                             // opens that list, by itself while the click that began the write still allows it.
//                             // what: { name, pick, hand, sent, label }; settle() opens the list and gives the device;
//                             // found() gives it when the page may use it already. Resolves the device, or null.
//     link,                   // the board's serial line, or null: { port, craft, ask(line, {wait, match}),
//                             //   close(), reopen(ms) -> true when the same board answers on it again,
//                             //   hush(on): optional, the lines not shown while on }
//     target,                 // a probe's attached target (swd.js), or null
//     met(role, device),      // optional: a device of the board's own that the write used ('loader'), to remember
//     viaProbe,               // write through the probe even when the board has its own way
//   }

const wait = (ms) => new Promise((ok) => setTimeout(ok, ms));
const secs = (t0) => ((performance.now() - t0) / 1000).toFixed(1);

// ---------------------------------------------------------------- a Pico in BOOTSEL: its boot ROM's PICOBOOT
export const PICO_VID = 0x2e8a, BOOT_PID = { 0x0003: 'rp2040', 0x000f: 'rp2350' };
const FAMILY = { rp2040: [0xe48bff56], rp2350: [0xe48bff59, 0xe48bff5a, 0xe48bff5b] };   // RP2350: ARM secure, ARM non-secure, RISC-V

// A .uf2 file's blocks gathered into 4 kB sectors of flash
export function uf2Sectors(buf, chip) {
  const sectors = new Map();
  let other = 0;
  for (let o = 0; o + 512 <= buf.length; o += 512) {
    const v = new DataView(buf.buffer, buf.byteOffset + o, 512);
    if (v.getUint32(0, true) !== 0x0A324655 || v.getUint32(4, true) !== 0x9E5D5157 || v.getUint32(508, true) !== 0x0AB16F30) continue;
    const flags = v.getUint32(8, true), addr = v.getUint32(12, true), size = v.getUint32(16, true);
    if (flags & 1) continue;                                          // not for the main flash
    if ((flags & 0x2000) && !FAMILY[chip].includes(v.getUint32(28, true))) { other++; continue; }
    if (addr < 0x10000000 || addr + size > 0x11000000) throw new Error(`a block at 0x${addr.toString(16)} is not in flash`);
    const at = addr & ~0xfff;
    if (!sectors.has(at)) sectors.set(at, new Uint8Array(4096).fill(0xff));
    sectors.get(at).set(buf.subarray(o + 32, o + 32 + size), addr - at);
  }
  if (!sectors.size) throw new Error(other ? `this .uf2 is for another chip than this Pico's ${chip.toUpperCase()}` : 'not a .uf2 file');
  return [...sectors].sort((a, b) => a[0] - b[0]);
}

async function picoboot(device) {
  await device.open();
  if (!device.configuration) await device.selectConfiguration(1);
  const iface = device.configuration.interfaces.find((i) => i.alternates[0].interfaceClass === 0xff);
  if (!iface) throw new Error('this Pico shows no PICOBOOT interface');
  await device.claimInterface(iface.interfaceNumber);
  const eps = iface.alternates[0].endpoints;
  const epOut = eps.find((e) => e.direction === 'out').endpointNumber, epIn = eps.find((e) => e.direction === 'in').endpointNumber;
  await device.controlTransferOut({ requestType: 'vendor', recipient: 'interface', request: 0x41, value: 0, index: iface.interfaceNumber });
  let token = 1;
  const u32 = (...xs) => { const b = new Uint8Array(4 * xs.length); const v = new DataView(b.buffer); xs.forEach((x, i) => v.setUint32(4 * i, x >>> 0, true)); return b; };
  async function cmd(id, args, { out = null, inLen = 0 } = {}) {
    const c = new Uint8Array(32), v = new DataView(c.buffer);
    v.setUint32(0, 0x431fd10b, true); v.setUint32(4, token++, true);
    v.setUint8(8, id); v.setUint8(9, args.length); v.setUint32(12, out ? out.length : inLen, true);
    c.set(args, 16);
    const ok = (r) => { if (r.status !== 'ok') throw new Error(`PICOBOOT command 0x${id.toString(16)}: ${r.status}`); return r; };
    ok(await device.transferOut(epOut, c));
    let data = null;
    if (out) ok(await device.transferOut(epOut, out));
    if (inLen) data = new Uint8Array(ok(await device.transferIn(epIn, inLen)).data.buffer);
    if (inLen) ok(await device.transferOut(epOut, new Uint8Array(0))); else ok(await device.transferIn(epIn, 64));
    return data;
  }
  return {
    exclusive: () => cmd(0x01, new Uint8Array([1])),
    exitXip: () => cmd(0x06, new Uint8Array(0)),
    erase: (addr, n) => cmd(0x03, u32(addr, n)),
    write: (addr, data) => cmd(0x05, u32(addr, data.length), { out: data }),
    read: (addr, n) => cmd(0x84, u32(addr, n), { inLen: n }),
    // RP2040: REBOOT (pc 0 = from flash, stack, delay); RP2350: REBOOT2 (flags 0 = normal, delay)
    reboot: (chip) => (chip === 'rp2040' ? cmd(0x02, u32(0, 0x20042000, 300)) : cmd(0x0a, u32(0, 300, 0, 0))).catch(() => {}),
    close: () => device.close().catch(() => {}),
  };
}

// skipSame: a sector that already reads as wanted is left alone (a rebuilt program changes only some of them)
export async function writeUf2(device, chip, uf2, progress = () => {}, skipSame = false) {
  const sectors = uf2Sectors(uf2, chip);
  const pb = await picoboot(device);
  try {
    await pb.exclusive();
    await pb.exitXip();
    let n = 0, written = 0;
    for (const [at, data] of sectors) {
      if (skipSame) {
        const now = await pb.read(at, 4096);
        if (!now.some((x, i) => x !== data[i])) { progress(++n / sectors.length); continue; }
      }
      written++;
      await pb.erase(at, 4096);
      for (let i = 0; i < 4096; i += 256) await pb.write(at + i, data.subarray(i, i + 256));
      const back = await pb.read(at, 4096);
      if (back.some((x, i) => x !== data[i])) throw new Error(`flash at 0x${at.toString(16)} reads back otherwise than written`);
      progress(++n / sectors.length);
    }
    await pb.reboot(chip);
    return { kb: sectors.length * 4, written, sectors: sectors.length };
  } finally { await pb.close(); }
}

const noUsb = 'This browser has no WebUSB: use Chrome or Edge on a computer.';
export async function bootselDevice() {
  if (!navigator.usb) throw new Error(noUsb);
  const device = await navigator.usb.requestDevice({ filters: Object.keys(BOOT_PID).map((p) => ({ vendorId: PICO_VID, productId: +p })) });
  return { device, chip: BOOT_PID[device.productId] };
}
// A Pico in BOOTSEL this page was allowed to use before
// (not: one that was in BOOTSEL already, when the one meant is on its way there: they all look the same)
export async function allowedBootsel(not = null) {
  if (!navigator.usb) return null;
  const d = (await navigator.usb.getDevices()).find((x) => x !== not && x.vendorId === PICO_VID && BOOT_PID[x.productId]);
  return d ? { device: d, chip: BOOT_PID[d.productId] } : null;
}

// A Pico on USB restarts into BOOTSEL on ++bootsel (craftcore), or when its port is opened at 1200 baud and closed
// (the Pico SDK's USB serial).
export async function toBootsel(link) {
  const port = link.port;
  if (link.craft) {
    const r = await link.ask('++bootsel', { wait: 800 });
    if (r && r.startsWith('ok')) { await link.close(); return; }
  }
  await link.close();
  try { await port.open({ baudRate: 1200 }); await wait(100); await port.close(); } catch {}
}

// A board back from its restart, in its loader: the device when this page may use it already, or null. A page that
// can open the browser's list (ctx.pick) does not wait long for a kind of loader it was never allowed: the list can
// open without another click only within some five seconds of the last one.
const allowedOnce = (kind, now) => { try { if (now) localStorage.setItem('craft-loader-' + kind, '1'); return localStorage.getItem('craft-loader-' + kind) === '1'; } catch { return true; } };
// A board removed by the user: a page can give up its leave to use a device only while the device is there, and a
// loader is there only during a write. So it is noted here, and given up when the loader next appears.
const LOADER_OF = { bootsel: 'pico', dfu: 'stm32', 'serial dfu': 'nrf52' };
export function forgetLoader(chip) { const kind = LOADER_OF[method(chip)]; if (kind) localStorage.setItem('craft-loader-' + kind, 'forget'); }
const unlessForgotten = (kind, find) => async () => {
  const d = await find();
  if (!d || localStorage.getItem('craft-loader-' + kind) !== 'forget') return d;
  localStorage.removeItem('craft-loader-' + kind);
  await (d.device || d).forget?.();
  return null;
};
async function comesBack(ctx, kind, found, ms) {
  let d = null;
  for (const end = performance.now() + (!ctx.pick ? ms : allowedOnce(kind) ? 3000 : 1000); !d && performance.now() < end;) { await wait(200); d = await found(); }
  if (d) allowedOnce(kind, true);
  return d;
}

// The page could not reach the board in its loader by itself: say what to do, and wait for the click that lets the
// browser ask which device
async function byHand(ctx, sent, { kind, name, hand, label, pick, settle, found }) {
  let d = null;
  if (ctx.pick) d = await ctx.pick({ name, pick, hand, sent, label }, settle, found);
  else {
    ctx.log(sent ? `Press "${label}" and pick ${pick}: the browser asks this once.`
      : `The ${name} is not connected: ${hand}. Then press "${label}" and pick ${pick}.`, 'i');
    if (!(await ctx.choose(label))) return null;
    try { d = await settle(); } catch { return null; }
  }
  if (d) allowedOnce(kind, true);
  return d;
}

async function afterWrite(ctx, t0, t1, what) {
  ctx.log(`${what}, in ${secs(t0)} s`, 'd');
  ctx.status(`written in ${secs(t0)} s`);
  if (ctx.link && ctx.link.port && (await ctx.link.reopen(8000))) ctx.log(`running again after ${secs(t1)} s`, 'd');
}

async function installPico(ctx, r) {
  if (!navigator.usb) throw new Error(noUsb + ' Or download the .uf2 and drop it on the drive.');
  const t0 = performance.now(), usbLink = ctx.link && ctx.link.port ? ctx.link : null;
  // with the board on its port, another Pico in BOOTSEL is not the one to write
  const stray = usbLink ? (await allowedBootsel())?.device : null;
  const find = unlessForgotten('pico', () => allowedBootsel(stray));
  let target = await find(), sent = false;
  if (!target && usbLink) {
    ctx.status('restarting the Pico into BOOTSEL…'); sent = true;
    await toBootsel(usbLink);
    target = await comesBack(ctx, 'pico', find, 8000);
  }
  if (!target) {
    target = await byHand(ctx, sent, { kind: 'pico', name: 'Pico', label: 'Choose the Pico', pick: '"RP2 Boot"',
      hand: 'hold the BOOTSEL button on the Pico while you plug USB in, then let go', settle: bootselDevice, found: find });
    if (!target) { ctx.status('not written'); ctx.log('Nothing written. No "RP2 Boot" in the list? The Pico is not in BOOTSEL.', 'i'); return false; }
  }
  ctx.met?.('loader', target.device);
  if (target.chip !== r.chip) throw new Error(`that Pico is an ${target.chip.toUpperCase()} (${target.chip === 'rp2040' ? 'Pico, Pico W or Tiny 2040' : 'Pico 2 or Pico 2 W'}); this was built for an ${r.chip.toUpperCase()}: choose its board and build again`);
  ctx.status('writing…'); ctx.progress(0);
  const w = await writeUf2(target.device, target.chip, r.uf2, ctx.progress, true);
  await afterWrite(ctx, t0, performance.now(), `written: ${w.written} of ${w.sectors} flash sectors changed`);
  return true;
}

async function installStm32(ctx, r) {
  if (!navigator.usb) throw new Error(noUsb);
  const dfu = await import('./dfu.js');
  const findDfu = unlessForgotten('stm32', async () => (await navigator.usb.getDevices()).find((d) => dfu.FILTERS.some((f) => d.vendorId === f.vendorId && d.productId === f.productId)));
  const t0 = performance.now(), usbLink = ctx.link && ctx.link.port ? ctx.link : null;
  let device = await findDfu(), sent = false;
  if (!device && usbLink && usbLink.craft) {
    ctx.status('restarting the board into DFU…'); sent = true;
    await usbLink.ask('++dfu', { wait: 800 });
    await usbLink.close();
    device = await comesBack(ctx, 'stm32', findDfu, 8000);
  }
  if (!device) {
    device = await byHand(ctx, sent, { kind: 'stm32', name: 'STM32', label: 'Choose the STM32', pick: '"STM32 BOOTLOADER"',
      hand: 'put it into DFU mode by hand: hold BOOT0 high (a button or jumper marked BOOT0 or BOOT) while you plug USB in or press RESET, then let go',
      settle: () => navigator.usb.requestDevice({ filters: dfu.FILTERS }), found: findDfu });
    if (!device) {
      ctx.status('not written');
      ctx.log('Nothing written. No "STM32 BOOTLOADER" in the list? The board is not in DFU mode.' +
        (/Windows/.test(navigator.userAgent) ? ' On Windows the DFU device also needs the WinUSB driver, once (Zadig installs it).' : ''), 'i');
      return false;
    }
  }
  ctx.met?.('loader', device);
  const d = await dfu.open(device);
  ctx.status('writing…'); ctx.progress(0);
  const w = await d.install([[r.base, r.bin]], { progress: ctx.progress });
  await d.leave(r.base);
  await afterWrite(ctx, t0, performance.now(), `written: ${w.written} of ${w.pages} flash pages changed`);
  return true;
}

async function installNrf52(ctx, r) {
  if (!('serial' in navigator)) throw new Error('This browser has no Web Serial: use Chrome or Edge on a computer.');
  const nrf = await import('./nrfdfu.js');
  const findBoot = unlessForgotten('nrf52', async () => (await navigator.serial.getPorts()).find((p) => nrf.FILTERS.some((f) => p.getInfo().usbVendorId === f.usbVendorId)));
  const t0 = performance.now(), usbLink = ctx.link && ctx.link.port ? ctx.link : null;
  let boot = await findBoot(), sent = false;
  if (!boot && usbLink) {
    // the touch: the port opened at 1200 baud and closed. craftcore's programs and the Arduino ones both take it.
    ctx.status('restarting the board into its bootloader…'); sent = true;
    const port = usbLink.port;
    await usbLink.close();
    try { await port.open({ baudRate: 1200 }); await port.close(); } catch {}
    boot = await comesBack(ctx, 'nrf52', findBoot, 10000);
  }
  if (!boot) {
    boot = await byHand(ctx, sent, { kind: 'nrf52', name: 'board', label: 'Choose the bootloader', pick: r.board === 'xiao_nrf52840' ? '"XIAO nRF52840"' : 'the board (on a XIAO: "XIAO nRF52840")',
      hand: 'press the board\'s reset button twice, quickly: its LED pulses and a drive (XIAO-SENSE, for one) appears',
      settle: () => navigator.serial.requestPort({ filters: nrf.FILTERS }), found: findBoot });
    if (!boot) { ctx.status('not written'); ctx.log('Nothing written. The board not in the list? It is not in its bootloader.', 'i'); return false; }
  }
  ctx.status('writing…'); ctx.progress(0);
  ctx.met?.('loader', boot);
  await boot.open({ baudRate: 115200 });
  let w;
  try { w = await nrf.install(boot, r.bin, { progress: ctx.progress }); } finally { try { await boot.close(); } catch {} }
  await afterWrite(ctx, t0, performance.now(), `written: ${w.kb} kB, checked by the bootloader`);
  return true;
}

async function runRam(ctx, r) {
  const t = ctx.target;
  if (!t) throw new Error('connect the board\'s debug probe first: it puts the program into the RAM');
  const t0 = performance.now();
  ctx.status('loading into RAM…');
  await t.runFromRam(r.base, r.bin);
  ctx.log(`${r.bin.length} bytes in the RAM in ${secs(t0)} s; the program runs. The flash was not touched: a restart brings its program back`, 'd');
  return true;
}

async function installProbe(ctx, r) {
  const t = ctx.target;
  if (!t) throw new Error('connect the board\'s debug probe first');
  const pieces = r.pieces ?? (r.bin && [[r.base ?? 0, r.bin]]);
  if (!pieces) throw new Error('this build has no plain program to write through a probe');
  const c = t.chip, base = pieces[0][0], end = Math.max(...pieces.map(([a, b]) => a + b.length));
  if (c.flashSize && (base < c.flash || end > c.flash + c.flashSize)) {
    throw new Error(`the probe is on ${c.name}, whose flash is 0x${c.flash.toString(16)}..0x${(c.flash + c.flashSize).toString(16)}: this program is for 0x${base.toString(16)}. Is it the right probe, and the right board?`);
  }
  const flash = await import('./flash.js');
  const t0 = performance.now();
  ctx.status('writing…'); ctx.progress(0);
  const w = await flash.program(t, pieces, { progress: ctx.progress });
  await t.reset();
  ctx.log(`written: ${w.written} of ${w.pages} pages changed in ${secs(t0)} s; the program runs`, 'd');
  ctx.status(`written in ${secs(t0)} s`);
  return true;
}

// ---------------------------------------------------------------- an ESP32: ++fw, or its ROM's loader
const ESP_CHIPS = ['esp32', 'esp32s3', 'esp32c3', 'esp32c6'];
const cstr = (b) => new TextDecoder().decode(b.subarray(0, b.indexOf(0) < 0 ? b.length : b.indexOf(0)));

// craftcore's ++fw, the steps of tools/update.py: begin, data, end, install, the restart, confirm. fw is a .fw file
// (a 96-byte header, then the program).
const RUNS = / (\d+\.\d+\.\d+\S*)( \(\w+\))?$/;      // the end of ++id's answer: the version, and in a program in Rust the board
export async function fwUpdate(ctx, fw) {
  const link = ctx.link, v = new DataView(fw.buffer, fw.byteOffset, fw.byteLength);
  const size = v.getUint32(8, true), image = fw.subarray(v.getUint32(4, true));
  const sha = [...fw.subarray(12, 44)].map((x) => x.toString(16).padStart(2, '0')).join('');
  const version = cstr(fw.subarray(44, 68)), target = cstr(fw.subarray(68, 84));
  const reply = (l, wait = 5000) => link.ask(l, { wait, match: (x) => /^(ok|error)/.test(x) });
  let r = await reply(`++fw begin ${size} ${sha} ${target} ${version}`);
  if (!r || !r.startsWith('ok')) throw new Error(r || 'no answer to ++fw begin');
  const t0 = performance.now(), CHUNK = 288;
  // What is sent: the difference from the program the board runs, when both know that one (delta.js), or the image
  const d = await import('./delta.js').catch(() => null), what = d ? await d.body(reply, fw) : { data: image };
  const all = what.data.length;
  if (link.hush) link.hush(true);
  try {
    for (let sent = 0; sent < all;) {
      r = await reply(`++fw data ${sent} ${btoa(String.fromCharCode(...what.data.subarray(sent, sent + CHUNK)))}`);
      if (r && r.startsWith('ok ')) sent = +r.slice(3);
      else if (r && r.startsWith('error: fw expected ')) sent = +r.slice(19);
      else if (r === null) continue;                 // a lost reply: the same piece again, the board says where it is
      else { if (what.delta) d.forget(); throw new Error(r); }
      ctx.progress(sent / all);
    }
  } finally { if (link.hush) link.hush(false); }
  r = await reply('++fw end', 15000);
  if (r !== 'ok staged') { if (what.delta) d.forget(); throw new Error(r || 'no answer to ++fw end'); }
  ctx.log(`sent ${what.delta ? `${all} bytes, the changes in ${size},` : `${size} bytes`} in ${secs(t0)} s; the board restarts with it…`, 'd');
  ctx.status('restarting…'); ctx.progress(null);
  await reply('++fw install', 3000);
  await link.close();
  // the same port again (a bridge's stays, a chip's own USB comes back), and the board answering with the new version
  const t1 = performance.now();
  let id = null;
  for (const end = t1 + 90000; !id && performance.now() < end;) {
    if (!(await link.reopen(Math.max(1000, end - performance.now())))) break;
    for (let i = 0; i < 12 && !id; i++) id = await link.ask('++id', { wait: 1500, match: (x) => RUNS.test(x) });
  }
  if (!id || id.match(RUNS)[1] !== version) throw new Error(`the new program is not running (${id || 'no answer'}): the previous one comes back by itself`);
  r = await reply('++fw confirm');
  if (!r || !r.startsWith('ok')) throw new Error(`++fw confirm: ${r || 'no answer'}; the previous program comes back in some minutes`);
  if (d) d.remember(fw);
  return { secs: secs(t0), back: secs(t1) };
}

async function installEsp(ctx, r) {
  const t0 = performance.now();
  if (ctx.link && ctx.link.port && ctx.link.craft) {
    ctx.status('writing…'); ctx.progress(0);
    const w = await fwUpdate(ctx, r.fw);
    ctx.log(`written and confirmed in ${w.secs} s; the program answered ${w.back} s after the restart`, 'd');
    ctx.status(`written in ${w.secs} s`);
    return true;
  }
  if (!('serial' in navigator)) throw new Error('This browser has no Web Serial: use Chrome or Edge on a computer.');
  const esp = await import('./esp.js');
  const img = esp.parse(r.bin);
  if (!img) throw new Error(`this is not a program that ${r.chip.toUpperCase()} starts from`);
  let port = ctx.link && ctx.link.port;
  if (port) await ctx.link.close();
  else {
    port = await byHand(ctx, false, { kind: 'esp32', name: 'board', label: 'Choose the ESP32', pick: 'its serial port',
      hand: 'plug it in (one without a USB bridge: then hold BOOT while you press RESET)', settle: () => navigator.serial.requestPort({ filters: esp.FILTERS }) });
    if (!port) { ctx.status('not written'); return false; }
  }
  ctx.status('restarting the board into its loader…');
  const e = await esp.connect(port);
  let w;
  try {
    if (e.chip !== r.chip) throw new Error(`that board is an ${e.chip.toUpperCase()}; this was built for an ${r.chip.toUpperCase()}: choose its board and build again`);
    ctx.status('writing…'); ctx.progress(0);
    w = await e.write(img, ctx.progress);
    await e.run();
  } finally { await e.close(); }
  await afterWrite(ctx, t0, performance.now(), `written and checked: ${w.written} of ${w.pieces} pieces changed, ${w.kb} kB`);
  return true;
}

// How a board takes its program, for the page to say
export function method(chip, viaProbe = false) {
  if (ESP_CHIPS.includes(chip)) return 'esp';
  if (chip === 'efr32' || chip === 'cc26x2' || chip === 'max32' || chip === 'sam' || chip === 'stm32h5' || chip === 'stm32g0' || chip === 'stm32wba' || chip === 'stm32wl3' || viaProbe) return 'probe';
  return { rp2040: 'bootsel', rp2350: 'bootsel', stm32: 'dfu', stm32l4: 'dfu', nrf52: 'serial dfu' }[chip] || 'probe';
}

// What was written is kept for the next ++fw update, which then sends only the changes (delta.js)
export async function install(ctx, r) {
  const done = await write(ctx, r);
  if (done && r.fw && !r.ram) import('./delta.js').then((d) => d.remember(r.fw)).catch(() => {});
  return done;
}

async function write(ctx, r) {
  if (!r || !r.ok) throw new Error('nothing built to write');
  try {
    if (r.ram) return await runRam(ctx, r);
    // an nRF52 program from address 0 has no bootloader before it (the nRF52 DK): only a probe writes it
    switch (method(r.chip, ctx.viaProbe || (r.chip === 'nrf52' && r.base === 0))) {
      case 'probe': return await installProbe(ctx, r);
      case 'bootsel': return await installPico(ctx, r);
      case 'dfu': return await installStm32(ctx, r);
      case 'esp': return await installEsp(ctx, r);
      default: return await installNrf52(ctx, r);
    }
  } catch (e) {
    if (/access|claim|security/i.test(e.message) && /Windows/.test(navigator.userAgent)) e.message += ' (on Windows this USB interface needs the WinUSB driver)';
    throw e;
  } finally { ctx.progress(null); }
}
