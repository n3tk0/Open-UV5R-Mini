#!/usr/bin/env python3
"""Update a running Open-UV5R-Mini radio without PTT-A + = (docs/PATCH-UPDATE.md): single apps, or the system as a patch.

    python tools/radio_update.py info  --port COM5
    python tools/radio_update.py look  --port COM5      # the flash, and what it and the app list disagree about
    python tools/radio_update.py try   --port COM5      # write two unused sectors; `look` after a restart shows if it stayed
    python tools/radio_update.py apps  --port COM5 --image build/fw/firmware.bin [--only SNAKE,APRS]
    python tools/radio_update.py system --port COM5 --image build/fw/firmware.bin --from OLD.bin
    python tools/radio_update.py all   --port COM5 --image build/fw/firmware.bin [--from OLD.bin]
    python tools/radio_update.py remove --port COM5 SNAKE
    python tools/radio_update.py scan  --port COM5      # the apps area of the external flash: ours, or what is in it
    python tools/radio_update.py save  --port COM5 FILE # a copy of the sectors in use, when it isn't ours (read only)
    python tools/radio_update.py clear --port COM5      # ERASES the apps area when it isn't ours: warns, asks, then MENU

The radio asks on its screen first: press MENU on it. --from is the firmware.bin the radio runs now: the patch is then a
few KB; without it the whole system is sent (about 130 KB). The radio must run a build with patches (1.1 on); the first
one goes on with a full cable update. The same link as radiomon.py: stop that first. Over Bluetooth: tools/ble_serial.py
and --port socket://localhost:PORT.
"""
import argparse
import base64
import sys
import time
import zlib

import mkpatch as P

CHUNK = 96                 # bytes of data a line
WINDOW = 1          # one line at a time: the radio's cable driver can lose a byte that comes while it answers


class Refused(Exception):
    pass


class Link:
    """send(line) and recv(timeout) -> line or None; lines starting with @."""

    def __init__(self, port):
        import serial
        self.s = serial.serial_for_url(port, 115200, timeout=0.05)
        self.buf = b''

    def send(self, line):
        self.s.write((line + '\r\n').encode())

    def recv(self, timeout):
        end = time.time() + timeout
        while True:
            i = self.buf.find(b'\n')
            if i >= 0:
                l, self.buf = self.buf[:i].strip().decode('latin1'), self.buf[i + 1:]
                if l.startswith('@'):
                    return l
                continue
            if time.time() > end:
                return None
            self.buf += self.s.read(256)


def cmd(link, line, timeout=3.0, tries=2):
    """The answer's lines (without @ok). Refused on @err."""
    for _ in range(tries):
        link.send('!up ' + line)
        out = []
        while True:
            l = link.recv(timeout)
            if l is None:
                break
            if l == '@ok':
                return out
            if l.startswith('@err'):
                raise Refused(out[-1][4:] if out and out[-1].startswith('@up ') else l)
            out.append(l)
    raise Refused('no answer')


def info(link):
    d = {'mods': []}
    for l in cmd(link, 'info', 5.0):
        w = l.split()
        if w[0] == '@sys':
            for kv in w[1:]:
                k, v = kv.split('=', 1)
                d[k] = v if k == 'build' else int(v, 10 if k == 'batt' else 16)
        elif w[0] == '@mod':
            d['mods'].append({'at': int(w[1], 16), 'id': int(w[2], 16), 'size': int(w[3], 16), 'crc': int(w[4], 16),
                              'name': ' '.join(w[5:]), 'ver': 0})
        elif w[0] == '@ver' and d['mods']:
            d['mods'][-1]['ver'] = int(w[2], 16)
    if 'sum' not in d:
        raise Refused('this radio has no patch updates: do a full cable update first')
    return d


def send_data(link, data, progress=lambda a, b: None):
    """Lines ahead of their answers; after a lost one, again from where the radio says."""
    off = acked = 0
    pending = []                                   # the end of each line on its way
    quiet = 0
    while acked < len(data):
        while off < len(data) and len(pending) < WINDOW:
            piece = data[off:off + CHUNK]
            link.send('!up d %X %s=%04X' % (off, base64.b64encode(piece).decode().rstrip('='), zlib.crc32(piece) & 0xFFFF))
            off += len(piece)
            pending.append(off)
        l = link.recv(2.0)
        if l == '@ok':
            acked = pending.pop(0) if pending else acked
            quiet = 0
            progress(acked, len(data))
        elif l and l.startswith('@up want '):
            want = int(l[9:], 16)
            while link.recv(0.3) is not None:      # the answers to what was sent after it
                pass
            off = acked = want
            pending = []
        elif l and l.startswith('@up '):
            raise Refused(l[4:])
        elif l is None:
            quiet += 1
            if quiet > 5:
                raise Refused('no answer')
            off = acked
            pending = []


def ask(link, system, mods, label, wait=120.0, out=print, note=None):
    cmd(link, 'ask %X %X %s' % (1 if system else 0, len(mods), label))
    if mods or note:
        try:
            cmd(link, 'note ' + (note or 'APPS: ' + ', '.join(m['name'] for m in mods))[:150])
        except Refused:
            pass                                   # a build from before notes
    out('Press MENU on the radio.')
    end = time.time() + wait
    while time.time() < end:
        st = cmd(link, 'state')
        if st and st[-1] == '@up go':
            return
        if st and st[-1] == '@up no':
            raise Refused('LATER was chosen on the radio')
        time.sleep(0.4)
    cmd(link, 'bye')
    raise Refused('nobody pressed MENU')


APPS_LO, SECTOR = 0x100000, 0x1000
XLINES = 16                # lines of 96 bytes an xread asks for (the radio gives 16 at most)
CLEAR_WARNING = """
WARNING: this ERASES the apps area of the radio's external flash (0x100000-0x1FFFFF, 1 MB) for good.

The radio has data there that Open did not write, so it will not install apps there. Most likely another firmware that
was on this radio left it (its own apps or settings). On a radio nobody has looked at, it could also be data the stock
firmware needs: then going back to stock may lose a feature, and nothing but a copy brings it back.

- Every sector in use there is erased: %d of 256.
- The channels, settings and RF calibration are elsewhere in the flash and are not touched.
- It cannot be undone. Keep a copy first: python tools/radio_update.py save --port PORT FILE
"""


def scan(link):
    """The apps area: {'ours': True}, or {'ours': False, 'used': n, 'sectors': [addresses in use]}."""
    out = cmd(link, 'xscan', 30.0)
    if '@xscan ours' in out:
        return {'ours': True}
    used = next(int(l.split('=')[1], 16) for l in out if l.startswith('@xscan used='))
    bits = bytes.fromhex(next(l[6:] for l in out if l.startswith('@xmap ')))
    sectors = [APPS_LO + i * SECTOR for i in range(256) if bits[i // 8] & (0x80 >> (i % 8))]
    return {'ours': False, 'used': used, 'sectors': sectors}


def save_area(link, sectors, progress=lambda a, b: None):
    """A 1 MB image of the apps area: the sectors in use read from the radio, the rest 0xFF."""
    img = bytearray(b'\xff' * (256 * SECTOR))
    for k, s in enumerate(sectors):
        a = s
        while a < s + SECTOR:
            for l in cmd(link, 'xread %X %X' % (a, XLINES), 10.0):
                if l.startswith('@xr '):
                    at, data = l[4:].split(' ', 1)
                    b = base64.b64decode(data + '=' * (-len(data) % 4))
                    o = int(at, 16) - APPS_LO
                    img[o:o + len(b)] = b[:len(img) - o]
            a += XLINES * 96
        progress(k + 1, len(sectors))
    return bytes(img)


def clear_area(link, used, confirm=input, out=print):
    """Erase the apps area after the warning, a typed ERASE, and MENU on the radio's ERASE screen."""
    out(CLEAR_WARNING % used)
    if confirm('Type ERASE to go on: ').strip() != 'ERASE':
        raise Refused('nothing erased')
    ask(link, False, [], 'ERASE APPS AREA', out=out,
        note='Channels and settings are kept.')
    cmd(link, 'xclear %X' % used, 60.0, 1)
    cmd(link, 'done')


def put_module(link, m, progress=lambda a, b: None):
    cmd(link, 'mod %X %X %X' % (m['at'], m['size'], m['crc']))
    send_data(link, m['data'], progress)
    cmd(link, 'end', 8.0, 1)


def put_system(link, data, i, progress=lambda a, b: None):
    cmd(link, 'sys %X %X %X %X %X %X %X' % (i['len'], i['crc'], i['old'], i['new'], i['steps'], i['kind'], i['layout']), 15.0, 1)
    send_data(link, data, progress)
    cmd(link, 'end', 60.0, 1)


def plan(have, image, only=None):
    """What differs: (the modules to send, whether the system does)."""
    old = {m['at']: m for m in have['mods']}
    mods = [m for m in P.modules_of(image) if (only is None or m['name'].upper() in only)
            and (m['at'] not in old or old[m['at']]['crc'] != m['crc'])]
    return mods, P.sector_sum(P.system_of(image)) != have['sum']


def room(size):
    """The flash an app of this size takes: 2 KB, or whole 4 KB sectors."""
    return P.UNIT if size <= P.UNIT else -(-size // P.SECTOR) * P.SECTOR


def in_the_way(have, mods):
    """Apps of the radio that must go first: the same app at another place, or one where a new one goes."""
    return [x for x in have['mods'] if any(
        m['at'] != x['at'] if m['id'] == x['id'] else m['at'] < x['at'] + room(x['size']) and x['at'] < m['at'] + m['room'] for m in mods)]


def update(link, image, old_image=None, want_system=True, only=None, out=print, progress=lambda a, b: None):
    have = info(link)
    new = P.system_of(image)
    h = P.head_of(new)
    if h['kind'] != have['kind']:
        raise Refused('this image is for the other kind of radio (NRF / NRFB)')
    if h['layout'] != have['layout']:
        raise Refused('another flash layout: do a full cable update')
    mods, differs = plan(have, image, only)
    system = want_system and differs
    api = have['api'] if not system else h['api']
    for m in mods:
        if m['api'] >> 16 != api >> 16 or (m['api'] & 0xFFFF) > (api & 0xFFFF):
            raise Refused('%s needs a newer system: update the system too' % m['name'])
    way = in_the_way(have, mods)
    for x in way:
        if not any(m['id'] == x['id'] for m in mods):
            raise Refused('%s is in the way: remove it first' % x['name'])
    if not mods and not system:
        out('Up to date.')
        return False
    ask(link, system, mods, h['build'][:20], out=out)
    if system:
        old = P.system_of(old_image) if old_image else None
        if old and P.sector_sum(old) == have['sum']:
            data, i = P.make(old, new)
        else:
            if old:                            # --from is not what this radio runs: say so, or only the size is seen
                out('--from is not the system this radio runs (%08X in the file, %08X in the radio): sending the whole '
                    'system' % (P.sector_sum(old), have['sum']))
            data, i = P.make(bytes(b ^ 1 if k % P.SECTOR >= 64 else b for k, b in enumerate(new)), new, True)
            i['old'] = have['sum']
        out('System: %d bytes' % len(data))
        put_system(link, data, i, progress)
    for x in way:
        cmd(link, 'rm %X' % x['at'])         # it comes back at its new place
    for m in mods:
        out('%s: %d bytes' % (m['name'], m['size']))
        put_module(link, m, progress)
    cmd(link, 'done')
    out('Done: the radio restarts.')
    return True


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('what', choices=('info', 'look', 'try', 'apps', 'system', 'all', 'remove', 'scan', 'save', 'clear'))
    ap.add_argument('names', nargs='*')
    ap.add_argument('--port', required=True)
    ap.add_argument('--image')
    ap.add_argument('--from', dest='old')
    ap.add_argument('--only')
    a = ap.parse_args()
    try:
        link = Link(a.port)
        if a.what == 'info':
            h = info(link)
            print('system %s, sum %08X, api %d.%d, battery %d %%' % (h['build'], h['sum'], h['api'] >> 16, h['api'] & 0xFFFF, h['batt']))
            for m in h['mods']:
                print('%08X  id %2d  %5d bytes  %08X  %-12s %s' % (m['at'], m['id'], m['size'], m['crc'], m['name'],
                                                                   'V%d.%d' % (m['ver'] >> 8, m['ver'] & 255) if m['ver'] else ''))
            return 0
        if a.what in ('scan', 'save', 'clear'):
            x = scan(link)
            if x['ours']:
                print('The apps area is Open\'s: nothing to clear.')
                return 0
            print('The apps area holds data Open did not write: %d of 256 sectors in use.' % x['used'])
            if x['sectors']:
                print('  ' + ' '.join('%06X' % s for s in x['sectors']))
            if a.what == 'save':
                if not a.names:
                    raise Refused('save needs a file name')
                show = lambda k, n: print('\r  %d of %d sectors' % (k, n), end='\n' if k == n else '', flush=True)
                open(a.names[0], 'wb').write(save_area(link, x['sectors'], show))
                print('written', a.names[0])
            if a.what == 'clear':
                if not x['used']:
                    print('It is blank: the next app installed puts the mark in.')
                    return 0
                clear_area(link, x['used'])
                print('Erased: apps can be installed now.')
            return 0
        if a.what in ('remove', 'try') and info(link)['layout'] < 3:      # layouts 1 and 2 wrote 4 KB too low
            raise Refused('this radio needs one full flash first')
        if a.what in ('look', 'try'):
            if a.what == 'try':                        # writes the two unused sectors, after MENU on the radio
                ask(link, False, [], 'FLASH TEST')
            for l in cmd(link, a.what, 30.0):
                print(l)
            return 0
        if a.what == 'remove':
            h = info(link)
            want = [m for m in h['mods'] if m['name'].upper() in [n.upper() for n in a.names]]
            if not want:
                raise Refused('no such app in the radio')
            ask(link, False, want, 'DELETE ' + (want[0]['name'] if len(want) == 1 else 'APPS'))
            for m in want:
                cmd(link, 'rm %X' % m['at'])
            cmd(link, 'done')
            return 0
        if not a.image:
            raise Refused('--image is needed')
        show = lambda x, n: print('\r  %3d %%' % (100 * x // n), end='\n' if x == n else '', flush=True)
        update(link, open(a.image, 'rb').read(), open(a.old, 'rb').read() if a.old else None, a.what != 'apps',
               {n.strip().upper() for n in a.only.split(',')} if a.only else (set() if a.what == 'system' else None), progress=show)
        return 0
    except Refused as e:
        print('Not done:', e)
        return 1


if __name__ == '__main__':
    sys.exit(main())
