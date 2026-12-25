#!/usr/bin/env python3
"""src/module/modules.def -> src/module/api.S, api.ld, vars.ld, modules.mk, image.ld, abi.h and modules.h.

    python tools/mkapi.py            write them
    python tools/mkapi.py --check    fail when they are out of date, or when an app's API entry moved (make check)
    python tools/mkapi.py --same     an app's source changed, but nothing people need an update for: keep its version
    python tools/mkapi.py --release  what this build promises the apps goes into tools/api.baseline (a release step)

--tables LIST is for tests/api_baseline_host.py only: it narrows the feature tables the tool sees, so a baseline that
records one the build does not have can be tried. It is not a release option.

src/module/appver.txt keeps each app's version with a checksum of its source: when the source changes and the version
doesn't, both commands above say so.

The system has one jump per function at a fixed address, so a module built against any system runs on every system
with the same major number and enough functions (docs/PATCH-UPDATE.md).

tools/api.baseline is what the last release promised: every function and variable it exported, in order, and every
app slot. --check fails when one of them moves, is renamed, resized or removed; adding at the end passes and is
recorded by --release. Nothing else may write it. src/module/abi.h asserts the layout of what an app can see.
"""
import os
import re
import sys
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DIR = os.path.join(ROOT, 'src', 'module')
BASELINE = os.path.join(ROOT, 'tools', 'api.baseline')
API_FN, API_FN_END = 0x01E06080, 0x01E06800    # 4 bytes each: room for 480
VARS, VARS_LEN = 0x00014000, 0x200             # the start of the system's .data
MODS, MODS_END = 0x01E52000, 0x01E69000
RUN, RUN_END = 0x01E56000, 0x01E5A000          # the run slot (module/shelf.h): between the small ones and the big ones
UNIT = 0x800
RAM, RAM_SHARED, RAM_END = 0x0002A900, 0x600, 0x0002BDC0
FLAGS = {'radio': 0, 'bt': 1, 'hidden': 2, 'mode': 64}   # mode: a radio app that offers a mode for MODULATION (map.h MOD_F_MODE)
NOTE = 'made by tools/mkapi.py from modules.def: do not edit'

# What an app sees of the system's memory. Each struct's size and its fields' offsets, as the modules' compiler lays
# them out (pi32v2: 4-byte pointers). abi.h asserts them, so a field added, moved or resized stops the build rather
# than reaching a radio. Raise major when one changes (docs/MAKE-APPS.md).
ABI = [
    ('Vfo_t', 'radio/radio.h', 28,
     [('freq', 0), ('step', 4), ('squelch', 5), ('volume', 6), ('narrow', 7), ('mod', 8), ('rx_tone', 12),
      ('tx_tone', 14), ('power', 16), ('tx_freq', 20), ('rx_only', 24), ('ptt_id', 25), ('wfm', 26)]),
    ('Channel_t', 'store/channels.h', 36,
     [('rx', 0), ('tx', 4), ('rx_tone', 8), ('tx_tone', 10), ('low_power', 12), ('narrow', 13), ('scan', 14),
      ('ptt_id', 15), ('has_ext', 16), ('mode', 17), ('mod', 18), ('step', 19), ('squelch', 20), ('name', 21),
      ('mode_idx', 34)]),
    ('BtLeStats_t', 'platform/jl_sdk/bt_le.h', 136,
     [('step', 0), ('last_event', 1), ('last_sub', 2), ('starts', 4), ('events', 8), ('msgs', 12),
      ('msgs_other', 16), ('conns', 20), ('acl_in', 24), ('acl_out', 28), ('acl_dropped', 32), ('log_n', 36),
      ('log', 40)]),
    ('ModHead_t', 'module/map.h', 64,
     [('magic', 0), ('api_major', 4), ('api_count', 6), ('def', 8), ('size', 12), ('data_load', 16),
      ('data_start', 20), ('data_end', 24), ('bss_end', 28), ('id', 32), ('flags', 33), ('units', 34), ('zero', 35),
      ('layout', 36), ('ver', 40), ('relocs', 42), ('modes', 44)]),
    ('Reception_t', 'app/apps.h', 16, [('freq', 0), ('end', 4), ('len_ms', 8), ('ch', 12), ('side', 14)]),
    ('AppTimer_t', 'app/apps.h', 16, [('from', 0), ('sum', 4), ('total', 8), ('on', 12), ('again', 13)]),
    ('AppDef_t', 'app/apps.h', 32,
     [('name', 0), ('enter', 4), ('key', 8), ('tick', 12), ('leave', 16), ('ptt_tunes', 20), ('ptt_stays', 21),
      ('help', 24), ('busy', 28)]),
    ('InputFeature_t', 'app/input.h', 20,
     [('size', 0), ('rev', 2), ('down', 4), ('edges', 8), ('claim', 12), ('release', 16)]),
    ('InputEdge_t', 'app/input.h', 8, [('contact', 0), ('down', 1), ('ms', 4)]),
    ('SerialFeature_t', 'app/serial.h', 20,
     [('size', 0), ('rev', 2), ('claim', 4), ('read', 8), ('write', 12), ('release', 16)]),
    ('IoFeature_t', 'app/io.h', 32,
     [('size', 0), ('rev', 2), ('pin_claim', 4), ('pin_read', 8), ('pin_write', 12), ('pin_release', 16),
      ('analog_stream', 20), ('analog_read', 24), ('analog_stop', 28)]),
    ('PerfFeature_t', 'app/io.h', 12, [('size', 0), ('rev', 2), ('set', 4), ('level', 8)]),
    ('RfFeature_t', 'app/rf.h', 40,
     [('size', 0), ('rev', 2), ('request', 4), ('prepare', 8), ('key', 12), ('release', 16), ('session', 20),
      ('overlay', 24), ('sidetone', 28), ('cancel', 32), ('why', 36)]),
    ('StorageFeature_t', 'app/appdata.h', 16, [('size', 0), ('rev', 2), ('load', 4), ('save', 8), ('capacity', 12)]),
    ('LightFeature_t', 'app/light.h', 20,
     [('size', 0), ('rev', 2), ('flashlight', 4), ('backlight', 8), ('led', 12), ('level', 16)]),
    ('LaunchFeature_t', 'app/launch.h', 12, [('size', 0), ('rev', 2), ('open', 4), ('read', 8)]),
    ('MemoryFeature_t', 'app/memory.h', 12, [('size', 0), ('rev', 2), ('save', 4), ('remove', 8)]),
    ('ZoneFeature_t', 'app/zone.h', 12, [('size', 0), ('rev', 2), ('get', 4), ('set', 8)]),
    ('SetRow_t', 'app/menu.h', 52,
     [('name', 0), ('value', 4), ('kind', 8), ('a', 12), ('b', 16), ('buf', 20)]),
    ('MenuFeature_t', 'app/menu.h', 52,
     [('size', 0), ('rev', 2), ('sections', 4), ('row', 8), ('get', 12), ('option', 16), ('put', 20), ('scan', 24),
      ('scanning', 28), ('is_home', 32), ('keylock', 36), ('monitor', 40), ('open', 44), ('dtmf', 48)]),
    ('ThemeFeature_t', 'ui/theme.h', 36,
     [('size', 0), ('rev', 2), ('get', 4), ('set', 8), ('reset', 12), ('font_get', 16), ('font_set', 20),
      ('font_info', 24), ('sysfont_get', 28), ('sysfont_set', 32)]),
    ('ModRow_t', 'module/loader.h', 16,
     [('def', 0), ('name', 4), ('ver', 8), ('size', 10), ('id', 12), ('flags', 13), ('shelf', 14)]),
    ('TextEntry_t', 'ui/textentry.h', 16,
     [('buf', 0), ('max', 4), ('len', 5), ('kind', 6), ('numbers', 7), ('tap_key', 8), ('tap_i', 9), ('tap_ms', 12)]),
    ('BtRaw_t', 'bt/bt.h', 24,
     [('acl', 0), ('adv', 4), ('adv_len', 8), ('addr', 9), ('links', 10), ('ver', 11), ('spare', 12), ('evt', 16),
      ('own', 20)]),
]
ABI_VARS = [('Vfo_t', 'gVfo'), ('BtLeStats_t', 'gBtLe'), ('BtRaw_t', 'gBtRaw')]   # the var it goes in (modules.def)
# Feature tables an app reads through SYS_Feature: baseline name, id, the ABI struct. Their members and size are
# pinned in abi.h for the build, and recorded in api.baseline across releases (a member or a byte can be added, never
# taken away).
TABLES = [('SYS_FEATURE_INPUT', 1, 'InputFeature_t'), ('SYS_FEATURE_SERIAL', 2, 'SerialFeature_t'),
          ('SYS_FEATURE_IO', 3, 'IoFeature_t'), ('SYS_FEATURE_PERF', 4, 'PerfFeature_t'),
          ('SYS_FEATURE_RF', 5, 'RfFeature_t'), ('SYS_FEATURE_STORE', 6, 'StorageFeature_t'),
          ('SYS_FEATURE_LIGHT', 7, 'LightFeature_t'),
          ('SYS_FEATURE_LAUNCH', 8, 'LaunchFeature_t'),
          ('SYS_FEATURE_MEMORY', 9, 'MemoryFeature_t'),
          ('SYS_FEATURE_ZONE', 10, 'ZoneFeature_t'),
          ('SYS_FEATURE_THEME', 11, 'ThemeFeature_t'),
          ('SYS_FEATURE_MENU', 12, 'MenuFeature_t')]
ABI_PTR = {'SetRow_t', 'AppDef_t', 'ModRow_t', 'TextEntry_t', 'BtRaw_t'}   # hold pointers: their size is the radio's, not a PC's
# A table whose revision macro is not its own name: SYS_FEATURE_STORE is APPDATA_FEATURE_REV (app/appdata.h)
TABLE_REV = {'SYS_FEATURE_STORE': 'APPDATA_FEATURE_REV'}


def opt(name, default=None):
    """--name VALUE on the command line (the tests run the tool on a copy of modules.def)."""
    i = sys.argv.index(name) if name in sys.argv else -1
    return sys.argv[i + 1] if 0 <= i < len(sys.argv) - 1 else default


def parse(text):
    d = {'major': 0, 'fn': [], 'to': {}, 'var': [], 'module': [], 'slots': []}
    for ln in text.splitlines():
        w = ln.split('#')[0].split()
        if not w:
            continue
        if w[0] == 'major':
            d['major'] = int(w[1])
        elif w[0] == 'fn':
            n, _, to = w[1].partition('=')   # fn NAME=TARGET: the modules' NAME is the system's TARGET
            d['fn'].append(n)
            d['to'][n] = to or n
        elif w[0] == 'var':
            d['var'].append((w[1], int(w[2])))
        elif w[0] == 'gap':
            d['module'].append({'gap': True, 'id': None, 'units': int(w[1]), 'ram': int(w[2])})
        elif w[0] == 'module':
            name, mid, sec, ram, df, fl, ver = w[1:8]
            hi, lo = (int(x) for x in ver.split('.'))
            assert 0 < hi < 256 and 0 <= lo < 256, name + ': version'
            d['module'].append({'name': name, 'id': int(mid), 'units': int(sec), 'ram': int(ram), 'def': df,
                                'flags': FLAGS[fl], 'ver': hi << 8 | lo, 'more': [] if w[8] == '-' else w[8:]})
        else:
            raise SystemExit('modules.def: ' + ln)
    d['slots'] = [{'gap': True} if 'gap' in m else {'id': m['id'], 'name': m['name']} for m in d['module']]
    real = [m for m in d['module'] if 'gap' not in m]
    assert len(set(d['fn'])) == len(d['fn']) and len({m['id'] for m in real}) == len(real)
    # the small ones (one unit of 2 KB, two to a 4 KB sector) from the start up, the others (whole sectors) from the end
    # down, so a new module at the end of the list moves none of those before it
    at, top, ram = MODS, MODS_END, RAM + RAM_SHARED
    for m in d['module']:
        n = m['units']
        if n <= 1:
            m['at'] = at
            at += n * UNIT
        else:
            assert n % 2 == 0, m['name'] + ': 1 unit or an even number'
            top -= n * UNIT
            m['at'] = top
        if m['ram']:
            m['ram_at'], m['ram_len'] = ram, (m['ram'] + 7) & ~7
            ram += m['ram_len']
        elif 'gap' not in m:
            m['ram_at'], m['ram_len'] = RAM, RAM_SHARED
            m['flags'] |= 4
    d['module'] = real
    if at > RUN or top < RUN_END:
        raise SystemExit('modules.def: too many module units')
    if ram > RAM_END:
        raise SystemExit('modules.def: too much module RAM (%d over)' % (ram - RAM_END))
    if API_FN + 4 * len(d['fn']) > API_FN_END:
        raise SystemExit('modules.def: too many functions')
    va = VARS
    d['vaddr'] = []
    for n, size in d['var']:
        d['vaddr'].append((n, va, size))
        va += (size + 3) & ~3
    if va > VARS + VARS_LEN:
        raise SystemExit('modules.def: too many variables')
    return d

ENUM = {'FM': 'FMRADIO'}   # the module ids' names (MOD_x): FM would be the modulation's MOD_FM (radio.h)


def abi_text(d):
    """src/module/abi.h: the layout of what an app can see, as static asserts."""
    vs = dict(d['var'])
    s = ['/* %s */' % NOTE,
         '/* What an app sees of the system\'s memory. A field added, moved or resized breaks every app built against',
         ' * the old layout, so the build stops here instead (tools/mkapi.py, docs/MAKE-APPS.md). The numbers are',
         ' * pi32v2 ones: the check is for the modules\' own compiler and for a 32-bit host build (tests/abi_host.py). */',
         '#ifndef MODULE_ABI_H', '#define MODULE_ABI_H', '', '#include <stddef.h>', '#include <stdint.h>']
    s += ['#include "%s"' % h for h in sorted({h for _, h, _, _ in ABI})]
    s += ['', '/* a struct an app is given: the size and every field\'s place, on a radio */']
    for name, _, size, fields in ABI:
        cond = ' && '.join(['sizeof(%s) == %d' % (name, size)] + ['offsetof(%s, %s) == %d' % (name, f, o) for f, o in fields])
        s.append('_Static_assert(sizeof(void *) != 4 || (%s),' % cond)
        s.append('               "%s changed: an app built against the old one reads it wrong");' % name)
    s.append('')
    for t, var in ABI_VARS:
        if var in vs:
            s.append('_Static_assert(%ssizeof(%s) <= %d, "%s must fit var %s in modules.def");'
                     % ('sizeof(void *) != 4 || ' if t in ABI_PTR else '', t, vs[var], t, var))
    s += ['', '#endif']
    return '\n'.join(s) + '\n'


def files(d):
    count = len(d['fn'])
    out = {}
    s = ['/* %s */' % NOTE, '\t.section .api,"ax"']
    for n in d['fn']:
        s += ['\t.balign 4', '\tgoto %s' % d['to'][n]]
    s += ['/* a function this build leaves out: a module calling it gets 0 back */', '\t.section .text.api_none,"ax"']
    for n in d['fn']:
        if n not in ('memcpy', 'memset'):
            s += ['\t.weak %s' % d['to'][n], '%s:' % d['to'][n]]
    s += ['\tr0 = 0', '\trts', '']
    out['api.S'] = '\n'.join(s)
    s = ['/* %s: the system as the modules see it */' % NOTE, 'API_MAJOR = %d;' % d['major'], 'API_COUNT = %d;' % count]
    s += ['%s = 0x%08X;' % (n, API_FN + 4 * i) for i, n in enumerate(d['fn'])]
    s += ['%s = 0x%08X;' % (n, a) for n, a, _ in d['vaddr']]
    out['api.ld'] = '\n'.join(s) + '\n'
    out['sysapi.ld'] = '/* %s */\n__api = 0x%08X;\n' % (NOTE, d['major'] << 16 | count)
    s = ['/* %s: the variables modules use, at the start of .data (src/firmware.ld) */' % NOTE]
    for n, a, size in d['vaddr']:
        s.append('. = __data_start + 0x%X; KEEP(*(.data.%s .bss.%s .sdata.%s .sbss.%s))' % (a - VARS, n, n, n, n))
    s.append('. = __data_start + 0x%X;' % VARS_LEN)
    out['vars.ld'] = '\n'.join(s) + '\n'
    s = ['# %s' % NOTE, '# the modules: where each is linked, its sources and its switch', 'MODULE_LIST :=', 'MODULE_SRC :=']
    for m in d['module']:
        n, swt = m['name'], m['def']
        s += ['', 'MODULE_SRC += src/app/%s.c %s' % (n, ' '.join(m['more'])),
              'ifneq ($(ENABLE_APP_%s),0)' % swt, 'MODULE_LIST += %s' % n, 'endif',
              '$(BUILD)/mod/%s.elf: MOD_ARGS := --defsym=APP_DEF=APP_%s --defsym=APP_AT=0x%08X --defsym=APP_UNITS=%d '
              '--defsym=APP_RAM=0x%08X --defsym=APP_RAM_LEN=%d --defsym=APP_ID=%d --defsym=APP_FLAGS=%d --defsym=APP_VER=0x%04X'
              % (n, swt, m['at'], m['units'], m['ram_at'], m['ram_len'], m['id'], m['flags'], m['ver']),
              ('$(BUILD)/mod/%s.elf: $(BUILD)/src/app/%s.o %s' % (n, n, ' '.join('$(BUILD)/%so' % x[:-1] for x in m['more']))).rstrip(),
              'MOD_OBJ_%s := %s' % (n, ' '.join(['$(BUILD)/src/app/%s.o' % n] + ['$(BUILD)/%so' % x[:-1] for x in m['more']]))]
    out['modules.mk'] = '\n'.join(s) + '\n'
    s = ['/* %s: the whole app slot: core, system, modules (map.h). The rest of the slot stays 0xFF. */' % NOTE,
         'SECTIONS {', '  .core 0x01E00100 : { *core*.bin(.data) }', '  .system 0x01E06000 : { *system*.bin(.data) }']
    s += ['  .m_%s 0x%08X : { *mod/%s.bin(.data) }' % (m['name'], m['at'], m['name']) for m in sorted(d['module'], key=lambda m: m['at'])]
    s += ['  ASSERT(SIZEOF(.core) <= 0x5F00, "the core is too big")',
          '  ASSERT(SIZEOF(.system) <= 0x4C000, "the system is too big: leave something out (features.mk)")', '}']
    out['image.ld'] = '\n'.join(s) + '\n'
    s = ['/* %s */' % NOTE, '#ifndef MODULE_MODULES_H', '#define MODULE_MODULES_H', '',
         '#define API_MAJOR %du' % d['major'], '#define API_COUNT %du' % count, 'enum {']
    s += ['\tMOD_%s = %d,' % (ENUM.get(m['def'], m['def']), m['id']) for m in d['module']]
    s += ['};', "#define MOD_RAM        0x%08Xu   /* the modules' RAM: the shared area, then each one's own */" % RAM,
          '#define MOD_RAM_SHARED 0x%Xu' % RAM_SHARED, '#define MOD_RAM_END    0x%08Xu' % RAM_END, '', '#endif']
    out['modules.h'] = '\n'.join(s) + '\n'
    out['abi.h'] = abi_text(d)
    return out


def ver_text(v):
    return '%d.%d' % (v >> 8, v & 255)


def sources(m):
    c = 0
    for p in ['src/app/%s.c' % m['name']] + m['more']:
        with open(os.path.join(ROOT, p), 'rb') as f:
            c = zlib.crc32(f.read().replace(b'\r\n', b'\n'), c)
    return c


def versions(d, check, same):
    """appver.txt against the sources. -> 1 when an app changed under the same version"""
    path, old, bad, lines = os.path.join(DIR, 'appver.txt'), {}, 0, []
    if os.path.exists(path):
        for ln in open(path, encoding='utf-8'):
            w = ln.split()
            if len(w) == 3 and w[0] != '#':
                old[w[0]] = (w[1], w[2])
    for m in d['module']:
        ver, crc = ver_text(m['ver']), '%08X' % sources(m)
        was = old.get(m['name'])
        if was and was[0] == ver and was[1] != crc and not same:
            print("%s: the app's source changed but its version is still %s: raise it in modules.def (and say what is new in "
                  "web/lib/appinfo.js), then run python tools/mkapi.py; or --same if nobody needs an update for it" % (m['name'], ver))
            bad, crc = 1, was[1]
        elif check and was != (ver, crc):
            print('appver.txt is out of date: run python tools/mkapi.py')
            bad = 1
        lines.append('%s %s %s\n' % (m['name'], ver, crc))
    if not check:
        with open(path, 'w', encoding='utf-8', newline='\n') as f:
            f.write("# made by tools/mkapi.py: each app's version and the CRC32 of its source\n" + ''.join(lines))
    return bad


# ----------------------------------------------------------------------------------------------- the baseline
BASE_NOTE = ("# tools/api.baseline: what the last release promised the apps (tools/mkapi.py). An entry may never move,\n"
             "# be renamed, resized or removed; new ones go at the end, and `python tools/mkapi.py --release` writes\n"
             "# them in. A module that goes leaves `gap` in its place: its id does not come back.\n"
             "#\n"
             "# A var line's last number is how many functions the system had when it first appeared: an app that uses\n"
             "# it needs a system of at least that many entries (tools/modstamp.py), because the loader only counts\n"
             "# functions. A variable cannot be added without a function in the same release, or the two are told\n"
             "# apart by nothing.\n"
             "#\n"
             "# A table line is a feature table an app reads through SYS_Feature: its id, revision, members and size,\n"
             "# then every field's name in order. The id and the order never change; a revision, members and size only\n"
             "# grow. A table that grew since the baseline is a release step (python tools/mkapi.py --release).\n")


def table_rows():
    """(name, id, rev, members, size, fields) for every feature table: what api.baseline records."""
    keep = opt('--tables')
    rows = TABLES if keep is None else [t for t in TABLES if t[0] in keep.split(',')]
    by = {n: (z, f, h) for n, h, z, f in ABI}
    out = []
    for name, tid, t in rows:
        size, fields, header = by[t]
        # each table's own revision: THEME_FEATURE_REV in ui/theme.h, and so on
        text = open(os.path.join(ROOT, 'src', header), encoding='utf-8').read()
        macro = TABLE_REV.get(name, name[len('SYS_FEATURE_'):] + '_FEATURE_REV')
        m = re.search(r'#define\s+%s\s+(\d+)u?' % macro, text)
        if not m:
            raise SystemExit('tools/mkapi.py: %s is not in src/%s as "#define %s n"' % (macro, header, macro))
        out.append((name, tid, int(m.group(1)), len(fields) - 2, size, [f for f, _ in fields]))
    return out


def baseline_text(d, base=BASELINE):
    old = {n: since for n, size, since in baseline_read(base)['var']} if os.path.exists(base) else {}
    s = [BASE_NOTE.rstrip('\n'), 'major %d' % d['major']]
    s += ['fn %s' % n for n in d['fn']]
    s += ['var %s %d %d' % (n, z, old.get(n, len(d['fn']))) for n, z in d['var']]
    s += ['gap' if 'gap' in m else 'mod %d %s' % (m['id'], m['name']) for m in d['slots']]
    s += ['table %s %d %d %d %d %s' % (r[0], r[1], r[2], r[3], r[4], ' '.join(r[5])) for r in table_rows()]
    return '\n'.join(s) + '\n'


def baseline_read(base=BASELINE):
    b = {'major': None, 'fn': [], 'var': [], 'slots': [], 'tables': []}
    for ln in open(base, encoding='utf-8'):
        w = ln.split('#')[0].split()
        if not w:
            continue
        if w[0] == 'major':
            b['major'] = int(w[1])
        elif w[0] == 'fn':
            b['fn'].append(w[1])
        elif w[0] == 'var':
            assert len(w) == 4, 'tools/api.baseline: a var line is "var NAME SIZE SINCE"'
            b['var'].append((w[1], int(w[2]), int(w[3])))
        elif w[0] == 'mod':
            b['slots'].append(('mod', int(w[1]), w[2]))
        elif w[0] == 'gap':
            b['slots'].append(('gap',))
        elif w[0] == 'table':
            assert len(w) >= 6, 'tools/api.baseline: a table line is "table NAME ID REV MEMBERS SIZE FIELDS..."'
            b['tables'].append((w[1], int(w[2]), int(w[3]), int(w[4]), int(w[5]), w[6:]))
        else:
            raise SystemExit('tools/api.baseline: ' + ln)
    return b


def baseline_check(d, base=BASELINE, notes=True):
    """-> 1 when what apps were promised changed. Appending is not a change, but needs --release."""
    if not os.path.exists(base):
        print('tools/api.baseline is missing: python tools/mkapi.py --release')
        return 1
    b, bad, new = baseline_read(base), 0, []
    if b['major'] != d['major']:
        print('api.baseline: major %d is now %d: the apps of the one do not run on the other (a release, not a patch)'
              % (b['major'], d['major']))
        bad = 1
    for i, n in enumerate(b['fn']):
        if i >= len(d['fn']):
            print('api.baseline: fn %d %s was removed' % (i, n))
            bad = 1
        elif d['fn'][i] != n:
            print('api.baseline: fn %d is %s where the baseline has %s: moved, renamed or removed'
                  % (i, d['fn'][i], n))
            bad = 1
    new += d['fn'][len(b['fn']):]
    for i, (n, size, since) in enumerate(b['var']):
        if i >= len(d['var']):
            print('api.baseline: var %d %s was removed' % (i, n))
            bad = 1
        elif d['var'][i][0] != n:
            print('api.baseline: var %d is %s where the baseline has %s: moved, renamed or removed'
                  % (i, d['var'][i][0], n))
            bad = 1
        elif d['var'][i][1] != size:
            print("api.baseline: var %d %s has %d bytes where the baseline has %d: an app's code would write past it"
                  % (i, n, d['var'][i][1], size))
            bad = 1
        elif not 0 < since <= len(b['fn']):
            print('api.baseline: var %s says it appeared at %d functions, and the baseline has %d: fix the line'
                  % (n, since, len(b['fn'])))
            bad = 1
    new += ['var %s' % n for n, _ in d['var'][len(b['var']):]]
    cur = {n: (i, rev, mem, size, fields) for n, i, rev, mem, size, fields in table_rows()}
    for name, tid, rev, mem, size, fields in b['tables']:
        if name not in cur:
            print('api.baseline: table %s was removed: an app that reads it has it no more' % name)
            bad = 1
            continue
        i, rev2, mem2, size2, fields2 = cur[name]
        if i != tid or rev2 < rev or mem2 < mem or size2 < size:
            print('api.baseline: table %s was id %d, rev %d, %d members, %d bytes, and is now id %d, rev %d, %d, %d: '
                  'it can only grow' % ((name, tid, rev, mem, size) + cur[name][:4]))
            bad = 1
        elif fields2[:len(fields)] != fields:
            print('api.baseline: table %s had %s, and now reads %s: a field moved, was renamed or was removed'
                  % (name, ' '.join(fields), ' '.join(fields2[:len(fields)])))
            bad = 1
        elif len(fields2) != len(fields):
            new.append('table %s' % name)   # it grew: a release step records the new members
    new += ['table %s' % n for n in cur if n not in {t[0] for t in b['tables']}]
    for i, s in enumerate(b['slots']):
        cur = d['slots'][i] if i < len(d['slots']) else None
        if s[0] == 'mod':
            if cur is None:
                print('api.baseline: app %s (id %d) was removed, not turned into a gap: the apps after it moved'
                      % (s[2], s[1]))
                bad = 1
            elif 'gap' in cur:
                if notes:
                    print('api.baseline: app %s (id %d) is gone: its id stays retired' % (s[2], s[1]))
            elif (cur['id'], cur['name']) != (s[1], s[2]):
                print('api.baseline: slot %d is %s (id %d) where the baseline has %s (id %d): an app moved, or its id '
                      'was taken by another' % (i, cur['name'], cur['id'], s[2], s[1]))
                bad = 1
        elif 'gap' not in cur:
            print('api.baseline: slot %d was a gap and is now app %s (id %d): an id does not come back'
                  % (i, cur['name'], cur['id']))
            bad = 1
    new += ['mod %s' % m['name'] for m in d['slots'][len(b['slots']):] if 'gap' not in m]
    if new and not bad:
        print('api.baseline: %d new at the end (%s): a release step writes them in (python tools/mkapi.py --release)'
              % (len(new), ', '.join(new[:4]) + (', ...' if len(new) > 4 else '')))
    return bad


def release(d):
    """The release step: what this build promises goes into tools/api.baseline. Only ever adds, and retires."""
    base = opt('--baseline', BASELINE)
    b = baseline_read(base) if os.path.exists(base) else None
    if b is not None and baseline_check(d, base, notes=False):
        print('api.baseline: not written: the baseline can only gain entries at its end (see above)')
        return 1
    if b is not None:
        new_fn, new_var = len(d['fn']) - len(b['fn']), [n for n, _ in d['var'][len(b['var']):]]
        if new_var and new_fn <= 0:
            print('api.baseline: not written: %s is new and this release adds no function. The loader only counts '
                  'functions, so an older system with the same count cannot be told from this one; add the function '
                  'that goes with the variable.' % ', '.join(new_var))
            return 1
    old = open(base, encoding='utf-8').read() if os.path.exists(base) else ''
    text = baseline_text(d, base)
    if text != old.replace('\r\n', '\n'):
        with open(base, 'w', encoding='utf-8', newline='\n') as f:
            f.write(text)
        print('wrote tools/api.baseline (%d functions, %d variables, %d slots)' % (len(d['fn']), len(d['var']), len(d['slots'])))
    else:
        print('tools/api.baseline is up to date')
    return 0


def main():
    d = parse(open(opt('--def', os.path.join(DIR, 'modules.def')), encoding='utf-8').read())
    if '--api-baseline-check' in sys.argv:      # tests/api_baseline_host.py: the baseline rules alone
        return 1 if baseline_check(d, opt('--baseline', BASELINE)) else 0
    if '--abi-list' in sys.argv:                # tests/abi_host.py: what abi.h holds, and where it is declared
        print('\n'.join('%s %s' % (n, h) for n, h, _, _ in ABI))
        return 0
    if '--release' in sys.argv:
        return release(d)
    bad = 0
    for name, text in files(d).items():
        p = os.path.join(DIR, name)
        old = None
        if os.path.exists(p):
            with open(p, encoding='utf-8', newline='') as f:
                old = f.read().replace('\r\n', '\n')
        if old == text:
            continue
        if '--check' in sys.argv:
            print('%s is out of date: run python tools/mkapi.py' % p)
            bad = 1
        else:
            with open(p, 'w', encoding='utf-8', newline='\n') as f:
                f.write(text)
            print('wrote', os.path.relpath(p, ROOT))
    if '--check' in sys.argv:
        bad |= baseline_check(d, opt('--baseline', BASELINE))
    return versions(d, '--check' in sys.argv, '--same' in sys.argv) or bad


if __name__ == '__main__':
    sys.exit(main())
