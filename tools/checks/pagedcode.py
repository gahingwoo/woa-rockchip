#!/usr/bin/env python3
# pagedcode.py - is anything that PortCls calls with a spin lock held in a
# paged section?
#
#   pagedcode.py [--known known.txt] <folder> ...
#   pagedcode.py --selftest
#
# An event handler (PCPFNEVENT_HANDLER) "must reside in nonpaged memory"
# (Microsoft Learn), GetPosition may run at DISPATCH_LEVEL, and so has what
# they call. csaudiork3x's jack event handler was under
# #pragma code_seg("PAGE"): a blue screen 0xD1 when the headphone endpoint
# went away while that page was not in memory, and no trouble otherwise.
#
# It reads text and follows names within a folder, as isr.py does.
#
# SPDX-License-Identifier: GPL-2.0-only

import glob
import os
import re
import sys

ROOT = re.compile(r'\bPPCEVENT_REQUEST\b|\bKSAUDIO_POSITION\s*\*')
WORDS = {'if', 'for', 'while', 'switch', 'return', 'sizeof'}


def clean(text):
    keep = lambda m: '\n' * m[0].count('\n') + ' '
    return re.sub(r'/\*.*?\*/|//[^\n]*', keep, text, flags=re.S)


def functions(text):
    """(name, parameters, body, paged) of each function at the outer level."""
    text = clean(text)
    marks = [(m.start(), '"PAGE' in m[1]) for m in re.finditer(r'#pragma\s+code_seg\s*\(([^)]*)\)', text)]
    text = re.sub(r'#pragma[^\n]*', lambda m: ' ' * len(m[0]), whole := text)
    alloc = set(re.findall(r'#pragma\s+alloc_text\s*\(\s*"?PAGE\w*"?\s*,\s*(\w+)', whole))
    for m in re.finditer(r'(?:\b\w+::)?(~?\w+)\s*\(([^;{}]*?)\)\s*(?:const\s*)?\{', text):
        name = m[1]
        if name in WORDS or text.count('{', 0, m.start()) != text.count('}', 0, m.start()):
            continue
        depth, i = 1, m.end()
        while depth and i < len(text):
            depth += {'{': 1, '}': -1}.get(text[i], 0)
            i += 1
        seg = [p for at, p in marks if at < m.start()]
        yield name, m[2], text[m.end():i], (bool(seg) and seg[-1]) or name in alloc


def check(files):
    """files: {name: text}. (problems, number of roots)."""
    known = {}
    for f, t in files.items():
        for name, args, body, paged in functions(t):
            known.setdefault(name, []).append((f, args, body, paged))
    roots = sorted(n for n, defs in known.items() if any(ROOT.search(d[1]) for d in defs))
    problems = []
    for root in roots:
        todo, seen = [(root,)], set()
        while todo:
            path = todo.pop()
            if path[-1] in seen:
                continue
            seen.add(path[-1])
            for f, _, body, paged in known[path[-1]]:
                if paged or 'PAGED_CODE' in body:
                    problems.append(f'{os.path.basename(f)}: {" > ".join(path)} is paged code')
                for c in re.findall(r'\b(\w+)\s*\(', body):
                    # one definition: a method name of several classes says nothing
                    if c in known and len(known[c]) == 1:
                        todo.append(path + (c,))
    return problems, len(roots)


def selftest():
    src = '''#pragma code_seg("PAGE")
void Other(int a) { PAGED_CODE(); }
VOID C::Add(PKSEVENT_ENTRY e) { x(e); }
#pragma code_seg()
NTSTATUS Handler(_In_ PPCEVENT_REQUEST r) { if (r) { p->Add(r->EventEntry); } return 0; }
'''
    assert check({'a.cpp': src}) == (['a.cpp: Handler > Add is paged code'], 1), check({'a.cpp': src})
    assert check({'a.cpp': src.replace('#pragma code_seg()\n', '')})[0][0] == 'a.cpp: Handler is paged code'
    assert check({'a.cpp': src.replace('p->Add', 'p->Else')}) == ([], 1)
    print('pagedcode.py: self-test passed')


def main():
    a, accepted = sys.argv[1:], []
    if a == ['--selftest']:
        return selftest()
    if a and a[0] == '--known':
        accepted = [k for l in open(a[1], encoding='utf-8') if (k := l.split('#')[0].strip())]
        a = a[2:]
    bad = total = 0
    for d in a:
        files = [f for e in ('cpp', 'h') for f in glob.glob(os.path.join(d, '**', '*.' + e), recursive=True)]
        problems, n = check({f: open(f, encoding='utf-8', errors='replace').read() for f in files})
        total += n
        for p in problems:
            if any(k in p for k in accepted):
                print('known:', p)
                continue
            bad += 1
            print(('::error::' if os.environ.get('CI') else 'ERROR ') + f'{d}: {p}')
    print(f'{total} callbacks followed, {bad} problems')
    if not total:
        sys.exit('no callback found: the check does not see anything')
    sys.exit(bool(bad))


if __name__ == '__main__':
    main()
