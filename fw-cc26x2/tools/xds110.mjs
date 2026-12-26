// SPDX-License-Identifier: Apache-2.0
// A CC26x2 LaunchPad through its own XDS110, from the command line: the console's debug-port code (console/cmsisdap.js,
// swd.js, flash.js) run in Node instead of a browser.
//
//   node xds110.mjs PROBE info                the chip, and whether its program runs; starts it again after
//   node xds110.mjs PROBE flash FILE.hex      writes a program and the chip's configuration, reads them back and starts
//                                             it; what the flash already holds is not written again
//   node xds110.mjs PROBE reset pin           starts the chip again by its reset pin, which also leaves its JTAG part off
//
// PROBE: the XDS110's serial number, always: no other
// probe of the computer is opened, not even to ask its name.
// It needs Node 20 or later and the package `usb` (npm install usb), found from here or in CRAFT_NODE_MODULES.
import { execFileSync } from 'node:child_process';
import { existsSync, readFileSync, readdirSync } from 'node:fs';
import { createRequire } from 'node:module';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';

const HERE = dirname(fileURLToPath(import.meta.url));
const CONSOLE = join(HERE, '..', '..', 'console');
const fail = (text) => { console.error(`xds110.mjs: ${text}`); process.exit(1); };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

// Where the system has the device of this serial number: { bus, address }, from its own list, nothing opened
function place(serial) {
  if (process.platform === 'darwin') {
    const out = execFileSync('ioreg', ['-p', 'IOUSB', '-l', '-w0'], { encoding: 'utf8', maxBuffer: 1 << 26 });
    for (const node of out.split('+-o ')) {
      const get = (k) => node.match(new RegExp(`"${k}" = "?([^"\\n]*)`))?.[1];
      if (Number(get('idVendor')) === 0x0451 && get('USB Serial Number') === serial)
        return { bus: Number(get('locationID')) >>> 24, address: Number(get('USB Address')) };
    }
    return null;
  }
  const root = '/sys/bus/usb/devices';
  const text = (d, f) => { try { return readFileSync(join(root, d, f), 'utf8').trim(); } catch { return ''; } };
  for (const d of existsSync(root) ? readdirSync(root) : [])
    if (text(d, 'idVendor') === '0451' && text(d, 'serial') === serial)
      return { bus: Number(text(d, 'busnum')), address: Number(text(d, 'devnum')) };
  return null;
}

function usbPackage() {
  for (const from of [join(HERE, 'x'), process.env.CRAFT_NODE_MODULES && join(process.env.CRAFT_NODE_MODULES, 'x')].filter(Boolean)) {
    try { return createRequire(from)('usb'); } catch (e) { if (e.code !== 'MODULE_NOT_FOUND') throw e; }
  }
  return fail('the package `usb` is not there: npm install usb, or CRAFT_NODE_MODULES=the node_modules folder that has it');
}

const [serial, what, arg] = process.argv.slice(2);
if (!/^\w+$/.test(serial ?? '') || !['info', 'flash', 'reset'].includes(what)
    || (what === 'flash' && !existsSync(arg ?? '')) || (what === 'reset' && arg !== 'pin'))
  fail('PROBE info | flash FILE.hex | reset pin');

const at = place(serial) ?? fail(`no XDS110 ${serial} on this computer`);
const { usb, WebUSBDevice } = usbPackage();
const found = usb.getDeviceList().find((d) => d.busNumber === at.bus && d.deviceAddress === at.address && d.deviceDescriptor.idVendor === 0x0451)
  ?? fail(`the XDS110 ${serial} is in the system's list but not in libusb's`);
let probe, code = 0;
try {
  const device = await WebUSBDevice.createInstance(found);
  const { open } = await import(join(CONSOLE, 'cmsisdap.js'));
  const { attach, look, lookText } = await import(join(CONSOLE, 'swd.js'));
  probe = await open(device);
  if (probe.serial !== serial) throw new Error(`the probe says it is ${probe.serial}`);
  if (what === 'reset') {
    await probe.reset(true); await sleep(50); await probe.reset(false);
  } else {
    await probe.speed(4000);
    const t = await attach(probe);
    if (t.chip?.family !== 'cc26x2') throw new Error(`${t.chip?.name ?? 'this chip'}: not a chip of this folder`);
    if (what === 'info') console.log(`${t.chip.name}, ${t.core}: ${lookText(await look(t))}`);
    else {
      const { program } = await import(join(CONSOLE, 'flash.js'));
      const { pieces: read } = await import(join(CONSOLE, 'dfu.js'));
      const pieces = read(arg, new Uint8Array(readFileSync(arg)));
      await t.halt();
      const r = await program(t, pieces);
      console.log(`Verified: ${pieces.reduce((n, p) => n + p[1].length, 0)} bytes, ${r?.written ? `${r.written} pages written` : 'already there'}`);
    }
    // The boot ROM waits for the debugger while JTAG is on: the reset pin takes it down, and the program starts as without a probe
    await t.reset();
  }
} catch (e) { console.error(`xds110.mjs: ${e.message}`); code = 1; }
await probe?.close?.().catch(() => {});
process.exit(code);
