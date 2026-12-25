#!/usr/bin/env python3
"""Builds the SBC encoder of the AUDIO LINK app (UV-5R-Mini-Apps/audiolink/sbc.c) for the PC and decodes its output with ffmpeg.

    python tests/sbc_host.py

Skips when there is no apps checkout (UV5R_APPS, or next to this repository) or no ffmpeg.
"""
import ctypes, math, os, shutil, subprocess, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def main():
    apps = os.environ.get('UV5R_APPS') or os.path.join(os.path.dirname(ROOT), 'UV-5R-Mini-Apps')
    d = os.path.join(apps, 'audiolink')
    if not os.path.exists(os.path.join(d, 'sbc.c')) or not shutil.which('ffmpeg') or not shutil.which('gcc'):
        print('sbc: skipped (no apps checkout, ffmpeg or gcc)')
        return 0
    out = os.path.join(ROOT, 'build', 'host')
    os.makedirs(out, exist_ok=True)
    dll = os.path.join(out, 'sbc_host.dll' if os.name == 'nt' else 'sbc_host.so')
    subprocess.run(['gcc', '-std=gnu11', '-O1', '-Wall', '-Wextra', '-Werror', '-shared', '-fPIC', '-I', d, '-o', dll, os.path.join(d, 'sbc.c')], check=True)
    if os.name == 'nt':
        os.add_dll_directory(os.path.dirname(shutil.which('gcc')))
    lib = ctypes.CDLL(os.path.abspath(dll))
    enc = ctypes.create_string_buffer(512)
    fails = 0
    for bitpool, need, stereo in ((100, 50.0, 0), (24, 12.0, 0), (100, 50.0, 1), (40, 12.0, 1), (100, 50.0, 2), (12, 12.0, 2)):
        e = ctypes.create_string_buffer(1200)
        lib.SBC_Init(e, 2, bitpool)
        if stereo:
            lib.SBC_SetStereo(e, 1)
        if stereo == 2:
            lib.SBC_SetJoint(e, 1)
        size = lib.SBC_FrameSize(e)
        n = 128 * 60
        pcm = [int(9000 * math.sin(2 * math.pi * 700 * i / 44100) + 5000 * math.sin(2 * math.pi * 2300 * i / 44100)) for i in range(n)]
        data = b''
        for f in range(n // 128):
            arr = (ctypes.c_int16 * 128)(*pcm[f * 128:(f + 1) * 128])
            got = lib.SBC_Encode(e, arr, enc)
            if got != size:
                print('FAIL frame size', got, size)
                fails += 1
            data += enc.raw[:got]
        sbc = os.path.join(out, 'sbc_host.sbc')
        raw = os.path.join(out, 'sbc_host.raw')
        chans = 2 if stereo else 1
        open(sbc, 'wb').write(data)
        subprocess.run(['ffmpeg', '-y', '-loglevel', 'error', '-f', 'sbc', '-i', sbc, '-f', 's16le', '-ar', '44100', '-ac', '1', raw], check=True)
        y = [int.from_bytes(raw_b, 'little', signed=True) for raw_b in (open(raw, 'rb').read()[i:i + 2] for i in range(0, len(open(raw, 'rb').read()) - 1, 2))]
        best = -99.0
        for delay in range(60, 90):
            a = pcm[2000:6000]
            b = y[2000 + delay:6000 + delay]
            if len(b) < len(a):
                continue
            num = sum(p * q for p, q in zip(a, b))
            den = sum(q * q for q in b) or 1
            g = num / den
            err = sum((p - g * q) ** 2 for p, q in zip(a, b)) / len(a)
            sig = sum(p * p for p in a) / len(a)
            best = max(best, 10 * math.log10(sig / max(err, 1e-9)))
        ok = best >= need
        print(('ok   ' if ok else 'FAIL ') + '%s bitpool %d: %d bytes a frame, %.1f dB against the input (need %.0f)' % (('mono', 'stereo', 'joint stereo')[stereo], bitpool, size, best, need))
        fails += 0 if ok else 1
    print('ALL OK' if not fails else 'FAILED: %d' % fails)
    return 1 if fails else 0


if __name__ == '__main__':
    sys.exit(main())
