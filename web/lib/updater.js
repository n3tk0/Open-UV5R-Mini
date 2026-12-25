// Updates a running radio: single apps or the system (docs/PATCH-UPDATE.md). The same steps as tools/radio_update.py.
// link: lib/remote.js's SerialRemote or BleRemote (cmd, exclusive, send, onReply).
import { crc32, layoutOf, systemOf, headOf, modulesOf, sectorSum, makePatch, roomOf } from './patch.js';

const CHUNK = 96;                        // bytes of data a line
const hex = v => (v >>> 0).toString(16).toUpperCase();
const b64 = b => btoa(String.fromCharCode(...b));

export class Refused extends Error {}

// Builds before this flash layout wrote apps 4 KB too low: what they were told to put in or take out went wrong.
export const GOOD_LAYOUT = 3;

async function cmd(link, line, ms = 5000) {
  for (let n = 0; ; n++) try { return await link.cmd('up ' + line, ms); } catch (e) {
    // the line itself was damaged on the way ("err ? ...", nothing said why): again
    if (n < 3 && !link.closed && !e.lines?.length && e.message.startsWith('err ?')) { await new Promise(r => setTimeout(r, 200)); continue; }
    // Bluetooth: the link stopped (nothing came back at all): a new one, and the line again; the radio keeps what it has for 20 s
    if (n < 2 && link.revive && !link.closed && !e.lines?.length && /no reply/.test(e.message)) { await link.revive(); continue; }
    throw new Refused(e.lines?.length && e.lines[e.lines.length - 1].startsWith('up ') ? e.lines[e.lines.length - 1].slice(3) : e.message);
  }
}

export async function radioInfo(link) {
  const d = { mods: [], ext: [], shelf: null };   // mods: in the main flash; ext: in the external one, if the system has a shelf there
  for (const l of await cmd(link, 'info', 8000)) {
    const w = l.split(' ');
    if (w[0] === 'sys') for (const kv of w.slice(1)) {
      const i = kv.indexOf('='), k = kv.slice(0, i), v = kv.slice(i + 1);
      d[k] = k === 'build' ? v : parseInt(v, k === 'batt' ? 10 : 16);
    } else if (w[0] === 'mod') {
      d.mods.push({ at: parseInt(w[1], 16), id: parseInt(w[2], 16), size: parseInt(w[3], 16), crc: parseInt(w[4], 16), name: w.slice(5).join(' '), ver: 0 });
    } else if (w[0] === 'shelf') {
      d.shelf = Object.fromEntries(w.slice(1).map(kv => { const [k, v] = kv.split('='); return [k, parseInt(v, 16)]; }));
    } else if (w[0] === 'xapp') {
      d.ext.push({ ext: true, id: parseInt(w[1], 16), ver: parseInt(w[2], 16), size: parseInt(w[3], 16), crc: parseInt(w[4], 16), sectors: parseInt(w[5], 16), name: w.slice(6).join(' ') });
    } else if (w[0] === 'ver' && d.mods.length) d.mods[d.mods.length - 1].ver = parseInt(w[2], 16);
  }
  if (!('sum' in d)) throw new Refused('this firmware has no patch updates');
  link.ahead = Math.min(d.ahead || 1, 4);   // how many lines the radio's Bluetooth side has room for; older builds: one
  d.all = [...d.mods, ...d.ext];
  return d;
}

// notes: lines of what is new, shown under the question (a radio with an older build shows the question alone)
export async function askRadio(link, system, apps, label, notes = []) {
  await cmd(link, `ask ${system ? 1 : 0} ${hex(apps)} ${label}`);
  try { for (const n of notes.slice(0, 6)) await cmd(link, 'note ' + n.replace(/[^\x20-\x7e]/g, '').slice(0, 80)); } catch { /* */ }
}
// an app of the main flash where the ones of the external flash run
// the run slot of either layout: neither one's lies where the other has apps
export const inSlot = m => !m.ext && [layoutOf(3), layoutOf(4)].some(L => m.at < L.runEnd && L.run < m.at + roomOf(m.size));
export const radioState = async link => ((await cmd(link, 'state')).pop() || '').replace(/^up /, '');
export const bye = link => cmd(link, 'bye').catch(() => {});

// Waits for MENU on the radio. alive(): false stops the wait. -> 'go' | 'no' | 'gone'
export async function waitMenu(link, alive = () => true, ms = 120000) {
  const end = performance.now() + ms;
  while (alive() && performance.now() < end) {
    const s = await radioState(link);
    if (s === 'go' || s === 'no') return s;
    if (s === 'idle') return 'gone';
    await new Promise(r => setTimeout(r, 500));
  }
  return 'gone';
}

// Lines ahead of their answers; after a lost or damaged one, again from where the radio says.
function sendData(link, data, progress) {
  return link.exclusive(async () => {
    const q = []; let wake = null, off = 0, acked = 0, pending = [], quiet = 0;
    link.onReply = l => { q.push(l); if (wake) { wake(); wake = null; } };
    const recv = async ms => {
      if (!q.length) await new Promise(res => { const t = setTimeout(res, ms); wake = () => { clearTimeout(t); res(); }; });
      return q.shift();
    };
    const window = link.ble && link.ahead || 1;   // by cable one line at a time: the radio's driver can lose a byte that comes while it answers
    const revive = async () => {                  // Bluetooth: a new link; the radio keeps what it has for 20 s (src/app/updater.c)
      await link.revive();
      q.length = 0; off = acked; pending = [];
      await link.send('ping').catch(() => {});    // ends a line that was cut off
      while (await recv(700) !== undefined);
    };
    let lost = false, revived = 0, at = -1;
    link.hold = true;
    try {
      while (acked < data.length) {
        if (lost || link.revive && quiet === 2) {
          lost = false;
          if (acked === at) { if (++revived > 2) throw new Refused('the radio stopped answering'); } else { at = acked; revived = 0; }
          quiet = 0;
          await revive();
        }
        while (!lost && off < data.length && pending.length < window) {
          const piece = data.subarray(off, off + CHUNK);
          // behind '=': a check of the line, which a radio with an older build doesn't look at
          try { await link.send(`up d ${hex(off)} ${b64(piece).replace(/=+$/, '')}=${hex(crc32(piece) & 0xFFFF).padStart(4, '0')}`); } catch (e) {
            if (!link.revive) throw e;
            lost = true;
            break;
          }
          off += piece.length; pending.push(off);
        }
        if (lost) continue;
        const l = await recv(3000);
        if (l === 'ok') { if (pending.length) acked = pending.shift(); quiet = 0; progress(acked, data.length); }
        else if (l?.startsWith('up want ')) {
          while (await recv(300) !== undefined);   // the answers to what was sent after it
          off = acked = parseInt(l.slice(8), 16); pending = [];
        } else if (l?.startsWith('err')) { off = acked; pending = []; }
        else if (l?.startsWith('up ')) throw new Refused(l.slice(3));
        else if (l === undefined) {
          if (++quiet > 5) throw new Refused('the radio stopped answering');
          off = acked; pending = [];
        }
      }
    } finally { link.hold = false; link.onReply = () => {}; }
  });
}

// damaged on the way: once more, up to three times
async function again(fn, log) {
  for (let n = 1; ; n++) {
    try { return await fn(); } catch (e) {
      if (n === 3 || !['crc', 'not all there', 'no reply', 'the radio stopped answering'].includes(e.message)) throw e;
      log(`Damaged on the way (${e.message}), sending it again`);
    }
  }
}

async function putModule(link, m, progress) {
  await cmd(link, m.ext ? `xmod ${hex(m.size)} ${hex(m.crc)}` : `mod ${hex(m.at)} ${hex(m.size)} ${hex(m.crc)}`);
  await sendData(link, m.data, progress);
  await cmd(link, 'end', 15000);
}

async function putSystem(link, p, progress) {
  await cmd(link, 'sys ' + [p.data.length, p.crc, p.old, p.new, p.steps, p.kind, p.layout].map(hex).join(' '), 30000);
  await sendData(link, p.data, progress);
  await cmd(link, 'end', 60000);
}

// What differs between the radio (radioInfo) and an image.
export function compare(have, image) {
  const sys = systemOf(image);
  if (!sys) throw new Refused('this version is from before updates in parts');
  const h = headOf(sys);
  if (h.kind !== have.kind) throw new Refused('this build is for the other kind of radio (NRF or NRFB)');
  if (h.layout !== have.layout) throw new Refused('this version needs one full cable update');
  const mods = modulesOf(image);
  return { sys, head: h, system: sectorSum(sys) !== have.sum, mods,
    changed: mods.filter(m => have.mods.some(x => x.id === m.id && (x.crc !== m.crc || x.at !== m.at))),
    absent: mods.filter(m => !have.mods.some(x => x.id === m.id)) };
}

// Apps of the radio that must go before these can be put in: the same app at another place, or one in the way.
export function inTheWay(have, mods, removes = []) {
  const gone = new Set(removes.map(m => m.at));
  return have.mods.filter(x => !gone.has(x.at) && mods.some(m => m.ext ? m.gone?.some(g => g.at === x.at) : m.id === x.id ? m.at !== x.at
    : m.at < x.at + roomOf(x.size) && x.at < m.at + (m.room || roomOf(m.size))));
}

// After MENU: the system (a patch against old's bytes if they are what the radio runs) and these modules, then a restart.
export async function install(link, have, c, o) {
  try { return await put(link, have, c, o); } catch (e) {
    if (/^flash/.test(e.message)) try {                  // what the flash says of itself, for the log
      for (const l of await cmd(link, 'look', 8000)) o.log?.(l);
    } catch { /* an older radio */ }
    throw e;
  }
}

async function put(link, have, c, { system, mods, removes = [], old = null, log = () => {}, progress = () => {} }) {
  if (have.layout < GOOD_LAYOUT) throw new Refused('this radio needs one full cable flash first');
  const api = system ? c.head.api : have.api;
  for (const m of mods)
    if (m.api >>> 16 !== api >>> 16 || (m.api & 0xFFFF) > (api & 0xFFFF)) throw new Refused(`${m.name} needs the newer system: update everything`);
  const way = inTheWay(have, mods, removes), other = way.find(x => !mods.some(m => m.id === x.id || m.gone?.some(g => g.at === x.at)));
  if (other) throw new Refused(`${other.name} is in the way: delete it first, or update all apps`);
  for (const m of way) await cmd(link, 'rm ' + hex(m.at));      // it comes back at its new place
  for (const m of removes) {
    log(`Deleting ${m.name}`);
    await cmd(link, m.ext ? 'xrm ' + hex(m.id) : 'rm ' + hex(m.at));
  }
  if (system) {
    const base = old && old.length === c.sys.length && sectorSum(old) === have.sum ? old : null;
    if (!base) console.info('[update] no copy of the radio\'s system here (sum ' + have.sum.toString(16) +
      (old ? ', and the one offered is not it' : '') + '): the whole system goes, which may not fit the stage');
    const p = makePatch(base, c.sys, !base, have.sum);
    log(`Sending the system: ${p.data.length} bytes${base ? ' (only what changed)' : ''}`);
    await again(() => putSystem(link, p, progress), log);
  }
  for (const m of mods) {
    log(`Sending ${m.name}: ${m.size} bytes`);
    try { await again(() => putModule(link, m, progress), log); } catch (e) {
      if (!system || e.message !== 'not for this system') throw e;
      log(`${m.name} goes in after the restart`);   // a radio from before it could take the two together
    }
  }
  await cmd(link, 'done');
}

// The apps area of the external flash when it isn't Open's ("memory in use": module/shelf.h). -> {ours: true}, or
// {ours: false, used, sectors: [addresses in use]}. Read only. A radio from before it: Refused.
export const APPS_LO = 0x100000, AREA = 0x100000, SECTOR = 0x1000;
export async function scanArea(link) {
  const out = await cmd(link, 'xscan', 30000);
  if (out.includes('xscan ours')) return { ours: true };
  const used = parseInt(out.find(l => l.startsWith('xscan used=')).slice(11), 16);
  const map = out.find(l => l.startsWith('xmap ')).slice(5), sectors = [];
  for (let i = 0; i < 256; i++) if (parseInt(map.slice(2 * (i >> 3), 2 * (i >> 3) + 2), 16) & (0x80 >> (i & 7))) sectors.push(APPS_LO + i * SECTOR);
  return { ours: false, used, sectors };
}

// A copy of the area: the sectors in use read from the radio, the rest 0xFF (1 MB, offset 0 = flash 0x100000). Read only.
export async function readArea(link, sectors, progress = () => {}) {
  const img = new Uint8Array(AREA).fill(0xFF), LINES = 16, LINE = 96;
  for (let k = 0; k < sectors.length; k++) {
    for (let a = sectors[k]; a < sectors[k] + SECTOR; a += LINES * LINE)
      for (const l of await cmd(link, `xread ${hex(a)} ${hex(LINES)}`, 10000)) {
        if (!l.startsWith('xr ')) continue;
        const [at, data] = l.slice(3).split(' '), o = parseInt(at, 16) - APPS_LO;
        const b = Uint8Array.from(atob(data), c => c.charCodeAt(0));
        img.set(b.subarray(0, Math.max(0, AREA - o)), o);
      }
    progress(k + 1, sectors.length);
  }
  return img;
}

// After MENU on the radio's ERASE screen (askRadio with the label 'ERASE APPS AREA'): erases the sectors in use, used of
// them as the scan said (the radio looks again and refuses if that changed), then the mark.
export async function clearArea(link, used) {
  await cmd(link, 'xclear ' + hex(used), 60000);
  await cmd(link, 'done');
}

// The commit a radio's build name is from ("v1.1.0", "v1.0.1-15-gce74105-dirty", "ce74105-web",
// "v1.0.21-web-4f2a9c1d", "v1.0.21-web-4f2a9c1d-c5a01"), by the site's index.
export function commitOf(index, build) {
  const b = build.replace(/-c[0-9a-f]+$/, '')       // the settings code (cfg.js)
    .replace(/-web(-[0-9a-f]{6,16})?$/, '').replace(/-(web|dirty)$/g, '').replace(/-(web|dirty)$/g, '');
  const rel = index.releases.find(r => r.tag === b);
  const m = /(?:^|-g)([0-9a-f]{7,40})$/.exec(b);
  const sha = rel ? rel.sha : m && m[1];
  return sha ? index.commits.find(c => c.sha.startsWith(sha)) || null : null;
}
