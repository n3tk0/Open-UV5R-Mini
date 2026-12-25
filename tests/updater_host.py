#!/usr/bin/env python3
"""Updates while the radio runs, on the PC: the real updater (src/app/updater.c) with a model flash, driven by the real
PC side (tools/radio_update.py) and, with node, by the web page's (web/lib/updater.js).

    python tests/updater_host.py [--image build/fw/firmware.bin]

Windows and Linux (the image is mapped at the radio's own addresses; macOS has no memory there). Needs a host gcc
and a built firmware.bin.
"""
import argparse
import os
import queue
import shutil
import subprocess
import sys
import tempfile
import threading

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, 'tools'))
import mkpatch as P  # noqa: E402
import radio_update as U  # noqa: E402

fails = 0


def check(cond, what):
    global fails
    fails += not cond
    print('%-74s %s' % (what, 'ok' if cond else 'FAIL'))


class Radio:
    """The program as a Link. Every send lets the radio's main loop run a little; mangle(line) may change or drop it."""

    def __init__(self, exe, image, out):
        self.out = out
        self.p = subprocess.Popen([exe, image, out], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1)
        self.q = queue.Queue()
        self.lines = []
        self.mangle = lambda l: l
        self.answer = None                 # a key to press when the radio asks
        threading.Thread(target=self._read, daemon=True).start()
        assert self._get(5) == 'READY', 'start'

    def _read(self):
        for l in self.p.stdout:
            self.q.put(l.strip())

    def _get(self, t):
        try:
            return self.q.get(timeout=t)
        except queue.Empty:
            return None

    def raw(self, line):
        self.p.stdin.write(line + '\n')
        self.p.stdin.flush()
        while True:
            l = self._get(20)
            if l is None or l == '.':
                return
            self.lines.append(l)

    def send(self, line):
        line = self.mangle(line)
        if line is None:
            return
        self.raw('TICK 20')
        self.raw(line)
        if line.startswith('!up state') and self.answer:
            self.raw('KEY ' + self.answer)

    def recv(self, timeout):
        while self.lines:
            l = self.lines.pop(0)
            if l.startswith('@'):
                return l
            if l.startswith('BAD'):
                check(False, l)
        return None

    def quit(self):
        self.p.stdin.write('QUIT\n')
        self.p.stdin.flush()
        self.p.wait(10)
        return open(self.out, 'rb').read()


def plain(flash, at, n):
    from jl_ufw_unpack import jl_crypt
    fl = at - 0x01E00000 + 0x4000
    out = b''
    for a in range(fl & ~31, fl + n, 32):
        out += jl_crypt(flash[a:a + 32], 0xB50F ^ (((a - 0x4000) >> 2) & 0xFFFF))
    return out[fl % 32:fl % 32 + n]


RUN, RUN_LEN = 0x01E56000, 0x4000


def shelf_app(api, name='TOY', aid=30, size=700, ver=0x100, flags=12, ptt=0, at=RUN, fill=0x5A):
    """a module for the run slot, as the linker makes one"""
    import struct
    de = at + 64
    h = struct.pack('<4sHHIIIIIIBBBBIHH5I', b'MOD1', api >> 16, api & 0xFFFF, de, size, at + size, 0x2A900, 0x2A900, 0x2A980,
                    aid, flags, 8, 0, 4, ver, 0, 0, 0, 0, 0, 0)
    d = struct.pack('<IIIIIBBBBII', at + 96, at + 1, at + 1, at + 1, at + 1, 0, ptt, 0, 0, at + 96, 0)
    return (h + d + name.encode() + b'\0').ljust(size, bytes([fill]))


def shelf_test(new_radio, mods):
    import re
    import zlib
    r = new_radio()

    def put(b, go=True):
        if go:
            U.cmd(r, 'ask 0 1 TEST')
            r.raw('TICK 50')
            r.raw('KEY MENU')
        U.cmd(r, 'xmod %X %X' % (len(b), zlib.crc32(b)))
        U.send_data(r, b)
        U.cmd(r, 'end')

    def no(f, why, what):
        try:
            f()
            check(False, what + ': taken')
        except U.Refused as e:
            check(why in str(e), '%s: %s' % (what, e))

    def shelf():
        ls = U.cmd(r, 'info')
        s = [l for l in ls if l.startswith('@shelf')]
        free = int(re.search(r'free=(\w+)', s[0])[1], 16) if s else None
        return free, {l.split(None, 6)[6]: (int(l.split()[1], 16), int(l.split()[2], 16), int(l.split()[4], 16)) for l in ls if l.startswith('@xapp')}

    def opened(i):
        r.lines = []
        r.raw('OPEN %d' % i)
        return [l for l in r.lines if l.startswith('OPENED')][0]
    api = U.info(r)['api']
    a, b = shelf_app(api), shelf_app(api, 'BIG ONE', 64, RUN_LEN, ptt=1)
    check(shelf() == (255, {}), 'shelf: empty, 255 sectors free')
    no(lambda: put(a, False), 'ask', 'shelf: before MENU')
    put(a)
    put(b)
    want = {'TOY': (30, 0x100, zlib.crc32(a)), 'BIG ONE': (64, 0x100, zlib.crc32(b))}
    # each app also keeps two sectors for its own bytes (SHELF_DATA, src/module/shelf.h)
    check(shelf() == (255 - 3 - 7, want), 'shelf: two apps, 3 and 7 sectors')
    check(opened(30).startswith('OPENED SLOT'), 'shelf: opened without a restart: ' + opened(30))
    check(opened(30) == 'OPENED SLOT 0', 'again: nothing is written')
    check(opened(64) == 'OPENED SLOT 4', 'the other one: four sectors')
    check(opened(30) == 'OPENED SLOT 1', 'back: one sector')
    r.raw('POWER')
    check(shelf()[1] == want and opened(30) == 'OPENED SLOT 0', 'after a restart: both there, and the last one still in the slot')
    check([m['id'] for m in U.info(r)['mods']] == [m['id'] for m in sorted(mods, key=lambda m: m['id'])], 'the slot is not a module of the main flash')
    # refused
    no(lambda: put(shelf_app(api, aid=18)), 'not for', 'shelf: an id of the system')
    no(lambda: put(shelf_app(api + 1)), 'not for', 'shelf: needs a newer system')
    no(lambda: put(shelf_app(api, at=0x01E52000)), 'not for', 'shelf: linked for another place')
    no(lambda: put(shelf_app(api, flags=4)), 'not for', 'shelf: not made for the slot')
    no(lambda: put(shelf_app(api, 'A NAME TOO LONG')), 'name', 'shelf: a long name')
    no(lambda: U.cmd(r, 'mod %X %X 1' % (RUN, 800)), 'no room', 'shelf: no module of the main flash goes into the slot')
    no(lambda: U.cmd(r, 'mod %X %X 1' % (RUN + 0x3800, 800)), 'no room', 'nor at its end')
    no(lambda: U.cmd(r, 'mod %X %X 1' % (RUN - 0x1000, 0x1800)), 'no room', 'nor into it')
    # a newer one, and the power gone at each step of that: the old or the new one, never none
    news = shelf_app(api, ver=0x101, size=5000, fill=0x33)
    n = bad = 0
    while True:
        r.raw('EXTCUT %d' % n)
        try:
            put(news)
            done = True
        except U.Refused:
            done = False
        r.raw('POWER')
        s = shelf()[1]
        ok = s.get('TOY') in (want['TOY'], (30, 0x101, zlib.crc32(news))) and opened(30).startswith('OPENED SLOT') and s.get('BIG ONE') == want['BIG ONE']
        bad += not ok
        n += 1
        if done or n > 60:
            break
        if s['TOY'][1] == 0x101:
            put(a)
            r.raw('POWER')
    check(n > 20 and not bad, 'the power gone at each of %d steps: there is always a whole one' % n)
    check(shelf()[1]['TOY'] == (30, 0x101, zlib.crc32(news)), 'then the new one')
    put(a)
    # damaged copies
    r.raw('POWER')
    for f in range(0x100000, 0x200000, 0x1000):
        pass
    U.cmd(r, 'xrm 40')
    check('BIG ONE' not in shelf()[1] and opened(64).startswith('OPENED NONE'), 'deleted')
    no(lambda: U.cmd(r, 'xrm 40'), 'no app', 'twice')
    check(opened(30).startswith('OPENED SLOT'), 'the other stays')
    # full
    k = 0
    try:
        for k in range(64):
            put(shelf_app(api, 'F%d' % k, 100 + k, 2048))                      # small: 64 of them fit the flash (1.0.18)
    except U.Refused as e:
        check('too many' in str(e) and k == 63, 'shelf: 64 apps at most (%d, %s)' % (k, e))
    check(len(shelf()[1]) == 64, 'all listed')
    r.raw('POWER')
    check(len(shelf()[1]) == 64, 'and after a restart')
    put(shelf_app(api, 'F3', 103, 2048, ver=0x200))
    check(shelf()[1]['F3'][1] == 0x200 and len(shelf()[1]) == 64, 'one of 64 replaced')
    r.quit()
    # a damaged copy, one in a main-flash app's way, memory that isn't ours, none
    r = new_radio()
    put(a)
    for x in range(0x100000 + 0x1000 + 256, 0x100000 + 0x2000, 1000):
        r.raw('EXTXOR %X' % x)
    check(opened(30) == 'OPENED APP IS DAMAGED 0', 'a damaged copy is not put into the slot')
    r.quit()
    r = new_radio()
    r.raw('EXTXOR 180000')
    no(lambda: put(a), 'memory in use', 'something else in the external flash')
    # that area erased by its owner (shelf.c SHELF_Clear): only after MENU on the ERASE screen, the mark last
    x = U.scan(r)
    check(not x['ours'] and x['used'] == 1 and x['sectors'] == [0x180000], 'the scan finds the one sector in use: %s' % x)
    no(lambda: U.cmd(r, 'xclear 1'), 'ask first', 'an erase without asking')

    def redraws():
        r.raw('REDRAWS')
        return int([l for l in r.lines if l.startswith('REDRAWS ')][-1].split()[1])
    n = redraws()                                  # the screen is still up with FAILED on it
    U.cmd(r, 'ask 0 0 ERASE APPS AREA')
    check(redraws() == n + 1, 'a new question on the open screen draws it whole (it was left from the failed app)')
    U.cmd(r, 'bye')
    r.raw('TICK 50')

    def erase_asked():
        U.cmd(r, 'ask 0 0 ERASE APPS AREA')
        r.raw('TICK 50')
        r.raw('FAKE MENU')
        check(U.cmd(r, 'state')[-1] == '@up ask', 'the ERASE screen: a key sent over the link does not answer it')
        r.raw('KEY MENU')
    erase_asked()
    no(lambda: U.cmd(r, 'xclear 2'), 'changed', 'an erase of another count than the scan')
    r.raw('EXTCUT 0')
    no(lambda: U.cmd(r, 'xclear 1'), 'memory erase', 'the power gone at the erase')
    r.raw('POWER')
    check(U.scan(r)['used'] == 1, 'after it: still in use, so it can be done again')
    erase_asked()
    r.raw('EXTCUT 1')
    no(lambda: U.cmd(r, 'xclear 1'), 'memory write', 'the power gone before the mark')
    r.raw('POWER')
    x = U.scan(r)
    check(not x['ours'] and x['used'] == 0, 'after it: blank, without the mark')
    put(a)
    check('TOY' in shelf()[1] and U.scan(r)['ours'], 'the next app puts the mark in and goes in')
    r.quit()
    r = new_radio()
    r.raw('EXTXOR 180000')
    r.raw('EXTXOR 1FFFFF')
    erase_asked()
    U.cmd(r, 'xclear 2')
    check(U.scan(r)['ours'], 'erased after MENU on the ERASE screen: the area is ours')
    put(a)
    check('TOY' in shelf()[1], 'and an app goes in')
    erase_asked()
    no(lambda: U.cmd(r, 'xclear 0'), 'ours', 'an erase of an area that is ours')
    U.cmd(r, 'bye')
    r.raw('NOEXT 1')
    r.raw('POWER')
    check(shelf() == (None, {}), 'no external flash: no shelf')
    no(lambda: put(a), 'no memory', 'and nothing goes there')
    r.quit()


def auto_test(new_radio, mods, old_sum):
    """PC INSTALL: apps of the external flash over the cable without MENU, and nothing else"""
    import zlib
    r = new_radio()
    a = shelf_app(U.info(r)['api'])

    def state():
        return U.cmd(r, 'state')[-1]

    def put():
        U.cmd(r, 'xmod %X %X' % (len(a), zlib.crc32(a)))
        U.send_data(r, a)
        U.cmd(r, 'end')

    def no(line, what):
        try:
            U.cmd(r, line)
            check(False, 'PC INSTALL: %s: taken' % what)
        except U.Refused as e:
            check('press MENU' in str(e) or 'ask' in str(e), 'PC INSTALL: %s refused: %s' % (what, e))

    def ask(line):
        U.cmd(r, line)
        r.raw('TICK 50')
        return state()

    xmod = 'xmod %X %X' % (len(a), zlib.crc32(a))
    check(ask('ask 0 1 TEST') == '@up ask', 'PC INSTALL off: asked')
    no(xmod, 'off, xmod')
    U.cmd(r, 'bye')
    r.raw('AUTO 1')
    no(xmod, 'without ask')
    check(ask('ask 1 1 TEST') == '@up ask', 'PC INSTALL: the system is asked for')
    no(xmod, 'an app before that answer')
    U.cmd(r, 'bye')
    check(ask('ask 0 1 DELETE TOY') == '@up ask', 'PC INSTALL: deleting is asked for')
    U.cmd(r, 'bye')
    check(ask('ask 0 0 ERASE APPS AREA') == '@up ask', 'PC INSTALL: erasing the apps area is asked for')
    no('xclear 0', 'an erase before that answer')
    U.cmd(r, 'bye')
    r.raw('BT 1')
    check(ask('ask 0 1 TEST') == '@up ask', 'PC INSTALL: Bluetooth is asked for')
    no(xmod, 'Bluetooth')
    U.cmd(r, 'bye')
    r.raw('BT 0')
    U.cmd(r, 'ask 0 1 TEST')
    r.raw('TICK 50')
    check(state() == '@up go', 'PC INSTALL: the cable, an app: yes')
    m = mods[0]
    for line, what in (('mod %X %X %X' % (m['at'], m['size'], m['crc']), 'an app of the chip'), ('rm %X' % m['at'], 'deleting one'),
                       ('sys 100 1 %X 2 1 1 3' % old_sum, 'the system'), ('xrm 1E', 'deleting one of the external flash'), ('try', 'the write test'),
                       ('xclear 0', 'erasing the apps area')):
        no(line, what)
    r.raw('BT 1')
    no(xmod, 'Bluetooth after the yes of the cable')
    r.raw('BT 0')
    r.raw('AUTO 0')
    no(xmod, 'switched off since')
    r.raw('AUTO 2')                                # changed under a yes for apps: the system was not in the question
    no('sys 100 1 %X 2 1 1 3' % old_sum, 'the system without it in the question')
    r.raw('AUTO 1')
    put()
    r.raw('OPEN 30')
    check(any(l.startswith('OPENED SLOT') for l in r.lines), 'PC INSTALL: the app is in and opens')
    U.cmd(r, 'bye')
    check(ask('ask 1 1 TEST') == '@up ask', 'PC INSTALL: the system is still asked for after it')
    r.raw('FAKE MENU')
    check(state() == '@up ask', 'PC INSTALL: a key sent over the link does not answer it')
    r.raw('KEY MENU')
    check(state() == '@up go', "the radio's MENU does")
    r.quit()

    # APPS + SYSTEM
    r = new_radio()
    r.raw('AUTO 2')
    no(xmod, 'APPS + SYSTEM without ask')
    check(ask('ask 0 1 DELETE TOY') == '@up ask', 'APPS + SYSTEM: deleting is asked for')
    U.cmd(r, 'bye')
    check(ask('ask 0 0 ERASE APPS AREA') == '@up ask', 'APPS + SYSTEM: erasing the apps area is asked for')
    U.cmd(r, 'bye')
    r.raw('BT 1')
    check(ask('ask 1 1 TEST') == '@up ask', 'APPS + SYSTEM: Bluetooth is asked for')
    no('sys 100 1 %X 2 1 1 3' % old_sum, 'APPS + SYSTEM, Bluetooth')
    U.cmd(r, 'bye')
    r.raw('BT 0')
    check(ask('ask 1 1 TEST') == '@up go', 'APPS + SYSTEM: the cable, the system: yes')
    for line, what in (('rm %X' % m['at'], 'deleting'), ('xrm 1E', 'deleting one of the external flash'), ('try', 'the write test')):
        no(line, 'APPS + SYSTEM, ' + what)
    for line, why in (('sys 100 1 %X 2 1 9 2' % old_sum, 'not for this radio'), ('sys 100 1 1 2 1 1 2', 'not for')):
        try:
            U.cmd(r, line)
            check(False, 'APPS + SYSTEM: a wrong system: taken')
        except U.Refused as e:
            check(why in str(e), 'APPS + SYSTEM: a wrong system refused: %s' % e)
    r.raw('AUTO 1')
    no('sys 100 1 %X 2 1 1 3' % old_sum, 'APPS + SYSTEM set back to APPS')
    r.raw('BATT 10')
    r.raw('AUTO 2')
    try:
        U.cmd(r, xmod)
        check(False, 'APPS + SYSTEM: low battery: taken')
    except U.Refused as e:
        check('battery' in str(e), 'APPS + SYSTEM: low battery refused: %s' % e)
    r.quit()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--image', default=os.path.join(ROOT, 'build', 'fw', 'firmware.bin'))
    a = ap.parse_args()
    if sys.platform == 'darwin':
        print('skip: macOS has no memory at the radio\'s addresses (Windows and Linux do)')
        return 0
    d = tempfile.mkdtemp(prefix='upd-')
    exe = os.path.join(d, 'u.exe')
    src = lambda *p: os.path.join(ROOT, 'src', *p)
    subprocess.run(['gcc', '-std=gnu11', '-O1', '-Wall', '-Wextra', '-Wno-int-to-pointer-cast', '-Wno-attributes', '-DSPLIT_IMAGE=1',
                    '-DUPD_HOST=1', '-DSETTINGS_ENABLE_SAVE=1', '-DREMOTE_ENABLE=1', '-DAPP_FM_ENABLE=0', '-I', os.path.join(ROOT, 'src'),
                    os.path.join(ROOT, 'tests', 'updater_host.c'), src('app', 'updater.c'), src('app', 'scratch.c'),
                    src('module', 'loader.c'), src('module', 'shelf.c'), src('patch', 'patch.c'), '-o', exe], check=True)
    image = open(a.image, 'rb').read()
    mods = P.modules_of(image)
    old = P.system_of(image)
    out = os.path.join(d, 'flash.bin')
    new_radio = lambda: Radio(exe, a.image, out)
    quiet = lambda *x: None

    r = new_radio()
    h = U.info(r)
    check(h['sum'] == P.sector_sum(old) and h['kind'] == P.head_of(old)['kind'], 'info: the system')
    check([(m['at'], m['crc'], m['name']) for m in h['mods']] == sorted([(m['at'], m['crc'], m['name']) for m in mods],
          key=lambda t: next(x['id'] for x in mods if x['at'] == t[0])), 'info: all %d modules' % len(mods))
    check(U.update(r, image, out=quiet) is False, 'the same image: nothing to do')

    shelf_test(new_radio, mods)
    auto_test(new_radio, mods, h['sum'])

    # without a press on the radio nothing goes
    m = mods[0]
    for line in ('mod %X %X %X' % (m['at'], m['size'], m['crc']), 'rm %X' % m['at'],
                 'sys 100 1 %X 2 1 1 3' % h['sum']):
        try:
            U.cmd(r, line)
            check(False, 'refused before MENU: ' + line.split()[0])
        except U.Refused as e:
            check('ask' in str(e), 'refused before MENU: ' + line.split()[0])
    U.cmd(r, 'ask 0 1 TEST')
    r.raw('TICK 50')
    r.raw('FAKE MENU')
    check(U.cmd(r, 'state')[-1] == '@up ask', 'a key sent over the link does not count')
    r.raw('KEY EXIT')
    check(U.cmd(r, 'state')[-1] == '@up no', 'EXIT: later')
    before = r.quit()

    # a changed app, put in place; lost and damaged lines on the way
    new = bytearray(image)
    snake = next(x for x in mods if x['name'] == 'SYSTEM INFO')   # its sector to itself (HEARD shares WEATHER's)
    o = snake['at'] - P.BASE
    new[o + 80] ^= 0x55
    n = [0]

    def mangle(l):
        if l.startswith('!up d'):
            n[0] += 1
            if n[0] % 7 == 3:
                return None
            if n[0] % 13 == 6:                     # one byte lost in the middle, as on Sean's radio
                return l[:50] + l[51:]
            if n[0] % 13 == 8 and len(l) > 60:                     # one byte changed
                return l[:60] + ('A' if l[60] != 'A' else 'B') + l[61:]
            if n[0] % 11 == 5:
                return l[:-3] + '\x7f'
        return l
    r = new_radio()
    r.answer = 'MENU'
    r.mangle = mangle
    ok = U.update(r, bytes(new), want_system=False, out=quiet)
    check(ok is True, 'one changed app sent over a bad link')
    for _ in range(3):
        r.raw('TICK 400')
    check('RESTART' in r.lines, 'the radio restarts')
    after = r.quit()
    check(plain(after, snake['at'], snake['size']) == bytes(new[o:o + snake['size']]), 'its bytes are in flash')
    lo = snake['at'] - 0x01E00000 + 0x4000
    UN = P.UNIT
    check(after[:lo] == before[:lo] and after[lo + UN:] == before[lo + UN:],
          'nothing else changed, the other app of its sector neither')

    # removed
    r = new_radio()
    r.answer = 'MENU'
    U.ask(r, False, [snake], 'REMOVE', out=quiet)
    U.cmd(r, 'rm %X' % snake['at'])
    f = r.quit()
    check(f[lo:lo + UN] == b'\xFF' * UN and f[:lo] == before[:lo] and f[lo + UN:] == before[lo + UN:], 'an app removed, and only it')

    # a flash that says yes to an erase and does nothing: twice, then always
    for what, n, ok in (('twice', 2, True), ('always', 1000, False)):
        for app in [snake] + [x for x in mods if x['size'] > P.SECTOR][:1]:   # no app over a sector is left in the system since 1.0.18
            r = new_radio()
            r.answer = 'MENU'
            U.ask(r, False, [app], 'REMOVE', out=quiet)
            r.raw('BADERASE %d' % n)
            try:
                U.cmd(r, 'rm %X' % app['at'])
                done = True
            except U.Refused as e:
                done = False
                check(str(e).startswith('flash left'), '  it says so: ' + str(e))
            r.raw('BADERASE 0')
            there = any(m['at'] == app['at'] for m in U.info(r)['mods'])
            check(done is ok and there is (not ok), 'erase does nothing %s: %s %s' % (what, app['name'], 'gone' if ok else 'still in the list'))
            f = r.quit()
            if not ok:
                check(f == before, '  and the flash is as before')

    # an app in the second half of a sector, and a big one
    small = next(x for x in mods if x['size'] <= UN and x['at'] % P.SECTOR == UN)
    big = next((x for x in mods if x['size'] > P.SECTOR), None)   # none since 1.0.18: SYSTEM INFO, WEATHER and HEARD are small
    if big:
        r = new_radio()
        r.answer = 'MENU'
        U.ask(r, False, [small, big], 'TWO', out=quiet)
        U.cmd(r, 'rm %X' % small['at'])
        U.cmd(r, 'rm %X' % big['at'])
        U.put_module(r, small)
        U.put_module(r, big)
        f = r.quit()
        fo = big['at'] - 0x01E00000 + 0x4000
        check(f[:fo] == before[:fo] and plain(f, big['at'], big['size']) == big['data'], 'removed and put back: the same as before')

    # apps that are elsewhere in a new version
    a1, a2 = [x for x in mods if x['size'] <= UN][:2]
    free = [P.MODULES + k * UN for k in range(50) if not any(m['at'] <= P.MODULES + k * UN < m['at'] + m['room'] for m in mods)]
    moved = {**a1, 'at': free[0]}
    have = {'mods': [{k: m[k] for k in ('at', 'id', 'size', 'crc', 'name')} for m in mods]}
    check([x['name'] for x in U.in_the_way(have, [moved])] == [a1['name']], 'an app that moved: the old place is cleared')
    check([x['name'] for x in U.in_the_way(have, [{**a1, 'at': a2['at']}])] == [a1['name'], a2['name']], 'an app in the way is found')
    check(U.in_the_way(have, mods) == [], 'nothing in the way of the same set')
    r = new_radio()
    r.answer = 'MENU'
    U.ask(r, False, [a1], 'X', out=quiet)
    try:
        U.cmd(r, 'mod %X %X %X' % (a2['at'], a1['size'], a1['crc']))
        U.send_data(r, a1['data'], lambda a, b: None)
        U.cmd(r, 'end')
        check(False, 'refused: an app linked for another place')
    except U.Refused:
        check(True, 'refused: an app linked for another place')
    r.quit()

    # what must be refused
    r = new_radio()
    r.answer = 'MENU'
    U.ask(r, True, [snake], 'X', out=quiet)
    bad = [('outside the modules', 'mod 1E06000 400 0'), ('in the core', 'mod 1E00100 400 0'), ('in the stage', 'mod 1E6B000 400 0'),
           ('not on a unit', 'mod 1E52100 400 0'), ('a big one not on a sector', 'mod 1E52800 1000 0'), ('too big', 'mod 1E52000 4001 0'),
           ('over another app', 'mod %X 2800 0' % (mods[0]['at'])), ('remove outside', 'rm 1E06000'),
           ('for the other kind', 'sys 100 1 %X 2 1 2 4' % h['sum']), ('another layout', 'sys 100 1 %X 2 1 1 3' % h['sum']),
           ('for another system', 'sys 100 1 1234 2 1 1 4'), ('a patch too big', 'sys 37000 1 %X 2 1 1 4' % h['sum']),
           ('end of nothing', 'end')]
    for what, line in bad:
        try:
            U.cmd(r, line)
            check(False, 'refused: ' + what)
        except U.Refused:
            check(True, 'refused: ' + what)
    for what, data, crc in (('a module with a wrong CRC', snake['data'], snake['crc'] ^ 1),
                            ('a module that is none', b'\0' * 200, P.zlib.crc32(b'\0' * 200)),
                            ('a module for a newer system', snake['data'][:6] + b'\xFF\x0F' + snake['data'][8:], None)):
        try:
            U.put_module(r, {'at': snake['at'], 'size': len(data), 'crc': P.zlib.crc32(data) if crc is None else crc, 'data': data})
            check(False, 'refused: ' + what)
        except U.Refused:
            check(True, 'refused: ' + what)
    r.raw('BATT 10')
    try:
        U.cmd(r, 'mod %X %X %X' % (snake['at'], snake['size'], snake['crc']))
        check(False, 'refused: battery low')
    except U.Refused as e:
        check('battery' in str(e), 'refused: battery low')
    f = r.quit()
    check(f == before, 'nothing was written by any of it')
    # its own radio: this one gets as far as the journal, which is erased before the patch's area is looked at
    r = new_radio()
    r.answer = 'MENU'
    U.ask(r, True, [], 'TEST', out=quiet)
    r.raw('EXTXOR D0000')            # something of another maker's in the middle of the patch's area
    try:
        U.cmd(r, 'sys 100 1 %X 2 1 1 4' % h['sum'])
        check(False, 'refused: the area for the patch is in use')
    except U.Refused as x:
        check('memory' in str(x), 'refused: the area for the patch is in use (%s)' % x)
    r.raw('EXTXOR D0000')
    r.quit()

    # the system: a patch and the whole thing, checked by the copier's own check, the journal written at the end only
    nsys = bytearray(old)
    nsys[0x400:0x400] = bytes(range(48))
    nsys = bytes(nsys[:P.SYS_LEN])
    img2 = bytearray(image)
    img2[P.SYSTEM - P.BASE:P.SYSTEM_END - P.BASE] = nsys
    for what, frm in (('a patch', image), ('the whole system', None)):
        r = new_radio()
        r.answer = 'MENU'
        got = []
        try:
            U.update(r, bytes(img2), frm, only=set(), out=got.append)
        except SystemExit as e:
            # Since the app API (2026-12-04) the system packed whole is bigger than the stage. A patch against a known
            # build still fits; without one the tools ask for a full cable update. Printed, so it is not forgotten.
            check(frm is None and 'too big' in str(e), 'system, %s: KNOWN LIMIT, refused (%s)' % (what, e))
            r.quit()
            continue
        f = r.quit()
        j = 0x01E69000 - 0x01E00000 + 0x4000
        check(f[j:j + 4] == b'OUJ1', 'system, %s (%s): journal ready' % (what, got[1]))
        check(f[:j] == before[:j], '  the running system and the core untouched')
    r = new_radio()
    r.answer = 'MENU'
    U.ask(r, True, [], 'X', out=quiet)
    data, i = P.make(old, nsys)
    try:
        U.put_system(r, data, {**i, 'new': i['new'] ^ 1})
        check(False, 'refused: a patch with another result')
    except U.Refused as e:
        check('wrong result' in str(e), 'refused: a patch with another result')
    f = r.quit()
    j = 0x01E69000 - 0x01E00000 + 0x4000
    check(f[j:j + 0x1000] == b'\xFF' * 0x1000, '  no journal')

    node = shutil.which('node')
    js = os.path.join(ROOT, 'web', 'lib', 'updater.js')
    if node and os.path.exists(js):
        n2 = os.path.join(d, 'new.bin')
        open(n2, 'wb').write(bytes(img2[:o]) + bytes(new[o:o + snake['size']]) + bytes(img2[o + snake['size']:]))
        for ble in ('1', ''):
            e = subprocess.run([node, os.path.join(ROOT, 'tests', 'updater_web.mjs'), exe, a.image, out, n2], capture_output=True, text=True,
                               env={**os.environ, 'UPD_BLE': ble})
            print(e.stdout, e.stderr[-1500:])
            check(e.returncode == 0, "the web page's side" + (', several lines on their way (Bluetooth)' if ble else ''))
        f = open(out, 'rb').read()
        check(f[j:j + 4] == b'OUJ1' and plain(f, snake['at'], snake['size']) == bytes(new[o:o + snake['size']]), '  system patch and app are there')
    shutil.rmtree(d, ignore_errors=True)
    print('FAIL' if fails else 'all ok')
    return fails != 0


if __name__ == '__main__':
    sys.exit(main())
