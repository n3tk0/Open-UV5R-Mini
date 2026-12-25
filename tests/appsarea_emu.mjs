// An apps area that isn't Open's (src/module/shelf.c SHELF_Foreign, SHELF_Clear; src/app/updater.c xscan, xread, xclear) in
// the built image in the emulator, driven by the page's own lib/updater.js: the scan, a copy, every way the erase is
// refused, the erase after MENU on the ERASE screen, and a chip that shows its first megabyte in the area again.
// The external flash images are made up here.
//   make ...; node tests/appsarea_emu.mjs   (a few minutes)
import { spawn } from 'node:child_process';
import { createInterface } from 'node:readline';
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { LineLink } from '../web/lib/remote.js';
import { radioInfo, askRadio, radioState, scanArea, readArea, clearArea, APPS_LO, SECTOR } from '../web/lib/updater.js';
import { PYTHON, ISA } from './python.mjs';

let bad = 0;
const check = (ok, what) => { bad += !ok; console.log((ok ? 'ok    ' : 'FAIL  ') + what); return ok; };
mkdirSync('build/tmp', { recursive: true });

class Emu extends LineLink {
  constructor(ext, more = []) {
    super();
    this.p = spawn(PYTHON, ['emu/boot_chain.py', '--isa', ISA, '--serve', '--ext', ext, ...more], { stdio: ['pipe', 'pipe', 'inherit'] });
    createInterface({ input: this.p.stdout }).on('line', l => {
      if (/OUTSIDE/.test(l)) check(false, l);
      else if (l !== '.' && l[0] !== '#') this.gotText(l + '\n');
    });
  }
  async write(b) { this.p.stdin.write(new TextDecoder().decode(b).replace(/\r\n/, '\n') + '\n\n'); }
  cmd(c, ms) { return super.cmd(c, Math.max(ms || 0, 300000)); }
  say(l) { this.p.stdin.write(l + '\n'); }
  async press(k) {                     // a key of the radio's own (the update screen takes no other), then a little time
    this.say('KEY ' + k);
    for (let i = 0; i < 40; i++) await this.cmd('ping');
  }
  async ext(name) { this.say('EXT ' + name); await this.cmd('ping'); return readFileSync(name); }
  end() { this.p.stdin.write('QUIT\n'); this.p.kill(); }
}
const MENU = 5, EXIT = 8;
const refused = async (p, want, what) => {
  try { await p; check(false, `${what}: taken`); } catch (e) { check(e.message.includes(want), `${what}: refused, "${e.message}"`); }
};
const up = (r, c) => r.cmd('up ' + c).catch(e => { throw new Error(e.lines?.at(-1)?.replace(/^up /, '') || e.message); });
const ask = async (r, label, key) => {
  await askRadio(r, false, 0, label, ['TEST']);
  await r.press(key);
  return radioState(r);
};
const same = (a, b) => a.length === b.length && a.every((x, i) => x === b[i]);

// the low megabyte as a set-up radio has it: channels, settings, the calibration
const ext = new Uint8Array(0x200000).fill(0xFF);
for (const [at, n] of [[0x0000, 512], [0x9000, 300], [0xF000, 0x220], [0x10000, 4096]])
  for (let i = 0; i < n; i++) ext[at + i] = (at >> 8 ^ i * 7) & 0xFF;
// another firmware's leftovers in the area: a whole sector, a page, a few bytes, and only the last byte of the last sector
const theirs = { 0x140000: 4096, 0x158000: 256, 0x1A9000: 64 };
for (const [at, n] of Object.entries(theirs)) for (let i = 0; i < n; i++) ext[+at + i] = (i * 13 + 5) & 0xFF;
ext[0x1FFFFF] = 0x00;
const want = [0x140000, 0x158000, 0x1A9000, 0x1FF000];
writeFileSync('build/tmp/area_theirs.bin', ext);

let r = new Emu('build/tmp/area_theirs.bin');
const have = await radioInfo(r);
check(!!have.shelf, 'the system has a shelf');
const x = await scanArea(r);
check(!x.ours && x.used === 4 && same(x.sectors, want), `scan: 4 sectors in use: ${x.used} ${x.sectors?.map(a => a.toString(16)).join(' ')}`);
const copy = await readArea(r, x.sectors);
check(same(copy, ext.subarray(APPS_LO)), 'the copy is the area, byte for byte');
const tail = await up(r, 'xread 1FFFC0 4');
check(tail.length === 1 && tail[0].startsWith('xr 1FFFC0 ') && atob(tail[0].slice(10)).length === 64, 'a read stops at the end of the area');
await refused(up(r, 'xread F000 1'), 'not in the apps area', 'a read of the calibration');
await refused(up(r, 'xread 0FFFA0 1'), 'not in the apps area', 'a read below the area');
await refused(up(r, 'xclear 4'), 'ask first', 'an erase without asking');
check(await ask(r, 'TEST', MENU) === 'go', 'an update asked and MENU pressed');
await refused(up(r, 'xclear 4'), 'ask first', 'an erase on the yes to an update');
check(await ask(r, 'ERASE APPS AREA', EXIT) === 'no', 'the ERASE screen asks again, and EXIT keeps');
await refused(up(r, 'xclear 4'), 'ask first', 'an erase after EXIT');
check(await ask(r, 'ERASE APPS AREA', MENU) === 'go', 'MENU on the ERASE screen');
await refused(up(r, 'xclear 3'), 'changed: look again', 'an erase of another count than the radio sees');
check((await scanArea(r)).used === 4, 'nothing erased');
const before = await r.ext('build/tmp/area_before.bin');
await clearArea(r, 4);
const after = await r.ext('build/tmp/area_after.bin');
// the system saves its settings by itself (0x9000-0xAFFF) at some point after the start: all the rest is as it was
const outside = b => [...b.subarray(0, 0x9000), ...b.subarray(0xB000, APPS_LO)];
check(same(outside(after), outside(before)), 'below the area (channels, calibration, fonts, picture) nothing changed');
const mark = new TextEncoder().encode('UV5R-MINI APPS1\0');
check(same(after.subarray(APPS_LO, APPS_LO + 16), mark), 'the mark is in');
check(after.subarray(APPS_LO + 16).every(b => b === 0xFF), 'the rest of the area is blank');
check((await scanArea(r)).ours, 'the area is Open\'s now');
check(await ask(r, 'ERASE APPS AREA', MENU) === 'go', 'asked again');
await refused(up(r, 'xclear 0'), 'the area is ours', 'an erase of an area that is Open\'s');
await up(r, 'bye');
r.end();
r = new Emu('build/tmp/area_after.bin');
const h = await radioInfo(r);
check(h.shelf?.free === 255 && h.ext.length === 0, `after a restart: an empty shelf, ${h.shelf?.free} sectors free`);
r.end();

// a chip that ignores address bit 20 (emu --ext-wrap: a 1 MB chip with our ID): the area is the first megabyte again
const one = new Uint8Array(0x200000).fill(0xFF);
one.set(ext.subarray(0, APPS_LO), 0);
writeFileSync('build/tmp/area_wrap.bin', one);
r = new Emu('build/tmp/area_wrap.bin', ['--ext-wrap']);
const m = await scanArea(r);
check(!m.ours && m.used >= 4 && m.sectors.includes(APPS_LO + 0xF000), `scan of a wrapping chip: ${m.used} sectors, the calibration's among them`);
const m0 = await r.ext('build/tmp/area_wrap0.bin');
check(await ask(r, 'ERASE APPS AREA', MENU) === 'go', 'MENU on the ERASE screen');
await refused(up(r, 'xclear ' + m.used.toString(16)), 'memory wraps', 'an erase on a wrapping chip');
const m1 = await r.ext('build/tmp/area_wrap1.bin');
check(same(outside(m1), outside(m0)), 'nothing erased: all but the settings log as it was');
check(same(m1.subarray(0xF000, 0xF220), ext.subarray(0xF000, 0xF220)), 'the calibration is there');
r.end();

console.log(bad ? `${bad} FAILED` : 'all ok');
process.exit(bad ? 1 : 0);
