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
//     log(text, kind),        // kind 'i' a note, 'e' an error
//     status(text),           // the short line beside the build buttons
//     progress(fraction),     // 0..1, or null when done
//     choose(label),          // show a button with this label; resolves true when clicked, false if given up.
//                             // The browser's device chooser opens only from a click, hence the button.
//     link,                   // the board's serial line, or null: { port, craft, ask(line, {wait, match}),
//                             //   close(), reopen(ms) -> true when the same board answers on it again,
//                             //   hush(on): optional, the lines not shown while on }
//     target,                 // a probe's attached target (swd.js), or null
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
export async function allowedBootsel() {
  if (!navigator.usb) return null;
  const d = (await navigator.usb.getDevices()).find((x) => x.vendorId === PICO_VID && BOOT_PID[x.productId]);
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

// The page could not reach the board in its loader by itself: say what to do, and wait for the click that lets the
// browser ask which device
async function byHand(ctx, sent, { name, loader, hand, label, pick, settle }) {
  const choose = `click "${label}" and pick ${pick} in the list`;
  if (sent) ctx.log(`The board is in its ${loader} now. The browser asks once which device this page may use: ${choose}. From then on Build and write goes by itself.`, 'i');
  else ctx.log(`The ${name} is not connected. If it runs a craftcore program (hello, for one): open its serial port, and Build and write again: it restarts into its ${loader} by itself.\nOtherwise ${hand}. Then ${choose}.`, 'i');
  if (!(await ctx.choose(label))) return null;
  try { return await settle(); } catch { return null; }
}

async function afterWrite(ctx, t0, t1, what) {
  ctx.log(`${what}, in ${secs(t0)} s`, 'i');
  ctx.status(`written in ${secs(t0)} s`);
  if (ctx.link && ctx.link.port && (await ctx.link.reopen(8000))) ctx.log(`running again after ${secs(t1)} s`, 'i');
  else ctx.log('the board starts with it. Open its serial port to talk to it; from then on Build and write restarts it into its loader by itself', 'i');
}

async function installPico(ctx, r) {
  if (!navigator.usb) throw new Error(noUsb + ' Or download the .uf2 and drop it on the drive.');
  const t0 = performance.now(), usbLink = ctx.link && ctx.link.port ? ctx.link : null;
  let target = await allowedBootsel(), sent = false;
  if (!target && usbLink) {
    ctx.status('restarting the Pico into BOOTSEL…'); sent = true;
    await toBootsel(usbLink);
    for (let i = 0; i < 40 && !target; i++) { await wait(200); target = await allowedBootsel(); }
  }
  if (!target) {
    target = await byHand(ctx, sent, { name: 'Pico', loader: 'BOOTSEL', label: 'Choose the Pico', pick: '"RP2 Boot"',
      hand: 'hold the BOOTSEL button on the Pico while you plug USB in, then let go', settle: bootselDevice });
    if (!target) { ctx.status('not written'); ctx.log('Nothing chosen, nothing written. If "RP2 Boot" was not in the list, the Pico is not in BOOTSEL: see above.', 'i'); return false; }
  }
  if (target.chip !== r.chip) throw new Error(`that Pico is an ${target.chip.toUpperCase()} (${target.chip === 'rp2040' ? 'Pico, Pico W or Tiny 2040' : 'Pico 2 or Pico 2 W'}); this was built for an ${r.chip.toUpperCase()}: choose its board and build again`);
  ctx.status('writing…'); ctx.progress(0);
  const w = await writeUf2(target.device, target.chip, r.uf2, ctx.progress, true);
  await afterWrite(ctx, t0, performance.now(), `written: ${w.written} of ${w.sectors} flash sectors changed`);
  return true;
}

async function installStm32(ctx, r) {
  if (!navigator.usb) throw new Error(noUsb);
  const dfu = await import('./dfu.js');
  const findDfu = async () => (await navigator.usb.getDevices()).find((d) => dfu.FILTERS.some((f) => d.vendorId === f.vendorId && d.productId === f.productId));
  const t0 = performance.now(), usbLink = ctx.link && ctx.link.port ? ctx.link : null;
  let device = await findDfu(), sent = false;
  if (!device && usbLink && usbLink.craft) {
    ctx.status('restarting the board into DFU…'); sent = true;
    await usbLink.ask('++dfu', { wait: 800 });
    await usbLink.close();
    for (let i = 0; i < 40 && !device; i++) { await wait(200); device = await findDfu(); }
  }
  if (!device) {
    device = await byHand(ctx, sent, { name: 'STM32', loader: 'DFU mode', label: 'Choose the STM32', pick: '"STM32 BOOTLOADER"',
      hand: 'put it into DFU mode by hand: hold BOOT0 high (a button or jumper marked BOOT0 or BOOT) while you plug USB in or press RESET, then let go',
      settle: () => navigator.usb.requestDevice({ filters: dfu.FILTERS }) });
    if (!device) {
      ctx.status('not written');
      ctx.log('Nothing chosen, nothing written. If "STM32 BOOTLOADER" was not in the list, the board is not in DFU mode: see above.' +
        (/Windows/.test(navigator.userAgent) ? ' On Windows the DFU device also needs the WinUSB driver, once (Zadig installs it).' : ''), 'i');
      return false;
    }
  }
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
  const findBoot = async () => (await navigator.serial.getPorts()).find((p) => nrf.FILTERS.some((f) => p.getInfo().usbVendorId === f.usbVendorId));
  const t0 = performance.now(), usbLink = ctx.link && ctx.link.port ? ctx.link : null;
  let boot = await findBoot(), sent = false;
  if (!boot && usbLink) {
    // the touch: the port opened at 1200 baud and closed. craftcore's programs and the Arduino ones both take it.
    ctx.status('restarting the board into its bootloader…'); sent = true;
    const port = usbLink.port;
    await usbLink.close();
    try { await port.open({ baudRate: 1200 }); await port.close(); } catch {}
    for (let i = 0; i < 40 && !boot; i++) { await wait(250); boot = await findBoot(); }
  }
  if (!boot) {
    boot = await byHand(ctx, sent, { name: 'board', loader: 'bootloader', label: 'Choose the bootloader', pick: 'the board (on a XIAO: "XIAO nRF52840")',
      hand: 'press the board\'s reset button twice, quickly: its LED pulses and a drive (XIAO-SENSE, for one) appears',
      settle: () => navigator.serial.requestPort({ filters: nrf.FILTERS }) });
    if (!boot) { ctx.status('not written'); ctx.log('Nothing chosen, nothing written. If the board was not in the list, it is not in its bootloader: see above.', 'i'); return false; }
  }
  ctx.status('writing…'); ctx.progress(0);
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
  ctx.log(`${r.bin.length} bytes in the RAM in ${secs(t0)} s; the program runs. The flash was not touched: a restart brings its program back`, 'i');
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
  ctx.log(`written: ${w.written} of ${w.pages} pages changed in ${secs(t0)} s; the program runs`, 'i');
  ctx.status(`written in ${secs(t0)} s`);
  return true;
}

// ---------------------------------------------------------------- an ESP32: ++fw, or its ROM's loader
const ESP_CHIPS = ['esp32', 'esp32s3', 'esp32c3', 'esp32c6'];
const cstr = (b) => new TextDecoder().decode(b.subarray(0, b.indexOf(0) < 0 ? b.length : b.indexOf(0)));

// craftcore's ++fw, the steps of tools/update.py: begin, data, end, install, the restart, confirm. fw is a .fw file
// (a 96-byte header, then the program).
export async function fwUpdate(ctx, fw) {
  const link = ctx.link, v = new DataView(fw.buffer, fw.byteOffset, fw.byteLength);
  const size = v.getUint32(8, true), image = fw.subarray(v.getUint32(4, true));
  const sha = [...fw.subarray(12, 44)].map((x) => x.toString(16).padStart(2, '0')).join('');
  const version = cstr(fw.subarray(44, 68)), target = cstr(fw.subarray(68, 84));
  const reply = (l, wait = 5000) => link.ask(l, { wait, match: (x) => /^(ok|error)/.test(x) });
  let r = await reply(`++fw begin ${size} ${sha} ${target} ${version}`);
  if (!r || !r.startsWith('ok')) throw new Error(r || 'no answer to ++fw begin');
  const t0 = performance.now(), CHUNK = 288;
  if (link.hush) link.hush(true);
  try {
    for (let sent = 0; sent < size;) {
      r = await reply(`++fw data ${sent} ${btoa(String.fromCharCode(...image.subarray(sent, sent + CHUNK)))}`);
      if (r && r.startsWith('ok ')) sent = +r.slice(3);
      else if (r && r.startsWith('error: fw expected ')) sent = +r.slice(19);
      else if (r === null) continue;                 // a lost reply: the same piece again, the board says where it is
      else throw new Error(r);
      ctx.progress(sent / size);
    }
  } finally { if (link.hush) link.hush(false); }
  r = await reply('++fw end', 15000);
  if (r !== 'ok staged') throw new Error(r || 'no answer to ++fw end');
  ctx.log(`sent ${size} bytes in ${secs(t0)} s; the board restarts with it…`, 'i');
  ctx.status('restarting…'); ctx.progress(null);
  await reply('++fw install', 3000);
  await link.close();
  // the same port again (a bridge's stays, a chip's own USB comes back), and the board answering with the new version
  const t1 = performance.now();
  let id = null;
  for (const end = t1 + 90000; !id && performance.now() < end;) {
    if (!(await link.reopen(Math.max(1000, end - performance.now())))) break;
    for (let i = 0; i < 12 && !id; i++) id = await link.ask('++id', { wait: 1500, match: (x) => / \d+\.\d+\.\d+\S*$/.test(x) });
  }
  if (!id || !id.endsWith(` ${version}`)) throw new Error(`the new program is not running (${id || 'no answer'}): the previous one comes back by itself`);
  r = await reply('++fw confirm');
  if (!r || !r.startsWith('ok')) throw new Error(`++fw confirm: ${r || 'no answer'}; the previous program comes back in some minutes`);
  return { secs: secs(t0), back: secs(t1) };
}

async function installEsp(ctx, r) {
  const t0 = performance.now();
  if (ctx.link && ctx.link.port && ctx.link.craft) {
    ctx.status('writing…'); ctx.progress(0);
    const w = await fwUpdate(ctx, r.fw);
    ctx.log(`written and confirmed in ${w.secs} s; the program answered ${w.back} s after the restart`, 'i');
    ctx.status(`written in ${w.secs} s`);
    return true;
  }
  if (!('serial' in navigator)) throw new Error('This browser has no Web Serial: use Chrome or Edge on a computer.');
  const esp = await import('./esp.js');
  const img = esp.parse(r.bin);
  if (!img) throw new Error(`this page's loader writes an ESP32 or an ESP32-S3 for now: write it to this ${r.chip.toUpperCase()} with ++fw, from the program it runs (open its serial port)`);
  let port = ctx.link && ctx.link.port;
  if (port) await ctx.link.close();
  else {
    ctx.log('The board is not connected. If it runs a craftcore program (hello, for one): open its serial port, and Build and write again: the program goes over ++fw. Otherwise its ROM\'s loader writes it: click "Choose the ESP32" and pick its serial port (a board without a USB bridge: hold BOOT while you press RESET first).', 'i');
    if (!(await ctx.choose('Choose the ESP32'))) { ctx.status('not written'); return false; }
    port = await navigator.serial.requestPort({ filters: esp.FILTERS });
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
  if (ESP_CHIPS.includes(chip)) return chip === 'esp32c3' || chip === 'esp32c6' ? 'fw' : 'esp';
  if (chip === 'efr32' || chip === 'cc26x2' || chip === 'max32' || chip === 'sam' || chip === 'stm32h5' || chip === 'stm32g0' || chip === 'stm32wba' || chip === 'stm32wl3' || viaProbe) return 'probe';
  return { rp2040: 'bootsel', rp2350: 'bootsel', stm32: 'dfu', stm32l4: 'dfu', nrf52: 'serial dfu' }[chip] || 'probe';
}

export async function install(ctx, r) {
  if (!r || !r.ok) throw new Error('nothing built to write');
  try {
    if (r.ram) return await runRam(ctx, r);
    // an nRF52 program from address 0 has no bootloader before it (the nRF52 DK): only a probe writes it
    switch (method(r.chip, ctx.viaProbe || (r.chip === 'nrf52' && r.base === 0))) {
      case 'probe': return await installProbe(ctx, r);
      case 'bootsel': return await installPico(ctx, r);
      case 'dfu': return await installStm32(ctx, r);
      case 'esp': case 'fw': return await installEsp(ctx, r);
      default: return await installNrf52(ctx, r);
    }
  } catch (e) {
    if (/access|claim|security/i.test(e.message) && /Windows/.test(navigator.userAgent)) e.message += ' (on Windows this USB interface needs the WinUSB driver)';
    throw e;
  } finally { ctx.progress(null); }
}
