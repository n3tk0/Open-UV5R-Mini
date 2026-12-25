#!/usr/bin/env python3
"""docs/MAKE-APPS.md against src/module/modules.def: what the doc says an app can use, and what it can.

    python tests/api_doc_host.py

Two kinds of drift: the doc says something is not there while modules.def exports it (it said "no `malloc`" for
months), and the doc names a call that apps have not got (a rename on one side only).
"""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DEF = os.path.join(ROOT, 'src', 'module', 'modules.def')
DOC = os.path.join(ROOT, 'docs', 'MAKE-APPS.md')

# What the doc may name that is not an exported function: app/userapp.h's own helpers, and macros the page knows.
ALLOWED = {'Clear', 'Print', 'PrintBig', 'Put', 'PutInt', 'Random', 'USER_APP', 'USER_APP_RX', 'USER_APP_FULL',
           'APP_VERSION', 'APP_NEEDS', 'APP_SYSTEM', 'APP_WARN', 'APP_MOD', 'APP_MOD_TRIED', 'APP_MODE', 'APP_RF', 'APP_BT',
           'KEY_Digit', 'RGB565', 'COLOR_TEXT', 'delete', 'new', 'std'}

fails = 0


def ok(cond, what):
    global fails
    print('%s %s' % ('ok  ' if cond else 'FAIL', what))
    if not cond:
        fails += 1


def main():
    exported = []
    for ln in open(DEF, encoding='utf-8'):
        w = ln.split('#')[0].split()
        if w and w[0] == 'fn':
            exported.append(w[1].partition('=')[0])   # the name the modules use
    doc = open(DOC, encoding='utf-8').read().replace('\r\n', '\n')

    # "There is no `X`" (and the like): X must not be exported
    for m in re.finditer(r'[Nn]o `([A-Za-z_][\w]*)`', doc):
        name = m.group(1)
        ok(name not in exported, 'the doc says there is no `%s`, and modules.def %s it'
           % (name, 'exports' if name in exported else 'does not export'))

    # every call the doc names in its tables (the system's, row by row) is a call apps have. Prose names the app's
    # own functions too (`enter`, `vm_start`), which are the app's to write.
    missing = []
    for ln in doc.splitlines():
        if not ln.startswith('| `'):
            continue
        for m in re.finditer(r'`([A-Za-z_]\w*)\([^`()]*\)`', ln):
            name = m.group(1)
            if name not in exported and name not in ALLOWED and name not in missing:
                missing.append(name)
    ok(not missing, 'every call the doc names in its tables is one apps have%s'
       % (': ' + ', '.join(missing) if missing else ''))

    # Phase 5: every exported function is either documented before the frozen list (named anywhere there) or in it.
    frozen = set()
    if '## Frozen calls' in doc:
        for ln in doc.split('## Frozen calls', 1)[1].splitlines():
            if ln.startswith('- '):
                frozen.update(re.findall(r'`([A-Za-z_]\w*)`', ln))
    before = doc.split('## Frozen calls', 1)[0]
    unnamed = [n for n in exported if n not in frozen and not re.search(r'\b%s\b' % re.escape(n), before)]
    ok(not unnamed, 'every exported function is documented or frozen%s'
       % (': ' + ', '.join(unnamed[:12]) + ('...' if len(unnamed) > 12 else '') if unnamed else ''))
    ok(bool(frozen), 'the frozen list is present')
    ok(len(frozen) == 179 and len(set(exported) - frozen) == 37,
       'the frozen/supported split is the documented 179/36')
    ok(not (frozen - set(exported)), 'the frozen list names only exported functions%s'
       % (': ' + ', '.join(sorted(frozen - set(exported))[:8]) if frozen - set(exported) else ''))

    print('FAIL: %d' % fails if fails else 'all ok')
    return 1 if fails else 0


if __name__ == '__main__':
    sys.exit(main())
