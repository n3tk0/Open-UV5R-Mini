#!/usr/bin/env python3
"""Checks src/bt/ssp.c (secure simple pairing cryptography) on the PC against Python's hashlib, hmac and big integers.

    python tests/ssp_host.py
"""
import ctypes
import hashlib
import hmac
import os
import random
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
P = 2**192 - 2**64 - 1
A = P - 3
B = 0x64210519E59C80E70FA7E9AB72243049FEB8DEECC146B9B1
N = 0xFFFFFFFFFFFFFFFFFFFFFFFF99DEF836146BC9B1B4D22831
G = (0x188DA80EB03090F67CBF20EB43A18800F4FF0AFD82FF1012, 0x07192B95FFC8DA78631011ED6B24CDD573F977A11E794811)


def add(p, q):
    if p is None: return q
    if q is None: return p
    if p[0] == q[0] and (p[1] + q[1]) % P == 0: return None
    if p == q: l = (3 * p[0] * p[0] + A) * pow(2 * p[1], -1, P) % P
    else: l = (q[1] - p[1]) * pow(q[0] - p[0], -1, P) % P
    x = (l * l - p[0] - q[0]) % P
    return (x, (l * (p[0] - x) - p[1]) % P)


def mul(k, p):
    r = None
    while k:
        if k & 1: r = add(r, p)
        p = add(p, p)
        k >>= 1
    return r


def le(n, size): return n.to_bytes(size, 'little')
def be(b): return int.from_bytes(b, 'big')


def main():
    out = os.path.join(ROOT, 'build', 'host')
    os.makedirs(out, exist_ok=True)
    dll = os.path.join(out, 'ssp_host.dll' if os.name == 'nt' else 'ssp_host.so')
    subprocess.run(['gcc', '-std=gnu11', '-O1', '-Wall', '-Wextra', '-Werror', '-shared', '-fPIC', '-I', os.path.join(ROOT, 'src'),
                    '-o', dll, os.path.join(ROOT, 'src', 'bt', 'ssp.c')], check=True)
    if os.name == 'nt':
        import shutil
        os.add_dll_directory(os.path.dirname(shutil.which('gcc')))
    lib = ctypes.CDLL(os.path.abspath(dll))
    lib.SSP_G.restype = ctypes.c_uint32
    fails = 0

    def check(name, ok):
        nonlocal fails
        print(('ok   ' if ok else 'FAIL ') + name)
        fails += 0 if ok else 1

    rnd = random.Random(7)
    h = ctypes.create_string_buffer(32)
    good = True
    for n in (0, 1, 55, 56, 63, 64, 65, 200, 1000):
        m = bytes(rnd.randrange(256) for _ in range(n))
        lib.SSP_Sha256(m, n, h)
        good &= h.raw == hashlib.sha256(m).digest()
    check('SHA-256 for several lengths', good)
    good = True
    for kl in (16, 24, 70):
        k = bytes(rnd.randrange(256) for _ in range(kl))
        m = bytes(rnd.randrange(256) for _ in range(77))
        lib.SSP_Hmac(k, kl, m, len(m), h)
        good &= h.raw == hmac.new(k, m, hashlib.sha256).digest()
    check('HMAC-SHA-256', good)

    good = True
    for _ in range(6):
        d = rnd.randrange(1, N)
        pub = ctypes.create_string_buffer(48)
        good &= bool(lib.SSP_PublicKey(le(d, 24), pub))
        x, y = mul(d, G)
        good &= pub.raw == le(x, 24) + le(y, 24)
        good &= bool(lib.SSP_PublicKeyValid(pub.raw))
    check('public key = d * G (6 random keys)', good)
    bad = bytearray(le(G[0], 24) + le(G[1], 24)); bad[30] ^= 1
    check('a point off the curve is refused', not lib.SSP_PublicKeyValid(bytes(bad)))

    good = True
    for _ in range(4):
        da, db = rnd.randrange(1, N), rnd.randrange(1, N)
        pb = mul(db, G)
        out24 = ctypes.create_string_buffer(24)
        good &= bool(lib.SSP_DhKey(le(da, 24), le(pb[0], 24) + le(pb[1], 24), out24))
        good &= out24.raw == le(mul(da, pb)[0], 24)
    check('DH key (4 random pairs)', good)

    u, v = os.urandom(24), os.urandom(24)
    x, y, n1, n2 = os.urandom(16), os.urandom(16), os.urandom(16), os.urandom(16)
    a1, a2, w, io = os.urandom(6), os.urandom(6), os.urandom(24), os.urandom(3)
    rv = lambda b: b[::-1]
    f = ctypes.create_string_buffer(16)
    lib.SSP_F1(u, v, x, 7, f)
    check('f1', f.raw == rv(hmac.new(rv(x), rv(u) + rv(v) + bytes([7]), hashlib.sha256).digest()[:16]))
    lib.SSP_F2(w, n1, n2, a1, a2, f)
    check('f2', f.raw == rv(hmac.new(rv(w), rv(n1) + rv(n2) + b'btlk' + rv(a1) + rv(a2), hashlib.sha256).digest()[:16]))
    lib.SSP_F3(w, n1, n2, y, io, a1, a2, f)
    check('f3', f.raw == rv(hmac.new(rv(w), rv(n1) + rv(n2) + rv(y) + rv(io) + rv(a1) + rv(a2), hashlib.sha256).digest()[:16]))
    g = lib.SSP_G(u, v, x, y)
    check('g', g == int.from_bytes(hashlib.sha256(rv(u) + rv(v) + rv(x) + rv(y)).digest()[28:], 'big'))
    print('ALL OK' if not fails else 'FAILED: %d' % fails)
    return 1 if fails else 0


if __name__ == '__main__':
    sys.exit(main())
