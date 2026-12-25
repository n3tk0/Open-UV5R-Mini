#!/usr/bin/env python3
"""tests/rf_host.c: guarded RF (app/rf.c) grants, refusals, takeover, restore, overlay and sidetone; the marker
and call-site wiring; and two mutations (no APP_RF predicate, no APP_TxRefusal gate). In make check."""
import os
import re
import subprocess

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, 'build', 'host')
TAB, NL = '\t', '\n'


def read(*p):
    with open(os.path.join(ROOT, *p), encoding='utf-8') as f:
        return f.read().replace('\r\n', '\n')


def main():
    os.makedirs(OUT, exist_ok=True)
    env = dict(os.environ, TMPDIR=OUT, TEMP=OUT, TMP=OUT)
    rc = 0

    def ok(cond, what):
        nonlocal rc
        print('%s %s' % ('ok  ' if cond else 'FAIL', what))
        if not cond:
            rc = 1

    base = ['gcc', '-std=c11', '-O1', '-Wall', '-Wextra', '-Werror', '-I', os.path.join(ROOT, 'src')]
    test = os.path.join(ROOT, 'tests', 'rf_host.c')
    src = [test, os.path.join(ROOT, 'src', 'app', 'rf.c')]
    exe = os.path.join(OUT, 'rf_host.exe' if os.name == 'nt' else 'rf_host')
    r = subprocess.run(base + src + ['-o', exe], env=env, capture_output=True, text=True)
    if r.returncode:
        print(r.stdout + r.stderr)
        ok(False, 'tests/rf_host.c builds')
        return 1
    r = subprocess.run([exe], env=env, capture_output=True, text=True)
    print(r.stdout, end='')
    ok(r.returncode == 0, 'app/rf.c: the RF test')

    # no new fn; the table is what SYS_Feature hands out and the baseline records it
    fns = [ln.split()[1].partition('=')[0] for ln in read('src', 'module', 'modules.def').splitlines()
           if ln.startswith('fn ')]
    ok(len(fns) == 216 and fns[208] == 'SYS_Feature', 'modules.def: 216 functions, SYS_Feature at its place (%d)' % len(fns))
    ok('{ SYS_FEATURE_RF, &RF_FEATURE }' in read('src', 'module', 'feature.c'),
       'feature.c: the RF table is handed out')
    ok('table SYS_FEATURE_RF 5 3 9 40 size rev request prepare key release session overlay sidetone cancel why'
       in read('tools', 'api.baseline'), 'api.baseline: the RF table is recorded')
    ok('sizeof(RfFeature_t) == 40' in read('src', 'module', 'abi.h'), 'abi.h: the RF layout is pinned')

    # The marker is written by the page at the header's real modes offset, and read with the same bytes at load time.
    js = read('web', 'lib', 'userapp.js')
    m = re.search(r'const MOD_MODES = (\d+);', js)
    abi = read('src', 'module', 'abi.h')
    off = re.search(r'offsetof\(ModHead_t, modes\) == (\d+)', abi)
    ok(m and off and m.group(1) == off.group(1), "the page's marker offset is ModHead_t.modes (%s)"
       % (m.group(1) if m else '?'))
    ok('bin[MOD_MODES] = 0x52; bin[MOD_MODES + 1] = 0x46; bin[MOD_MODES + 2] = 0;' in js,
       'the page writes "RF\\0" exactly where the loader reads it')
    ok('rfOf(code) && modeOf(code)' in js and 'APP_RF cannot be used with APP_MODE' in js,
       'the page refuses APP_RF with APP_MODE/APP_MODES instead of writing a marker the loader denies')
    ok('_Static_assert(sizeof(void *) != 4 || sizeof(s_rf) == 32' in read('src', 'app', 'rf.c'),
       'the 32-byte RF state (28 + the CW mode byte) is pinned')
    ok('#define RF_FEATURE_REV 3u' in read('src', 'app', 'rf.h') and '#define RF_MODE_CW          1u' in read('src', 'app', 'rf.h'),
       'RF revision 3: the CW mode and the power levels')
    app_c = read('src', 'app', 'app.c')
    ok('if (UPD_Busy() || REMSET_Busy() || p != PROGRAM_IDLE) {' in app_c
       and app_c.index('RF_LinkTaken();') > app_c.index('if (UPD_Busy() || REMSET_Busy() || p != PROGRAM_IDLE) {'),
       'the takeover calls are inside their if, not run every tick')
    loader = read('src', 'module', 'loader.c')
    ok("h->modes[0] == 'R' && h->modes[1] == 'F' && h->modes[2] == 0" in loader
       and '!(h->flags & MOD_F_MODE)' in loader,
       'MODULES_RfAllowed reads the same three bytes, and only when no mode')
    ok(loader.count('MODULES_RfAllowed') == 1, 'MODULES_RfAllowed has one definition')
    fmrx = read('src', 'platform', 'jl_sdk', 'fmrx.c')
    radio = read('src', 'radio', 'radio.c')
    ok('void FMRX_BeepCancel(void)' in fmrx and 's_bleft = 0;' in fmrx and 's_bms = 0;' in fmrx,
       'FMRX_BeepCancel clears the DAC beep count and amp')
    ok('FMRX_BeepCancel();' in radio and 'void RADIO_BeepCancel(void)' in radio,
       'RADIO_BeepCancel calls the DAC path, not only the BK4819 countdown')
    ok('RF_Init();' in app_c and 'void RF_Init(void)' in read('src', 'app', 'rf.c'),
       'RF_Init clears the .ram2 state at power-on')
    ok('RF_RAMP_DOWN_MS 4u' in read('src', 'app', 'rf.c') and 'RF_DEAD_MS      1u' in read('src', 'app', 'rf.c')
       and 'RF_SETTLE_MS    5u' in read('src', 'app', 'rf.c'),
       'the requested CW gap is 4 ms ramp down, 1 ms dead and 5 ms receive settle')
    example = read('web', 'examples', 'rf.c')
    ok('#define APP_RF "' in example and 'SYS_FEATURE_RF' in example,
       'the RF example asks for the RF table and declares APP_RF')
    ours = read('web', 'lib', 'ours.js')
    ok('RF_WARN' in ours and 'rf: !!rf' in ours and "rf && RF_WARN" in ours,
       'an APP_RF app card gets the RF flag beside APP_MOD')
    ok('APP_TxRefusal' in app_c and 'APP_TxRefusal' in read('src', 'app', 'apps.h'),
       'APP_TxRefusal is the core gate the RF table asks')

    # The two takeover call sites, and the tick, are in the app and not only in a comment.
    prog = read('src', 'app', 'program.c')
    ok(app_c.count('RF_LinkTaken()') == 1 and prog.count('RF_LinkTaken()') == 1,
       'RF_LinkTaken is on both programming paths (app.c monitor, PROGRAM start)')
    ok('RF_Tick();' in app_c and app_c.count('RF_Reset(') >= 3,
       'the tick and the leave/evict/power hooks are wired')

    # Mutation 1: the core gate removed must let a busy or low-battery app through and fail the test.
    copy = os.path.join(OUT, 'rf_gate.c')
    gate = (TAB + 'if ((r = APP_TxRefusal()) != APP_TX_OK) {' + NL + TAB + TAB + 'why_set(why_of_tx(r));' + NL
            + TAB + TAB + 'return 0;' + NL + TAB + '}' + NL)
    mut = read('src', 'app', 'rf.c').replace(gate, gate.replace(' != APP_TX_OK) {', ' != APP_TX_OK && 0) {'), 1)
    if mut == read('src', 'app', 'rf.c'):
        ok(False, 'mutation: the APP_TxRefusal gate was not found')
    else:
        open(copy, 'w', encoding='utf-8').write(mut)
        mex = os.path.join(OUT, 'rf_gate.exe' if os.name == 'nt' else 'rf_gate')
        r = subprocess.run(base + [test, copy, '-o', mex], env=env, capture_output=True, text=True)
        if r.returncode:
            print(r.stdout + r.stderr)
            ok(False, 'tx gate mutation builds')
        else:
            r = subprocess.run([mex], env=env, capture_output=True, text=True)
            ok(r.returncode != 0 and 'FAIL busy channel: refused' in r.stdout,
               'mutation: without APP_TxRefusal the gate test fails (FAIL busy channel: refused)')

    # Mutation 2: the APP_RF predicate removed must grant an undeclared app and fail the test.
    copy = os.path.join(OUT, 'rf_mut.c')
    pred = (TAB + 'if (!MODULES_RfAllowed(s_rf.owner))' + NL + TAB + TAB + 'return REASON_NOT_RF;' + NL)
    mut = read('src', 'app', 'rf.c').replace(pred, '', 1)
    if mut == read('src', 'app', 'rf.c'):
        ok(False, 'mutation: the APP_RF predicate was not found')
    else:
        open(copy, 'w', encoding='utf-8').write(mut)
        mex = os.path.join(OUT, 'rf_mut.exe' if os.name == 'nt' else 'rf_mut')
        r = subprocess.run(base + [test, copy, '-o', mex], env=env, capture_output=True, text=True)
        if r.returncode:
            print(r.stdout + r.stderr)
            ok(False, 'mutation builds')
        else:
            r = subprocess.run([mex], env=env, capture_output=True, text=True)
            ok(r.returncode != 0 and 'FAIL' in r.stdout,
               'mutation: without the APP_RF predicate the RF test fails')

    print('%s' % ('ok: every RF check' if rc == 0 else 'FAIL: a check failed'))
    return rc


if __name__ == '__main__':
    raise SystemExit(main())
