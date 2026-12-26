// SPDX-License-Identifier: Apache-2.0
// A Curiosity Nano through its own debugger, the nEDBG, from the command line: the console's debug-port code
// (console/cmsisdap.js, swd.js, flash.js) run in Node instead of a browser.
//
//   node nedbg.mjs PROBE info             the chip, and whether its program runs
//   node nedbg.mjs PROBE flash FILE       writes a program (.hex, or .bin at the start of the flash), reads it back and
//                                         starts it; what the flash already holds is not written again
//   node nedbg.mjs PROBE reset pin        starts the chip again by its reset pin
//   node nedbg.mjs PROBE power [MS]       cuts the chip's supply for MS milliseconds (3000), at 3.3 V after it
//
// PROBE: the nEDBG's serial number, always. CRAFT_HOST: the computer the board is plugged into, reached with ssh; without
// it, this one. That computer runs Linux and has Python 3: a few lines of it (nedbg_bridge.py) carry the debugger's HID
// reports, and `power` uses the debugger's own USB drive, which must be mounted. Node 20 or later is needed here alone.
import { spawn } from 'node:child_process';
import { existsSync, readFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';

const HERE = dirname(fileURLToPath(import.meta.url));
const CONSOLE = join(HERE, '..', '..', 'console');
const REPORT = 64;
const fail = (text) => { console.error(`nedbg.mjs: ${text}`); process.exit(1); };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

const [serial, what, arg] = process.argv.slice(2);
if (!/^\w+$/.test(serial ?? '') || !['info', 'flash', 'reset', 'power'].includes(what)
    || (what === 'flash' && !existsSync(arg ?? '')) || (what === 'reset' && arg !== 'pin')
    || (what === 'power' && arg !== undefined && !/^\d{1,5}$/.test(arg)))
  fail('PROBE info | flash FILE | reset pin | power [MS]');

const host = process.env.CRAFT_HOST;
if (!host && process.platform !== 'linux') fail('on Linux only, or with CRAFT_HOST=a Linux computer that has the board');
if (host && !/^[\w.@-]+$/.test(host)) fail('CRAFT_HOST is a computer\'s name');

// The Python there: its program goes as an argument, its standard input and output carry the reports
function bridge(...args) {
  const code = `exec(__import__('base64').b64decode('${readFileSync(join(HERE, 'nedbg_bridge.py')).toString('base64')}'))`;
  return host ? spawn('ssh', ['-o', 'BatchMode=yes', '-o', 'ConnectTimeout=10', host, `python3 -c "${code}" ${args.join(' ')}`])
    : spawn('python3', ['-c', code, ...args]);
}

// The nEDBG as the browser's WebHID would give it (cmsisdap.js, overHid)
async function hidDevice() {
  const child = bridge('hid', serial);
  let got = Buffer.alloc(0), said = '', ready, broken;
  const start = new Promise((ok, no) => { ready = ok; broken = no; });
  const device = {
    opened: true, serialNumber: serial, oninputreport: null,
    collections: [{ outputReports: [{ reportId: 0, items: [{ reportSize: 8, reportCount: REPORT }] }] }],
    sendReport: (id, bytes) => new Promise((ok, no) => child.stdin.write(bytes, (e) => (e ? no(e) : ok()))),
    async close() { child.stdin.end(); },
  };
  child.stderr.on('data', (d) => { said += d; if (said.includes('ready\n')) ready(); });
  child.on('close', () => broken(new Error(said.trim().split('\n').pop() || 'no way to the debugger')));
  child.stdin.on('error', () => {});
  child.stdout.on('data', (d) => {
    got = Buffer.concat([got, d]);
    for (; got.length >= REPORT; got = got.subarray(REPORT))
      device.oninputreport?.({ data: new DataView(Uint8Array.from(got.subarray(0, REPORT)).buffer) });
  });
  await start;
  return device;
}

let probe, code = 0;
try {
  if (what === 'power') {
    const child = bridge('power', serial, arg ?? '3000');
    let said = '';
    child.stderr.on('data', (d) => { said += d; });
    const end = await new Promise((r) => child.on('close', r));
    if (end !== 0) throw new Error(said.trim().split('\n').pop() || `ended with ${end}`);
    process.exit(0);
  }
  const { open } = await import(join(CONSOLE, 'cmsisdap.js'));
  const { attach, look, lookText } = await import(join(CONSOLE, 'swd.js'));
  probe = await open(await hidDevice());
  if (what === 'reset') {
    await probe.reset(true); await sleep(50); await probe.reset(false);
  } else {
    await probe.speed(4000);
    const t = await attach(probe);
    if (!['same5x', 'pic32cm'].includes(t.chip?.family)) throw new Error(`${t.chip?.name ?? 'this chip'}: not a chip of this folder`);
    if (what === 'info') console.log(`${t.chip.name}, ${t.core}: ${lookText(await look(t))}`);
    else {
      const { program } = await import(join(CONSOLE, 'flash.js'));
      const { pieces: read } = await import(join(CONSOLE, 'dfu.js'));
      const pieces = read(arg, new Uint8Array(readFileSync(arg)), 0);
      await t.halt();
      const r = await program(t, pieces);
      console.log(`Verified: ${pieces.reduce((n, p) => n + p[1].length, 0)} bytes, ${r?.written ? `${r.written} pages written` : 'already there'}`);
      await t.reset();
    }
  }
} catch (e) { console.error(`nedbg.mjs: ${e.message}`); code = 1; }
await probe?.close?.().catch(() => {});
await sleep(200);                                                   // the last report out
process.exit(code);
