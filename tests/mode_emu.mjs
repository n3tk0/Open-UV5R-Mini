// Modes of apps (MOD_F_MODE, app.c mode_tick) in the built image in the emulator: NXDN put in the external flash, its NXDN48
// chosen in MODULATION, runs on the main screen; it stops for another app and comes back; FM again stops it; it is kept over a
// restart. Its second mode (APP_MODES), NXDN96, is offered and runs too, and is kept on a channel.
// APRS (an app of the apps repo since 1.0.18) the same way.
//   make ufw ...; node tests/mode_emu.mjs   (needs build/site and UV-5R-Mini-Apps)
import { spawn } from 'node:child_process';
import { createInterface } from 'node:readline';
import { LineLink } from '../web/lib/remote.js';
import { radioInfo, askRadio, waitMenu, install } from '../web/lib/updater.js';
import { forShelf } from '../web/lib/userapp.js';
import { withApp } from '../web/lib/ownbuild.js';
import { readConf, readSection, readOptions, putSetting } from '../web/lib/settings.js';
import { buildExtra, appCode } from './userbuild.mjs';
import { PYTHON, ISA } from './python.mjs';

let bad = 0;
const check = (ok, what) => { bad += !ok; console.log((ok ? 'ok    ' : 'FAIL  ') + what); return ok; };
class Emu extends LineLink {
  constructor(ext, more = []) {
    super();
    this.p = spawn(PYTHON, ['emu/boot_chain.py', '--isa', ISA, '--serve', '--bt', '--calib', ...more, ...(ext ? ['--ext', ext] : [])], { stdio: ['pipe', 'pipe', 'inherit'] });
    createInterface({ input: this.p.stdout }).on('line', l => {
      if (/OUTSIDE/.test(l)) check(false, l);
      else if (l !== '.' && l[0] !== '#') this.gotText(l + '\n');
    });
  }
  async write(b) { const t = new TextDecoder().decode(b).replace(/\r\n/, '\n'); this.p.stdin.write(t + '\n\n' + (t.startsWith('!up state') ? 'KEY 5\n' + '\n'.repeat(30) : '')); }
  cmd(c) { return super.cmd(c, 300000); }
  async state() { return (await this.cmd('state'))[0]; }
  async up() { return Number(/up_ms (\d+)/.exec(await this.state())[1]); }
  async wait(ms) { const t = await this.up(); while (await this.up() - t < ms) for (let i = 0; i < 20; i++) await this.cmd('ping'); }
  async key(k, ms = 70) { await this.cmd(`key ${k} ${ms}`); await this.wait(ms + 150); }
  async home() { for (let i = 0; i < 6 && !(await this.state()).includes('screen MAIN'); i++) await this.key('EXIT'); }
  async rows() { const out = []; for (const s of (await readConf(this)).sections) out.push(...await readSection(this, s.id)); return out; }
  async set(n, what) { const r = (await this.rows()).find(x => x.name === n), o = await readOptions(this, r); check(o.includes(what), `${n} offers ${what}: ${o.join(', ')}`); await putSetting(this, r.id, o.indexOf(what)); }
  async is(what, why, yes = true) { const s = await this.state(); check(s.includes(what) === yes, `${why}: ${s}`); }
  say(l) { this.p.stdin.write(l + '\n'); }
  end() { this.p.stdin.write('QUIT\n'); this.p.kill(); }
}

const bins = {};
for (const n of ['nxdn', 'calc', 'aprs']) bins[n] = await buildExtra(n);
let r = new Emu();
let have = await radioInfo(r), now = have;
const mods = ['nxdn', 'calc', 'aprs'].map(n => { const m = forShelf(bins[n].data, now, bins[n].name, appCode(n)); now = withApp(now, m); return m; });
await askRadio(r, false, mods.length, 'TEST', []);
check(await waitMenu(r) === 'go', 'MENU on the radio');
{
  const line = r.cmd.bind(r);
  r.cmd = async c => c === 'up done' ? [] : line(c);
  await install(r, have, null, { system: false, mods });
  r.cmd = line;
}
const restart = async (more) => { r.say('EXT build/tmp/mode_ext.bin'); await r.cmd('ping'); r.end(); r = new Emu('build/tmp/mode_ext.bin', more); have = await radioInfo(r); };
await restart();
check(have.ext.map(m => m.name).sort().join() === 'APRS,CALC,NXDN', 'the apps there: ' + have.ext.map(m => m.name));
for (const x of await r.rows()) if (x.name === 'WATCH MODE') await putSetting(r, x.id, 1);
await r.set('LAMP PRESS', 'CALC');
for (const c of '446006') await r.key(c);   // a UHF frequency (446.00625 MHz, receive only here)
await r.wait(1700);                         // three decimals finish after a pause (more could follow)
await r.home();
await r.set('MODULATION', 'NXDN48');
await r.wait(4000);
await r.is('mode NXDN48', 'runs as the main screen\'s mode');
await r.key('LAMP');
await r.wait(1500);
await r.is('app CALC', 'another app opens');
await r.is('mode NXDN48', 'the mode stops for it', false);
await r.home();
await r.wait(4500);
await r.is('mode NXDN48', 'back on the main screen: the mode again');
await restart();
await r.wait(5000);
await r.is('mode NXDN48', 'kept over a restart');
// BLUETOOTH ON. On a radio its heap took the mode's malloc and was too small: "MODE DID NOT START" (Sean). This emulator's
// Bluetooth is a stand-in with no heap of its own, so here it only shows the mode still starts with the setting on.
await r.set('BLUETOOTH', 'ON');
await r.wait(3000);
await r.set('MODULATION', 'FM');
await r.wait(1500);
await r.set('MODULATION', 'NXDN48');
await r.wait(4500);
await r.is('mode NXDN48', 'with BLUETOOTH ON set, the mode starts');
await r.set('BLUETOOTH', 'OFF');
await r.set('MODULATION', 'NXDN96');           // the app's second mode (APP_MODES)
await r.wait(4500);
await r.is('mode NXDN96', 'the app\'s second mode runs');
await r.is('mode NXDN48', 'and not the first', false);
await restart();
await r.wait(5000);
await r.is('mode NXDN96', 'the second mode kept over a restart');
// safe mode (EXIT held at power-on): no app mode starts, and it can be turned off there (issue 186)
await restart(['--exit']);
await r.wait(5000);
await r.is('mode NXDN', 'safe mode: the mode does not start', false);
await r.set('MODULATION', 'FM');
await r.wait(1500);
await restart();
await r.wait(5000);
await r.is('mode NXDN', 'FM set in safe mode is kept', false);
await r.set('MODULATION', 'NXDN96');
await r.wait(4500);
await r.is('mode NXDN96', 'and the mode can be set again');
await r.set('MODULATION', 'FM');
await r.wait(1500);
await r.is('mode NXDN', 'FM again: it stops', false);
await r.set('MODULATION', 'APRS');           // APRS, installed from the apps repo (built into the image until 1.0.17)
await r.wait(4000);
await r.is('mode APRS', 'APRS runs as the main screen\'s mode');
await r.key('LAMP');
await r.wait(1500);
await r.is('mode APRS', 'it stops for another app', false);
await r.home();
await r.wait(4500);
await r.is('mode APRS', 'and comes back');
await r.set('WATCH MODE', 'DUAL WATCH');               // the side with a mode keeps the receiver (Sean: no voice with it on)
await r.wait(4500);
await r.is('mode APRS', 'with dual watch on, the mode still runs');
await r.set('WATCH MODE', 'SINGLE WATCH');
await r.set('MODULATION', 'FM');
await r.wait(1500);
await r.is('mode APRS', 'FM again: APRS stops', false);
// NXDN opened as an app: MENU listens until MENU again (it was 10 s with the radio held). This emulator shows no app's text, so
// here only that it keeps going: the radio answers and the app stays open through it, and EXIT leaves.
await r.set('LAMP PRESS', 'NXDN');
await r.key('LAMP');
await r.wait(1500);
await r.is('app NXDN', 'NXDN opens as an app');
await r.key('MENU');
await r.wait(12000);
await r.is('app NXDN', 'MENU: listening, 12 s on the radio still answers');
await r.key('UP');
await r.wait(1500);
await r.is('freq 145.520 ', 'UP tunes a step meanwhile', false);
await r.key('MENU');
await r.wait(1000);
await r.key('EXIT');
await r.wait(1500);
await r.is('screen MAIN', 'MENU stops, EXIT leaves');
await r.home();
r.end();
console.log(bad ? bad + ' FAILED' : 'mode_emu: all passed');
process.exit(bad ? 1 : 0);
