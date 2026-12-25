#!/usr/bin/env python3
"""Open UV-5R Mini flasher: GUI (and CLI) for flashing a UV-5R Mini over the USB programming cable, for either kind
of radio (NRF, stock V0.27, and NRFB, stock V0.04 or V0.05). The kind follows your stock file (KINDS below), and a file of
one kind never passes the checks for the other. Built-in emulated radio to rehearse on first.

  python tools/uv5r_flasher.py                       # GUI
  python tools/uv5r_flasher.py --cli --stock firmware/stock-nrf-v0.27-hw1.7.ufw --firmware build/x.patch.json --port emu
  python tools/uv5r_flasher.py --cli --stock firmware/stock-nrfb-v0.04-hw1.7.ufw --firmware build/open-uv5r-mini-nrfb.ufw \\
      --loader-baud 19200 --port COM5                 # an NRFB radio in update mode (asks to confirm)
  python tools/uv5r_flasher.py --cli ... --port COM5  # a real radio in update mode (asks to confirm)
  See docs/NRFB05-RECOVERY.md for the experimental, resume-only NRFB V0.05 option.

Firmware may be a patch (.json, applied to the stock file) or a flashable .ufw. Before anything is sent, the image
must pass the same checks as tools/flashcheck.py (container, CRCs, pinned loader, area, stock bytes, kind) and its app
must contain an update mode, so the radio can always be flashed again.

The update protocol is the stock one, as documented by Codeplug Studio
(pskillen/codeplug-studio docs/reference/radios/baofeng/uv-5r-mini/firmware.md). This is an independent
implementation: frames `AA 55 | len u16 | cmd u8 | data | crc16-xmodem u16`, len = 1 + data length; commands
1 rate/hello, 2 read {off u32, len u32} -> {off, len, bytes}, 3 result {code}, 4 length {u32}, 6 ping.
The radio drives the session; the host only answers reads from the image and echoes the radio's own frames.

The emulated radio ("emu" port) models that session end to end, with a 1 MiB emulated flash that starts as stock,
an erase of 0x4000..0x7C000, a loader record that survives a power cut (so a cut update resumes), and a boot check
that decrypts the installed app and verifies every CRC the way the bootloader would. It emulates the update
protocol and the flash, not the CPU: it does not run the firmware.
"""
import argparse
import hashlib
import json
import os
import queue
import struct
import sys
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from jl_ufw_unpack import jl_crypt  # noqa: E402
from mkufw import APP_AREA, APP_BIN_OFFSET, app_area_crypt, crc16  # noqa: E402
from ufwpatch import apply_patch  # noqa: E402

APP_LEN_V026 = 0x77A48          # stock V0.26's app slot, 0x80 shorter than V0.27's
V026_APP_SHA = '9b463bf86b2c27c59f362920e7c453c22960c9be911aa3b9aa96020400ba01bf'

FLASH_SOC = 0x1000
AREA_START, AREA_END = 0x4000, 0x7C000
# The two kinds of radio, the same numbers as web/lib/ufw.js (tests/flasher_guard.py checks that the two agree).
# The kind follows your stock file: its SHA-256 names it, so a file of one kind can never pass the checks for the
# other (AGENTS.md rule 4).
#   windows  what may differ from the stock file inside flash.bin: the app slot (stock's app.bin length, so NRFB's
#            is 596 bytes longer) and the two length fields of the app area's directory
#   loaders  SHA-256 of the packed uart_user.bin in ota.bin, from Codeplug Studio's pins
#   writes   the windows the image's own update mode may name (its marker, src/variant/*.c; the same as
#            src/driver/flash.c's WRITABLE for that kind)
#   patchResult  SHA-256 of the .ufw MM9PDY's to-stock patch makes for the kind: the only .json image that
#            may stand in for an update mode (tools/ufwpatch.py checks the patch's own hashes, this the
#            result)
KINDS = {
    'nrf': {
        'label': 'NRF', 'stockName': 'V0.27', 'stockFile': 'stock-nrf-v0.27-hw1.7.ufw', 'base': 'nrf-v0.27',
        'vm': 0x94000, 'stockSha': '811b4b37253e0685c7efbd3ff0a24aac2bcad223e5453d95b5bfc3f42c089128',
        'windows': [(0x4100, 0x7BBC8), (0x4000, 0x4004), (0x4020, 0x4024)],
        'loaders': {'957bb486bb1d8cb5c971e366cd5c45a6da3c64fe611203096b56bb799ab02372': 'L2 (1.1.0)',
                    '1e6c3e0d563a50f38caa2972c773ccdff99aa875c1e9098cc923be1cb5b6193e': 'L2-v2'},
        'writes': [(0x1000, 0x7C000), (0xFA000, 0xFE000)],
        'patchResult': 'adaef30b2dc7d9e1126b25e50ae0123ee5323b21bd46dd7cdf07d9e707415670',
    },
    'nrfb': {
        'label': 'NRFB', 'stockName': 'V0.04', 'stockFile': 'stock-nrfb-v0.04-hw1.7.ufw', 'base': 'nrfb-v0.04',
        'vm': 0x95000, 'stockSha': '02419efb44081227faeccf1525bca0e6b0340c9d988ab80b2141c2ee48a7f74e',
        'windows': [(0x4100, 0x7BE1C), (0x4000, 0x4004), (0x4020, 0x4024)],
        'loaders': {'b314ace5106ed3b5ec67846b38d7bf8e65415824343b24650622efb8bdc604dd': 'L1-v2 (1.0.0)'},
        'writes': [(0x1000, 0x7C000), (0xF9000, 0xFD000)],
        'patchResult': '9b6aa8a777c0c64540592db3b059ab67befbe73182b4277a5c173487dcb4c890',
    },
    # NRFB radios shipped with V0.05 ("Mini 5"): the same layout and the same firmware as V0.04, but another loader.
    # Per MM9PDY's notes such a radio takes the V0.04 file, erases its firmware and then does not start. The radio
    # can't be told apart over the cable, so the stock file the user gives is what decides.
    'nrfb05': {
        'label': 'NRFB', 'stockName': 'V0.05', 'stockFile': 'stock-nrfb-v0.05-hw1.7.ufw', 'base': 'nrfb-v0.05',
        'vm': 0x95000, 'stockSha': '054bddccd181b615b6f367179fada95f67b4f1b8611153e4f3d2836b86222772',
        'windows': [(0x4100, 0x7BE4C), (0x4000, 0x4004), (0x4020, 0x4024)],
        'loaders': {'bb3e038cde0412127992206cb1461b6ce7bc5e21273c1f2b0d2a09a46ca649da': 'NRFB V0.05 (1.1.2)'},
        'writes': [(0x1000, 0x7C000), (0xF9000, 0xFD000)],
        'patchResult': '6d5e478d4aa6ff80324d766289d5f9ba4e1377404cfc8665abf13d5f1fad0322',
    },
}
# NRF radios of hardware V1.0: their own V0.26 file, with the loader of the V0.27 patch (tools/ufwpatch.py).
KINDS['nrfhw10'] = dict(KINDS['nrf'], stockName='V0.26', stockFile='stock-nrf-v0.26-hw1.0.ufw',
                        stockSha='6374eecbdbff950f874c80b828f5b4e5c79ca17e35b18ed97647ee39536198f1',
                        patchResult='4fcabc1cad0b3f07d0d955ca53771adf0b25f077f19be807ad38a6f26ac8ef05', v026=True)
# the stock file with the loader added, per kind (make ufw / ufw-nrfb / ufw-nrfb05 / ufw-nrfhw10), in build/
REFERENCE = {'nrf': 'stock-flashable-reference.ufw', 'nrfb': 'stock-nrfb-flashable-reference.ufw',
             'nrfb05': 'stock-nrfb05-flashable-reference.ufw', 'nrfhw10': 'stock-nrfhw10-flashable-reference.ufw'}

# Roadmap 1.9: the cable update mode the image's app must keep, or the radio can only be recovered with the case open.
# Stock v0.27 app code that the update mode runs (entry, screen, UART, parser, record, reset, loader store, and the
# RAM code with the flash driver and hand-over), as app addresses. All of it byte for byte = the stock update mode.
APP_BASE = 0x01E00100
STOCK_UPDATE_CODE = [
    (0x01E492C0, 0x01E4948C),   # entry check and setup (PTT-A + =)
    (0x01E4917A, 0x01E491C2),   # UPDATE... screen
    (0x01E42AF2, 0x01E42D30),   # loader-slot allocator
    (0x01E42EE4, 0x01E42F6C),   # hand-over record
    (0x01E43206, 0x01E432E6),   # frame parser
    (0x01E431A2, 0x01E431EE),   # baud
    (0x01E433C8, 0x01E43426),   # send
    (0x01E43590, 0x01E43676),   # record filler, reset, uart_update task
    (0x01E59374, 0x01E59546),   # UART ISR
    (0x01E68F1A, 0x01E693FC),   # loader download and store
    (0x01E6AAAC, 0x01E6AAAC + 53492),  # RAM code: flash driver, hand-over
]
# Our own C update mode declares itself with this marker and the flash windows its code may write (src/variant/*.c):
# the app area and the update loader's slot of its kind, never the rest of PRCT or VM (KINDS[*]['writes']).
OUR_MARKER = b'OPENUV5R-UPDATE-MODE/1 writes='
RESCUE_WARNING = (
    "WARNING: this image's cable update mode has not been proven on a radio. If it does not work, this radio can NOT "
    "be flashed again over the cable. The only way back is to open the case and use the ROM USB rescue mode: wires "
    "soldered to the G, M and P pads, a USB key sender (an ESP32 with tools/jl_usbkey) and a full backup of this "
    "radio's flash made beforehand (docs/TESTING.md, roadmap 1.8). Without all of that, do not continue.")
CONFIRM_PHRASE = 'I CAN OPEN THE CASE'


def update_mode_status(app, stock_app, allowed=None, kind='nrf'):
    """('stock' | 'ours' | 'none', detail). 'ours' still needs the rescue warning: not proven on a radio.
    allowed: the windows our marker may name (default KINDS[kind]['writes']; tools/mkufw.py passes its kind's).
    kind: which radio's marker windows and stock app the app is read against (web/lib/ufw.js updateModeStatus)."""
    if not app:
        return 'none', 'no app'
    if stock_app and app == stock_app:
        return 'stock', 'the stock app, unchanged'
    # The stock update mode's code byte for byte: NRF only, because those are V0.27 addresses (V0.04's app has other
    # ones; its stock app is caught by the equality above and MM9PDY's patched ones by our marker's absence)
    if kind == 'nrf' and stock_app and all(hi - APP_BASE <= len(app)
                                           and app[lo - APP_BASE:hi - APP_BASE] == stock_app[lo - APP_BASE:hi - APP_BASE]
                                           for lo, hi in STOCK_UPDATE_CODE):
        return 'stock', 'the stock update mode, unchanged'
    i = app.find(OUR_MARKER)
    if i >= 0:
        end = app.find(b';', i)
        spec = app[i + len(OUR_MARKER):end if end > i else i + 80].decode('latin1')
        try:
            wins = [tuple(int(x, 16) for x in w.split('-')) for w in spec.split(',') if w]
        except ValueError:
            return 'none', 'our marker is unreadable'
        lim = KINDS[kind]['writes'] if allowed is None else allowed
        bad = [w for w in wins if len(w) != 2 or not any(lo <= w[0] < w[1] <= hi for lo, hi in lim)]
        if not wins or bad:
            return 'none', 'its update mode may write outside the app and loader slot: %s' % spec
        return 'ours', 'Open-UV5R update mode (writes %s); not proven on a radio' % spec
    return 'none', 'MISSING: a radio running this could not be flashed again over the cable'


def needs_rescue_warning(checks):
    return any(c == 'Update mode' and ok and d.startswith('Open-UV5R') for c, ok, d in checks)


CMD_BAUD, CMD_DATA, CMD_RESULT, CMD_LENGTH, CMD_PING = 1, 2, 3, 4, 6
APP_BAUD, LOADER_BAUD = 9600, 19200
# The rate for the radio's own app stage (it reads the image there; --app-baud). 9600 is what it starts on, and 19200
# halves the time it spends fetching (about 24 s -> 12 s). It takes two frames: a different rate is only set and echoed,
# the current one starts the read (update.h).
APP_RATE = APP_BAUD
# The loader's rate: 19200 worked on a radio every time (2026-11-22 and later); at 38400 the loader asked for the
# first 512-byte block four times and gave up (Prolific K1 cable), and 115200 once reached 99 %. This tool and
# --loader-baud start at 19200; the page's flasher (web/lib/flasher.js) still starts at 38400. 9600 is the safest
# (the app stage's own rate).
# A resumed update goes on at 9600 by itself: a resumed loader would not switch (radio, 2026-11-22).
# Pause before answering a loader read: an answer that comes back within a millisecond or two may start before the
# loader listens again (the 38400 failure above). --reply-delay changes it.
REPLY_DELAY = 0.01
# Above 9600, send in CHUNK-byte pieces with a CHUNK_GAP pause after each (--chunk-gap, ms; 0 = one burst). The
# loader at 38400 took our short frames but never a 527-byte answer sent as one unbroken burst (Prolific cable).
CHUNK, CHUNK_GAP = 32, 0.0
MAX_READ = 0x1000
# A read request the same as the one before, arriving within this many seconds of it, is the loader's duplicate copy
# and is not answered again. Its copies come within a millisecond; its own re-ask after a lost answer, ~0.3 s later.
DUP_WINDOW = 0.1
T_LISTEN, T_PING, T_PING_TOTAL, T_SETTLE, T_IDLE = 2.0, 1.0, 30.0, 0.3, 60.0


# ----------------------------------------------------------------------------------------------------------- frames
def frame(cmd, data=b''):
    body = b'\xAA\x55' + struct.pack('<HB', 1 + len(data), cmd) + bytes(data)
    return body + struct.pack('<H', crc16(body))


class FrameParser:
    """Bytes in, (cmd, data) out. Junk before AA 55 is dropped; a frame with a bad CRC is returned as cmd None."""

    def __init__(self, max_length=0xffff):
        self.buf = bytearray()
        self.max_length = max_length

    def feed(self, b):
        self.buf += b
        out = []
        while True:
            i = self.buf.find(b'\xAA\x55')
            if i < 0:
                self.buf = self.buf[-1:] if self.buf[-1:] == b'\xAA' else bytearray()
                return out
            del self.buf[:i]
            if len(self.buf) < 4:
                return out
            ln = struct.unpack_from('<H', self.buf, 2)[0]
            if ln == 0 or ln > self.max_length:
                del self.buf[:2]
                out.append((None, b''))
                continue
            total = ln + 6
            if len(self.buf) < total:
                return out
            f = bytes(self.buf[:total])
            del self.buf[:total]
            if struct.unpack_from('<H', f, total - 2)[0] != crc16(f[:total - 2]):
                out.append((None, f))
            else:
                out.append((f[4], f[5:total - 2]))


# ------------------------------------------------------------------------------------------------------ image checks
def ufw_files(u):
    hdr = jl_crypt(u[:0x40])
    out = {}
    for i in range(struct.unpack_from('<H', hdr, 8)[0]):
        r = jl_crypt(u[0x40 + 0x50 * i:0x90 + 0x50 * i])
        name = r[0x40:].split(b'\0')[0].decode('latin1')
        off, ln = struct.unpack_from('<II', r, 8)
        out[name] = (off, ln, struct.unpack_from('<H', r, 4)[0])
    return hdr, out


def area_report(flash):
    """Decrypt the app area of flash.bin bytes (flash[0] = SoC 0x1000) and check its CRCs, as the bootloader does.
    Returns (ok, app bytes or None, list of problems)."""
    bad = []
    try:
        area_head = app_area_crypt(bytes(flash[APP_AREA:APP_AREA + 64]), 0)
        head, ent = area_head[:32], area_head[32:64]
        if head[16:29] != b'app_area_head' or ent[16:23] != b'app.bin':
            return False, None, ['no app area directory (erased or damaged)']
        area_len = struct.unpack_from('<I', head, 8)[0]
        app_len = struct.unpack_from('<I', ent, 8)[0]
        if not (APP_BIN_OFFSET <= area_len <= len(flash) - APP_AREA and APP_BIN_OFFSET + app_len <= area_len):
            return False, None, ['app area lengths out of range']
        n = (area_len + 31) // 32 * 32
        area = app_area_crypt(bytes(flash[APP_AREA:APP_AREA + n]), 0)
        app = area[APP_BIN_OFFSET:APP_BIN_OFFSET + app_len]
        if crc16(head[2:32]) != struct.unpack_from('<H', head, 0)[0]:
            bad.append('app_area_head entry CRC')
        if crc16(area[0x20:area_len]) != struct.unpack_from('<H', head, 2)[0]:
            bad.append('app area data CRC')
        if crc16(ent[2:32]) != struct.unpack_from('<H', ent, 0)[0]:
            bad.append('app.bin entry CRC')
        if crc16(app) != struct.unpack_from('<H', ent, 2)[0]:
            bad.append('app.bin data CRC')
        return not bad, app, bad
    except (struct.error, IndexError) as e:
        return False, None, ['unreadable app area: %s' % e]


def kind_of_stock(stock):
    """'nrf' | 'nrfb' | None for a stock .ufw, by its SHA-256 (both files are pinned; tools/setup.py)."""
    s = hashlib.sha256(stock).hexdigest()
    return next((k for k, v in KINDS.items() if v['stockSha'] == s), None)


def kind_of_flash(flash):
    """'nrf' | 'nrfb' | None from a flash.bin's app-area directory: the address of its VM entry (tools/mkufw.py
    base_vm, web/lib/ufw.js baseKind). 0x94000 on NRF (stock V0.27), 0x95000 on NRFB (stock V0.04)."""
    try:
        d = app_area_crypt(bytes(flash[APP_AREA:APP_AREA + 0x400]), 0)
    except (struct.error, IndexError, AssertionError):
        return None
    for e in range(32, 0x400, 32):
        if d[e + 16:e + 19] == b'VM\0':
            vm = struct.unpack_from('<I', d, e + 4)[0]
            return next((k for k, v in KINDS.items() if v['vm'] == vm), None)
    return None


def is_to_stock_image(img, kind='nrf'):
    """True when img is exactly the .ufw MM9PDY's to-stock patch makes for the kind. That image carries
    Baofeng's own update mode, which no marker and no V0.27 code range can show on NRFB."""
    return hashlib.sha256(img).hexdigest() == KINDS[kind]['patchResult']


def check_image(img, stock, kind=None, pinned_patch=False):
    """[(check, ok, detail)] for a flashable image against the stock .ufw. Same rules as tools/flashcheck.py.
    kind: the radio the image is for (default: what the stock file is, KINDS).
    pinned_patch: the image came from a .json patch, so an app with neither a marker nor the stock update code is
    accepted only when the image is the one MM9PDY's to-stock patch makes for the kind (is_to_stock_image): that
    image carries Baofeng's update mode. The patch file's own hashes prove nothing about what was handed in."""
    k = kind or kind_of_stock(stock) or 'nrf'
    K = KINDS[k]
    res = []
    try:
        hdr, f = ufw_files(img)
        _, fs = ufw_files(stock)
    except Exception as e:  # noqa: BLE001
        return [('Container', False, 'not a .ufw: %s' % e)]
    res.append(('Container', set(f) == {'flash.bin', 'ota.bin'} and all(o + n <= len(img) for o, n, _ in f.values()),
                ', '.join(sorted(f))))
    if not res[-1][1]:
        return res
    crc_ok = (crc16(hdr[2:0x40]) == struct.unpack_from('<H', hdr, 0)[0]
              and crc16(img[0x40:0x40 + 0x50 * len(f)]) == struct.unpack_from('<H', hdr, 2)[0]
              and all(crc16(img[o:o + n]) == c for o, n, c in f.values()))
    fo, fl_n, _ = f['flash.bin']
    fl = img[fo:fo + fl_n]
    fh = jl_crypt(fl[:32])
    crc_ok &= crc16(fh[2:32]) == struct.unpack_from('<H', fh, 0)[0]
    a_ok, app, a_bad = area_report(fl)
    res.append(('CRCs', crc_ok and a_ok, 'all good' if crc_ok and a_ok else ', '.join(a_bad) or 'container CRC'))
    oo, on, _ = f['ota.bin']
    ota = img[oo:oo + on]
    ent = ota[:0x20]
    lo, ll = struct.unpack_from('<II', ent, 4)
    lsha = hashlib.sha256(ota[lo:lo + ll]).hexdigest()
    res.append(('Loader', ent[16:29] == b'uart_user.bin' and lsha in K['loaders'],
                K['loaders'].get(lsha, 'not a pinned %s (%s) loader: %s' % (K['base'], K['stockName'], lsha[:16]))))
    res.append(('Area', FLASH_SOC + len(fl) <= AREA_END, 'flash.bin SoC 0x%X..0x%X' % (FLASH_SOC, FLASH_SOC + len(fl))))
    so, sn, _ = fs['flash.bin']
    sfl = stock[so:so + sn]
    v026 = k in ('nrf', 'nrfhw10') and app is not None and len(app) == APP_LEN_V026
    out = [i for i in range(min(len(fl), len(sfl))) if fl[i] != sfl[i]
           and not any(lo_ <= FLASH_SOC + i < hi for lo_, hi in K['windows'])]
    res.append(('Stock bytes', len(fl) == len(sfl) and not out,
                'only the app window differs' if not out else 'differs at SoC 0x%X' % (FLASH_SOC + out[0])))
    ik = kind_of_flash(fl)
    same = ik is not None and KINDS[ik]['vm'] == K['vm']      # V0.04 and V0.05 share a layout: the loader tells
    res.append(('Kind', same, K['label'] if same else
                'not an %s image%s' % (K['label'], '' if ik is None else ' (that is ' + KINDS[ik]['label'] + ')')))
    _, sapp, _ = area_report(sfl)
    mode, detail = update_mode_status(app, sapp, kind=k)
    if v026 and hashlib.sha256(app).hexdigest() == V026_APP_SHA:
        mode, detail = 'stock', "stock V0.26's own app, with its update mode"
    if mode == 'none' and pinned_patch:
        # NRFB's stock app has none of the V0.27 code ranges above, and MM9PDY's to-stock file may differ from stock
        # in more than ota.bin, so the app alone does not say what its update mode is. The image's SHA-256 does: only
        # the one his patch makes carries Baofeng's update mode, and a patch file's own hashes prove nothing.
        got = hashlib.sha256(img).hexdigest()
        if got == K['patchResult']:
            mode, detail = 'stock', "Baofeng's update mode in MM9PDY's to-stock image (sha256 %s)" % got[:16]
        else:
            mode, detail = 'none', 'not MM9PDY\'s to-stock image for %s (sha256 %s)' % (K['label'], got[:16])
    res.append(('Update mode', mode != 'none', detail))
    if K.get('v026'):
        res.append(('Layout', v026, 'for a radio that came with V0.26' if v026 else
                    'made for V0.27\'s app slot, not V0.26\'s'))
    return res


def load_firmware(stock_path, fw_path, kind=None):
    """(image bytes, name, checks). Raises ValueError with a readable reason.
    kind: 'nrf' or 'nrfb' when the user said so (--radio); it must be what the stock file is."""
    stock = open(stock_path, 'rb').read()
    k = kind_of_stock(stock)
    if k is None:
        raise ValueError('%s is not a stock UV-5R Mini .ufw (neither %s); see the README, "Which radio"'
                         % (os.path.basename(stock_path), ' nor '.join(v['stockFile'] for v in KINDS.values())))
    if kind and kind not in KINDS:
        raise ValueError('kind %r: expected nrf, nrfhw10, nrfb or nrfb05' % (kind,))
    if kind and kind != k:
        raise ValueError('%s is the stock file of %s radios (stock %s), not %s'
                         % (os.path.basename(stock_path), KINDS[k]['label'], KINDS[k]['stockName'],
                            KINDS[kind]['label'] + ' ' + KINDS[kind]['stockName']))
    if fw_path.lower().endswith('.json'):
        p = json.load(open(fw_path, encoding='utf-8'))
        if p.get('base') != KINDS[k]['base']:
            raise ValueError('patch is for base %r, not %r (%s radios)'
                             % (p.get('base'), KINDS[k]['base'], KINDS[k]['label']))
        try:
            img = apply_patch(p, stock)
        except SystemExit as e:
            raise ValueError(str(e))
        name = p.get('build', {}).get('name') or os.path.basename(fw_path)
        return img, name, check_image(img, stock, k, pinned_patch=True)
    img = open(fw_path, 'rb').read()
    return img, os.path.basename(fw_path), check_image(img, stock, k)


def nrfb05_recovery(img, stock):
    """Rebuild a checked Open image in memory for an already waiting V0.05 loader.

    Start from the pinned reference and require a byte-identical normal build first.
    Never accept a supplied terminal image or widen the normal stock-byte windows.
    """
    from mkufw import build

    if kind_of_stock(stock) != 'nrfb05':
        raise ValueError('recovery requires the original NRFB V0.05 stock file')
    patch = 'uv5rmini-fw-to-stock-nrfb-v0.05-hw1.7-1.1.2.patch.json'
    with open(os.path.join(HERE, '..', 'web', 'vendor', 'mm9pdy', patch), encoding='utf-8') as stream:
        ref = apply_patch(json.load(stream), stock)
    if not is_to_stock_image(ref, 'nrfb05'):
        raise ValueError('unexpected NRFB V0.05 reference image')
    off, size, _ = ufw_files(ref)[1]['flash.bin']
    ok, app, _ = area_report(img[off:off + size])
    marker = OUR_MARKER + b'A000-7B000,F9000-FD000;'
    if not ok or not app or app.count(OUR_MARKER) != 1 or marker not in app:
        raise ValueError('recovery requires the Open NRFB cable update mode')
    if build(ref, app) != img:
        raise ValueError('expected an unmodified Open image built on the NRFB V0.05 reference')

    # The loader walks on to partially retained resources when this field is zero.
    # Keep the application, the resource fragment and the loader byte for byte.
    pos = off + APP_AREA
    head = bytearray(app_area_crypt(ref[pos:pos + 32], 0))
    if head[14:16] != b'\0\0' or head[16:30] != b'app_area_head\0':
        raise ValueError('unexpected NRFB V0.05 directory')
    struct.pack_into('<H', head, 14, 1)
    base = ref[:pos] + app_area_crypt(head, 0) + ref[pos + 32:]
    recovery = build(base, app)  # includes the usual update-mode check and recalculates all CRCs
    # UFW and table CRCs, flash.bin CRC, directory CRC and the terminal field.
    allowed = {0, 1, 2, 3, 0x44, 0x45, pos, pos + 1, pos + 14}
    if (len(recovery) != len(img) or recovery[pos + 14] == img[pos + 14]
            or any(a != b and i not in allowed for i, (a, b) in enumerate(zip(img, recovery)))):
        raise ValueError('unexpected change outside the recovery header and CRCs')
    return recovery


def boot_info(app):
    """What the radio would show: the hold-8 start-up string and the version, read from the app's strings."""
    info = {}
    for s in (b'5RMINI', b'OPENUV'):
        i = app.find(s)
        if i >= 0:
            info['start-up'] = app[i:i + 16].split(b'\0')[0].decode('latin1')
            break
    i = app.find(b'V0.')
    if i >= 0:
        info['version'] = app[i:i + 8].split(b'\0')[0].decode('latin1')
    return info


# -------------------------------------------------------------------------------------------------------------- links
class SerialLink:
    """A real serial port (or a pyserial URL such as socket://127.0.0.1:PORT for a TCP serial bridge)."""

    def __init__(self, port):
        import serial
        self.s = serial.serial_for_url(port, baudrate=APP_BAUD, timeout=0)
        for attr in ('dtr', 'rts'):
            try:
                setattr(self.s, attr, False)
            except Exception:  # noqa: BLE001
                pass

    def read(self, timeout):
        # On Windows changing pySerial's timeout reconfigures the port during a
        # transfer (PL2303 report in #85). Keep it nonblocking, even for polls.
        deadline = time.monotonic() + timeout
        while True:
            data = self.s.read(4096)
            remaining = deadline - time.monotonic()
            if data or remaining <= 0:
                return data
            time.sleep(min(remaining, 0.001))

    def write(self, b):
        if CHUNK_GAP and self.s.baudrate > APP_BAUD:
            # In pieces with a gap, as USB adapters like the CH340 send (see CHUNK_GAP).
            for i in range(0, len(b), CHUNK):
                self.s.write(b[i:i + CHUNK])
                self.s.flush()
                time.sleep(CHUNK * 10.0 / self.s.baudrate + CHUNK_GAP)
        else:
            self.s.write(b)
            self.s.flush()
        # flush() returns once the driver has the bytes; a USB adapter still sends them after that. 10 bits a byte,
        # plus a margin for the adapter's own buffer.
        self.idle_at = time.monotonic() + len(b) * 10.0 / self.s.baudrate + 0.04

    def set_baud(self, baud):
        # Changing the rate while the last frame is still going out garbles its tail: the loader then never gets
        # the rate frame (both stock and our firmware failed at the 38400 switch, 2026-11-22).
        time.sleep(max(0.0, getattr(self, 'idle_at', 0) - time.monotonic()))
        self.s.reset_input_buffer()             # bytes half-heard at the old rate are noise at the new one
        self.s.baudrate = baud
        for attr in ('dtr', 'rts'):
            try:
                setattr(self.s, attr, False)
            except Exception:  # noqa: BLE001
                pass

    def close(self):
        self.s.close()


class _Wire:
    """One direction of the emulated cable. Bytes sent at a rate the receiver isn't set to are lost, as on a UART."""

    def __init__(self):
        self.q = queue.Queue()

    def send(self, b, baud):
        self.q.put((bytes(b), baud))

    def recv(self, baud, timeout):
        out = bytearray()
        end = time.monotonic() + timeout
        while True:
            try:
                b, at = self.q.get(timeout=max(0.0, end - time.monotonic()) if not out else 0)
            except queue.Empty:
                return bytes(out)
            if at == baud:
                out += b


class EmuLink:
    """Host end of the cable to an emulated radio."""

    def __init__(self, radio):
        self.radio = radio
        self.baud = APP_BAUD
        self.to_radio, self.to_host = _Wire(), _Wire()
        radio.plug(self)

    def read(self, timeout):
        return self.to_host.recv(self.baud, timeout)

    def write(self, b):
        self.to_radio.send(b, self.baud)

    def set_baud(self, baud):
        self.baud = baud

    def radio_off(self):
        """True once the emulated radio has stopped (power cut, refusal, or finished): no need to wait 60 s."""
        return not self.radio.thread.is_alive() and self.to_host.q.empty()

    def close(self):
        self.radio.unplug()


# ----------------------------------------------------------------------------------------------------- emulated radio
class EmuRadio:
    """An nrf-v0.27 or nrfb-v0.04 radio as the update protocol sees it: stock app update stage, then the loader.

    flash: 1 MiB, SoC addresses. record: the loader's progress record (survives a power cut, like the real one).
    kind: 'nrf' or 'nrfb' (default: what the stock file is); the loaders it accepts are that kind's.
    """

    def __init__(self, stock_ufw, kind=None, flash=None, loader_check=False):
        """flash: a 1 MiB dump to start from instead of the stock file (tools/uv5r_dump_doctor.py).
        loader_check: after the write, walk the areas as the loader does (tools/jl_chain.py) and answer 0x85/0x88
        when they fail, staying in the loader as a radio does."""
        self.kind = kind or kind_of_stock(stock_ufw) or 'nrf'
        self.loaders = KINDS[self.kind]['loaders']
        self.flash = bytearray(b'\xFF' * 0x100000)
        if flash is not None:
            if len(flash) != 0x100000:
                raise ValueError('a flash dump is 1 MiB')
            self.flash[:] = flash
        else:
            _, f = ufw_files(stock_ufw)
            o, n, _ = f['flash.bin']
            self.flash[FLASH_SOC:FLASH_SOC + n] = stock_ufw[o:o + n]
        self.loader_check = loader_check
        self.record = None          # {'area': n, 'done': bytes written} while an update is unfinished
        self.cut_at = None          # fraction of the loader write after which the power is cut (test)
        self.log = lambda s: None
        self.link = None
        self.thread = None
        self.baud = APP_BAUD
        self.keys_update = True     # power on holding PTT-A and = (update mode)
        self.late_every = 7         # loader: every 7th answer is seen late (see _loader_read); 0 = never

    # -- the radio's view of the cable
    def plug(self, link):
        self.link = link
        self.alive = True
        self.thread = threading.Thread(target=self._power_on, daemon=True)
        self.thread.start()

    def unplug(self):
        self.alive = False

    def _send(self, cmd, data=b''):
        self.link.to_host.send(frame(cmd, data), self.baud)

    def _recv(self, timeout):
        """Next good frame (cmd, data) or None."""
        end = time.monotonic() + timeout
        while self.alive and time.monotonic() < end:
            b = self.link.to_radio.recv(self.baud, min(0.05, max(0.0, end - time.monotonic())))
            if b:
                for cmd, data in self._parser.feed(b):
                    if cmd is not None:
                        return cmd, data
        return None

    def _read(self, off, n):
        """Ask the host for image bytes, retrying a few times."""
        if self.in_loader:
            return self._loader_read(off, n)
        for _ in range(3):
            self._send(CMD_DATA, struct.pack('<II', off, n))
            end = time.monotonic() + 3
            while time.monotonic() < end:
                r = self._recv(end - time.monotonic())
                if r is None:
                    break
                cmd, d = r
                if cmd == CMD_DATA and d[:8] == struct.pack('<II', off, n) and len(d) == 8 + n:
                    return d[8:]
        raise IOError('host stopped answering reads')

    def _loader_read(self, off, n):
        """As the real loader seems to (byte logs, radio, 2026-11-22): each request is sent twice; the next answer of
        the right length is taken without checking its address; and now and then (late_every) an answer is seen only
        after the loader has asked again, so the host's answer to that re-ask comes while the next block is awaited."""
        req = struct.pack('<II', off, n)
        for _ in range(3):
            self._send(CMD_DATA, req)
            self._send(CMD_DATA, req)
            r = self._recv(3)
            while r is not None and not (r[0] == CMD_DATA and len(r[1]) == 8 + n):
                r = self._recv(3)
            if r is None:
                continue
            self._reads = getattr(self, '_reads', 0) + 1
            if self.late_every and self._reads % self.late_every == 0:
                time.sleep(0.3)                             # its time-out ran out first: asked again, ~0.3 s on
                self._send(CMD_DATA, req)
                self._send(CMD_DATA, req)
            return r[1][8:]
        raise IOError('host stopped answering reads')

    # -- power on
    def boot_check(self):
        """What the bootloader would find in flash: (ok, app, problems)."""
        return area_report(self.flash[FLASH_SOC:AREA_END])

    def _power_on(self):
        self.in_loader = False
        self._parser = FrameParser()
        self.baud = APP_BAUD
        try:
            if self.record is not None:
                self.log('radio: dark screen, the loader resumes an unfinished update')
                self._loader(resumed=True)
                return
            ok, app, bad = self.boot_check()
            if not ok:
                self.log('radio: app area damaged (%s): bricked, needs a case-open repair' % ', '.join(bad))
                return
            if not self.keys_update:
                self.log('radio: normal start-up (%s)' % boot_info(app))
                return
            if b'UPDATE\x00' not in app:
                self.log('radio: the installed app has no update mode, keys ignored: needs a case-open repair')
                return
            self.log('radio: UPDATE... (stock app update mode)')
            self._app_stage()
        except IOError as e:
            self.log('radio: %s' % e)
        except Exception as e:  # noqa: BLE001
            self.log('radio: emulator error %r' % e)

    def _app_stage(self):
        while self.alive:                                   # wait for the ping
            r = self._recv(60)
            if r is None:
                return
            if r[0] == CMD_PING:
                self._send(CMD_BAUD)                        # pong
                break
        r = self._recv(5)                                   # the host asks for a rate
        if not r or r[0] != CMD_BAUD or len(r[1]) < 4:
            return
        self.baud = struct.unpack('<I', r[1][:4])[0]
        # Read the container like the stock app does: header, records, then the loader.
        hdr = jl_crypt(self._read(0, 0x40))
        if crc16(hdr[2:0x40]) != struct.unpack_from('<H', hdr, 0)[0] or hdr[0x10:0x16] != b'AC695N':
            self._send(CMD_RESULT, b'\x83')
            return
        nrec = struct.unpack_from('<H', hdr, 8)[0]
        recs = self._read(0x40, 0x50 * nrec)
        ota = None
        for i in range(nrec):
            rr = jl_crypt(recs[0x50 * i:0x50 * i + 0x50])
            if rr[0x40:].split(b'\0')[0] == b'ota.bin':
                ota = struct.unpack_from('<II', rr, 8)
        if not ota:
            self._send(CMD_RESULT, b'\x83')
            return
        ent = self._read(ota[0], 0x20)
        lo, ll = struct.unpack_from('<II', ent, 4)
        if ent[16:29] != b'uart_user.bin':
            self._send(CMD_RESULT, b'\x83')
            return
        loader = b''.join(self._read(ota[0] + lo + i, min(0x200, ll - i)) for i in range(0, ll, 0x200))
        if hashlib.sha256(loader).hexdigest() not in self.loaders:
            self._send(CMD_RESULT, b'\x8F')
            return
        self.log('radio: loader received (%d bytes), resetting into it' % ll)
        self._loader(resumed=False)

    def _loader(self, resumed):
        self.in_loader = True
        self.baud = APP_BAUD
        while self.alive:                                   # hello at 9600 until told the rate
            self._send(CMD_BAUD, struct.pack('<I', APP_BAUD))
            r = self._recv(0.5)
            if r and r[0] == CMD_BAUD and len(r[1]) >= 4:
                break
        else:
            return
        self.baud = struct.unpack('<I', r[1][:4])[0]
        end = time.monotonic() + 0.7                        # hello again at the new rate, ~700 ms
        while self.alive:
            self._send(CMD_BAUD, struct.pack('<I', self.baud))
            r = self._recv(0.2)
            if r and r[0] == CMD_BAUD:
                break
            if time.monotonic() > end:
                self.log('radio: no answer at %d, loader resets to 9600' % self.baud)
                return self._loader(resumed)
        hdr = jl_crypt(self._read(0, 0x40))
        nrec = struct.unpack_from('<H', hdr, 8)[0]
        recs = self._read(0x40, 0x50 * nrec)
        fl = None
        for i in range(nrec):
            rr = jl_crypt(recs[0x50 * i:0x50 * i + 0x50])
            if rr[0x40:].split(b'\0')[0] == b'flash.bin':
                fl = struct.unpack_from('<II', rr, 8)
        if not fl:
            self._send(CMD_RESULT, b'\x8F')
            return
        f_off, f_len = fl
        if FLASH_SOC + f_len > AREA_END:
            self._send(CMD_RESULT, b'\x90')
            return
        area = FLASH_SOC + f_len - AREA_START
        self._send(CMD_LENGTH, struct.pack('<I', area))
        r = self._recv(3)
        if not r or r[0] != CMD_LENGTH:
            return
        if self.record is None:
            self.log('radio: erasing 0x%X..0x%X' % (AREA_START, AREA_START + area))
            self.flash[AREA_START:AREA_START + area] = b'\xFF' * area
            self.record = {'area': area, 'done': 0}
        else:
            self.log('radio: continuing from 0x%X' % (AREA_START + self.record['done']))
        cut = None if self.cut_at is None else int(area * self.cut_at) // MAX_READ * MAX_READ
        while self.record['done'] < area:
            if cut is not None and self.record['done'] >= cut:
                self.cut_at = None
                self.alive = False
                self.log('radio: POWER CUT at 0x%X (test)' % (AREA_START + self.record['done']))
                return
            pos = self.record['done']
            n = min(MAX_READ, area - pos)
            data = self._read(f_off + (AREA_START - FLASH_SOC) + pos, n)
            self.flash[AREA_START + pos:AREA_START + pos + n] = data
            self.record['done'] = pos + n
        if self.loader_check:
            from jl_chain import verify_chain
            chk = verify_chain(self.flash)
            if not chk['ok']:
                # the loader stays: at the next power-on it waits for the whole file again
                self.record = {'area': area, 'done': 0}
                self.log('radio: loader check failed: %s' % chk['why'])
                self._send(CMD_RESULT, bytes([chk['code'] or 0x88]))
                self._recv(2)
                return
            self.log('radio: loader check passed (%s)' % chk['why'])
        self.record = None
        self._send(CMD_RESULT, b'\x00')
        self._recv(2)                                       # the host echoes the result
        self.log('radio: update finished, restarting')


# ------------------------------------------------------------------------------------------------------------ updater
RESULT_TEXT = {
    0x00: 'Done. The radio restarts by itself; check its power-on screen.',
    0x01: 'Nothing was written: the image is not for this radio\'s key. Switch the radio off and on.',
    0x83: 'The radio refused the file (not for this firmware).',
    0x86: 'This firmware is already on the radio, or it can\'t be replaced by this image. Nothing was erased.',
    0x87: 'Nothing was written; the radio boots the installed app.',
    0x88: 'The loader failed to verify the update data (0x88).',
    0x8A: 'Nothing was written: the image is for another stock version.',
    0x8F: 'The radio refused it: its flash layout isn\'t the one this file is for. Nothing was installed. Switch it off and on; '
          'it should start as before (if the screen stays dark, its loader waits for the right file). Most likely it is the other kind: hold 8 while you switch it on and check whether it says '
          '5RMINI NRF or NRFB. If it says the kind the file is for, its stock firmware is another version.',
    0x90: 'The image runs past the area the radio can install. Nothing was erased.',
}
RECOVER = ('The update did not finish. Leave the cable in, switch the radio off and on with NO keys held '
           '(the screen stays dark), then press Flash again with the same files: the loader continues. If it stops '
           'again, ask for a lower rate: --loader-baud 9600.')
# The radio's update mode keeps the rate it was given, even after an attempt was cut off: pinging at 9600 then hears
# nothing from a radio left at 19200 (2026-12-05). Both tools now ping at every rate; this is the message if none answers.
NO_PING_ANSWER = ('No radio in update mode answered. Nothing was sent that the radio acted on. If an earlier attempt was '
                  'cut off, the radio may still be waiting at the speed it was given: switch it off, then on again '
                  'holding PTT-A and = (that puts it back to 9600), and try again.')
# The radio came back by itself with nothing written: the loader refused the file (its own layout or version check) or
# never started. Check the kind, and don't resume: there is nothing to resume.
NOTHING_WRITTEN = ('The radio restarted without writing anything: the loader refused the file, or never ran, so the '
                   'flash was not touched and the radio starts as before. Check that it is the kind you gave the tool: '
                   'switch it off, hold 8, switch it on, and see whether it says 5RMINI NRF or 5RMINI NRFB; then give '
                   'that kind\'s stock file (stock-nrf-v0.27-hw1.7.ufw, stock-nrfb-v0.04-hw1.7.ufw or stock-nrfb-v0.05-hw1.7.ufw). If it is the '
                   'right kind, its '
                   'stock firmware is another version than the file\'s.')
# The radio read the image and stopped before its loader took over: nothing was written.
APP_STAGE_STOPPED = ('The radio\'s own stage fetched the image and then stopped before its loader took over, so nothing was '
                     'written and your firmware is unchanged. If it restarted by itself, its update mode gave up while '
                     'storing the loader (about 16 KB of flash work): charge the battery fully and try again. If the '
                     'screen instead stays dark when you switch it on with NO keys held, the loader is stored and '
                     'waiting: run the same command again and it continues.')


class Cancelled(Exception):
    pass


def open_trace():
    """A file for every byte in and every frame out, with times, for finding out why an update stalled."""
    d = os.path.join(os.path.dirname(HERE), 'build', 'flash-logs')
    try:
        os.makedirs(d, exist_ok=True)
        path = os.path.join(d, time.strftime('flash-%Y%m%d-%H%M%S.log'))
        return open(path, 'w', encoding='ascii'), path
    except OSError:
        return None, None


def flash_radio(link, image, log, progress=lambda p: None, cancel=threading.Event(), trace=None, *, resume_only=False):
    """Run one update session. Returns (ok, message). trace: an open text file for the byte-level log, or None."""
    t0 = time.monotonic()

    def tr(what, b=b''):
        if trace:
            trace.write('%9.3f %-5s %s\n' % (time.monotonic() - t0, what, b.hex(' ') if isinstance(b, bytes) else b))
            trace.flush()
    _, f = ufw_files(image)
    f_off, f_len = f['flash.bin'][:2]
    area_lo = f_off + (AREA_START - FLASH_SOC)
    # Limit incoming requests only. The emulator parses large replies too.
    parser = FrameParser(max_length=0x100)
    rate = APP_BAUD
    phase = 'listen'
    reads = 0
    area_len = None
    result = None
    touched = False

    def send(cmd, data=b''):
        if cmd == CMD_DATA:                                 # outgoing guard: only image bytes the radio asked for
            off, n = struct.unpack_from('<II', data)
            if n > MAX_READ or off + n > len(image) or data[8:] != image[off:off + n]:
                raise ValueError('refusing to send: read 0x%X+0x%X is outside the image' % (off, n))
            tr('out', 'cmd 2 0x%X+%d @%d' % (off, n, rate))
        else:
            tr('out', 'cmd %d %s @%d' % (cmd, bytes(data).hex(' '), rate))
        link.write(frame(cmd, data))

    def frames(timeout):
        if cancel.is_set():
            raise Cancelled()
        out = []
        raw = link.read(timeout)
        if raw:
            tr('in', raw)
        for cmd, d in parser.feed(raw):
            if cmd is None:
                log('  (bad frame ignored)')
            else:
                out.append((cmd, d))
        return out

    log('Listening %.0f s for a loader that is part-way through an update...' % T_LISTEN)
    pending = []
    end = time.monotonic() + T_LISTEN
    while time.monotonic() < end and not pending:
        pending = [x for x in frames(0.1) if x[0] == CMD_BAUD]
    if resume_only and not any(d in (b'', struct.pack('<I', APP_BAUD)) for _, d in pending):
        return False, 'No waiting loader at 9600. Recovery stopped without sending anything.'
    if pending:
        log('The radio was part-way through an update: continuing it at %d (a resumed loader would not switch to'
            ' 115200 on a radio, 2026-11-22).' % APP_BAUD)
        globals()['LOADER_BAUD'] = APP_BAUD
        phase, touched = 'loader', True
        send(CMD_BAUD, struct.pack('<I', LOADER_BAUD))
        # Already at 9600. Reopening the port here can discard the next hello.
        pending = []
    else:
        log('Pinging the radio (hold PTT-A and = while switching on, release at UPDATE...)')
        phase = 'ping'
        # the radio keeps the rate it was given, even after a cut-off attempt: ping at every rate a session can set
        end = time.monotonic() + T_PING_TOTAL
        while phase == 'ping':
            if time.monotonic() > end:
                return False, NO_PING_ANSWER
            for r in (APP_BAUD, 19200, 38400, 57600, 115200):
                if r != rate:
                    link.set_baud(r)
                    rate = r
                send(CMD_PING)
                t = time.monotonic() + T_PING
                while time.monotonic() < t:
                    if any(c == CMD_BAUD and not d for c, d in frames(0.1)):
                        phase = 'app'
                        break
                if phase != 'ping':
                    break
        settle = time.monotonic() + T_SETTLE                # soak up pongs to earlier pings
        while time.monotonic() < settle:
            frames(0.05)
        log('Radio in update mode answered at %d.' % rate)
        if APP_RATE == rate:
            send(CMD_BAUD, struct.pack('<I', rate))              # the current rate: this starts the radio's stage
        else:
            log('Asking the radio for %d for its own stage (9600 is where its reads time out).' % APP_RATE)
            send(CMD_BAUD, struct.pack('<I', APP_RATE))          # a different rate is only set and echoed (update.h)...
            link.set_baud(APP_RATE)
            rate = APP_RATE
            send(CMD_BAUD, struct.pack('<I', APP_RATE))          # ...and the current rate starts it

    last = time.monotonic()
    switched_at, fallbacks = None, 0
    blocks, asked, quiet_logged = {}, None, False       # loader reads of the app area: offset -> length
    last_req = None                                     # ((offset, length), time received): duplicate filter
    last_ask = None                                     # the last read the radio asked for, for the message on a stall
    while True:
        got = pending or frames(0.25)
        pending = []
        if not got:
            if phase == 'loader' and area_len and not quiet_logged and time.monotonic() - last > 3:
                quiet_logged = True
                log('  the loader went quiet at %d baud: last asked for 0x%X, %d of %d blocks done (log: %s)' % (
                    rate, asked[0] if asked else 0, len(blocks), -(-area_len // 0x200),
                    getattr(trace, 'name', 'none')))
            # No hello at the new rate: the loader may not have got the rate frame. It says hello at 9600 again,
            # so listen there and offer the rate once more (as Codeplug Studio's updater does).
            if switched_at and time.monotonic() - switched_at > 1.5 and fallbacks < 5:
                fallbacks += 1
                log('No hello at %d: back to %d for the next loader hello.' % (LOADER_BAUD, APP_BAUD))
                link.set_baud(APP_BAUD)
                rate, switched_at = APP_BAUD, None
            if time.monotonic() - last > T_IDLE or getattr(link, 'radio_off', lambda: False)():
                # the radio's own update mode went quiet: it never handed over to the loader
                if phase == 'app':
                    if last_ask:
                        log('  its last read was 0x%X+%d (the loader ends at 0x7EF40)' % last_ask)
                    return False, APP_STAGE_STOPPED
                # nothing written yet (no CMD_LENGTH): the loader refused the file or never started
                if phase == 'loader' and not area_len:
                    return False, NOTHING_WRITTEN
                return False, ('The radio stopped talking. ' + RECOVER) if touched else 'The radio stopped talking.'
            continue
        last, switched_at, quiet_logged = time.monotonic(), None, False
        asks = [(i, struct.unpack_from('<II', d)) for i, (c, d) in enumerate(got) if c == CMD_DATA and len(d) >= 8]
        for i, (cmd, d) in enumerate(got):
            if cmd == CMD_BAUD:
                if phase == 'app' and reads:
                    log('Hand-over: the radio reset into the loader. Switching to %d.' % LOADER_BAUD)
                    phase, touched = 'loader', True
                    send(CMD_BAUD, struct.pack('<I', LOADER_BAUD))
                    if rate != LOADER_BAUD:          # set_baud drops what is already buffered: skip it when it is a no-op
                        link.set_baud(LOADER_BAUD)
                        rate = LOADER_BAUD
                    rate, switched_at = LOADER_BAUD, time.monotonic()
                elif phase == 'loader':
                    if rate != LOADER_BAUD:
                        send(CMD_BAUD, struct.pack('<I', LOADER_BAUD))
                        link.set_baud(LOADER_BAUD)
                        rate, switched_at = LOADER_BAUD, time.monotonic()
                    else:
                        send(CMD_BAUD, struct.pack('<I', LOADER_BAUD))
            elif cmd == CMD_DATA and len(d) >= 8:
                off, n = struct.unpack_from('<II', d)
                last_ask = (off, n)
                # The loader sends every read request twice, back to back (byte log, radio, 2026-11-22). Answering
                # both put a second 512-byte answer on the line while it waited for the next block: at 115200 that
                # cost a re-ask per block and ended in 0x88. A real re-ask comes much later, after its time-out.
                now = time.monotonic()
                if last_req and last_req[0] == (off, n) and now - last_req[1] < DUP_WINDOW:
                    tr('note', 'duplicate request 0x%X+%d not answered' % (off, n))
                    continue
                last_req = ((off, n), now)
                # Answer only the newest request. The loader re-asks a block after ~0.3 s and, when our first answer
                # then arrives, asks for the next block at once: both requests come in one burst. Answering both put
                # the old block's data on the line while it waited for the new one, and it seems to take the next
                # answer without checking the address: 167 such bursts in one 115200 run, which ended in 0x88.
                if any(j > i and a != (off, n) for j, a in asks):
                    tr('note', 'request 0x%X+%d not answered: a newer one came with it' % (off, n))
                    continue
                if phase == 'loader' and REPLY_DELAY:
                    time.sleep(REPLY_DELAY)                 # let the loader re-arm its receive first
                    more = frames(0)
                    if any(c == CMD_DATA and struct.unpack_from('<II', x)[:2] != (off, n) for c, x in more
                           if len(x) >= 8):
                        tr('note', 'request 0x%X+%d not answered: a newer one came during the pause' % (off, n))
                        pending += more
                        continue
                    pending += more
                send(CMD_DATA, d[:8] + image[off:off + n])
                if phase == 'loader' and not area_len:      # what the loader checks before it erases
                    log('  loader read 0x%X, %d bytes' % (off, n))
                reads += 1
                if phase == 'loader' and area_len and off >= area_lo:
                    # Progress = distinct blocks asked for (the loader doesn't read in order; it reached the end early
                    # on a radio, 2026-11-22). A block asked for again means our answer, or its request, was lost.
                    if asked == (off, n) or off in blocks:
                        log('  loader asked again for 0x%X (+%d): an answer was lost' % (off, n))
                    blocks[off] = n
                    asked = (off, n)
                    progress(min(0.99, sum(blocks.values()) / area_len))
            elif cmd == CMD_LENGTH and phase == 'loader':
                if resume_only and d != struct.pack('<I', AREA_END - AREA_START):
                    return False, 'Unexpected loader write length. Recovery stopped without acknowledging it.'
                if len(d) < 4:
                    continue
                area_len = struct.unpack('<I', d[:4])[0]
                log('The radio is erasing its firmware area (0x%X bytes) and writing...' % area_len)
                send(CMD_LENGTH, d)
            elif cmd == CMD_RESULT and d:
                result = d[0]
                if phase == 'loader':
                    send(CMD_RESULT, d)
                txt = RESULT_TEXT.get(result, 'Result 0x%02X.' % result)
                if resume_only and result == 0x88:
                    txt += ' Recovery verification failed. Stop and keep the byte log for review.'
                elif (result == 0x88 and phase == 'loader' and area_len == AREA_END - AREA_START
                        and all(blocks.get(area_lo + i) == 512 for i in range(0, area_len, 512))):
                    txt += (' All 960 blocks were served. Save the log before retrying. On NRFB V0.05, '
                            'retained resources can cause this even with a correct transfer. See docs/NRFB05-RECOVERY.md.')
                elif result != 0 and phase == 'loader' and area_len:
                    txt += ' ' + RECOVER
                progress(1.0 if result == 0 else 0)
                return result == 0, txt
            elif cmd == 0x7F and len(d) >= 36:
                v = struct.unpack_from('<7I', d)          # our update mode's debug frame (src/update/update_radio.c)
                log('  radio: step %d, last asked 0x%X (retries %d), received %d bytes, sent %d frames, dropped %d,'
                    ' reads answered %d, collects flag/backstop %d/%d, last in: %s' % (v[1], v[2] & 0xFFFFFF, v[2] >> 24, v[3], v[4], v[5], reads, v[0] >> 16, v[0] & 0xFFFF,
                                                         d[28:36].hex(' ')))
            else:
                log('  (frame cmd %d ignored)' % cmd)


# ---------------------------------------------------------------------------------------------------------------- CLI
def cli(a):
    log = print
    try:
        stock = open(a.stock, 'rb').read()
        k = a.radio or kind_of_stock(stock)
        if k is None:
            raise ValueError('%s is not a stock UV-5R Mini .ufw (neither kind); see the README, "Which radio"'
                             % os.path.basename(a.stock))
        img, name, checks = load_firmware(a.stock, a.firmware, k)
    except (OSError, ValueError, KeyError, struct.error) as e:
        raise SystemExit('FAILED: %s' % e)
    print('Radio: %s, stock %s.  Input: %s.  Loader asked for %d baud.' % (
        KINDS[k]['label'], KINDS[k]['stockName'], name, APP_BAUD if a.recover_nrfb05 else LOADER_BAUD))
    for c, ok, d in checks:
        print('%-12s %s %s' % (c, 'ok ' if ok else 'BAD', d))
    if not all(ok for _, ok, _ in checks):
        raise SystemExit('FAILED: not flashing')
    if a.recover_nrfb05:
        try:
            img = nrfb05_recovery(img, stock)
        except (OSError, ValueError, KeyError, struct.error) as e:
            raise SystemExit('FAILED: %s' % e)
        print('EXPERIMENTAL NRFB V0.05 recovery after a complete transfer ending in 0x88.\n'
              'The loader will check the app and stop before the resources. The last 436 bytes of the transfer\n'
              'are outside this check. Existing resource damage or incompatibility remains.\n'
              'The cable cannot identify the original stock version or the installed loader.')
        print('Recovery SHA-256:', hashlib.sha256(img).hexdigest())
    if k.startswith('nrfb'):
        print('NRFB %s: use this only on a radio that shipped with stock %s (MENU > Radio Info, before the first '
              'flash). The other version\'s file leaves the radio unable to start.' % (KINDS[k]['stockName'],
                                                                                 KINDS[k]['stockName']))
        print('NRFB: our firmware has run on one radio so far. Charge the battery and keep the cable in until it '
              'restarts. Never put this file on an NRF radio: their internal flash layouts differ by 4 KB.')
    if a.port == 'emu':
        radio = EmuRadio(stock, k)
        radio.log = log
        if a.recover_nrfb05:
            radio.record = {'area': AREA_END - AREA_START, 'done': 0}
        if a.cut is not None:
            radio.cut_at = a.cut
        ok, msg = flash_radio(EmuLink(radio), img, log, resume_only=a.recover_nrfb05)
        print(msg)
        if not ok and a.cut is not None:
            print('-- power on again with no keys (resume) --')
            time.sleep(0.2)
            ok, msg = flash_radio(EmuLink(radio), img, log)
            print(msg)
        time.sleep(0.2)
        bok, app, bad = radio.boot_check()
        _, f = ufw_files(img)
        o, n, _ = f['flash.bin']
        same = radio.flash[AREA_START:FLASH_SOC + n] == img[o + AREA_START - FLASH_SOC:o + n]
        # A shared NRFB app can contain a V0.04 string even on a V0.05 base.
        info = 'app CRCs only' if a.recover_nrfb05 else (boot_info(app) if app else '')
        print('emulated flash equals the image: %s; boot check: %s %s' % (
            same, 'ok' if bok else 'BAD ' + ', '.join(bad), info))
        sys.exit(0 if ok and bok and same else 1)
    if needs_rescue_warning(checks):
        print('\n' + '!' * 78 + '\n' + RESCUE_WARNING + '\n' + '!' * 78)
        if input('To go on anyway, type %s: ' % CONFIRM_PHRASE).strip() != CONFIRM_PHRASE:
            raise SystemExit('not flashed')
    if a.recover_nrfb05:
        prompt = ('Confirm the radio shipped with NRFB V0.05, failed with 0x88 after a full transfer and is '
                  'already waiting in the loader. Flash experimental recovery from %s on %s? Type yes: ')
    else:
        prompt = ('Flash %s to the radio on %s? Charge it first. Put the radio in update mode: switch off, hold PTT-A '
                  'and =, switch on, let go at UPDATE... Type yes: ')
    if input(prompt % (name, a.port)).strip() != 'yes':
        raise SystemExit('not flashed')
    link = SerialLink(a.port)
    trace, path = open_trace()
    if path:
        print('Byte log: %s' % path)
    try:
        ok, msg = flash_radio(link, img, log, lambda p: print('\r%3d%%' % (p * 100), end=''), trace=trace,
                              resume_only=a.recover_nrfb05)
    finally:
        link.close()
        if trace:
            trace.close()
    print(msg)
    sys.exit(0 if ok else 1)


# ---------------------------------------------------------------------------------------------------------------- GUI
def gui():
    import tkinter as tk
    from tkinter import filedialog, messagebox, ttk

    root = tk.Tk()
    root.title('Open UV-5R Mini Flasher')
    root.minsize(720, 520)
    ev = queue.Queue()
    state = {'radio': None, 'busy': False, 'cancel': threading.Event()}
    default_stock = os.path.join(os.path.dirname(HERE), 'firmware', 'stock-nrf-v0.27-hw1.7.ufw')
    EMU = 'Emulated radio (built in)'

    v_stock = tk.StringVar(value=default_stock if os.path.exists(default_stock) else '')
    v_fw = tk.StringVar()
    v_port = tk.StringVar(value=EMU)
    v_cut = tk.BooleanVar(value=False)
    v_cutpct = tk.IntVar(value=40)
    v_status = tk.StringVar(value='Choose what to flash: stock back, or a firmware file.')
    v_what = tk.StringVar(value='stock')
    v_baud = tk.StringVar(value='19200')            # worked on a radio (2026-11-22); 38400 not yet

    frm = ttk.Frame(root, padding=10)
    frm.pack(fill='both', expand=True)
    frm.columnconfigure(1, weight=1)

    def picker(row, label, var, types):
        ttk.Label(frm, text=label).grid(row=row, column=0, sticky='w', pady=2)
        ttk.Entry(frm, textvariable=var).grid(row=row, column=1, sticky='ew', padx=6)
        ttk.Button(frm, text='Browse...', command=lambda: var.set(
            filedialog.askopenfilename(filetypes=types) or var.get())).grid(row=row, column=2)

    picker(0, 'Stock .ufw (V0.27, V0.04, V0.05)', v_stock, [('UFW', '*.ufw'), ('All', '*.*')])
    what = ttk.Frame(frm)
    what.grid(row=1, column=0, columnspan=3, sticky='ew', pady=2)
    ttk.Label(what, text='Flash').pack(side='left')
    ttk.Radiobutton(what, text='Stock (put the original back)', variable=v_what, value='stock').pack(
        side='left', padx=6)
    ttk.Radiobutton(what, text='From file:', variable=v_what, value='file').pack(side='left')
    ttk.Entry(what, textvariable=v_fw).pack(side='left', fill='x', expand=True, padx=6)

    def browse_fw():
        f = filedialog.askopenfilename(initialdir=os.path.join(os.path.dirname(HERE), 'build'),
                                       filetypes=[('Patch or UFW', '*.json *.ufw'), ('All', '*.*')])
        if f:
            v_fw.set(f)
            v_what.set('file')
    ttk.Button(what, text='Browse...', command=browse_fw).pack(side='left')

    ttk.Label(frm, text='Radio').grid(row=2, column=0, sticky='w', pady=2)
    port_box = ttk.Combobox(frm, textvariable=v_port, state='readonly')
    port_box.grid(row=2, column=1, sticky='ew', padx=6)

    def refresh_ports():
        ports = [EMU]
        try:
            from serial.tools import list_ports
            ports += ['%s  %s' % (p.device, p.description) for p in list_ports.comports()]
        except Exception:  # noqa: BLE001
            pass
        port_box['values'] = ports
        if v_port.get() == EMU and len(ports) > 1:
            v_port.set(ports[1])                 # a real port if there is one
    ttk.Button(frm, text='Refresh', command=refresh_ports).grid(row=2, column=2)
    refresh_ports()

    opts = ttk.Frame(frm)
    opts.grid(row=3, column=0, columnspan=3, sticky='ew', pady=6)
    ttk.Label(opts, text='Loader speed').pack(side='left')
    ttk.Combobox(opts, textvariable=v_baud, values=('9600', '19200', '38400', '57600', '115200'), width=7, state='readonly').pack(
        side='left', padx=6)
    ttk.Label(opts, text='(if it fails part-way, pick a lower one: 9600 is slow but safest)').pack(side='left')
    emu = ttk.LabelFrame(opts, text='Emulated radio', padding=6)
    emu.pack(side='right')
    ttk.Checkbutton(emu, text='Cut the power during the write at', variable=v_cut).pack(side='left')
    ttk.Spinbox(emu, from_=1, to=99, width=4, textvariable=v_cutpct).pack(side='left')
    ttk.Label(emu, text='%   ').pack(side='left')

    checks = ttk.Treeview(frm, columns=('ok', 'detail'), height=6)
    checks.heading('#0', text='Check')
    checks.heading('ok', text='')
    checks.heading('detail', text='Detail')
    checks.column('#0', width=110, stretch=False)
    checks.column('ok', width=40, stretch=False, anchor='center')
    checks.grid(row=4, column=0, columnspan=3, sticky='ew')

    bar = ttk.Progressbar(frm, maximum=1000)
    bar.grid(row=5, column=0, columnspan=3, sticky='ew', pady=6)
    btns = ttk.Frame(frm)
    btns.grid(row=6, column=0, columnspan=3, sticky='ew')
    logw = tk.Text(frm, height=12, wrap='word', state='disabled')
    logw.grid(row=7, column=0, columnspan=3, sticky='nsew', pady=(6, 0))
    frm.rowconfigure(7, weight=1)
    ttk.Label(frm, textvariable=v_status, wraplength=700).grid(row=8, column=0, columnspan=3, sticky='w', pady=4)

    def log(s):
        ev.put(('log', s))

    def show_checks(res):
        checks.delete(*checks.get_children())
        for c, ok, d in res:
            checks.insert('', 'end', text=c, values=('ok' if ok else 'BAD', d))

    def get_image():
        try:
            fw = v_fw.get()
            if v_what.get() == 'stock':
                # the stock file with MM9PDY's loader added, of your radio's kind (make ufw / make ufw-nrfb)
                try:
                    k = kind_of_stock(open(v_stock.get(), 'rb').read())
                except OSError:
                    k = None
                ref = os.path.join(os.path.dirname(HERE), 'build', REFERENCE.get(k, REFERENCE['nrf']))
                if not os.path.exists(ref):
                    raise ValueError('%s is missing. Make it once: make %s TOOLCHAIN=... (docs/BUILDING.md).'
                                     % (ref, {'nrfb': 'ufw-nrfb', 'nrfb05': 'ufw-nrfb05', 'nrfhw10': 'ufw-nrfhw10'}.get(k, 'ufw')))
                fw = ref
            elif not fw:
                raise ValueError('Pick a firmware file, or choose Stock.')
            img, name, res = load_firmware(v_stock.get(), fw)
        except (OSError, ValueError, KeyError, json.JSONDecodeError) as e:
            messagebox.showerror('Firmware', str(e))
            return None
        show_checks(res)
        state['checks'] = res
        if not all(ok for _, ok, _ in res):
            v_status.set('Checks FAILED: this image will not be flashed.')
            return None
        v_status.set('All checks passed for %s.' % name)
        return img, name

    def emu_radio():
        if state['radio'] is None:
            state['radio'] = EmuRadio(open(v_stock.get(), 'rb').read())
            state['radio'].log = log
            log('Emulated radio created with the stock file in its flash: %s.' % KINDS[state['radio'].kind]['label'])
        return state['radio']

    def run_bg(fn):
        if state['busy']:
            return
        state['busy'] = True
        state['cancel'].clear()

        def w():
            try:
                fn()
            except Cancelled:
                log('Stopped.')
            except Exception as e:  # noqa: BLE001
                log('Error: %s' % e)
            finally:
                ev.put(('done', None))
        threading.Thread(target=w, daemon=True).start()

    def do_flash():
        got = get_image()
        if not got:
            return
        img, name = got
        port = v_port.get()
        globals()['LOADER_BAUD'] = int(v_baud.get())
        if port == EMU:
            radio = emu_radio()
            radio.keys_update = True
            radio.cut_at = v_cutpct.get() / 100 if v_cut.get() else None
            link = EmuLink(radio)
        else:
            dev = port.split()[0]
            if needs_rescue_warning(state.get('checks', [])) and not messagebox.askyesno(
                    'Not recoverable over the cable', RESCUE_WARNING + '\n\nContinue anyway?', icon='warning',
                    default='no'):
                return
            if not messagebox.askyesno('Flash a real radio', (
                    'Flash "%s" to the radio on %s?\n\n'
                    'Charge the battery first. Put the radio in update mode: switch off, hold PTT-A and =, switch on, '
                    'release at UPDATE..., then press Yes. Keep the cable in until it restarts.') % (name, dev),
                    icon='warning'):
                return
            try:
                link = SerialLink(dev)
            except Exception as e:  # noqa: BLE001
                messagebox.showerror('Port', str(e))
                return
        bar['value'] = 0

        def job():
            trace, path = open_trace()
            if path:
                log('Byte log: %s' % path)
            try:
                ok, msg = flash_radio(link, img, log, lambda p: ev.put(('progress', p)), state['cancel'], trace)
            finally:
                link.close()
                if trace:
                    trace.close()
            log(msg)
            ev.put(('status', ('Finished: ' if ok else 'Not finished: ') + msg))
            if port == EMU:
                time.sleep(0.3)
                emu_boot()
        run_bg(job)

    def emu_boot():
        r = emu_radio()
        ok, app, bad = r.boot_check()
        log('Emulated radio boot check: %s%s' % ('ok ' + str(boot_info(app)) if ok else 'FAILED (%s)' % ', '.join(bad),
                                                ' | update unfinished: power on with no keys to resume'
                                                if r.record else ''))

    def emu_reset():
        state['radio'] = None
        emu_radio()

    ttk.Button(btns, text='Check image', command=get_image).pack(side='left')
    ttk.Button(btns, text='Flash', command=do_flash).pack(side='left', padx=6)
    ttk.Button(btns, text='Stop', command=lambda: state['cancel'].set()).pack(side='left')
    ttk.Separator(btns, orient='vertical').pack(side='left', fill='y', padx=10)
    ttk.Button(btns, text='Emu: boot check', command=emu_boot).pack(side='left')
    ttk.Button(btns, text='Emu: back to stock', command=emu_reset).pack(side='left', padx=6)

    def pump():
        try:
            while True:
                k, v = ev.get_nowait()
                if k == 'log':
                    logw.configure(state='normal')
                    logw.insert('end', v + '\n')
                    logw.see('end')
                    logw.configure(state='disabled')
                elif k == 'progress':
                    bar['value'] = v * 1000
                elif k == 'status':
                    v_status.set(v)
                elif k == 'done':
                    state['busy'] = False
        except queue.Empty:
            pass
        root.after(50, pump)
    pump()
    root.mainloop()


def main():
    ap = argparse.ArgumentParser(description='Open UV-5R Mini flasher (GUI without --cli)')
    ap.add_argument('--cli', action='store_true')
    ap.add_argument('--recover-nrfb05', action='store_true',
                    help='experimental recovery after a complete transfer ending in 0x88. Requires --cli '
                         '--radio nrfb05, an ordinary Open .ufw and a waiting loader. See docs/NRFB05-RECOVERY.md')
    ap.add_argument('--stock', default=os.path.join(os.path.dirname(HERE), 'firmware', 'stock-nrf-v0.27-hw1.7.ufw'))
    ap.add_argument('--firmware')
    ap.add_argument('--radio', choices=('nrf', 'nrfhw10', 'nrfb', 'nrfb05'),
                    help='which kind of radio: nrf (stock V0.27), nrfb (V0.04) or nrfb05 (V0.05), nrfhw10 (hardware V1.0 that came with V0.26). Default: whatever '
                         'the stock file is, by its SHA-256. The wrong one is refused')
    ap.add_argument('--port', default='emu', help='emu (built-in emulated radio), COMn, or a pyserial URL')
    ap.add_argument('--cut', type=float, help='emu only: cut the power at this fraction of the write, then resume')
    ap.add_argument('--loader-baud', type=int, default=LOADER_BAUD,
                    help='rate asked of the loader (default 19200: the rate that worked each time on a radio; 38400 is in '
                         'the page\'s list and the loader gave up on it once; 9600 is slowest and safest)')
    ap.add_argument('--app-baud', type=int, default=APP_BAUD,
                    help='rate for the radio\'s own first stage, before the loader (default 9600, what it starts on); 19200 '
                         'halves the time it spends fetching the image (it takes two frames: UPDATE-MODE.md)')
    ap.add_argument('--reply-delay', type=float, default=REPLY_DELAY * 1000,
                    help='ms to wait before answering a loader read (default 10)')
    ap.add_argument('--chunk-gap', type=float, default=0,
                    help='above 9600: send in 32-byte pieces with this many ms between them (default 0: one burst)')
    a = ap.parse_args()
    if a.recover_nrfb05 and (not a.cli or a.radio != 'nrfb05' or a.cut is not None
                             or not (a.firmware or '').lower().endswith('.ufw')):
        ap.error('--recover-nrfb05 requires --cli --radio nrfb05 and an Open .ufw, without --cut')
    globals()['LOADER_BAUD'] = a.loader_baud
    globals()['APP_RATE'] = a.app_baud
    globals()['REPLY_DELAY'] = a.reply_delay / 1000.0
    globals()['CHUNK_GAP'] = a.chunk_gap / 1000.0
    if a.cli:
        if not a.firmware:
            ap.error('--firmware is required with --cli')
        cli(a)
    else:
        gui()


if __name__ == '__main__':
    main()
