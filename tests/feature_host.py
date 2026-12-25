#!/usr/bin/env python3
r"""Build and run tests/feature_host.c (module/feature.c and the input table an app is handed), and check where
SYS_Feature sits and that an app can see it.

    python tests/feature_host.py

Needs a host gcc (MSYS2 mingw64 on Windows: put C:\msys64\mingw64\bin on PATH).
"""
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def main():
    out = os.path.join(ROOT, 'build', 'host')
    os.makedirs(out, exist_ok=True)
    exe = os.path.join(out, 'feature_host.exe' if os.name == 'nt' else 'feature_host')
    env = dict(os.environ, TMPDIR=out, TEMP=out, TMP=out)
    r = subprocess.run(['gcc', '-std=c11', '-O1', '-Wall', '-Wextra', '-Werror',
                        '-I', os.path.join(ROOT, 'src'),
                        os.path.join(ROOT, 'tests', 'feature_host.c'),
                        os.path.join(ROOT, 'src', 'app', 'input.c'),
                        os.path.join(ROOT, 'src', 'app', 'serial.c'),
                        os.path.join(ROOT, 'src', 'module', 'feature.c'), '-o', exe],
                       env=env, capture_output=True, text=True)
    if r.returncode != 0:
        print(r.stdout + r.stderr)
        print('FAIL: feature_host.c did not build')
        return 1
    rc = subprocess.run([exe], env=env).returncode

    def read(*p):
        with open(os.path.join(ROOT, *p), encoding='utf-8') as f:
            return f.read().replace('\r\n', '\n')

    def ok(cond, what):
        print('%s %s' % ('ok  ' if cond else 'FAIL', what))
        return 0 if cond else 1

    # the entry keeps the place app code calls, and the baseline has it (the release step was run)
    fns = [ln.split()[1].partition('=')[0] for ln in read('src', 'module', 'modules.def').splitlines()
           if ln.startswith('fn ')]
    rc |= ok(len(fns) == 216 and fns[208] == 'SYS_Feature', 'modules.def: SYS_Feature keeps its place (entry 208)')
    base = [ln.split()[1] for ln in read('tools', 'api.baseline').splitlines() if ln.startswith('fn ')]
    rc |= ok(base == fns, 'api.baseline: the release with SYS_Feature is written (%d functions)' % len(fns))

    # an app can see the feature, and the table it reads cannot change silently
    ua = read('src', 'app', 'userapp.h')
    rc |= ok('#include "app/input.h"' in ua and '#include "app/serial.h"' in ua and '#include "module/feature.h"' in ua,
             'userapp.h: an app sees the feature, the input table and the serial session')
    rc |= ok('#include "app/appdata.h"' in ua, 'userapp.h: and the storage table (app/appdata.h)')
    rc |= ok('#include "app/light.h"' in ua, 'userapp.h: and the lights table (app/light.h)')
    rc |= ok('#include "app/zone.h"' in ua and '{ SYS_FEATURE_ZONE, &ZONE_FEATURE }' in read('src', 'module', 'feature.c'),
             'userapp.h and feature.c: an app sees the zone table')
    ih = read('src', 'app', 'input.h')
    rc |= ok('sizeof(InputEdge_t) == 8' in ih and 'sizeof(InputFeature_t) == 4 + 4 * INPUT_FEATURE_MEMBERS' in ih,
             'input.h: the table and an edge keep their size where an app reads them')
    rc |= ok('offsetof(InputFeature_t, release)' in read('web', 'examples/keys.c'),
             'keys.c: an app checks the size up to the members it uses, not the whole of its own header')
    rc |= ok('SYS_FEATURE_STORE' in read('web', 'examples/keys.c'),
             'keys.c: the example uses the storage feature too, and runs without it')

    # the example app is on the page, in its test, and compiles against the headers an app really gets
    rc |= ok("'hello', 'dice', 'watch', 'coin', 'ball', 'keys', 'serial'" in read('tests', 'userapp_host.mjs'),
             'tests/userapp_host.mjs: KEYS and SERIAL are built with the page\'s toolchain too')
    rc |= ok("keys: 'KEYS:" in read('web', 'make.js'), 'web/make.js: KEYS is one of the examples')
    r = subprocess.run(['gcc', '-fsyntax-only', '-std=c11', '-Wall', '-Wextra', '-Werror',
                        '-I', os.path.join(ROOT, 'src'),
                        os.path.join(ROOT, 'web', 'examples', 'keys.c')], env=env, capture_output=True, text=True)
    rc |= ok(r.returncode == 0, "web/examples/keys.c: the example compiles against an app's headers")
    if r.returncode != 0:
        print(r.stdout + r.stderr)

    if rc:
        print('FAIL')
    return 1 if rc else 0


if __name__ == '__main__':
    sys.exit(main())
