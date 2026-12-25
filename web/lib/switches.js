// The switches of features.mk as the pages show them: the one place for their names, groups and rows. The builder's
// Features section (app.js) and the Apps page's Radio options (apps.js) both draw from here.
export const NAMES = {
  ENABLE_TX: 'Transmit', ENABLE_REGIONS: 'Region transmit modes', REGION: 'Region', ENABLE_TX_UNLOCK: 'UNLOCKED transmit mode',
  ENABLE_CHIRP: 'CHIRP over the cable', ENABLE_SAVE: 'Save channels and settings', ENABLE_SCREEN_TEST: 'Cable set-up test at start-up',
  ENABLE_APP_SPECTRUM: 'Spectrum', ENABLE_APP_METER: 'Signal meter', ENABLE_APP_CHANNELS: 'Channel book',
  ENABLE_APP_SYSINFO: 'System info', ENABLE_APP_APRS: 'APRS', ENABLE_APP_SUBGHZ: 'Sub-GHz receive (315/433 MHz)',
  ENABLE_APP_FM: 'FM broadcast radio', ENABLE_APP_SNAKE: 'Snake', ENABLE_APP_FMTX: 'FM broadcast transmit',
  ENABLE_REMOTE: 'Remote control and updates', ENABLE_RX_PRIORITY: 'Calls come before apps', ENABLE_CW_DECODE: 'Morse on the main screen',
  ENABLE_FAST_SCAN: 'Fast scanning', ENABLE_INPUT: 'Keys and input for apps',
  ENABLE_CHANNEL_NAMES16: '16-character names · 9×12 scrolling',
  ENABLE_BT_LE: 'Bluetooth LE', ENABLE_BT_CLASSIC: 'Classic Bluetooth (headphones)', ENABLE_BT_PAIRED_ONLY: 'Paired devices only', ENABLE_APP_BTSCAN: 'BLE scan',
  ENABLE_APP_BTINFO: 'BT info', ENABLE_APP_BTBEACON: 'BT beacon', ENABLE_APP_FINDHUB: 'Find Hub tracker', ENABLE_APP_TEXT: 'Text messages', ENABLE_APP_BTSERIAL: 'BT serial terminal',
  ENABLE_APP_BTCHIRP: 'CHIRP over Bluetooth',
  ENABLE_SWAP_PTT: 'Swap PTT-A and PTT-B', ENABLE_LCD_SPI: 'Fast screen and flash (SPI1 hardware)', ENABLE_KEYTEST: 'Key test', ENABLE_DEBUGGING: 'Debug output',
};

export const GROUPS = [
  ['Transmit', ['ENABLE_TX', 'ENABLE_REGIONS', 'REGION', 'ENABLE_TX_UNLOCK']],
  ['Programming and memory', ['ENABLE_CHIRP', 'ENABLE_SAVE', 'ENABLE_CHANNEL_NAMES16', 'ENABLE_SCREEN_TEST']],
  ['Receive', ['ENABLE_RX_PRIORITY', 'ENABLE_FAST_SCAN', 'ENABLE_CW_DECODE']],
  ['Remote and Bluetooth', ['ENABLE_REMOTE', 'ENABLE_BT_LE', 'ENABLE_BT_CLASSIC', 'ENABLE_BT_PAIRED_ONLY']],
  ['Hardware and debugging', ['ENABLE_SWAP_PTT', 'ENABLE_LCD_SPI', 'ENABLE_KEYTEST', 'ENABLE_DEBUGGING']],
];
// one line of help: drop a leading "Name: " and the source file references, keep the first sentence
export function firstSentence(t) {
  t = t.replace(/^[A-Za-z][\w -]{0,24}: /, '').replace(/\s*\((src|tools)\/[^)]*\)/g, '');
  const m = t.match(/^.*?\.(\s|$)/);
  const one = (m ? m[0] : t).trim();
  return one.charAt(0).toUpperCase() + one.slice(1);
}
// Off on this page unless ticked, and marked experimental (not yet working reliably on a radio), whatever
// features.mk says; the build then passes them as =0, as the shown make command does.
export const EXPERIMENTAL = new Set(['ENABLE_APP_BTSCAN', 'ENABLE_APP_BTINFO',
  'ENABLE_APP_BTBEACON', 'ENABLE_APP_FINDHUB', 'ENABLE_APP_BTSERIAL', 'ENABLE_APP_BTCHIRP', 'ENABLE_APP_SUBGHZ', 'ENABLE_APP_APRS',
  'ENABLE_APP_TEXT']);
export const pageDefault = f => (EXPERIMENTAL.has(f.name) ? 0 : f.default);
// apps are not in the list of switches: the builder has cards for them, the Apps page installs and removes them
export const isApp = f => /^ENABLE_APP_/.test(f.name) && f.name !== 'ENABLE_APP_FMTX' && !f.values;

function el(tag, cls, text) { const e = document.createElement(tag); if (cls) e.className = cls; if (text != null) e.textContent = text; return e; }

function row(f, v, id) {
  const n = f.name, r = el('div', 'feat' + (f.values ? ' select' : '')), lab = el('label'), ctl = el('div', 'ctl');
  r.id = id + 'd-' + n;
  lab.htmlFor = id + 't-' + n;
  lab.append(el('span', 'name', NAMES[n] || n), el('span', 'sw', n));
  if (EXPERIMENTAL.has(n)) lab.append(el('span', 'exp', 'experimental'));
  let input;
  if (f.values) {
    input = el('select');
    for (const [k, t] of Object.entries(f.values)) input.add(new Option(t, k));
    input.value = String(v);
    ctl.append(lab, document.createTextNode(' '), input);
    r.append(ctl);
  } else {
    input = el('input', 'toggle');
    input.type = 'checkbox';
    input.checked = !!+v;
    ctl.append(input);
    r.append(ctl, lab);
  }
  input.id = id + 't-' + n;
  const help = el('div', 'help', firstSentence(f.help || ''));
  help.title = f.help || '';
  r.append(help, el('div', 'needs'));
  return r;
}

// feats: a version's switches; valueOf(f): what a switch is set to; id: rows are <id>d-NAME, their inputs <id>t-NAME
export function renderSwitches(box, feats, valueOf, id) {
  const list = feats.filter(f => !isApp(f)), byName = Object.fromEntries(list.map(f => [f.name, f]));
  const known = new Set(GROUPS.flatMap(g => g[1]));
  box.textContent = '';
  for (const [title, names] of [...GROUPS, ['Other', list.map(f => f.name).filter(n => !known.has(n))]]) {
    const items = names.filter(n => byName[n]);
    if (!items.length) continue;
    const g = el('div', 'group');
    g.append(el('h3', null, title));
    for (const n of items) g.append(row(byName[n], valueOf(byName[n]), id));
    box.append(g);
  }
}
