// The input feature's phase 2 exit in the emulator (plan section 14): KEYS, which calls SYS_Feature, on a system that
// has SYS_Feature but was built without the feature (ENABLE_INPUT=0). KEYS installs, draws NO FEATURE and gets
// keys as key() calls. PTT belongs to the radio again and leaves the app.
// Build that image first (in its own directory, so the normal one stays), then run this against it:
//   make TOOLCHAIN=/path/to/pi32v2-llvm/bin BUILD=build/fw-off ENABLE_INPUT=0 -j8
//   node tests/featureoff_emu.mjs --dir build/fw-off
// On a feature-on image it fails at "NO FEATURE": that is the point, the image is the other system.
import { spawn } from 'node:child_process';
import { createInterface } from 'node:readline';
import { mkdirSync, readFileSync } from 'node:fs';
import { headOf, systemOf } from '../web/lib/patch.js';
import { LineLink } from '../web/lib/remote.js';
import { readConf, readSection, readOptions, putSetting } from '../web/lib/settings.js';
import { buildCode, extImage } from './userbuild.mjs';
import { PYTHON, ISA } from './python.mjs';

let bad = 0;
const check = (ok, what) => { bad += !ok; console.log((ok ? 'ok    ' : 'FAIL  ') + what); };
const FILE = 'build/tmp/featureoff_ext.bin';
const DIR = process.argv.includes('--dir') ? process.argv[process.argv.indexOf('--dir') + 1] : 'build/fw';
mkdirSync('build/tmp', { recursive: true });

class Emu extends LineLink {
  constructor(ext) {
    super();
    this.texts = [];
    this.p = spawn(PYTHON, ['emu/boot_chain.py', '--isa', ISA, '--serve', '--texts', '--dir', DIR, ...(ext ? ['--ext', ext] : [])], { stdio: ['pipe', 'pipe', 'inherit'] });
    createInterface({ input: this.p.stdout }).on('line', l => {
      if (l.startsWith('EXT WRITE OUTSIDE')) check(false, l);
      else if (l.startsWith('#text ')) this.texts.push(l.slice(6).split(' ').slice(2).join(' '));
      else if (l !== '.' && l[0] !== '#') this.gotText(l + '\n');
    });
  }
  async write(b) { this.p.stdin.write(new TextDecoder().decode(b).replace(/\r\n/, '\n') + '\n\n'); }
  cmd(c) { return super.cmd(c, 300000); }
  async state() { return (await this.cmd('state'))[0]; }
  async up() { return Number(/up_ms (\d+)/.exec(await this.state())[1]); }
  async idle(n) { for (let i = 0; i < n; i++) await this.cmd('ping'); }
  async wait(ms) { const t = await this.up(); while (await this.up() - t < ms) await this.idle(30); }
  async key(k, ms = 70) { await this.cmd(`key ${k} ${ms}`); await this.wait(ms + 200); }
  ptt(w) { this.p.stdin.write(`PTT ${w}\n`); }
  async home() { for (let i = 0; i < 5 && !(await this.state()).includes('screen MAIN'); i++) await this.key('EXIT'); }
  async rows() {
    const s = (await readConf(this)).sections.find(x => x.name === 'BUTTON MAP');
    return s ? readSection(this, s.id) : [];
  }
  async set(n, what) {
    const r = (await this.rows()).find(x => x.name === n), o = await readOptions(this, r);
    const got = await putSetting(this, r.id, o.indexOf(what));
    check(got.value === what, `${n}: ${got.value}`);
  }
  end() { this.p.stdin.write('QUIT\n'); this.p.kill(); }
}
const last = (r, re) => r.texts.filter(t => re.test(t)).pop();
async function drawn(r, re, why, ms = 6000) {
  const t0 = await r.up();
  for (;;) {
    const l = last(r, re);
    if (l) return l;
    if (await r.up() - t0 > ms) break;
    await r.idle(10);
  }
  check(false, `${why}: not drawn (${r.texts.slice(-6).join(' | ')})`);
  return undefined;
}

const m = await buildCode(readFileSync('web/examples/keys.c', 'utf8').replace(/\r/g, ''));
check(m && m.name === 'KEYS', `KEYS builds: ${m ? m.size + ' bytes' : 'no'}`);
// The web builder keeps module.ld's full API stamp. tests/stamp_host.py checks the minimum for SYS_Feature.
const sys = systemOf(readFileSync(`${DIR}/firmware.bin`));
if (!sys) throw new Error(`No system header in ${DIR}/firmware.bin`);
const api = headOf(sys).api;
const stamp = n => `${n >>> 16}.${n & 0xFFFF}`;
check(m.api === api, `KEYS web API stamp: expected ${stamp(api)} from the system, got ${stamp(m.api)}`);
const r = new Emu(extImage([m], FILE));
await r.cmd('ping');
await r.home();
await r.set('= PRESS', 'KEYS');
await r.key('EQ');
const s0 = await r.state();
check(s0.includes('screen APP app KEYS'), `KEYS opens on the feature-off system: ${s0}`);
check(await drawn(r, /^KEYS$/, 'the title'), 'it draws its title');
check(await drawn(r, /^NO FEATURE$/, 'the feature is not there'), 'and says the feature is not there');

await r.key('UP');
check(await drawn(r, /^KEY 1  KEYS 0$/, 'a key comes as key() only'), 'an unclaimed key reaches it as key(), not as an edge');

await r.wait(1000);              // PTT counts only after the radio has seen both released for PTT_ARM_MS since power-on
r.ptt('a');
await r.wait(400);
r.ptt('-');
let s = await r.state();
check(s.includes('screen MAIN'), `PTT is the radio's again: it leaves the app (${s})`);

await r.key('EQ');
s = await r.state();
check(s.includes('screen APP app KEYS'), `KEYS opens again (${s})`);
await r.key('EXIT');
s = await r.state();
check(s.includes('screen MAIN'), `EXIT leaves (${s})`);
r.end();

console.log(bad ? `FAIL: ${bad}` : 'featureoff_emu: all passed');
process.exit(bad ? 1 : 0);
