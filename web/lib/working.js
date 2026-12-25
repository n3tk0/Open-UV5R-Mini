// The window that stays over the page while the radio is being written to (firmware, apps, channels, the power-on
// picture), and the percentage beside every progress bar. One for all the pages: the page says what it is doing
// (say, line, progress) and ends it. It cannot be closed meanwhile, and leaving the page asks first.
//   working.begin('Updating the radio'); working.say('Sending'); working.progress(5, 10); working.wait(); working.line('...');
//   working.end('Done', 'good')

const ID = 'working-pop';
let pop = null, busy = false;
const stay = e => { e.preventDefault(); e.returnValue = ''; };

function make(tag, cls, text) { const e = document.createElement(tag); if (cls) e.className = cls; if (text != null) e.textContent = text; return e; }

function dialog() {
  if (pop) return pop;
  pop = make('dialog', 'working');
  pop.id = ID;
  pop.setAttribute('aria-labelledby', ID + '-h');
  const h = make('h2'), msg = make('p', 'pop-msg'), bar = make('progress'), log = make('p', 'small pop-log');
  const warn = make('p', 'pop-warn', 'Do not leave this page while the flash is in progress.');
  const close = make('button', '', 'Close'), acts = make('div', 'leaving-acts');
  h.id = ID + '-h';
  msg.setAttribute('aria-live', 'polite');
  bar.hidden = true;
  close.type = 'button';
  close.hidden = true;
  close.addEventListener('click', () => pop.close());
  const stop = make('button', '', 'Cancel cable check');
  stop.type = 'button';
  stop.hidden = true;
  acts.append(close, stop);
  pop.append(h, msg, bar, log, warn, acts);
  pop.addEventListener('cancel', e => { if (busy) e.preventDefault(); });      // Esc does not close it while work is going on
  document.body.append(pop);
  pop.parts = { h, msg, bar, log, warn, close, stop };
  watch(bar);
  return pop;
}

export const working = {
  get active() { return busy; },
  begin(title = 'Updating the radio', text = '') {
    const p = dialog().parts;
    busy = true;
    p.h.textContent = title;
    p.msg.textContent = text; p.msg.className = 'pop-msg';
    p.log.textContent = '';
    p.bar.hidden = true;
    p.warn.hidden = false; p.close.hidden = true;
    if (!pop.open) pop.showModal();
    addEventListener('beforeunload', stay);
  },
  say(text, kind = '') {
    if (!busy) return;
    const p = pop.parts;
    p.msg.textContent = text; p.msg.className = 'pop-msg ' + kind;
  },
  cancelCheck(cancel) {
    const stop = pop.parts.stop;
    stop.hidden = !cancel;
    stop.onclick = cancel || null;
  },
  line(text) { if (busy) pop.parts.log.textContent = text; },
  progress(value, max = 1) {
    if (!busy) return;
    const b = pop.parts.bar;
    b.hidden = false; b.max = max; b.value = value;
  },
  // work that can't be measured: the bar moves to and fro, without a percentage
  wait() {
    if (!busy) return;
    const b = pop.parts.bar;
    b.removeAttribute('value'); b.hidden = false;
  },
  // the work is over: the last words stay, and it can be closed
  end(text, kind = '', next = null) {
    if (!busy) return;
    const p = pop.parts;
    busy = false;
    this.cancelCheck(null);
    removeEventListener('beforeunload', stay);
    if (text != null) { p.msg.textContent = text; p.msg.className = 'pop-msg ' + kind; }
    p.h.textContent = next?.title || 'Finished';
    p.warn.hidden = true; p.bar.hidden = true; p.close.hidden = false;
    if (next) {
      p.log.textContent = next.detail;
      const option = make('label', 'ack'), input = make('input');
      input.type = 'checkbox';
      if (next.option) {
        option.append(input, ' ' + next.option);
        p.log.after(option);
      }
      const button = make('button', 'primary', next.label);
      button.type = 'button';
      const clear = () => {
        pop.removeEventListener('close', clear);
        button.remove();
        option.remove();
        next.dispose?.();
      };
      pop.addEventListener('close', clear);
      button.addEventListener('click', () => { clear(); next.run(input.checked); }, { once: true });
      p.close.after(button);
    }
    // Enter must never accept another write by default.
    p.close.focus();
  },
};

// A percentage beside a progress bar, for older eyes: the bar is put in a row with it, and follows the bar's value, max
// and hidden. An indeterminate bar (no value) shows none.
function watch(bar) {
  if (bar.dataset.pct) return;
  bar.dataset.pct = '1';
  const row = make('div', 'bar'), pct = make('span', 'pct');
  pct.setAttribute('aria-hidden', 'true');
  bar.replaceWith(row);
  row.append(bar, pct);
  const show = () => {
    row.hidden = bar.hidden;
    const max = Number(bar.getAttribute('max')) || 1;
    pct.textContent = bar.hasAttribute('value') ? Math.min(100, Math.round(Number(bar.getAttribute('value')) / max * 100)) + '%' : '';
  };
  new MutationObserver(show).observe(bar, { attributes: true, attributeFilter: ['value', 'max', 'hidden'] });
  show();
}
for (const b of document.querySelectorAll('progress')) watch(b);
