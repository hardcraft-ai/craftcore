// SPDX-License-Identifier: Apache-2.0
// A Silicon Labs board through its own J-Link, from the command line: the console's debug-port code (console/jlink.js,
// swd.js, flash.js) run in Node instead of a browser.
//
//   node jlink.mjs PROBE info                 the chip, and whether its program runs
//   node jlink.mjs PROBE flash FILE.bin       writes a program at the flash's start, reads it back and starts it; what the
//                                             flash already holds is not written again
//   node jlink.mjs PROBE ram FILE.bin         a program built with CRAFT_RAM_RUN, loaded into RAM and started
//   node jlink.mjs PROBE reset core|pin       starts the chip again: through its core, or by the reset pin
//
// PROBE: the J-Link's serial number, always: no other J-Link of the computer is opened, not even to ask its name.
// Another platform's flash.sh says in CRAFT_CHIPS which chip families it writes; without it, Silicon Labs' own.
// CRAFT_HOST: the computer the J-Link is plugged into, when it is another one. This file, the console's code and FILE go
// there over ssh into a folder of their own, are run there and taken away; CRAFT_HOST_NODE is Node there (node), and
// CRAFT_HOST_NODE_MODULES the node_modules folder that has `usb`.
// It needs Node 20 or later and the package `usb` (npm install usb), found from here or in CRAFT_NODE_MODULES.
import { execFileSync, spawnSync } from 'node:child_process';
import { existsSync, readFileSync, readdirSync } from 'node:fs';
import { createRequire } from 'node:module';
import { basename, dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const HERE = dirname(fileURLToPath(import.meta.url));
const CONSOLE = join(HERE, '..', '..', 'console');
const fail = (text) => { console.error(`jlink.mjs: ${text}`); process.exit(1); };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const bare = (s) => String(s).replace(/^0+/, '');

// Where the system has the device of this serial number: { bus, address }, from its own list, nothing opened
function place(serial) {
  if (process.platform === 'darwin') {
    const out = execFileSync('ioreg', ['-p', 'IOUSB', '-l', '-w0'], { encoding: 'utf8', maxBuffer: 1 << 26 });
    for (const node of out.split('+-o ')) {
      const get = (k) => node.match(new RegExp(`"${k}" = "?([^"\\n]*)`))?.[1];
      if (Number(get('idVendor')) === 0x1366 && bare(get('USB Serial Number') ?? '') === bare(serial))
        return { bus: Number(get('locationID')) >>> 24, address: Number(get('USB Address')) };
    }
    return null;
  }
  const root = '/sys/bus/usb/devices';
  const text = (d, f) => { try { return readFileSync(join(root, d, f), 'utf8').trim(); } catch { return ''; } };
  for (const d of existsSync(root) ? readdirSync(root) : [])
    if (text(d, 'idVendor') === '1366' && bare(text(d, 'serial')) === bare(serial))
      return { bus: Number(text(d, 'busnum')), address: Number(text(d, 'devnum')) };
  return null;
}

// The same command on the computer that has the probe → its exit code
function there(host) {
  const quote = (s) => `'${String(s).replaceAll("'", "'\\''")}'`;
  const ssh = (command, input) => spawnSync('ssh', ['-o', 'BatchMode=yes', '-o', 'ConnectTimeout=10', host, command],
    { input, stdio: ['pipe', 'pipe', 'inherit'], maxBuffer: 1 << 26 });
  const root = join(HERE, '..', '..'), file = ['flash', 'ram'].includes(what);
  const tar = spawnSync('tar', ['cf', '-', '-C', root, 'fw-efr32/tools/jlink.mjs',
    ...readdirSync(CONSOLE).filter((f) => f.endsWith('.js')).map((f) => `console/${f}`),
    ...(file ? ['-C', dirname(resolve(arg)), basename(arg)] : [])], { maxBuffer: 1 << 28, env: { ...process.env, COPYFILE_DISABLE: '1' } });
  if (tar.status !== 0) fail(`tar: ${tar.stderr}`);
  const env = { CRAFT_CHIPS: process.env.CRAFT_CHIPS, CRAFT_NODE_MODULES: process.env.CRAFT_HOST_NODE_MODULES };
  const set = Object.entries(env).filter(([, v]) => v).map(([k, v]) => `${k}=${quote(v)}`).join(' ');
  const r = ssh(`d=$(mktemp -d) && trap 'rm -rf "$d"' EXIT && cd "$d" && tar xf - && env ${set} ${quote(process.env.CRAFT_HOST_NODE || 'node')} ` +
    `fw-efr32/tools/jlink.mjs ${quote(serial)} ${what} ${file ? `./${quote(basename(arg))}` : quote(arg ?? '')}`, tar.stdout);
  process.stdout.write(r.stdout ?? '');
  return r.status ?? 1;
}

function usbPackage() {
  for (const from of [join(HERE, 'x'), process.env.CRAFT_NODE_MODULES && join(process.env.CRAFT_NODE_MODULES, 'x')].filter(Boolean)) {
    try { return createRequire(from)('usb'); } catch (e) { if (e.code !== 'MODULE_NOT_FOUND') throw e; }
  }
  return fail('the package `usb` is not there: npm install usb, or CRAFT_NODE_MODULES=the node_modules folder that has it');
}

const [serial, what, arg] = process.argv.slice(2);
if (!/^\d+$/.test(serial ?? '') || !['info', 'flash', 'ram', 'reset'].includes(what)
    || (['flash', 'ram'].includes(what) && !existsSync(arg ?? '')) || (what === 'reset' && !['core', 'pin'].includes(arg)))
  fail('PROBE info | flash FILE.bin | ram FILE.bin | reset core|pin');

if (process.env.CRAFT_HOST) process.exit(there(process.env.CRAFT_HOST));

const at = place(serial) ?? fail(`no J-Link ${serial} on this computer`);
const { usb, WebUSBDevice } = usbPackage();
const found = usb.getDeviceList().find((d) => d.busNumber === at.bus && d.deviceAddress === at.address && d.deviceDescriptor.idVendor === 0x1366)
  ?? fail(`the J-Link ${serial} is in the system's list but not in libusb's`);
let probe, code = 0;
try {
  const device = await WebUSBDevice.createInstance(found);
  const { open } = await import(join(CONSOLE, 'jlink.js'));
  const { attach, look, lookText } = await import(join(CONSOLE, 'swd.js'));
  // Another program that looks through every J-Link of the computer has it for a moment: a few seconds are waited
  for (const end = Date.now() + 5000; !probe;) {
    try { probe = await open(device); } catch (e) {
      if (!/in use/.test(e.message) || Date.now() > end) throw e;
      await sleep(300);
    }
  }
  if (bare(probe.serial) !== bare(serial)) throw new Error(`the probe says it is ${probe.serial}`);
  if (what === 'reset' && arg === 'pin') {
    await probe.reset(true); await sleep(50); await probe.reset(false);
  } else {
    await probe.speed?.(4000);
    // A program that sleeps with the debug port off does not answer: what replaces or restarts it takes hold under reset
    const t = await attach(probe).catch((e) => {
      if (what === 'info' || !/target/.test(e.message)) throw e;
      return attach(probe, { underReset: true });
    });
    if (what === 'info') console.log(`${t.chip.name}, ${t.core}: ${lookText(await look(t))}`);
    else if (what === 'reset') await t.write32(0xe000ed0c, 0x05fa0004).catch(() => {});     // AIRCR: some chips go before they answer
    else {
      const bytes = new Uint8Array(readFileSync(arg));
      if (!(process.env.CRAFT_CHIPS ?? 'efr32s2 efr32s3').split(' ').includes(t.chip.family)) throw new Error(`${t.chip.name}: not a chip of this folder`);
      if (what === 'ram') {
        await t.runFromRam(0x20000000, bytes);
        console.log(`${bytes.length} bytes in RAM, started`);
      } else {
        const { program } = await import(join(CONSOLE, 'flash.js'));
        await t.halt();
        const r = await program(t, [[t.chip.flash, bytes]]);
        await t.reset();
        console.log(`Verified: ${bytes.length} bytes, ${r?.written ? `${r.written} pages written` : 'already there'}`);
      }
    }
  }
} catch (e) { console.error(`jlink.mjs: ${e.message}`); code = 1; }
await probe?.close?.().catch(() => {});
process.exit(code);
