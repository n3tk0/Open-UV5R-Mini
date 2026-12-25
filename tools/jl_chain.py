#!/usr/bin/env python3
"""The UART loader's last check after a full cable update, modelled on the PC, and a fix made from a flash dump.

After the loader has written SoC 0x4000..0x7C000 it walks the areas in flash and checks each one (loader 1.1.2,
function 0xC5A6; byte-identical in the NRF 1.1.0 and NRFB 1.0.0 loaders):

  1. the flash header at 0x1000 (key 0xFFFF) must pass its CRC;
  2. the entries after it (key 0xFFFF) are read until one is named app_dir_head; each must pass its CRC;
  3. from the address that entry names (0x4000), area entries follow one after the other: a 32-byte header (chip
     key, block key counted from 0x4000, read in 32-byte blocks aligned to that address), then length - 32 data bytes.
     The header must pass its CRC (else result 0x85); the CRC-16/XMODEM of the data, decrypted when bit 7 of header
     byte 12 is set, must equal header bytes 2-3 (else 0x88);
  4. the walk ends with success at the first entry whose 16-bit field at +14 is not 0. Otherwise the next entry
     starts right after this one's data.

In stock directories app_area_head has +14 = 0, so the walk goes on into `tone`, whose header sits in the last
bytes the cable writes (0x7BE4C on NRFB V0.05) while almost all its data was written at the factory and is never
sent. When those factory bytes don't match the header that the file brings, the result is 0x88 (docs/RE-NOTES.md,
"NRFB V0.05 loader verification").

With a dump of the radio's own flash, made before any flash, the bytes the cable writes over the tone area can be
taken from the radio itself (strategy 'own'), or the tone header can be resealed over the bytes the radio really
has ('reseal', 'reseal-last'). match_image() picks the first strategy that makes the modelled check pass and
changes nothing else: the app area, the loader and every other byte stay as they were.

This models the loader's code as read from its disassembly; it has not run on a radio.
"""
import binascii
import hashlib
import os
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from jl_ufw_unpack import jl_crypt  # noqa: E402

CHIP_KEY = 0xB50F
FLASH_SOC = 0x1000          # flash.bin[0] / the flash header
AREA_BASE = 0x4000          # app_dir_head's area: the block key counts from here
AREA_END = 0x7C000          # the cable writes AREA_BASE..AREA_END
FLASH_SIZE = 0x100000

RESULT_OK, RESULT_HEADER, RESULT_DATA = 0x00, 0x85, 0x88


def crc16(b, crc=0):
    return binascii.crc_hqx(bytes(b), crc)


# ------------------------------------------------------------------------------------------------- area cipher
def _keystream_xor(mem, lo, hi):
    """Plain bytes of mem[lo:hi] (SoC addresses >= AREA_BASE), decrypting whole 32-byte blocks as the loader does."""
    a = AREA_BASE + ((lo - AREA_BASE) & ~31)
    out = bytearray()
    while a < hi:
        rel = a - AREA_BASE
        out += jl_crypt(bytes(mem[a:a + 32]), CHIP_KEY ^ ((rel >> 2) & 0xFFFF))
        a += 32
    s = lo - (AREA_BASE + ((lo - AREA_BASE) & ~31))
    return bytes(out[s:s + hi - lo])


def area_read(mem, lo, n):
    return _keystream_xor(mem, lo, lo + n)


def area_write(mem, lo, plain):
    """Encrypt plain into mem at lo (any alignment): cipher = old cipher ^ old plain ^ new plain."""
    old = _keystream_xor(mem, lo, lo + len(plain))
    for i, (o, p) in enumerate(zip(old, plain)):
        mem[lo + i] ^= o ^ p


def header_ok(h):
    """The loader's header check (0xAC4E): CRC of bytes 2..31 in bytes 0..1; a CRC of 0 also needs a data CRC."""
    c = crc16(h[2:32])
    if c != struct.unpack_from('<H', h, 0)[0]:
        return False
    return c != 0 or struct.unpack_from('<H', h, 2)[0] != 0


def seal_header(h):
    h = bytearray(h)
    struct.pack_into('<H', h, 0, crc16(h[2:32]))
    return bytes(h)


def name_of(h):
    return bytes(h[16:32]).split(b'\0')[0].split(b'\xff')[0].decode('latin1', 'replace')


# ------------------------------------------------------------------------------------------------------ the walk
def verify_chain(mem, max_entries=64):
    """The loader's walk over a full flash image (1 MiB, SoC addresses).

    Returns {'ok', 'code', 'why', 'entries': [{addr, name, length, attr, last, header_ok, data_ok, crc, calc}],
    'dir': app_dir_head's area address}. code is 0x00, 0x85 or 0x88; None when the walk can't even start."""
    res = {'ok': False, 'code': None, 'why': '', 'entries': [], 'dir': None}
    if len(mem) < FLASH_SIZE:
        mem = bytes(mem) + b'\xFF' * (FLASH_SIZE - len(mem))
    fh = jl_crypt(bytes(mem[FLASH_SOC:FLASH_SOC + 32]))
    if not header_ok(fh):
        res.update(code=RESULT_HEADER, why='flash header at 0x%X fails its CRC' % FLASH_SOC)
        return res
    a = FLASH_SOC + 32
    for _ in range(max_entries):
        e = jl_crypt(bytes(mem[a:a + 32]))
        if not header_ok(e):
            res.update(code=RESULT_HEADER, why='flash directory entry at 0x%X fails its CRC' % a)
            return res
        if bytes(e[16:29]) == b'app_dir_head\0':
            break
        a += 32
    else:
        res.update(why='no app_dir_head in the flash directory')
        return res
    a = FLASH_SOC + struct.unpack_from('<I', e, 4)[0]
    res['dir'] = a
    for _ in range(max_entries):
        if a + 32 > FLASH_SIZE:
            res.update(code=RESULT_HEADER, why='walk ran off the end of the flash')
            return res
        h = area_read(mem, a, 32)
        ent = {'addr': a, 'name': name_of(h), 'length': struct.unpack_from('<I', h, 8)[0], 'attr': h[12],
               'last': struct.unpack_from('<H', h, 14)[0], 'header_ok': header_ok(h), 'data_ok': None,
               'crc': struct.unpack_from('<H', h, 2)[0], 'calc': None}
        res['entries'].append(ent)
        if not ent['header_ok']:
            res.update(code=RESULT_HEADER, why='area header at 0x%X fails its CRC' % a)
            return res
        n = ent['length'] - 32
        if n < 0 or a + 32 + n > FLASH_SIZE:
            res.update(code=RESULT_DATA, why='area at 0x%X claims %d bytes, past the end of the flash'
                       % (a, ent['length']))
            ent['data_ok'] = False
            return res
        data = area_read(mem, a + 32, n) if h[12] & 0x80 else bytes(mem[a + 32:a + 32 + n])
        ent['calc'] = crc16(data)
        ent['data_ok'] = ent['calc'] == ent['crc']
        if not ent['data_ok']:
            res.update(code=RESULT_DATA, why='data CRC of %s at 0x%X: flash has %04X, header says %04X'
                       % (ent['name'] or '?', a, ent['calc'], ent['crc']))
            return res
        if ent['last']:
            res.update(ok=True, code=RESULT_OK, why='all areas up to %s check out' % (ent['name'] or '?'))
            return res
        a += ent['length']
    res.update(why='more than %d areas without an end mark' % max_entries)
    return res


# ------------------------------------------------------------------------------------------------- image + dump
def ufw_flash(img):
    """(offset of flash.bin in the .ufw, its length, record index)."""
    hdr = jl_crypt(bytes(img[:0x40]))
    for i in range(struct.unpack_from('<H', hdr, 8)[0]):
        r = jl_crypt(bytes(img[0x40 + 0x50 * i:0x90 + 0x50 * i]))
        if r[0x40:].split(b'\0')[0] == b'flash.bin':
            off, ln = struct.unpack_from('<II', r, 8)
            return off, ln, i
    raise ValueError('no flash.bin in the .ufw')


def refresh_ufw_crcs(img):
    """Recompute flash.bin's record CRC and the .ufw header CRCs (tools/ufwpatch.py _refresh_crcs)."""
    hdr = bytearray(jl_crypt(bytes(img[:0x40])))
    n = struct.unpack_from('<H', hdr, 8)[0]
    for i in range(n):
        o = 0x40 + 0x50 * i
        r = bytearray(jl_crypt(bytes(img[o:o + 0x50])))
        if r[0x40:].split(b'\0')[0] == b'flash.bin':
            off, ln = struct.unpack_from('<II', r, 8)
            struct.pack_into('<H', r, 4, crc16(img[off:off + ln]))
            img[o:o + 0x50] = jl_crypt(bytes(r))
    struct.pack_into('<H', hdr, 2, crc16(img[0x40:0x40 + 0x50 * n]))
    struct.pack_into('<H', hdr, 0, crc16(hdr[2:0x40]))
    img[:0x40] = jl_crypt(bytes(hdr))


def image_mem(img):
    """The flash as the .ufw's flash.bin would leave it on a blank chip (1 MiB, SoC addresses)."""
    off, ln, _ = ufw_flash(img)
    mem = bytearray(b'\xFF' * FLASH_SIZE)
    mem[FLASH_SOC:FLASH_SOC + ln] = img[off:off + ln]
    return mem


def after_cable(dump, img):
    """What the radio's flash holds after a full cable update with img: the dump, with AREA_BASE..the end of
    flash.bin replaced (that is what the loader erases and writes)."""
    off, ln, _ = ufw_flash(img)
    mem = bytearray(dump)
    end = FLASH_SOC + ln
    mem[AREA_BASE:end] = img[off + AREA_BASE - FLASH_SOC:off + ln]
    return mem


def first_after_dir_head(mem):
    """The area after the first one (app_area_head) in mem's own chain: (address, header) or None."""
    r = verify_chain(mem)
    if not r['entries']:
        return None
    e = r['entries'][0]
    a = e['addr'] + e['length']
    return a, area_read(mem, a, 32)


def check_dump(dump):
    """[(level, text)] about the dump itself: size, two identical reads are the caller's business."""
    out = []
    if len(dump) != FLASH_SIZE:
        out.append(('bad', 'the dump is %d bytes, a full read is 1 048 576' % len(dump)))
        return out
    if dump[FLASH_SOC:FLASH_SOC + 32] == b'\xFF' * 32:
        out.append(('bad', 'blank at 0x1000: not a read of this chip, or the read failed'))
    if len(set(dump[:0x1000])) == 1 and len(set(dump)) == 1:
        out.append(('bad', 'every byte is the same: the read failed'))
    return out


def analyze(dump, stock_flash=None):
    """A report on a dump. stock_flash: the stock .ufw's flash.bin, to tell whether the radio had been flashed.

    Returns {'size_ok', 'problems', 'chain', 'stock_same', 'stock_diff_at', 'tail_same', 'tone_addr'}."""
    rep = {'problems': check_dump(dump), 'chain': None, 'stock_same': None, 'stock_diff_at': None,
           'tail_same': None, 'tone_addr': None}
    rep['size_ok'] = len(dump) == FLASH_SIZE
    if not rep['size_ok']:
        return rep
    rep['chain'] = verify_chain(dump)
    if len(rep['chain']['entries']) >= 2:
        rep['tone_addr'] = rep['chain']['entries'][1]['addr']
    elif rep['chain']['entries']:
        e = rep['chain']['entries'][0]
        rep['tone_addr'] = e['addr'] + e['length']
    if stock_flash is not None:
        # up to the header after the app: the firmware itself; from there to 0x7C000: the bytes over the tone area,
        # which on an affected radio differ from the file even before any flash
        n = min(len(stock_flash), AREA_END - FLASH_SOC)
        cut = n if rep['tone_addr'] is None else min(n, max(0, rep['tone_addr'] - FLASH_SOC))
        got = dump[FLASH_SOC:FLASH_SOC + n]
        rep['stock_same'] = got[:cut] == stock_flash[:cut]
        if not rep['stock_same']:
            rep['stock_diff_at'] = FLASH_SOC + next(i for i in range(cut) if got[i] != stock_flash[i])
        rep['tail_same'] = got[cut:n] == stock_flash[cut:n]
    return rep


def _with_tail(img, tail_at, tail):
    """img with flash bytes from SoC tail_at replaced by tail, CRCs of the container refreshed."""
    out = bytearray(img)
    off, ln, _ = ufw_flash(out)
    p = off + tail_at - FLASH_SOC
    assert tail_at >= AREA_BASE and tail_at + len(tail) <= FLASH_SOC + ln
    out[p:p + len(tail)] = tail
    refresh_ufw_crcs(out)
    return bytes(out)


def allowed_changes(img, tail_at):
    """Byte positions of the .ufw that a matched image may change: its header CRCs, flash.bin's record CRC and the
    flash from tail_at to the end of flash.bin."""
    off, ln, i = ufw_flash(img)
    rec = 0x40 + 0x50 * i + 4
    return {0, 1, 2, 3, rec, rec + 1}, (off + tail_at - FLASH_SOC, off + ln)


STRATEGIES = {
    'none': "the ordinary file already passes the loader's check on this radio: nothing to change",
    'own': "the bytes the cable writes over the tone area are the radio's own from the dump: the tone header and "
           "the data after it are exactly as the factory left them",
    'reseal': "the tone header gets the CRC of the data this radio really has; everything after it stays as the "
              "factory left it",
    'reseal-last': "the tone header gets the CRC of the data this radio really has and is marked as the last area, "
                   "so the loader stops after it (the areas after it on this radio don't check out)",
}


def match_image(img, dump):
    """Make img pass the loader's check on the radio the dump came from.

    Returns {'ok', 'strategy', 'image', 'tail_at', 'ordinary': chain of the unchanged img, 'result': chain of the
    returned image, 'tried': [(strategy, chain)], 'why'}. image is img itself for 'none' and None when no strategy
    works. Only bytes from the tone header to the end of flash.bin (and the .ufw's own CRCs) can change."""
    out = {'ok': False, 'strategy': None, 'image': None, 'tail_at': None, 'tried': [], 'why': ''}
    if len(dump) != FLASH_SIZE:
        out['why'] = 'the dump is not 1 MiB'
        return out
    off, ln, _ = ufw_flash(img)
    end = FLASH_SOC + ln
    sim = after_cable(dump, img)
    out['ordinary'] = verify_chain(sim)
    out['tried'].append(('none', out['ordinary']))
    if out['ordinary']['ok']:
        out.update(ok=True, strategy='none', image=bytes(img), result=out['ordinary'])
        return out
    nxt = first_after_dir_head(image_mem(img))
    if nxt is None:
        out['why'] = "the image's own app area does not check out"
        return out
    tail_at, file_head = nxt
    out['tail_at'] = tail_at
    if not (AREA_BASE < tail_at and tail_at + 32 <= end):
        out['why'] = 'the area after the app is not inside what the cable writes (0x%X)' % tail_at
        return out
    if out['ordinary']['entries'][:1] and not out['ordinary']['entries'][0]['data_ok']:
        out['why'] = 'the app area itself fails: this is not the tone area problem'
        return out

    def attempt(name, tail):
        cand = _with_tail(img, tail_at, tail)
        chain = verify_chain(after_cable(dump, cand))
        out['tried'].append((name, chain))
        if chain['ok']:
            out.update(ok=True, strategy=name, image=cand, result=chain)
        return chain['ok']

    dump_chain = verify_chain(dump)
    dump_has_head = any(e['addr'] == tail_at and e['header_ok'] for e in dump_chain['entries'])
    if not dump_has_head:
        h = area_read(dump, tail_at, 32)
        dump_has_head = header_ok(h)
    own = bytes(dump[tail_at:end])
    if dump_has_head and attempt('own', own):
        return out

    # reseal: the header the radio had (or the file's), its data CRC over what will really be in flash
    base_tail = own if dump_has_head else bytes(img[off + tail_at - FLASH_SOC:off + ln])
    work = after_cable(dump, _with_tail(img, tail_at, base_tail))
    h = bytearray(area_read(work, tail_at, 32))
    length = struct.unpack_from('<I', h, 8)[0]
    if length < 32 or tail_at + length > FLASH_SIZE:
        out['why'] = 'the tone header names an impossible length (%d)' % length
        return out
    n = length - 32
    data = area_read(work, tail_at + 32, n) if h[12] & 0x80 else bytes(work[tail_at + 32:tail_at + 32 + n])
    for name, last in (('reseal', None), ('reseal-last', 1)):
        hh = bytearray(h)
        struct.pack_into('<H', hh, 2, crc16(data))
        if last is not None:
            struct.pack_into('<H', hh, 14, last)
        hh = seal_header(hh)
        m = bytearray(work)
        area_write(m, tail_at, hh)
        if attempt(name, bytes(m[tail_at:end])):
            return out
    out['why'] = 'no strategy passes: ' + out['tried'][-1][1]['why']
    return out


def verify_matched(img, matched, tail_at):
    """True when matched differs from img only where allowed_changes() allows."""
    if len(img) != len(matched):
        return False
    single, (lo, hi) = allowed_changes(img, tail_at)
    return all(a == b or i in single or lo <= i < hi for i, (a, b) in enumerate(zip(img, matched)))


def sha256(b):
    return hashlib.sha256(bytes(b)).hexdigest()
