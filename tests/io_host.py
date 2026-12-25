#!/usr/bin/env python3
r"""Build and run tests/io_host.c (app/io.c: the pins, the analog wire and the clock for the open app), check what the
system hands an app (the tables behind SYS_Feature(SYS_FEATURE_IO/PERF), their baseline records), and run the mutation:
an allow table with PB10 in it must make the pin test fail.

    python tests/io_host.py

Needs a host gcc (MSYS2 mingw64 on Windows: put C:\msys64\mingw64\bin on PATH).
"""
import os
import subprocess

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, 'build', 'host')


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

    src = [os.path.join(ROOT, 'tests', 'io_host.c'), os.path.join(ROOT, 'src', 'app', 'io.c')]
    exe = os.path.join(OUT, 'io_host.exe' if os.name == 'nt' else 'io_host')
    base = ['gcc', '-std=c11', '-O1', '-Wall', '-Wextra', '-Werror', '-DIO_HOST_TEST', '-DAPP_FM_ENABLE=1',
            '-I', os.path.join(ROOT, 'src')]
    r = subprocess.run(base + src + ['-o', exe], env=env, capture_output=True, text=True)
    if r.returncode != 0:
        print(r.stdout + r.stderr)
        ok(False, 'tests/io_host.c builds')
        return 1
    r = subprocess.run([exe], env=env, capture_output=True, text=True)
    print(r.stdout, end='')
    ok(r.returncode == 0, 'app/io.c: the shipped build (level 1 refused: its tick rate is unmeasured)')

    # the fast level, as it would be once a radio has measured the rate
    fexe = os.path.join(OUT, 'io_host_fast.exe' if os.name == 'nt' else 'io_host_fast')
    r = subprocess.run(base + ['-DPERF_FAST_MEASURED=1'] + src + ['-o', fexe], env=env, capture_output=True, text=True)
    if r.returncode != 0:
        print(r.stdout + r.stderr)
        ok(False, 'tests/io_host.c builds with PERF_FAST_MEASURED')
    else:
        r = subprocess.run([fexe], env=env, capture_output=True, text=True)
        ok(r.returncode == 0, 'app/io.c: the fast level once measured (refusals, tick rate, restore)')

    # the tables are what SYS_Feature hands out, and the release step recorded them
    app_c = read('src', 'app', 'app.c')
    init = app_c.index('void APP_Init(void)')
    init_end = app_c.index('\n}', init)
    guard_call = app_c.find('IO_BootGuard();')
    ok(guard_call != -1 and init < guard_call < init_end,
       'app.c: APP_Init calls IO_BootGuard before any app opens')
    fc = read('src', 'module', 'feature.c')
    ok('#include "app/io.h"' in fc and '{ SYS_FEATURE_IO, &IO_FEATURE }' in fc and
       '{ SYS_FEATURE_PERF, &PERF_FEATURE }' in fc,
       'feature.c: both tables are among the ones SYS_Feature hands out')
    fh = read('src', 'module', 'feature.h')
    ok('#define SYS_FEATURE_IO 3u' in fh and '#define SYS_FEATURE_PERF 4u' in fh,
       'feature.h: SYS_FEATURE_IO is 3 and SYS_FEATURE_PERF is 4')
    base_lines = [ln for ln in read('tools', 'api.baseline').splitlines() if ln.startswith('table SYS_FEATURE_')]
    ok(base_lines == [
        'table SYS_FEATURE_INPUT 1 1 4 20 size rev down edges claim release',
        'table SYS_FEATURE_SERIAL 2 1 4 20 size rev claim read write release',
        'table SYS_FEATURE_IO 3 1 7 32 size rev pin_claim pin_read pin_write pin_release analog_stream '
        'analog_read analog_stop',
        'table SYS_FEATURE_PERF 4 1 2 12 size rev set level',
        'table SYS_FEATURE_RF 5 3 9 40 size rev request prepare key release session overlay sidetone cancel why',
        'table SYS_FEATURE_STORE 6 2 3 16 size rev load save capacity',
        'table SYS_FEATURE_LIGHT 7 2 4 20 size rev flashlight backlight led level',
        'table SYS_FEATURE_LAUNCH 8 1 2 12 size rev open read',
        'table SYS_FEATURE_MEMORY 9 1 2 12 size rev save remove',
        'table SYS_FEATURE_ZONE 10 1 2 12 size rev get set',
        'table SYS_FEATURE_THEME 11 3 8 36 size rev get set reset font_get font_set font_info sysfont_get sysfont_set',
        'table SYS_FEATURE_MENU 12 1 11 48 size rev sections row get option put scan scanning is_home keylock monitor open',
    ], 'api.baseline: every table is recorded, with every field in order')
    ok('sizeof(IoFeature_t) == 32' in read('src', 'module', 'abi.h'),
       'abi.h: the layout an app reads is pinned at build time')
    ua = read('src', 'app', 'userapp.h')
    ok('#include "app/io.h"' in ua, 'userapp.h: an app sees the tables')

    # no new fn: the broker is behind SYS_Feature
    fns = [ln.split()[1].partition('=')[0] for ln in read('src', 'module', 'modules.def').splitlines()
           if ln.startswith('fn ')]
    ok(len(fns) == 216 and fns[208] == 'SYS_Feature',
       'modules.def: 216 functions, SYS_Feature at its place (%d)' % len(fns))

    # mutation: PB10 in the allow table must make the pin test fail
    copy = os.path.join(OUT, 'io_mut.c')
    src_io = read('src', 'app', 'io.c')
    mutated = src_io.replace('#define IO_ALLOWED PIN_WIRE', '#define IO_ALLOWED IO_PORTB(10)', 1)
    if mutated == src_io:
        ok(False, 'mutation: the allow table was not found')
    else:
        with open(copy, 'w', encoding='utf-8') as f:
            f.write(mutated)
        mex = os.path.join(OUT, 'io_mut.exe' if os.name == 'nt' else 'io_mut')
        r = subprocess.run(base + [os.path.join(ROOT, 'tests', 'io_host.c'), copy, '-o', mex],
                           env=env, capture_output=True, text=True)
        if r.returncode != 0:
            ok(False, 'mutation build: PB10 as the allowed pin compiles')
        else:
            r = subprocess.run([mex], env=env, capture_output=True, text=True)
            ok(r.returncode != 0 and 'FAIL' in r.stdout,
               'mutation: PB10 in the allow table makes the pin test fail')

    print('%s: %s' % ('ok' if rc == 0 else 'FAIL', 'every check' if rc == 0 else 'a check failed'))
    return rc


if __name__ == '__main__':
    raise SystemExit(main())
