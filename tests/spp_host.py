#!/usr/bin/env python3
r"""Test the classic Bluetooth host side on the PC: src/bt/spp.c (L2CAP, SDP, RFCOMM; tests/spp_host.c) and src/bt/btc.c (the HCI
session and pairing, over spp.c; tests/btc_host.c). The phone and the controller are scripted in the tests, from the specifications.
Builds with a host gcc; with AddressSanitizer and UBSan too when this gcc has them (MSYS2 mingw has not; Linux and WSL have).

    python tests/spp_host.py
"""
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, 'src')
RUNS = [('spp', ['tests/spp_host.c', 'src/bt/spp.c']), ('btc', ['tests/btc_host.c', 'src/bt/btc.c', 'src/bt/spp.c'])]


def build_run(name, files, extra, tag):
    out = os.path.join(ROOT, 'build', 'host')
    os.makedirs(out, exist_ok=True)
    exe = os.path.join(out, f'{name}_host{tag}' + ('.exe' if os.name == 'nt' else ''))
    cmd = ['gcc', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-I', SRC, *extra,
           *[os.path.join(ROOT, f) for f in files], '-o', exe]
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode:
        return None, r.stderr
    r = subprocess.run([exe], capture_output=True, text=True)
    return r, ''


def main():
    bad = 0
    san = ['-fsanitize=address,undefined', '-fno-sanitize-recover=all']
    for name, files in RUNS:
        r, err = build_run(name, files, ['-DBTC_SSP=1', '-DBTC_JUSTWORKS=0'], '')
        if r is None:
            print(f'{name}: does not build\n{err}')
            bad += 1
            continue
        print(f'{name}: {r.stdout.strip().splitlines()[-1] if r.stdout.strip() else r.stderr.strip()}')
        bad += r.returncode != 0
        if r.returncode:
            print(r.stdout)
        r, err = build_run(name, files, san, '_san')
        if r is None:
            print(f'{name} with sanitizers: not available here')
        else:
            print(f'{name} with sanitizers: {(r.stdout.strip().splitlines() or [r.stderr.strip()[:300]])[-1]}')
            bad += r.returncode != 0
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
