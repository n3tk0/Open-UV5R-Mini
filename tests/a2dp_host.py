#!/usr/bin/env python3
"""Runs the AUDIO LINK app's a2dp.c and sbc.c on the PC against a pretend A2DP sink (tests/a2dp_host.c): L2CAP, AVDTP, the media
packets. Then decodes the SBC the sink collected with ffmpeg and looks for the two test tones.

    python tests/a2dp_host.py

Skips without an apps checkout (UV5R_APPS, or next to this repository), gcc or ffmpeg.
"""
import math, os, shutil, struct, subprocess, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def main():
    apps = os.environ.get('UV5R_APPS') or os.path.join(os.path.dirname(ROOT), 'UV-5R-Mini-Apps')
    d = os.path.join(apps, 'audiolink')
    if not os.path.exists(os.path.join(d, 'a2dp.c')) or not shutil.which('ffmpeg') or not shutil.which('gcc'):
        print('a2dp: skipped (no apps checkout, ffmpeg or gcc)')
        return 0
    out = os.path.join(ROOT, 'build', 'host')
    os.makedirs(out, exist_ok=True)
    exe = os.path.join(out, 'a2dp_host' + ('.exe' if os.name == 'nt' else ''))
    subprocess.run(['gcc', '-std=gnu11', '-O1', '-Wall', '-Wextra', '-Werror', '-I', d, '-I', os.path.join(ROOT, 'src', 'bt'), '-o', exe,
                    os.path.join(ROOT, 'tests', 'a2dp_host.c'), os.path.join(d, 'a2dp.c'), os.path.join(d, 'sbc.c'), '-lm'], check=True)
    sbc = os.path.join(out, 'a2dp_host.sbc')
    r = subprocess.run([exe, sbc], capture_output=True, text=True)
    print(r.stdout.strip())
    if r.returncode:
        print('FAIL the exchange with the pretend sink')
        return 1
    raw = os.path.join(out, 'a2dp_host.raw')
    subprocess.run(['ffmpeg', '-y', '-loglevel', 'error', '-f', 'sbc', '-i', sbc, '-f', 's16le', '-ar', '44100', '-ac', '1', raw], check=True)
    data = open(raw, 'rb').read()
    y = struct.unpack('<%dh' % (len(data) // 2), data)
    seg = y[20000:20000 + 4410]            # 0.1 s: a bin every 10 Hz

    def power(f):
        re = sum(v * math.cos(2 * math.pi * f * i / 44100) for i, v in enumerate(seg))
        im = sum(v * math.sin(2 * math.pi * f * i / 44100) for i, v in enumerate(seg))
        return (re * re + im * im) ** 0.5 / len(seg)
    p700, p2300, p1500 = power(700), power(2300), power(1500)
    ok = p700 > 2000 and p2300 > 1000 and p1500 < 300
    print(('ok   ' if ok else 'FAIL ') + 'decoded tones: 700 Hz %.0f, 2300 Hz %.0f, 1500 Hz (none) %.0f' % (p700, p2300, p1500))
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main())
