// SPDX-License-Identifier: Apache-2.0
// The difference between two update files, for fw-pico/tools/update.py --from:   node tools/delta.mjs OLD.fw NEW.fw OUT
import { readFileSync, writeFileSync } from 'node:fs';
import { diff } from '../console/delta.js';

const [old, now] = process.argv.slice(2, 4).map((f) => { const b = readFileSync(f); return b.subarray(b.readUInt32LE(4)); });
writeFileSync(process.argv[4], diff(old, now));
