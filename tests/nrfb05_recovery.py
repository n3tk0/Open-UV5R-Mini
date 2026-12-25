#!/usr/bin/env python3
"""PC tests. Optionally supply stock V0.05 and a normal Open V0.05 .ufw, in that order."""
import binascii
import hashlib
import io
import struct
import sys
import unittest
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import uv5r_flasher as F  # noqa: E402

STOCK = ROOT / 'firmware/stock-nrfb-v0.05-hw1.7.ufw'
OPEN = ROOT / 'build/open-uv5r-mini-nrfb-v0.05.ufw'
HELLO = F.frame(F.CMD_BAUD)
LENGTH = F.frame(F.CMD_LENGTH, struct.pack('<I', 0x78000))


class Link:
    def __init__(self, packets):
        self.packets = iter(packets)
        self.sent = []

    def read(self, timeout):
        return next(self.packets)

    def set_baud(self, baud):
        if baud != 9600:
            raise AssertionError(baud)

    def write(self, data):
        self.sent.append(data)


class Protocol(unittest.TestCase):
    def session(self, link, resume=True):
        files = {'flash.bin': (0x200, 0x7b000, 0)}
        with patch.object(F, 'ufw_files', return_value=(None, files)), patch.object(F, 'REPLY_DELAY', 0), \
                patch.object(F, 'LOADER_BAUD', 19200):
            return F.flash_radio(link, bytes(0x7b200), lambda s: None, resume_only=resume)

    def test_no_loader_no_ping(self):
        link = Link([])
        with patch.object(F, 'T_LISTEN', 0):
            self.assertFalse(self.session(link)[0])
        self.assertEqual(link.sent, [])
        link = Link([F.frame(F.CMD_BAUD, b'bad')])
        self.assertFalse(self.session(link)[0])
        self.assertEqual(link.sent, [])

    def test_wrong_length_no_ack(self):
        link = Link([HELLO, F.frame(F.CMD_LENGTH, struct.pack('<I', 0x79000))])
        self.assertFalse(self.session(link)[0])
        self.assertEqual(link.sent, [F.frame(F.CMD_BAUD, struct.pack('<I', 9600))])

    def test_explicit_kind_required(self):
        for kind in ([], ['--radio', 'nrf'], ['--radio', 'nrfb']):
            args = ['flasher', '--cli', '--recover-nrfb05', '--firmware', 'open.ufw', *kind]
            with patch.object(sys, 'argv', args), patch.object(sys, 'stderr', io.StringIO()), \
                    self.assertRaises(SystemExit) as exc:
                F.main()
            self.assertEqual(exc.exception.code, 2)

    def test_recovery_failure(self):
        link = Link([HELLO, LENGTH, F.frame(F.CMD_RESULT, b'\x88')])
        ok, msg = self.session(link)
        self.assertFalse(ok)
        self.assertNotIn(F.RECOVER, msg)
        self.assertNotIn('retained resources', msg)

    def test_verification_result(self):
        reads = [F.frame(F.CMD_DATA, struct.pack('<II', i, 512)) for i in range(0x7b000, 0x31ff, -512)]
        for complete in (False, True):
            # A repeated first block cannot make up for the missing last one.
            blocks = reads if complete else reads[:-1] + reads[:1]
            result = F.frame(F.CMD_RESULT, b'\x88')
            link = Link([HELLO, LENGTH, *blocks, result])
            ok, msg = self.session(link, resume=False)
            self.assertFalse(ok)
            self.assertEqual(link.sent[-1], result)
            self.assertEqual('retained resources' in msg, complete)
            self.assertEqual(F.RECOVER in msg, not complete)

    def test_unknown_stock(self):
        with self.assertRaisesRegex(ValueError, 'stock'):
            F.nrfb05_recovery(b'', b'unknown')


class Images(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if len(sys.argv) == 1 and not (STOCK.is_file() and OPEN.is_file()):
            raise unittest.SkipTest('supply the stock V0.05 and Open .ufw paths to run image tests')
        cls.stock = STOCK.read_bytes()
        cls.source = OPEN.read_bytes()
        cls.built = F.nrfb05_recovery(cls.source, cls.stock)

    def test_image(self):
        checks = F.check_image(self.source, self.stock, 'nrfb05')
        self.assertTrue(all(ok for _, ok, _ in checks), checks)
        self.assertTrue(F.needs_rescue_warning(checks))
        # All CRCs and the loader still pass. The standard path must reject the new field.
        bad = [(c, d) for c, ok, d in F.check_image(self.built, self.stock, 'nrfb05') if not ok]
        self.assertEqual(bad, [('Stock bytes', 'differs at SoC 0x400E')])
        self.assertEqual(len(self.built), len(self.source))
        delta = {i for i, (a, b) in enumerate(zip(self.source, self.built)) if a != b}
        self.assertLessEqual(delta, {0, 1, 2, 3, 68, 69, 0x3200, 0x3201, 0x320e})
        if hashlib.sha256(self.source).hexdigest() == 'ff93b1f12b77315816cccf0cde02ab0e9a2e558bf42efbff78b49fcc0166554c':
            self.assertEqual(hashlib.sha256(self.built).hexdigest(),
                             '30b79a6b486926286d84c57a35f4ec9618dd40bbc1a78aeadf39b1c8af3abd13')

    def test_retained_tail(self):
        def area(img):
            return F.app_area_crypt(img[0x3200:0x7b200], 0)

        before, after = area(self.source), area(self.built)
        self.assertEqual(before[14:16], b'\0\0')
        self.assertEqual(after[14:16], b'\1\0')
        self.assertEqual(before[16:], after[16:])
        self.assertEqual(struct.unpack_from('<I', after, 8)[0], len(after) - 436)
        tone = after[-436:]
        self.assertEqual(struct.unpack_from('<H', tone, 2)[0], 0xed6b)
        prefix = binascii.crc_hqx(after[-404:], 0)
        self.assertEqual(prefix, 0x43f0)
        # Two measurements of the retained tail on the recovered unit gave E425.
        self.assertEqual(binascii.crc_hqx(bytes(96764), prefix) ^ 0xe425, 0x921c)

    def test_reject_other_inputs(self):
        for image in (self.stock, self.built, self.source[:-1], self.source + b'\0'):
            with self.assertRaises(ValueError):
                F.nrfb05_recovery(image, self.stock)


if __name__ == '__main__':
    if len(sys.argv) == 3:
        STOCK, OPEN = map(Path, sys.argv[1:])
    elif len(sys.argv) != 1:
        sys.exit('usage: python tests/nrfb05_recovery.py [stock-v0.05.ufw open-v0.05.ufw]')
    unittest.main(argv=sys.argv[:1], verbosity=2)
