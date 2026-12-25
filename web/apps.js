// The Apps tab of remote.html: every app there is, with or without a radio; what is in the connected radio, what has an
// update, adding and removing, and the system's own update. remote.js owns the link and calls connected() and
// disconnected(). See docs/PATCH-UPDATE.md.
import { buildFirmware } from './lib/build.js';
import { loadIndex, loadVersion, buildName } from './lib/versions.js';
import { cfgCode, cfgSwitches } from './lib/cfg.js';
import { remember, recall } from './lib/buildcache.js';
import { loadMarket, fetchApp, shelf } from './lib/market.js';
import { roomOf, verText, systemOf, sectorSum, headOf } from './lib/patch.js';
import { loadOurs, newerOurs, ourRows, fetchOurs, shelfVersion, CATS } from './lib/ours.js';
import { buildOwn, withApp } from './lib/ownbuild.js';
import { systemNews, appNews } from './lib/news.js';
import { APP_ROOM, RUN_KB, appPicture, appText, appAuthor } from './lib/appinfo.js';
import { KINDS } from './lib/ufw.js';
import { working } from './lib/working.js';
import { isApp, renderSwitches } from './lib/switches.js';
import { GOOD_LAYOUT, radioInfo, askRadio, waitMenu, radioState, inSlot, bye, compare, install, commitOf, scanArea, clearArea } from './lib/updater.js';

const $ = id => document.getElementById(id);
const BASE = new URL('.', import.meta.url).href;
const DAY = 24 * 3600 * 1000;
let link = null, have = null, index = null, market = null, version = null, busy = false, own = null, ours = [];
let after = () => {};                    // what to do when the radio restarts (remote.js)
let show = 'all', search = '';
const SHOW_MODS = new URLSearchParams(location.search).has('mods');   // apps needing a hardware change, not tried with it yet (ours.js HW)
const picked = new Map();                // app id -> 'add' | 'remove': changes waiting to be sent in one go
export const updating = () => busy;
export const radioApps = () => have?.all || null;
export const radioHave = () => have;
export const ourNames = () => ours.map(a => a.name);
export const marketVersion = () => {       // the newest of the site's that the connected radio can run apps of
  const fits = v => !have || (v.api >>> 16 === have.api >>> 16 && (v.api & 0xFFFF) <= (have.api & 0xFFFF));
  return market?.versions.find(fits)?.sha || null;
};
// An app needs a newer system: the newest of the site's is chosen at the top, if this radio can go to it. -> its name, or ''
// fits: async sha -> has that version what the app needs?
export async function chooseNewer(fits) {
  const v = market?.versions[0];
  if (busy || own || !v || !have || !(await fits(v.sha))) return '';
  const was = [version, $('a-sysver').value];
  const set = (ver, sys) => { version = ver; $('a-version').value = ver?.sha || ''; $('a-sysver').value = sys; render(); };
  set(v, v.sha);
  if (!pending().system) { set(...was); return ''; }     // it has that one, or the site doesn't know the radio's
  msg(`Version ${v.name} is chosen: "Update all" puts it in.`);
  $('a-all').scrollIntoView({ block: 'center' });
  return v.name + (v.release ? '' : ', which is not released yet');
}
export const hasApp = id => !!have?.all.some(m => m.id === id);   // in the connected radio

function el(tag, cls, text) { const e = document.createElement(tag); if (cls) e.className = cls; if (text != null) e.textContent = text; return e; }
function cardText(cls, text) { const p = el('p', cls); p.append(...appText(text)); return p; }
function msg(t, kind = '') {
  for (const id of ['amsg', 'upmsg']) { $(id).textContent = t; $(id).className = 'msg ' + kind; }
  working.say(t, kind);
}
function log(t) { const l = $('alog'); l.textContent += t + '\n'; l.scrollTop = l.scrollHeight; working.line(t); }
function bar(a, b) { $('abar').hidden = false; $('abar').max = b; $('abar').value = a; working.progress(a, b); }
const kb = n => (n / 1024).toFixed(1) + ' KB';
const split = v => 'src/module/map.h' in v.files;
// the radio's build and the site's newest, as commits of the site's index
const here = () => (index && have && commitOf(index, have.build)) || null;
const commit = sha => index?.commits.find(c => c.sha === sha) || null;
function apps() {
  const h = here(), v = version && commit(version.sha);
  const std = shelf(version, have, !!(h && v && h.time >= v.time));
  // some of ours are a part of older versions: those count while the radio has no room for apps in the external flash
  const here_ = have ? !!have.shelf : !!shelfVersion(market, null), mine = ourRows(ours, market, have).filter(o => !o.hidden || o.mod || SHOW_MODS);
  return here_ ? [...std.filter(x => !mine.some(o => o.name === x.name)), ...mine]
    : [...std.filter(x => !(x.state === 'unknown' && mine.some(o => o.name === x.name))), ...mine.filter(o => !std.some(x => x.name === o.name && x.state !== 'unknown'))];
}
// the chosen ones as they go to the radio, in order; gone: what is deleted first
async function getApps(list, gone = []) {
  let now = { ...have, mods: have.mods.filter(m => !gone.includes(m)), ext: have.ext.filter(m => !gone.includes(m)), all: have.all.filter(m => !gone.includes(m)) };
  if (now.shelf) now.shelf = { ...now.shelf, free: now.shelf.of - now.ext.reduce((a, m) => a + m.sectors, 0) };
  const out = [];
  for (const x of list) {
    if (!x.ours) { out.push(await fetchApp(BASE, version.sha, x.app)); continue; }
    const v = shelfVersion(market, have);
    let m = await fetchOurs(BASE, v, x, now);
    if (!m) {
      msg(`Building ${x.name}, which is newer than this page. The first time downloads the compiler (21 MB).`);
      m = await buildOwn(x.code, v.sha, now, log, () => {}, []);
    }
    now = withApp(now, m);
    out.push(m);
  }
  return out;
}
const sentKey = x => `${x.app.id}:${x.app.crc}`;
const sentBefore = () => { try { return JSON.parse(localStorage.getItem('uv5r-sent') || '[]'); } catch { return []; } };
function remember1(list) { try { localStorage.setItem('uv5r-sent', JSON.stringify([...new Set([...sentBefore(), ...list.map(sentKey)])].slice(-100))); } catch { /* */ } }
// what there is to update: a newer system, apps (market ones). Apps that need the newer system count when it comes along.
function pending() {
  const sha = $('a-sysver').value, h = here(), then = commit(sha);
  const system = !own && !!(h && then && h.sha !== then.sha && h.time < then.time && !(h.fw && h.fw === then.fw) && market?.versions.some(v => v.sha === sha && split2(v) && v.layout === have?.layout));
  const ups = apps().filter(x => x.state === 'update' || (system && version?.sha === sha && x.state === 'old' && x.mod && !x.ours));
  return { system, ups, sha, h, then, name: market?.versions.find(v => v.sha === (system ? sha : version?.sha))?.name || '' };
}
const split2 = v => v.apps.length > 0;
const newsLines = x => {
  const n = appNews(x, x.mod?.ver || 0, x.app.ver || 0x100);
  return n.length || !x.move ? n : ['goes to the external flash'];
};
function newsOf(p) {
  const n = p.system && p.h && p.then ? systemNews(p.h.time, p.then.time) : [];
  for (const x of p.ups) for (const t of newsLines(x)) n.push(`${x.name}: ${t}`);
  const quiet = p.ups.filter(x => !newsLines(x).length);
  if (quiet.length) n.push((quiet.length === p.ups.length ? 'Apps: ' : 'Also: ') + quiet.map(x => x.title).join(', '));
  if (p.system && !n.length) n.push('Fixes and small changes');
  return n;
}
function showNews(n) {
  $('a-news').textContent = '';
  $('a-news').append(...n.map(t => el('li', null, t)));
  $('a-newsbox').hidden = !n.length;
}
const kindOf = () => Object.keys(KINDS).find(k => KINDS[k].kind === have?.kind);

// --- the shelf
const BADGE = { installed: 'Installed', update: 'Update', available: '', old: 'Needs newer system', builtin: 'Part of the system', unknown: 'Installed' };

function wanted(x) {
  const t = search.trim().toLowerCase();
  if (t && !`${x.title} ${x.name} ${x.cat} ${x.text}`.toLowerCase().includes(t)) return false;
  return show === 'all' || (show === 'in' && x.mod) || (show === 'up' && (x.state === 'update' || (x.state === 'old' && x.mod && !x.ours))) || (show === 'out' && !x.mod && x.state !== 'builtin');
}

function card(x) {
  const c = el('article', 'app-card' + (picked.has(x.id) ? ' picked' : '')), b = el('div', 'app-body');
  const head = el('div', 'app-head');
  head.append(el('h3', null, x.title));
  const badge = x.move && x.mod.ver >= x.app.ver ? 'Can move' : x.moves ? 'Must move' : x.ours && x.state === 'old' ? 'Needs newer system' : BADGE[x.state];
  if (badge) head.append(el('span', 'badge ' + x.state, badge));
  if (x.exp) head.append(el('span', 'exp', 'experimental'));
  b.append(head, ...(x.warn ? [cardText('app-warn', x.warn)] : []), cardText('app-text', x.text));
  const bits = [x.cat], now = verText(x.mod?.ver), then = verText(x.app.ver);
  if (x.state === 'update' && then && x.app.ver > (x.mod?.ver || 0)) bits.push(now ? `${now} → ${then}` : 'new version ' + then);
  else if (now || then) bits.push('version ' + (now || then));
  if (x.app.size) bits.push(kb(x.app.size));
  if (have?.shelf && x.mod) bits.push(x.mod.ext ? 'in the external flash' : 'in the main flash');
  if (x.state === 'unknown') bits.push(x.app.id >= 30 ? 'not one of ours' : 'not in this version');
  if (x.move) bits.push('moving it makes room in the main flash');
  if (x.moves) bits.push('the apps of the external flash run in its place');
  if (x.other) bits.push('built a little differently from the site\'s');
  if (x.bt) bits.push('needs a system built with Bluetooth');
  const meta = el('p', 'app-meta', bits.join(' · '));
  meta.append(...appAuthor(x.author));
  b.append(meta);
  const acts = el('div', 'app-acts');
  const btn = (text, what, primary) => {
    const on = picked.get(x.id) === what, e = el('button', primary && !on ? 'primary' : '', on ? 'Undo' : text);
    e.type = 'button'; e.disabled = busy || !have;
    if (!have) e.title = 'Connect a radio first';
    e.setAttribute('aria-label', (on ? 'Undo: ' : '') + text + ' ' + x.title);
    e.onclick = () => { on ? picked.delete(x.id) : picked.set(x.id, what); render(); };
    acts.append(e);
  };
  if (x.state === 'available') btn('Install', 'add', true);
  if (x.state === 'old' && !x.mod && !x.ours && canSystem()) btn('Install', 'add', true);
  if (x.state === 'update') btn(x.moves || (x.move && x.mod.ver >= x.app.ver) ? 'Move' : 'Update', 'add', true);
  if (x.mod) btn('Delete', 'remove');
  if (x.other) btn('Reinstall', 'add', false);
  if (acts.childNodes.length) b.append(acts);
  if (x.state === 'update') {
    const n = x.move ? [] : newsLines(x);
    if (n.length) head.after(el('p', 'app-new', 'New: ' + n.join('. ')));
  }
  c.append(appPicture(x), b);
  return c;
}

function render() {
  // Listen (remote.js) only with the AUDIO LINK app in the radio
  document.getElementById('b-listen').hidden = !have?.all.some(m => m.name === 'AUDIO LINK');
  const list = apps(), box = $('a-cards');
  for (const id of [...picked.keys()]) if (!list.some(x => x.id === id && (picked.get(id) === 'remove' ? x.mod : x.state === 'available' || x.state === 'update' || x.state === 'old' || x.other))) picked.delete(id);
  const p = have ? pending() : { system: false, ups: [] }, ups = p.ups, free = list.filter(x => x.state === 'available');
  box.textContent = '';
  box.classList.toggle('no-radio', !have);
  const rows = list.filter(wanted);
  for (const cat of CATS) {
    const r = rows.filter(x => x.cat === cat).sort((a, b) => a.title.localeCompare(b.title));
    if (!r.length) continue;
    box.append(el('h3', 'sub-h', cat));
    const g = el('div', 'app-grid');
    g.append(...r.map(card));
    box.append(g);
  }
  if (!rows.length) box.append(el('p', 'small', !version && !have ? '' : show === 'up' ? 'Nothing to update.' : 'Nothing here.'));
  for (const [id, t, n] of [['all', 'All', list.length], ['in', 'Installed', list.filter(x => x.mod).length], ['up', 'Updates', ups.length], ['out', 'Not installed', list.filter(x => !x.mod && x.state !== 'builtin').length]]) {
    const b = $('f-' + id);
    b.textContent = have || id === 'all' ? `${t} (${n})` : t;
    b.setAttribute('aria-pressed', show === id);
    b.disabled = !have && id !== 'all';
  }
  // the radio
  $('a-off').hidden = !!have; $('a-on').hidden = !have;
  if (have) {
    const room = APP_ROOM - (have.shelf ? RUN_KB : 0), used = have.mods.filter(m => !have.shelf || !inSlot(m)).reduce((a, m) => a + roomOf(m.size) / 1024, 0);
    const taken = m => m.sectors || Math.ceil((m.size + 256) / 4096), ext0 = have.ext.reduce((a, m) => a + taken(m), 0);
    let after = used, ext = ext0;
    for (const x of list) if (picked.has(x.id)) {
      const gone = picked.get(x.id) === 'remove';
      if (x.mod) x.mod.ext ? ext -= taken(x.mod) : after -= have.shelf && inSlot(x.mod) ? 0 : roomOf(x.mod.size) / 1024;
      if (!gone) x.ours ? ext += taken(x.app) : after += roomOf(x.app.size) / 1024;
    }
    $('a-fill').style.width = Math.min(100, 100 * after / room) + '%';
    $('a-space').textContent = `Main flash: ${have.mods.length} apps, ${after} of ${room} KB.` + (have.shelf?.cache ? ' The rest holds copies of installed apps, so they open at once.' : '');
    $('a-ext').hidden = !have.shelf;
    if (have.shelf) {
      $('a-xfill').style.width = Math.min(100, 100 * ext / have.shelf.of) + '%';
      $('a-xspace').textContent = `External flash: ${have.ext.length} apps, ${ext * 4} of ${have.shelf.of * 4} KB.`;
    }
    $('a-sysnow').textContent = `System ${have.build} (${kindOf()?.toUpperCase() || 'unknown kind'})` + (have.batt >= 0 ? `, battery ${have.batt} %.` : '.');
  }
  $('a-all').disabled = busy || (!ups.length && !p.system);
  $('a-all').textContent = p.system ? `Update all (system${ups.length ? ` + ${ups.length}` : ''})`
    : ups.length ? `Update all (${ups.length})` : 'Up to date';
  $('a-all').hidden = !have;
  $('a-every').hidden = !have || free.length < 2;
  $('a-every').disabled = busy;
  $('a-every').textContent = `Install others (${free.length})`;
  showNews(have ? newsOf(p) : []);
  // what waits
  const n = picked.size, adds = [...picked.values()].filter(v => v === 'add').length;
  $('a-cart').hidden = !n || !have;
  $('a-cart-text').textContent = [adds && `${adds} to install or update`, n - adds && `${n - adds} to delete`].filter(Boolean).join(', ');
  $('a-apply').disabled = $('a-clear').disabled = busy;
  for (const id of ['a-sys', 'a-version', 'a-file', 'a-sysver']) $(id).disabled = busy || (id === 'a-sys' && !have);
  $('a-opts').disabled = busy || !have || !!own;   // a firmware.bin of one's own is built already
  systemLine();
}

const canSystem = () => !!(have && version && commit(version.sha));
function systemLine() {
  if (!have) { $('a-sysline').textContent = 'Connect a radio to see its version.'; return; }
  const h = here(), then = commit($('a-sysver').value);
  $('a-sysline').textContent = own ? 'Your own firmware.bin is chosen.' : !then ? '' : h?.sha === then.sha ? 'The radio has this version.'
    : h && h.time < then.time ? 'This version is newer than the radio\'s.' : h ? 'This version is older than the radio\'s.'
      : 'This site does not know that build.';
}

// --- doing things: one at a time, buttons off, the page's other polling stopped
async function run(fn, title = 'Updating the radio') {
  if (busy || !link) return;
  busy = true; render(); working.begin(title, $('amsg').textContent);
  let awake = null;                      // a phone's screen going off would stop the transfer
  try { awake = await navigator.wakeLock?.request('screen'); } catch { /* not allowed now */ }
  try { await fn(); } catch (e) {
    msg('Not done: ' + e.message, 'bad'); log('Not done: ' + e.message);
    if (/memory in use/.test(e.message)) await foreignLook();
  }
  try { await awake?.release(); } catch { /* */ }
  working.end();
  busy = false; $('abar').hidden = true; render();
}

// --- the apps area holds data Open did not write ("memory in use", module/shelf.h): what is there, a copy, and an erase
// behind a plain warning, a tick and MENU on the radio's own ERASE screen
let foreign = null;                      // the last look: {used, sectors}
async function foreignLook() {
  foreign = null;
  $('a-foreign').hidden = true;
  try { foreign = await scanArea(link); } catch (e) { log('Could not look at the apps area: ' + e.message); return; }
  if (foreign.ours || !foreign.used) { foreign = null; return; }
  const at = foreign.sectors.map(a => a.toString(16).toUpperCase().padStart(6, '0'));
  log(`Apps area: ${foreign.used} of 256 sectors hold data: ${at.join(' ')}`);
  $('a-fgn-ok').checked = false;
  $('a-fgn-erase').disabled = true;
  $('a-foreign').hidden = false;
  $('a-foreign').scrollIntoView({ block: 'center' });
}

function eraseArea() {
  return run(async () => {
    if (!foreign) throw new Error('look at the apps area first');
    if (!$('a-fgn-ok').checked) throw new Error('tick the box first');
    await menu(false, 0, 'ERASE APPS AREA', ['Channels and settings are kept.']);
    const t0 = Date.now(), say = () => msg(`Erasing the old data: ${Math.round((Date.now() - t0) / 1000)} s. Keep the radio on and connected.`);
    say();
    $('abar').removeAttribute('value'); $('abar').hidden = false;     // no measure: the bars move until the radio answers
    working.wait();
    const tick = setInterval(say, 1000);
    try { await clearArea(link, foreign.used); } finally { clearInterval(tick); }
    log(`Erased the apps area (${foreign.used} sectors)`);
    foreign = null;
    $('a-foreign').hidden = true;
    have = await radioInfo(link);
    msg('The old data is erased. Apps can be installed now.', 'good');
  }, 'Erasing the old data');
}

async function menu(system, n, label, notes = []) {
  await askRadio(link, system, n, label, notes);
  msg('Press MENU on the radio to go ahead.');
  const r = await waitMenu(link, () => !!link);
  if (r !== 'go') { await bye(link); throw new Error(r === 'no' ? 'Later was chosen on the radio. Nothing changed.' : 'Nobody pressed MENU on the radio. Nothing changed.'); }
}

function sent(system) {
  msg(system ? 'Done. The radio restarts and installs; do not switch it off.' : 'Done. The radio restarts.', 'good');
  picked.clear();
  setTimeout(() => after(system), 1500);
}

// the picked changes: deletes first, then the rest, one restart
const apply = () => run(async () => {
  const list = apps().filter(x => picked.has(x.id));
  const gone = list.filter(x => picked.get(x.id) === 'remove').map(x => x.mod), add = list.filter(x => picked.get(x.id) === 'add');
  msg('Getting the apps…');
  const mods = await getApps(add, gone);
  if (add.some(x => x.state === 'old')) {              // they need the newer system: it comes along
    const p = pending(), ups = p.ups.filter(x => picked.get(x.id) !== 'remove' && !add.includes(x));
    const more = await getApps(ups, gone);
    await menu(true, mods.length + more.length, version.name, newsOf({ ...p, ups: [...add, ...ups] }));
    await holding(async () => sendSystem(await buildSystem(version.sha), [...mods, ...more], gone), [...add, ...ups]);
    return;
  }
  await menu(false, list.length, list.length === 1 ? (gone.length ? 'DELETE ' : '') + list[0].name : mods.length ? version.name : 'DELETE APPS', mods.length ? newsOf({ system: false, ups: add }) : gone.length > 1 ? gone.map(m => m.name) : []);
  msg(mods.length ? 'Sending. Keep the radio on.' : 'Deleting.');
  await install(link, have, null, { system: false, mods, removes: gone, log, progress: bar });
  remember1(add);
  sent(false);
});

// apps of people's own (make.js, sources.js): built for this radio already
const ownRun = async fn => {
  if (!link || !have) throw new Error('connect a radio first');
  if (busy) throw new Error('something else is being sent');
  let failed = null;
  await run(async () => { try { await fn(); } catch (e) { failed = e; throw e; } });
  if (failed) throw failed;
};
const ownMenu = async (n, label, notes) => {
  await askRadio(link, false, n, label, notes);
  const r = await waitMenu(link, () => !!link);
  if (r !== 'go') { await bye(link); throw new Error(r === 'no' ? 'Later was chosen on the radio. Nothing changed.' : 'Nobody pressed MENU on the radio. Nothing changed.'); }
};
export const installOwn = (mods, say0, progress0) => ownRun(async () => {
  const say = (t, k) => { say0(t, k); working.say(t, k); }, progress = (a, b) => { progress0?.(a, b); working.progress(a, b); };
  const one = mods.length === 1, same = have.all.some(x => x.id === mods[0].id);
  await ownMenu(mods.length, one ? mods[0].name : `${mods.length} OWN APPS`, [...(one ? [same ? 'YOUR OWN APP AGAIN' : 'YOUR OWN APP'] : mods.slice(0, 4).map(m => m.name)), 'NOT CHECKED BY US']);
  say('Sending. Keep the radio on.');
  await install(link, have, null, { system: false, mods, log, progress });
  say(`${mods.map(m => m.name).join(', ')}: sent. Look in MENU, APPS after the restart.`, 'good');
  sent(false);
});
export const removeOwn = (mod, say0) => ownRun(async () => {
  const say = (t, k) => { say0(t, k); working.say(t, k); };
  await ownMenu(1, 'DELETE ' + mod.name, []);
  await install(link, have, null, { system: false, mods: [], removes: [mod], log });
  say(`${mod.name} is out. The radio is restarting.`, 'good');
  sent(false);
});

// work that takes a while after MENU: the radio's screen stays open meanwhile
async function holding(fn, list) {
  const l = link, alive = setInterval(() => radioState(l).catch(() => {}), 10000);
  try { await fn(); remember1(list); } finally { clearInterval(alive); }
}

// The switches the radio's system was built with, as what differs from version v's defaults. known false: this page
// cannot tell (a build it did not make and whose name it cannot read).
async function radioSwitches(v) {
  let sw = null;
  const code = (/-c([0-9a-f]+)$/.exec(have.build || '') || [])[1];
  if (code && here()) {                    // the radio's own build name carries them
    const was = await loadVersion(BASE, index, here().sha, log);
    const its = cfgSwitches(was.features, code);
    if (its) sw = Object.fromEntries(Object.entries(its).filter(([k, x]) => x !== +was.features.find(f => f.name === k).default));
  }
  if (!sw) sw = (await recall(have.sum))?.switches;     // or this browser built it
  const known = !!sw;
  sw = { ...(sw || {}) };
  for (const k of Object.keys(sw)) if (!v.features.some(f => f.name === k)) delete sw[k];
  return { sw, known };
}

// chosen: the switches picked in Radio options; null: as the radio has them
async function buildSystem(sha = $('a-sysver').value, chosen = null) {
  if (own) return own;
  const v = await loadVersion(BASE, index, sha, log);
  if (!split(v)) throw new Error('that version is from before updates in parts: it needs a full cable update');
  const sw = chosen || (await radioSwitches(v)).sw;
  const kind = kindOf();
  if (!kind) throw new Error('unknown kind of radio');
  const name = buildName(index, v, cfgCode(v.features, sw));
  msg('Building ' + name + '. The first time downloads the compiler (21 MB).');
  const r = await buildFirmware(BASE, v, sw, name, log, KINDS[kind].goal);
  await remember(r.bin, sw, v.sha);
  return r.bin;
}

// The system the radio runs, to patch against: this browser's own build of it if kept, else rebuilt here from the
// version its build name names. A rebuild has the same sources and compiler as the build it stands for, so a radio
// flashed somewhere else still takes a few KB of changes instead of the whole system (more than the stage holds).
const hx = n => (n >>> 0).toString(16).padStart(8, '0');
const say = (...a) => console.info('[update]', ...a);
async function runningSystem() {
  const kept = await recall(have.sum);
  if (kept) {
    say('base: this browser built the system the radio runs', hx(have.sum));
    return kept.sys;
  }
  const h = here(), kind = kindOf();
  say('no build of the radio\'s system in this browser:', {
    build: have.build, sum: hx(have.sum), layout: have.layout, kind: have.kind, api: have.api, siteVersion: h ? h.sha : null });
  if (!h || !kind) {
    say('the site cannot name that build (its name is not one of its versions): the whole system would have to go');
    return null;                     // a build the site cannot name: the whole system, as before
  }
  try {
    const v = await loadVersion(BASE, index, h.sha, log);
    if (!split(v)) {
      say('that version has no system of its own (from before updates in parts): no base');
      return null;                   // from before updates in parts
    }
    // which compiler and which switches built the image on the radio: its name ends -web-<id>-c<code> (versions.js
    // buildName; the code is web/lib/cfg.js)
    const tc = (/-web-([0-9a-f]{6,16})(?:-c[0-9a-f]+)?$/.exec(have.build || '') || [])[1] || '';
    if (tc && tc !== (index.toolchain || '') && !(index.toolchains || []).includes(tc)) {
      say(`the radio's build says compiler ${tc}; this site has ${index.toolchain || 'another one'} only`);
      log(`The radio was built by compiler ${tc}, which this site does not carry (it has ${index.toolchain || 'another one'}), so it cannot rebuild that image. Flash the newest build once with the cable, or give this page the firmware.bin the radio runs.`);
      return null;
    }
    // The name is in the image's system header (src/app/version.c: .syshead.build), so the rebuild has to carry the
    // radio's own name, not today's: a radio flashed before names carried the compiler (`v1.0.21-web`) built with
    // `v1.0.21-web-9269a36c` would differ in that one string and never match.
    const cfg = (/-c([0-9a-f]+)$/.exec(have.build || '') || [])[1] || '';
    const sw = cfg ? cfgSwitches(v.features, cfg) : null;
    if (cfg && !sw) say('the build settings code is not one this version makes:', cfg);
    const rb = have.build || buildName(index, v, cfgCode(v.features, sw || {}));
    say('rebuilding it:', { version: v.sha, name: rb, compiler: tc || 'the site\'s', from: v.from || 'site',
      switches: sw || 'the version\'s own features.mk' });
    msg('Rebuilding the system this radio runs, to send only what changed.');
    const r = await buildFirmware(BASE, v, sw || {}, rb, log, KINDS[kind].goal, tc);
    const sys = systemOf(r.bin), sum = sys && sectorSum(sys);
    say('rebuilt:', { system: sys ? sys.length : 0, sum: sum ? hx(sum) : null, radio: hx(have.sum),
      same: sum === have.sum, nameInImage: sys ? headOf(sys).build : null, layoutInImage: sys ? headOf(sys).layout : null });
    if (!sum || sum !== have.sum) {       // other switches, or not our build: no base
      say('the rebuild is not the system the radio runs (the sums differ): the whole system would have to go');
      log(`The rebuild of ${rb} has system ${sum ? hx(sum) : '(none)'} but the radio runs ${hx(have.sum)}: sending the whole system instead.`);
      return null;
    }
    await remember(r.bin, sw || {}, v.sha);
    return sys;
  } catch (e) {
    say('rebuilding it failed:', e);
    log(`Could not rebuild the system this radio runs (${e.message}): sending the whole system instead.`);
    return null;
  }
}

// mods: the site's own builds of the apps to send (null: what differs in the image)
async function sendSystem(image, mods = null, removes = []) {
  const c = compare(have, image), old = c.system ? await runningSystem() : null;
  msg('Sending. Keep the radio on.');
  await install(link, have, c, { system: c.system, mods: mods || c.changed, removes, old, log, progress: bar });
  sent(c.system);
}

const updateSystem = (chosen = null) => run(async () => {
  const image = await buildSystem(undefined, chosen), c = compare(have, image), p = pending();
  const site = !own && version?.sha === p.sha;          // the apps come as the site has them, so nothing is left to update after
  const ups = site ? apps().filter(x => x.mod && (x.state === 'update' || (x.state === 'old' && !x.ours))) : [];
  const n = site ? ups.length : c.changed.length;
  if (!c.system && !n) { msg('The radio has exactly this already.', 'good'); return; }
  const mods = site ? await getApps(ups) : null;
  await menu(c.system, n, c.head.build.slice(0, 20), own ? [] : newsOf({ ...p, system: c.system, ups }));
  await sendSystem(image, mods);
  remember1(ups);
});

// --- Radio options: the version chosen under System, built with other switches, and what changed sent
let opts = null;                         // while the window is open: {sw, list}
async function openOptions() {
  if (busy || !have || own) return;
  try {
    const v = await loadVersion(BASE, index, $('a-sysver').value, log);
    if (!split(v)) throw new Error('that version is from before updates in parts: it needs a full cable update');
    const { sw, known } = await radioSwitches(v), list = v.features.filter(f => !isApp(f));
    if (!list.length) throw new Error('that version has no switches');
    opts = { sw, list };
    $('a-optver').textContent = `Builds ${$('a-sysver').selectedOptions[0]?.text || v.sha.slice(0, 7)} with these and sends what changed. The radio asks first.`;
    $('a-optwarn').textContent = 'This page cannot tell how the radio was built. The boxes show the usual settings: check them all.';
    $('a-optwarn').hidden = known;
    renderSwitches($('a-optlist'), list, f => +(sw[f.name] ?? f.default), 'o');
    for (const [name, what] of [['ENABLE_BT_LE', 'Off: only the cable can reach the radio afterwards.'],
      ['ENABLE_REMOTE', 'Off: this page cannot reach the radio afterwards. Only a full cable update brings it back.']]) {
      const needs = document.querySelector('#od-' + name + ' .needs');
      if (needs) needs.textContent = what;
    }
    $('a-optpop').showModal();
  } catch (e) { msg('Radio options: ' + e.message, 'bad'); }
}
function sendOptions() {
  $('a-optpop').close();
  if (!opts || busy || !have) return;
  const sw = { ...opts.sw };
  for (const f of opts.list) {
    const input = $('ot-' + f.name), value = f.values ? +input.value : input.checked ? 1 : 0;
    if (value === +f.default) delete sw[f.name];
    else sw[f.name] = value;
    if (f.name === 'ENABLE_BT_LE' && value) delete sw.ENABLE_APP_FM;   // Bluetooth needs its libraries (features.mk)
  }
  opts = null;
  updateSystem(sw);
}

// the newest system and every app update in one go: one MENU press, one restart
async function installAll(p) {
  const mods = await getApps(p.ups);
  if (p.system) {
    await holding(async () => sendSystem(await buildSystem(p.sha), mods), p.ups);
    return;
  }
  msg('Sending. Keep the radio on.');
  await install(link, have, null, { system: false, mods, log, progress: bar });
  remember1(p.ups);
  sent(false);
}
const updateAll = () => run(async () => {
  const p = pending();
  await menu(p.system, p.ups.length, p.name, newsOf(p));
  await installAll(p);
});

// --- the radio's own UPDATE AVAILABLE screen, when it connects and the site has something newer
// A radio of an older flash layout than the newest version's: only the cable takes it across.
const CABLE = 'Needs one full cable update: PTT-A and = at power-on, then Build and flash.';
async function offer() {
  if (!index || !market) return;
  if (have && market.versions.some(v => v.layout > have.layout)) { msg(CABLE, 'warn'); return; }
  const p = pending(), { system: newer, ups, name } = p;
  if (!newer && !ups.length) { msg(p.h ? 'The radio has the newest version.' : 'Connected.', 'good'); return; }
  const before = sentBefore(), stuck = ups.filter(x => before.includes(sentKey(x)));
  if (!newer && stuck.length === ups.length) {         // sent already, and the radio still has the old one: don't nag
    msg(`${stuck.map(x => x.title).join(', ')}: sent before, the radio still has the old one. Try again.`, 'bad');
    return;
  }
  let later = {};
  try { later = JSON.parse(localStorage.getItem('uv5r-later') || '{}'); } catch { /* */ }
  const what = [newer && `Version ${name} is out`, ups.length && `${ups.length} app${ups.length > 1 ? 's have' : ' has'} an update`].filter(Boolean).join(', ');
  if (later[name] && Date.now() - later[name] < DAY) { msg(`${what}. You chose later on the radio today.`); return; }
  msg(`${what}. Press MENU on the radio to install.`);
  await askRadio(link, newer, ups.length, name, newsOf(p));
  const l = link, r = await waitMenu(l, () => link === l && !busy, 90000);
  if (r === 'no') { try { localStorage.setItem('uv5r-later', JSON.stringify({ [name]: Date.now() })); } catch { /* */ } msg('Later was chosen on the radio.'); }
  if (link !== l || busy) return;
  if (r !== 'go') { await bye(l); return; }
  await run(() => installAll(p));
}

// --- start, link up, link down
const ready = (async () => {
  try { index = await loadIndex(BASE); } catch { /* a bare copy of the site */ }
  try { market = await loadMarket(BASE); market.versions = market.versions.filter(v => v.layout >= GOOD_LAYOUT); } catch (e) { msg(e.message + '.'); }
  try {
    const site = await loadOurs(BASE);
    ours = site.apps;
    newerOurs(site).then(n => {          // the repository has newer ones: a moment later
      if (!n) return;
      const was = new Map(site.apps.map(a => [a.name, a.sum]));
      ours = n.apps.map(a => ({ ...a, fresh: was.get(a.name) !== a.sum }));
      render();
      document.dispatchEvent(new Event('our-apps'));
    });
    document.dispatchEvent(new Event('our-apps'));
  } catch { /* a bare copy of the site */ }
  const pick = market?.versions.find(v => v.release) || market?.versions[0] || null;
  version = pick;
  for (const v of market?.versions || []) {
    const text = `${v.name} (${v.date})${v.release ? '' : ', newest, not released'}`;
    $('a-version').append(new Option(text, v.sha));
  }
  $('a-version').value = version?.sha || '';
  $('a-verrow').hidden = (market?.versions.length || 0) < 2;
  for (const c of index?.commits || []) {
    const rel = index.releases.find(r => r.sha === c.sha);
    $('a-sysver').append(new Option(rel ? `${rel.tag} (${rel.date})` : `${c.sha.slice(0, 7)} (${c.date}) ${c.subject.slice(0, 50)}`, c.sha));
  }
  $('a-sysver').value = version?.sha || index?.head || '';
  render();
})();

export async function connected(l, restarted) {
  link = l; after = restarted; have = foreign = null; picked.clear();
  $('a-foreign').hidden = true;
  await ready;
  try { have = await radioInfo(l); } catch {
    if (link !== l) return;
    msg('This build cannot change apps yet. Flash a current build by cable once.');
    render();
    return;
  }
  if (link !== l) return;
  if (have.layout < GOOD_LAYOUT) {
    have = null;
    msg('This build writes apps to the wrong place. Flash the newest build by cable once.', 'bad');
    render();
    return;
  }
  render();
  offer().catch(e => { if (link === l) msg(e.message); });
}

export function disconnected() { link = have = foreign = opts = null; $('a-optpop').close(); picked.clear(); msg(''); $('a-foreign').hidden = true; render(); }

for (const id of ['all', 'in', 'up', 'out']) $('f-' + id).addEventListener('click', () => { show = id; render(); });
$('a-search').addEventListener('input', e => { search = e.target.value; render(); });
$('a-apply').addEventListener('click', apply);
$('a-clear').addEventListener('click', () => { picked.clear(); render(); });
$('a-all').addEventListener('click', updateAll);
$('a-every').addEventListener('click', () => { for (const x of apps()) if (x.state === 'available') picked.set(x.id, 'add'); render(); });
$('a-version').addEventListener('change', e => { version = market.versions.find(v => v.sha === e.target.value); picked.clear(); render(); });
$('a-sysver').addEventListener('change', () => { own = null; $('a-file').value = ''; render(); });
$('a-sys').addEventListener('click', () => updateSystem());
$('a-opts').addEventListener('click', openOptions);
$('a-optclose').addEventListener('click', () => $('a-optpop').close());
$('a-optsend').addEventListener('click', sendOptions);
$('a-fgn-ok').addEventListener('change', e => { $('a-fgn-erase').disabled = !e.target.checked; });
$('a-fgn-erase').addEventListener('click', eraseArea);
$('a-file').addEventListener('change', async e => {
  const f = e.target.files[0];
  own = null;
  if (!f) { render(); return; }
  const img = new Uint8Array(await f.arrayBuffer()), sys = systemOf(img);
  if (have && sys && sectorSum(sys) === have.sum) {      // the image the radio runs: a base, not an install
    await remember(img, {}, null);
    say('base: the firmware.bin the user chose is the system the radio runs', hx(have.sum));
    msg('That is the firmware.bin the radio runs: the update sends only what changed.', 'good');
    render();
    return;
  }
  own = img;
  render();
});
