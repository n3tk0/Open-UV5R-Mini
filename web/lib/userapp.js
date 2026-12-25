// Apps of people's own: one C file, or several of C and C++ (appfiles.js), built against a version's sources with the same steps as the site's apps, linked for a place
// that is free in the radio it goes into (docs/MAKE-APPS.md). Used by make.js and, in Node, tests/userapp_host.mjs.
import { makePlan, BUILTINS } from './plan.js';
import { layoutOf, UNIT, crc32, moduleAt } from './patch.js';
import { modulesOfVersion } from './appinfo.js';
import { splitFiles, mainOf, isCode, isCpp, cxxArgs } from './appfiles.js';

export const HEADER = 'src/app/userapp.h';
export const ID_MIN = 30, ID_MAX = 39;              // the ids of apps that aren't in a build: the site's are below
const ID_MORE = [64, 127];                          // and these, when the radio has a shelf (95 until 1.0.18; BUTTON MAP takes up to 127 since)
const MOVED = [9, 10, 22, 25, 26,                     // apps that were in a build once and kept their ids
  3, 4, 5, 6, 7, 8, 11, 12, 13, 14, 15, 16, 17, 19, 20, 21, 23, 24, 27, 28];   // and those moved for 1.0.18 (Sean, 2026-12-03)
const F_BT = 1, F_SHARED = 4, F_RUN = 8, F_QUIET = 16, F_MODE = 64;   // src/module/map.h
export const MAX_SIZE = 0x4000;                     // what a radio takes in one go (SCRATCH_LEN)
const RAM = 0x2A900, RAM_LEN = 1536;                // the RAM apps share, cleared when one opens
// an app with #define APP_RESIDENT 1 has RAM of its own instead (src/module/map.h), and stays running while others are open
const resident = (files, code) => {
  if (!/^[ \t]*#[ \t]*define[ \t]+APP_RESIDENT\b/m.test(code)) return null;
  const map = files['src/module/map.h'] || '', at = +/MAP_RES_RAM\s+(0x[0-9A-Fa-f]+)/.exec(map)?.[1], end = +/MAP_RES_END\s+(0x[0-9A-Fa-f]+)/.exec(map)?.[1];
  if (!at || !end) throw new Error('this version has no RAM for an app that stays running');
  return { at, len: end - at };
};

// the radio's flash an app of `size` bytes takes, in units
export const unitsOf = size => size <= UNIT ? 1 : 2 * Math.ceil(size / (2 * UNIT));

// "#define APP_VERSION "1.2"" -> 0x0102
export function versionOf(code) {
  const m = /^[ \t]*#[ \t]*define[ \t]+APP_VERSION[ \t]+"?(\d{1,3})\.(\d{1,3})"?/m.exec(code);
  if (!m) return 0x0100;
  if (+m[1] > 255 || +m[2] > 255 || !(+m[1] || +m[2])) throw new Error('APP_VERSION: from 0.1 to 255.255');
  return +m[1] << 8 | +m[2];
}
// USER_APP("NAME", ...): its name, or ''
export const nameOf = code => /\bUSER_APP(?:_RX|_FULL)?\s*\(\s*"([^"\n]{0,24})"/.exec(code.replace(/\/\*[\s\S]*?\*\/|\/\/[^\n]*/g, ''))?.[1] || '';

// #define APP_NEEDS "NAME": a system function, or a feature-table id, an older system may not have. false: these sources don't have it
// #define APP_SYSTEM "1.0.18" (manifest.json "system"): the oldest system it builds for
const verNum = v => (v || '0').split('.').reduce((n, x) => n * 256 + (+x || 0), 0);
export const systemOk = (files, code) => {
  const want = /^[ \t]*#[ \t]*define[ \t]+APP_SYSTEM[ \t]+"([\d.]+)"/m.exec(code)?.[1];
  const have = /FW_VERSION\s+"([\d.]+)"/.exec(files['src/app/version.h'] || '')?.[1];
  return !want || (!!have && verNum(have) >= verNum(want));
};
export function hasNeeds(files, code) {
  if (!systemOk(files, code)) return false;
  const m = /^[ 	]*#[ 	]*define[ 	]+APP_NEEDS[ 	]+"(\w+)"/m.exec(code), t = (files['src/module/api.S'] || '') + ' ' + (files['src/module/api.ld'] || '') + ' ' + (files['src/module/feature.h'] || '');   // functions, variables, and a feature table's id
  return !m || t.split(/[^A-Za-z0-9_]/).includes(m[1]);
}

// #define APP_WARN "...": shown on the app's card, or ''
export const warnOf = code => /^[ \t]*#[ \t]*define[ \t]+APP_WARN[ \t]+"([^"\n]{1,120})"/m.exec(code)?.[1] || '';

// #define APP_ID 9: ours that were in a build once; 0: none
const idOf = code => { const id = +(/^[ \t]*#[ \t]*define[ \t]+APP_ID[ \t]+(\d+)/m.exec(code)?.[1] || 0); return MOVED.includes(id) ? id : 0; };
const quiet = code => /^[ \t]*#[ \t]*define[ \t]+APP_QUIET[ \t]+1/m.test(code);
// #define APP_BT 1: a Bluetooth app (under BLUETOOTH in the menu, and the system lends it the link; system 1.0.18)
const btOf = code => /^[ \t]*#[ \t]*define[ \t]+APP_BT[ \t]+1/m.test(code);
// #define APP_MODE 1: it offers a mode for MODULATION (src/app/apps.h gAppMode)
// #define APP_MODES "NXDN48,NXDN96": several modes (system 1.0.16), named in MODULATION: up to 4, 1 to 12 characters each,
// 18 bytes in all with a 0 after each. They go into the module header's modes (src/module/map.h ModHead_t).
export const modesOf = code => {
  const m = /^[ \t]*#[ \t]*define[ \t]+APP_MODES[ \t]+"([^"]*)"/m.exec(code);
  if (!m) return null;
  const n = m[1].split(',').map(x => x.trim());
  if (n.length > 4 || n.some(x => !/^[A-Z0-9 +\-./]{1,12}$/.test(x)) || n.reduce((a, x) => a + x.length + 1, 0) > 18)
    throw new Error('APP_MODES: up to 4 names in capitals, 1 to 12 characters each, 18 characters in all with one more for each');
  return n;
};
// #define APP_SHORTCUTS "PLAY": what BUTTON MAP offers of the app, the same rules as APP_MODES; in the modes area too
export const shortcutsOf = code => {
  const m = /^[ \t]*#[ \t]*define[ \t]+APP_SHORTCUTS[ \t]+"([^"]*)"/m.exec(code);
  if (!m) return null;
  const n = m[1].split(',').map(x => x.trim());
  if (n.length > 4 || n.some(x => !/^[A-Z0-9 +\-./]{1,12}$/.test(x)) || n.reduce((a, x) => a + x.length + 1, 0) > 18)
    throw new Error('APP_SHORTCUTS: up to 4 names in capitals, 1 to 12 characters each, 18 characters in all with one more for each');
  return n;
};
// #define APP_HOME 1: it can be the home screen (MENU, SYSTEM, HOME APP); not with APP_MODE or APP_MODES
export const homeOf = code => /^[ \t]*#[ \t]*define[ \t]+APP_HOME[ \t]+1/m.test(code);
export const modeOf = code => /^[ \t]*#[ \t]*define[ \t]+APP_MODE[ \t]+1/m.test(code) || !!modesOf(code);
// #define APP_RF "TX": the RF capability (phase 4). It is not a flags bit (all eight are used), so it goes in the
// header's modes area, which an app that offers no modes leaves empty; the core's MODULES_RfAllowed reads it.
export const rfOf = code => /^[ \t]*#[ \t]*define[ \t]+APP_RF[ \t]+"/m.test(code);
const MOD_MODES = 44;                                   // ModHead_t modes: 20 bytes
const putRf = bin => { bin[MOD_MODES] = 0x52; bin[MOD_MODES + 1] = 0x46; bin[MOD_MODES + 2] = 0; return bin; };
const putModes = (bin, names) => { let o = MOD_MODES; for (const x of names) { for (const c of x) bin[o++] = c.charCodeAt(0); bin[o++] = 0; } return bin; };
// #define APP_AUTHOR "@name" (manifest.json "author"): who made it, a GitHub username with an @, as in a CODEOWNERS file; or ''
export const AUTHOR = /^@[A-Za-z0-9][A-Za-z0-9-]{0,38}$/;
export const authorOf = code => { const a = word(code, 'AUTHOR'); return AUTHOR.test(a) ? a : ''; };
// #define APP_TITLE "..." and the like, or ''
export const word = (code, what, most = 60) => new RegExp(`^[ \\t]*#[ \\t]*define[ \\t]+APP_${what}[ \\t]+"([^"\\n]{1,${most}})"`, 'm').exec(code)?.[1] || '';

// What to run: the WEATHER app's own compile and link, with other files and another place. Several files are optimised as one by the
// linker (-flto): the app would be bigger otherwise
export function planUser(files, code = '') {
  const plan = makePlan(files, {}, 'user');
  const one = plan.compile.find(j => j.src === 'src/app/weather.c');
  const ld = plan.after.find(s => s.tool === 'ld.lld' && s.args.includes('--defsym=APP_DEF=APP_WEATHER'));
  if (!one || !ld) throw new Error('this version can\'t build single apps');
  const own = splitFiles(code).filter(f => isCode(f.name));
  const jobs = own.map(f => {
    const src = 'src/user/' + f.name, obj = 'build/user/' + f.name.replace(/\.\w+$/, '.o');
    const args = one.args.map(a => a === one.src ? src : a === one.obj ? obj : a);
    return { src, obj, args: [...(own.length > 1 ? ['-flto'] : []), ...(isCpp(f.name) ? cxxArgs(args) : args)] };
  });
  const res = resident(files, code);
  const step = (at, units, id, ver, flags = F_SHARED) => {
    const set = { APP_DEF: 'APP_USER', APP_AT: '0x' + at.toString(16), APP_UNITS: units, APP_RAM: '0x' + (res ? res.at : RAM).toString(16), APP_RAM_LEN: res ? res.len : RAM_LEN,
      APP_ID: id, APP_FLAGS: flags, APP_VER: ver };
    const args = ld.args.filter(a => !a.startsWith('--defsym=') && a !== one.obj);
    const o = args.indexOf('-o');
    args.splice(o, 2, ...Object.entries(set).map(([k, v]) => `--defsym=${k}=${v}`), ...jobs.map(j => j.obj), BUILTINS, '--emit-relocs', '-o', 'build/user/app.elf');
    return { after: [{ tool: 'ld.lld', args }, { tool: 'llvm-objcopy', args: ['-O', 'binary', 'build/user/app.elf', 'build/user/app.bin'] }], output: 'build/user/app.bin',
      elf: 'build/user/app.elf' };
  };
  return { jobs, step };
}

// The places of the site's apps, which people's own should leave free if they can: [{at, units, id, off}]; off: left out of
// a build unless asked for
export function siteSlots(files) {
  const out = [], known = modulesOfVersion(files), t = files['src/module/modules.mk'] || '';
  const off = new Set([...(files['features.mk'] || '').matchAll(/^(ENABLE_APP_\w+)\s*\?=\s*0/gm)].map(m => known[m[1]]?.id));
  for (const m of t.matchAll(/APP_AT=0x([0-9A-Fa-f]+).*?APP_UNITS=(\d+).*?APP_ID=(\d+)/g)) out.push({ at: parseInt(m[1], 16), units: +m[2], id: +m[3], off: off.has(+m[3]) });
  return Object.keys(known).length ? out : [];
}

// Where an app of `units` goes in a radio (mods: radioInfo's; null: no radio). Its old place if it was there before and still
// fits; a place no app of the site wants; then one only an app that is off by default wants; then any free one. null: no room.
export function place(mods, units, slots, old = null, layout = 4) {
  const { mods: MODULES, modsEnd: MODULES_END } = layoutOf(layout);
  const n = (MODULES_END - MODULES) / UNIT, taken = new Array(n).fill(false), wanted = new Array(n).fill(false), likely = new Array(n).fill(false);
  const mark = (a, at, k) => { for (let i = 0; i < k; i++) a[(at - MODULES) / UNIT + i] = true; };
  for (const m of mods || []) if (m !== old) mark(taken, m.at, unitsOf(m.size));
  for (const s of slots) { mark(wanted, s.at, s.units); if (!s.off) mark(likely, s.at, s.units); }
  const free = (u, what) => { for (let i = u; i < u + units; i++) if (i >= n || taken[i] || what?.[i]) return false; return true; };
  const step = units > 1 ? 2 : 1;                     // whole flash sectors
  if (old) { const u = (old.at - MODULES) / UNIT; if (u % step === 0 && free(u, null)) return old.at; }
  for (const what of [wanted, likely, null]) for (let u = 0; u + units <= n; u += step) if (free(u, what)) return MODULES + u * UNIT;
  return null;
}

// What to delete so that there is room: the fewest apps, then the smallest, that leave a place: [names], null: nothing helps
export function makeRoom(mods, units, layout = 4) {
  const { mods: MODULES, modsEnd: MODULES_END } = layoutOf(layout);
  const n = (MODULES_END - MODULES) / UNIT, step = units > 1 ? 2 : 1;
  let best = null;
  for (let u = 0; u + units <= n; u += step) {
    const at = MODULES + u * UNIT, hit = mods.filter(m => m.at < at + units * UNIT && at < m.at + unitsOf(m.size) * UNIT);
    const cost = hit.length * 1e6 + hit.reduce((a, m) => a + m.size, 0);
    if (!best || cost < best.cost) best = { cost, names: hit.map(m => m.name) };
  }
  return best?.names || null;
}

// The id of an app for the shelf: the one it has in the radio, its own from when it was in a build, or the first free one.
// all: every app of the radio. -> {id, gone}: gone: copies of it in the main flash, which this one is instead of
export function shelfId(all, name, code = '') {
  const is = all.filter(m => m.name === name), gone = is.filter(m => !m.ext), ok = id => MOVED.includes(id) || (id >= ID_MIN && id <= ID_MAX) || (id >= ID_MORE[0] && id <= ID_MORE[1]);
  const old = is.find(m => m.ext && ok(m.id)) || is.find(m => ok(m.id));
  if (old) return { id: old.id, gone };
  const free = id => !all.some(m => m.id === id && m.name !== name);
  const own = idOf(code);
  if (own && free(own)) return { id: own, gone };
  for (const [a, b] of [[ID_MIN, ID_MAX], ID_MORE]) for (let id = a; id <= b; id++) if (free(id)) return { id, gone };
  throw new Error('the radio has no number left for another app');
}

// what a built one takes of the external flash, in its 4 KB sectors
export const sectorsOf = size => Math.ceil((size + 256) / 4096);

// A built one for this radio: its id in it (the one place that has it is its header), and is there room
export function forShelf(bin, have, name, code) {
  const { id, gone } = shelfId(have.all, name, code), data = bin.slice();
  data[32] = id;
  // the big run slot's (src/module/shelf.h): by its size, or where it was linked (MOD_F_BIG, 1.0.18)
  const at = data[8] | data[9] << 8 | data[10] << 16 | data[11] * 0x1000000;
  const big = data.length > have.shelf.len || (!!have.shelf.big && at >= have.shelf.big);
  if (big && !(data.length <= have.shelf.blen)) throw new Error(have.shelf.big ? `${name} is too big: ${have.shelf.blen / 1024} KB at most` : `${name} needs a newer system for apps over ${have.shelf.len / 1024} KB`);
  const m = { ...checkApp(data, big ? have.shelf.big : have.shelf.run, id, (big ? have.shelf.blen : have.shelf.len) / UNIT), ext: true, gone };
  const back = have.ext.find(x => x.id === id)?.sectors || 0;
  if (sectorsOf(m.size) > have.shelf.free + back) throw new Error(`no room for ${name} in the external flash: delete an app first`);
  if (!back && have.ext.length >= have.shelf.max) throw new Error(`the external flash has ${have.shelf.max} apps already: delete one first`);
  return m;
}

// its id: the one it has in the radio, else the first free one
export function pickId(mods, name) {
  const old = (mods || []).find(m => m.id >= ID_MIN && m.id <= ID_MAX && m.name === name) || null;
  if (old) return { id: old.id, old };
  for (let id = ID_MIN; id <= ID_MAX; id++) if (!(mods || []).some(m => m.id === id)) return { id, old: null };
  throw new Error(`the radio has ${ID_MAX - ID_MIN + 1} apps of people's own already: delete one`);
}

// Looks at a built one as the radio will. -> the module {at, id, size, crc, api, ver, name, data}
export function checkApp(bin, at, id, units) {
  const m = moduleAt(bin, at, at);
  if (!m || m.at !== at || m.id !== id || m.size !== bin.length || m.size > units * UNIT || m.crc !== crc32(bin)) throw new Error('the built app is not right');
  if (!/^[\x20-\x60\x7b-\x7e]{1,12}$/.test(m.name) || m.name !== m.name.trim()) throw new Error(`the name "${m.name}": 1 to 12 characters, capitals and digits`);
  return { ...m, room: units * UNIT };
}

// build: async (job) -> {code, log, obj}; link: async (plan, objs) -> {code, log, bin}. mods: the main flash's apps or null; have: what
// radioInfo says of a radio. With a shelf (src/module/shelf.h) the app is made for that, else for a free place of the main flash.
export async function buildUser({ files, code, have = null, mods = have?.mods || null, taken = [], compile, link, log = () => {} }) {
  const name = nameOf(code), ver = versionOf(code), own = splitFiles(code);
  if (own.filter(f => nameOf(f.text)).length > 1) throw new Error('USER_APP is in two files: an app has one');
  if (own.length > 1 && name && !nameOf(mainOf(own).text)) throw new Error('USER_APP has to be in a .c or .cpp file');
  if (!name) throw new Error('USER_APP("NAME", enter, key, tick, leave, "HELP"); is missing at the end');
  if (rfOf(code) && modeOf(code)) throw new Error('APP_RF cannot be used with APP_MODE or APP_MODES: the header has one modes area');
  if (!hasNeeds(files, code)) throw Object.assign(new Error(`${name} needs a newer system than this radio's`), { needs: code });
  if (taken.includes(name)) throw new Error(`there is an app called ${name} already: choose another name`);
  if (!have?.shelf && mods?.some(m => m.name === name && m.id < ID_MIN)) throw new Error(`the radio has an older ${name} of another kind: delete that one first`);
  const shortcuts = shortcutsOf(code);
  if (shortcuts && (modeOf(code) || rfOf(code))) throw new Error('APP_SHORTCUTS cannot be used with APP_MODE, APP_MODES or APP_RF: the header has one names area');
  if (homeOf(code) && modeOf(code)) throw new Error('APP_HOME cannot be used with APP_MODE or APP_MODES');
  const { jobs, step } = planUser(files, code), objs = {}, modes = modesOf(code), rf = rfOf(code) && !modeOf(code);
  for (const job of jobs) {
    const c = await compile(job);
    for (const l of c.log) log(l);
    if (!c.code && c.obj) objs[job.obj] = c.obj;
  }
  if (Object.keys(objs).length < jobs.length) throw new Error('the compiler found mistakes');
  const anywhere = have?.shelf && /\bSHELF_R_ABS32\b/.test(files['src/module/shelf.h'] || '');   // 1.0.19: it can go anywhere
  const run = async (at, units, id, flags) => {
    const r = await link(step(at, units, id, ver, flags), objs);
    if (r.code || !r.bin) {
      s_tooBig = r.log.some(l => l.includes('bigger than its units') || l.includes("will not fit in region 'slot'"));
      for (const l of r.log) log(explain(l));
      throw new Error('the app could not be put together');
    }
    let bin = modes ? putModes(r.bin, modes) : r.bin;
    if (rf) bin = putRf(bin);
    if (shortcuts) { bin = putModes(bin, shortcuts); bin[35] = shortcuts.length; }   // ModHead_t shortcuts
    if (homeOf(code)) bin[35] |= 0x80;                                                  // MOD_ZERO_HOME
    if (anywhere && r.elf) {
      bin = withRelocs(bin, r.elf, at);
      if (bin.length > units * UNIT) { s_tooBig = true; throw new Error('the app could not be put together'); }
    }
    return bin;
  };
  if (have?.shelf) {
    const flags = F_SHARED | F_RUN | (quiet(code) ? F_QUIET : 0) | (modeOf(code) ? F_MODE : 0) | (btOf(code) ? F_BT : 0);
    let bin;
    // one that goes on in the background: the big slot, so that an app opened meanwhile (in the small one) leaves it alone
    const bg = have.shelf.big && /\bAPP_Background\s*\(/.test(code) && /\bMOD_F_BIG\b/.test(files['src/module/map.h'] || '');
    if (bg) {
      log('(it goes on in the background: made for the big slot)');
      bin = await run(have.shelf.big, have.shelf.blen / UNIT, ID_MIN, flags);
    } else try { bin = await run(have.shelf.run, have.shelf.len / UNIT, ID_MIN, flags); } catch (e) {
      if (!have.shelf.big || !s_tooBig) throw e;           // bigger than the run slot: the big one, on systems that have it
      log(`(over ${have.shelf.len / 1024} KB: made for the big slot)`);
      bin = await run(have.shelf.big, have.shelf.blen / UNIT, ID_MIN, flags);
      if (bin.length <= have.shelf.len) throw new Error('the app is too big for one slot and too small for the other: add or take out a little');
    }
    return { ...forShelf(bin, have, name, code), over: [] };
  }
  const { id, old } = pickId(mods, name), slots = siteSlots(files);
  // once for its size, in a place that has room for the biggest, then where it goes
  const size = (await run(layoutOf(have?.layout).mods, MAX_SIZE / UNIT, id)).length;
  if (size > MAX_SIZE) throw new Error(`the app has ${size} bytes: at most ${MAX_SIZE}`);
  const units = unitsOf(size), at = place(mods, units, slots, old, have?.layout);
  if (at === null) throw new Error(`no room for ${name}, it takes ${units * UNIT / 1024} KB in one piece: delete ${makeRoom(mods || [], units, have?.layout)?.join(' and ') || 'an app'} first`);
  const m = checkApp(await run(at, units, id), at, id, units);
  const over = slots.filter(s => s.at < at + units * UNIT && at < s.at + s.units * UNIT);
  return { ...m, over };
}

let s_tooBig = false;   // the last link failed for the size alone

// An app that can go anywhere (src/module/shelf.h "Anywhere", 1.0.19): its image gets the list of the places that hold an
// address, from the linker's relocations (--emit-relocs). Only those that change when it moves: an address of its own in a word
// or a load (they move with it), a call out of it (it stays). The list's words: offset | type << 24; their number in the
// header's relocs (offset 42), and size (12) takes them in. elf: the app's, linked at base.
export function withRelocs(bin, elf, base) {
  const dv = new DataView(elf.buffer, elf.byteOffset, elf.byteLength), u16 = o => dv.getUint16(o, true), u32 = o => dv.getUint32(o, true);
  const size = bin[12] | bin[13] << 8 | bin[14] << 16 | bin[15] << 24, b = bin.slice(0, size);
  const r16 = o => b[o] | b[o + 1] << 8, w32 = o => (b[o] | b[o + 1] << 8 | b[o + 2] << 16 | b[o + 3] << 24) >>> 0;
  const dataLoad = w32(16), dataStart = w32(20), dataEnd = w32(24), inApp = a => a >= base && a < base + size;
  const offOf = a => inApp(a) && a < dataLoad ? a - base : a >= dataStart && a < dataEnd ? dataLoad - base + a - dataStart : -1;
  const shoff = u32(32), shsz = u16(46), shn = u16(48), out = new Map([[8, 8], [16, 8]]);   // the header's def and data_load
  for (let i = 0; i < shn; i++) {
    const sh = shoff + i * shsz;
    if (u32(sh + 4) !== 4) continue;                    // SHT_RELA
    const at = u32(sh + 16), n = u32(sh + 20) / 12;
    for (let k = 0; k < n; k++) {
      const p = u32(at + k * 12), type = u32(at + k * 12 + 4) & 255, o = offOf(p);
      if (o < 0) continue;                              // not in the image (debug sections and the like)
      const sx = (v, bits) => v << (32 - bits) >> (32 - bits);
      let moves;
      if (type === 8) moves = inApp(w32(o));
      else if (type === 5) moves = inApp((r16(o + 2) | r16(o + 4) << 16) >>> 0);
      else if (type === 2 || type === 1) moves = !inApp(p + 4 + 2 * (type === 2 ? sx((r16(o) & 63) << 16 | r16(o + 2), 22) : sx(r16(o + 2), 16)));
      else if (type === 4) moves = !inApp(p + 6 + 2 * sx(r16(o + 2) >> 1 | r16(o + 4) << 15, 31));
      else if (type === 3) moves = !inApp(p + 6 + 2 * sx(r16(o + 4), 16));
      else moves = (type === 6 || type === 7) ? false : null;
      if (moves === null) throw new Error(`the app has an address of a kind (${type}) that can't be moved`);
      if (moves && (type === 1 || type === 3)) throw new Error('the app has a short jump out of it, which can\'t be moved');
      if (moves) out.set(o, type);
    }
  }
  const list = [...out].sort((x, y) => x[0] - y[0]);
  const res = new Uint8Array(size + list.length * 4);
  res.set(b);
  list.forEach(([o, t], i) => { const w = (o | t << 24) >>> 0; for (let j = 0; j < 4; j++) res[size + i * 4 + j] = w >>> (8 * j) & 255; });
  const all = res.length;
  for (let j = 0; j < 4; j++) res[12 + j] = all >>> (8 * j) & 255;
  res[42] = list.length & 255; res[43] = list.length >> 8;
  return res;
}

// the linker's words for what people do most
function explain(l) {
  const u = /undefined symbol: (.+)/.exec(l), d = /duplicate symbol: (.+)/.exec(l);
  if (d) return `error: ${d[1]} is in two of the files: make it static, or have it in one only.`;
  if (u && /^operator new|^operator delete|^__cxa_/.test(u[1])) return `error: ${u[1]}: not here (new, exceptions and the like need more than the radio has).`;
  if (u) return `${u[1]}: apps can't use this one. The ones they can are in src/module/modules.def.${/[(]/.test(u[1]) ? ' C functions and the radio\'s headers need extern "C" { } around them in C++.' : ''}`;
  if (l.includes('more RAM')) return 'error: too many variables: apps have 1536 bytes of RAM together.';
  if (l.includes('bigger than its units')) return 'error: the app is too big (16 KB at most; 48 KB on the external flash of newer systems).';
  return l;
}

// the compiler's complaints about the app's own files: [{file, line, col, kind, text}]
export function complaints(lines) {
  const out = [];
  for (const l of lines) {
    const m = /^(?:\/)?src\/user\/([\w-]+\.\w+):(\d+):(\d+): (?:fatal )?(error|warning): (.*)$/.exec(l);
    if (m) out.push({ file: m[1], line: +m[2], col: +m[3], kind: m[4], text: m[5] });
  }
  return out;
}
