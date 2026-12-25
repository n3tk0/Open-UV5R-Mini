#!/usr/bin/env python3
r"""Build and run tests/serial_session_host.c (app/serial.c: the cable as a session for the open app), and check what
the system hands an app: the table behind SYS_Feature(SYS_FEATURE_SERIAL), its baseline record, and the example.

    python tests/serial_session_host.py

Needs a host gcc (MSYS2 mingw64 on Windows: put C:\msys64\mingw64\bin on PATH).
"""
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def main():
    out = os.path.join(ROOT, 'build', 'host')
    os.makedirs(out, exist_ok=True)
    exe = os.path.join(out, 'serial_session_host.exe' if os.name == 'nt' else 'serial_session_host')
    env = dict(os.environ, TMPDIR=out, TEMP=out, TMP=out)
    r = subprocess.run(['gcc', '-std=c11', '-O1', '-Wall', '-Wextra', '-Werror',
                        '-I', os.path.join(ROOT, 'src'),
                        os.path.join(ROOT, 'tests', 'serial_session_host.c'),
                        os.path.join(ROOT, 'src', 'app', 'serial.c'), '-o', exe],
                       env=env, capture_output=True, text=True)
    if r.returncode != 0:
        print(r.stdout + r.stderr)
        print('FAIL: serial_session_host.c did not build')
        return 1
    rc = subprocess.run([exe], env=env).returncode

    def read(*p):
        with open(os.path.join(ROOT, *p), encoding='utf-8') as f:
            return f.read().replace('\r\n', '\n')

    def ok(cond, what):
        print('%s %s' % ('ok  ' if cond else 'FAIL', what))
        return 0 if cond else 1

    # the system hands it out, and the baseline records it
    fc = read('src', 'module', 'feature.c')
    rc |= ok('#include "app/serial.h"' in fc and '{ SYS_FEATURE_SERIAL, &SERIAL_FEATURE }' in fc,
             'feature.c: the serial session is one of the tables SYS_Feature hands out')
    fh = read('src', 'module', 'feature.h')
    rc |= ok('#define SYS_FEATURE_SERIAL 2u' in fh, 'feature.h: SYS_FEATURE_SERIAL is 2')
    base = [ln for ln in read('tools', 'api.baseline').splitlines() if ln.startswith('table SYS_FEATURE_SERIAL ') or
            ln.startswith('table SYS_FEATURE_INPUT ')]
    rc |= ok(base == ['table SYS_FEATURE_INPUT 1 1 4 20 size rev down edges claim release',
                      'table SYS_FEATURE_SERIAL 2 1 4 20 size rev claim read write release'],
             'api.baseline: both tables are recorded, with every field in order')
    sh = read('src', 'app', 'serial.h')
    rc |= ok('sizeof(SerialFeature_t) == 4 + 4 * SERIAL_FEATURE_MEMBERS' in sh,
             'serial.h: the table keeps its size where an app reads it')
    ua = read('src', 'app', 'userapp.h')
    rc |= ok('#include "app/serial.h"' in ua, 'userapp.h: an app sees the serial table')

    # no new fn: the session is behind SYS_Feature, as the input claim is
    fns = [ln.split()[1].partition('=')[0] for ln in read('src', 'module', 'modules.def').splitlines()
           if ln.startswith('fn ')]
    rc |= ok(len(fns) == 216 and fns[208] == 'SYS_Feature',
             'modules.def: 216 functions, SYS_Feature at its place: the session added no slot (%d)' % len(fns))

    # the example is on the page, in its test, and compiles against the headers an app really gets
    rc |= ok("serial: 'SERIAL:" in read('web', 'make.js'), 'web/make.js: SERIAL is one of the examples')
    rc |= ok("'keys', 'serial'" in read('tests', 'userapp_host.mjs'),
             'tests/userapp_host.mjs: SERIAL is built with the page\'s toolchain too')
    r = subprocess.run(['gcc', '-fsyntax-only', '-std=c11', '-Wall', '-Wextra', '-Werror',
                        '-I', os.path.join(ROOT, 'src'),
                        os.path.join(ROOT, 'web', 'examples', 'serial.c')], env=env, capture_output=True, text=True)
    rc |= ok(r.returncode == 0, "web/examples/serial.c: the example compiles against an app's headers")
    if r.returncode != 0:
        print(r.stdout + r.stderr)

    if rc:
        print('FAIL')
    return 1 if rc else 0


if __name__ == '__main__':
    sys.exit(main())
