#!/usr/bin/env python3
"""tools/jl_chain.py and the dump doctor on synthetic flash images (no stock file needed).

A made-up .ufw with the stock layout's shape (flash header, app_dir_head, app area, a tone area whose header is in
the last bytes the cable writes, two more areas after it) and a made-up "factory" dump. Checks:
  - the loader model passes a consistent flash and fails a changed byte with 0x88, a changed header with 0x85;
  - match_image picks 'none', 'own', 'reseal' and 'reseal-last' in the cases each one is for, and changes nothing
    outside the tone tail and the container CRCs;
  - the emulated radio started from the dump answers 0x88 to the ordinary image and 0x00 to the matched one.
"""
import hashlib
import os
import struct
import sys
import time
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, 'tools'))
import jl_chain as jc  # noqa: E402
import uv5r_flasher as uf  # noqa: E402
from jl_ufw_unpack import jl_crypt  # noqa: E402

TONE_AT = 0x7BE4C
TONE_LEN = 0x939FC - TONE_AT
CFG_LEN, EQ_LEN = 0x300, 0x120
FL_LEN = jc.AREA_END - jc.FLASH_SOC


def ent(name, off, length, attr=0x80, last=0, data_crc=0):
    h = bytearray(32)
    struct.pack_into('<HIII', h, 2, data_crc, off, length, attr)
    struct.pack_into('<H', h, 14, last)
    h[16:16 + len(name)] = name
    return jc.seal_header(h)


def build_mem(app, tone_data, cfg=b'C' * (CFG_LEN - 32), eq=b'E' * (EQ_LEN - 32), cfg_ok=True):
    """1 MiB flash: header, app area, tone, cfg_tool.bin, eq_cfg_hw.bin (last), all CRCs right."""
    mem = bytearray(b'\xFF' * jc.FLASH_SIZE)
    mem[jc.FLASH_SOC:jc.FLASH_SOC + 32] = jl_crypt(ent(b'flash_head', 0, FL_LEN, 0))
    mem[jc.FLASH_SOC + 32:jc.FLASH_SOC + 64] = jl_crypt(ent(b'app_dir_head', 0x3000, 0x40, 0))
    area_len = TONE_AT - jc.AREA_BASE
    area = bytearray(b'\0' * area_len)
    area[0x100:0x100 + len(app)] = app
    area[32:64] = ent(b'app.bin', 0x100, len(app), 0x80, 0, jc.crc16(app))
    area[0:32] = ent(b'app_area_head', 0, area_len, 0x80, 0, jc.crc16(area[32:]))
    jc.area_write(mem, jc.AREA_BASE, bytes(area))
    a = TONE_AT
    for name, data, last in ((b'tone', tone_data, 0), (b'cfg_tool.bin', cfg, 0), (b'eq_cfg_hw.bin', eq, 1)):
        jc.area_write(mem, a, ent(name, 0, 32 + len(data), 0x80, last, jc.crc16(data)))
        jc.area_write(mem, a + 32, data)
        a += 32 + len(data)
    if not cfg_ok:
        mem[TONE_AT + TONE_LEN + 40] ^= 0x55              # inside cfg_tool.bin's data
    return mem


def ufw_from(mem, loader=b'L' * 600):
    fl = bytes(mem[jc.FLASH_SOC:jc.AREA_END])
    ota = bytearray(0x20)
    struct.pack_into('<II', ota, 4, 0x20, len(loader))
    ota[16:29] = b'uart_user.bin'
    ota = bytes(ota) + loader
    f_off = 0x200
    o_off = f_off + len(fl)
    img = bytearray(o_off + len(ota))
    img[f_off:o_off] = fl
    img[o_off:] = ota
    for i, (name, off, data) in enumerate(((b'flash.bin', f_off, fl), (b'ota.bin', o_off, ota))):
        r = bytearray(0x50)
        struct.pack_into('<H', r, 4, jc.crc16(data))
        struct.pack_into('<II', r, 8, off, len(data))
        r[0x40:0x40 + len(name)] = name
        img[0x40 + 0x50 * i:0x90 + 0x50 * i] = jl_crypt(bytes(r))
    h = bytearray(0x40)
    struct.pack_into('<H', h, 8, 2)
    h[0x10:0x16] = b'AC695N'
    img[:0x40] = jl_crypt(bytes(h))
    jc.refresh_ufw_crcs(img)
    return bytes(img), hashlib.sha256(loader).hexdigest()


APP = b'OPENUV5R test app UPDATE\x00' + bytes(range(256)) * 8
FACTORY_TONE = bytes((i * 7 + 3) & 0xFF for i in range(TONE_LEN - 32))
# the file's tone header describes other resources than this radio's factory bytes after the first 404
FILE_TONE = b'F' * 404 + bytes(b ^ 0x5A for b in FACTORY_TONE[404:])


class Chain(unittest.TestCase):
    def test_consistent_and_broken(self):
        mem = build_mem(APP, FACTORY_TONE)
        r = jc.verify_chain(mem)
        self.assertTrue(r['ok'], r['why'])
        self.assertEqual([e['name'] for e in r['entries']], ['app_area_head', 'tone', 'cfg_tool.bin', 'eq_cfg_hw.bin'])
        self.assertEqual(r['entries'][1]['addr'], TONE_AT)
        bad = bytearray(mem)
        bad[0x80000] ^= 1                                # factory tone data
        self.assertEqual(jc.verify_chain(bad)['code'], 0x88)
        bad = bytearray(mem)
        bad[TONE_AT + 5] ^= 1                            # tone header
        self.assertEqual(jc.verify_chain(bad)['code'], 0x85)

    def test_unaligned_roundtrip(self):
        mem = bytearray(os.urandom(0x1000)) * 256
        before = bytes(mem)
        plain = jc.area_read(mem, TONE_AT, 50)
        jc.area_write(mem, TONE_AT, b'x' * 50)
        self.assertEqual(jc.area_read(mem, TONE_AT, 50), b'x' * 50)
        jc.area_write(mem, TONE_AT, plain)
        self.assertEqual(bytes(mem), before)


class Match(unittest.TestCase):
    def case(self, factory, file_mem):
        img, _ = ufw_from(file_mem)
        return img, jc.match_image(img, bytes(factory))

    def check_limits(self, img, m):
        self.assertTrue(jc.verify_matched(img, m['image'], m['tail_at']))
        self.assertEqual(m['tail_at'], TONE_AT)

    def test_none(self):
        f = build_mem(APP, FACTORY_TONE)
        _, m = self.case(f, f)
        self.assertEqual(m['strategy'], 'none')

    def test_own(self):
        factory = build_mem(APP, FACTORY_TONE)
        img, m = self.case(factory, build_mem(APP, FILE_TONE))
        self.assertFalse(m['ordinary']['ok'])
        self.assertEqual(m['ordinary']['code'], 0x88)
        self.assertEqual(m['strategy'], 'own', m['why'])
        self.check_limits(img, m)

    def test_reseal(self):
        factory = build_mem(APP, FACTORY_TONE)
        factory[0x85000] ^= 0xFF                         # the radio's own tone data doesn't match its header
        img, m = self.case(factory, build_mem(APP, FILE_TONE))
        self.assertEqual(m['strategy'], 'reseal', m['why'])
        self.check_limits(img, m)

    def test_reseal_last(self):
        factory = build_mem(APP, FACTORY_TONE, cfg_ok=False)
        img, m = self.case(factory, build_mem(APP, FILE_TONE))
        self.assertEqual(m['strategy'], 'reseal-last', m['why'])
        self.assertEqual(m['result']['entries'][-1]['name'], 'tone')
        self.check_limits(img, m)

    def test_other_app_same_fix(self):
        """An Open app instead of stock's: only the app area differs, the fix is the same."""
        factory = build_mem(APP, FACTORY_TONE)
        img, m = self.case(factory, build_mem(APP[::-1] + b'UPDATE\x00', FILE_TONE))
        self.assertEqual(m['strategy'], 'own')


class Emu(unittest.TestCase):
    def flash(self, dump, img, sha):
        radio = uf.EmuRadio(img, 'nrfb05', flash=dump, loader_check=True)
        radio.loaders = {sha: 'test'}
        radio.keys_update = True
        lines = []
        radio.log = lines.append
        ok, msg = uf.flash_radio(uf.EmuLink(radio), img, lambda s: None)
        time.sleep(0.1)
        return ok, msg, radio

    def test_ordinary_fails_matched_passes(self):
        factory = build_mem(APP, FACTORY_TONE)
        img, sha = ufw_from(build_mem(APP, FILE_TONE))
        ok, msg, _ = self.flash(bytes(factory), img, sha)
        self.assertFalse(ok)
        self.assertIn('0x88', msg)
        m = jc.match_image(img, bytes(factory))
        ok, msg, radio = self.flash(bytes(factory), m['image'], sha)
        self.assertTrue(ok, msg)
        self.assertTrue(jc.verify_chain(radio.flash)['ok'])
        self.assertEqual(bytes(radio.flash[TONE_AT:]), bytes(factory[TONE_AT:]))   # the radio's own, untouched


if __name__ == '__main__':
    unittest.main()
