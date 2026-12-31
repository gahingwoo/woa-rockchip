#!/usr/bin/env python3
# check_ids.py - does each board's list in the built package have a driver
# for every device of that board (board-ids.tsv)?
#
#   check_ids.py <package>\rk3576-drivers board-ids.tsv [rk3588-ids.tsv]
#
# For each line of board-ids.tsv and each Windows build it names, exactly
# one driver of the board's list must take the ID, and it must be one the
# line names. INFs are read as Windows reads them: of the models sections
# for ARM64, the one with the highest build that is not above the target's.
# A driver on a board's list that no line of the board names fails too:
# either the board does not need it or its device is missing in the table.
#
# <board>-base in the table is what goes into a Windows that is not running
# ("base" in the manifest).
#
# rk3588-ids.tsv is for the board id rk3588, any board nobody here has. No
# driver of that list may take a device the table does not give to us, on
# any build, nor an ID that could be on a board without us knowing: every ID
# of its INFs is in the table, an ACPI one of another Rockchip SoC or a card on
# an SDIO host (SD\), which only firmware for such a board describes. The
# base drivers may take the devices that are "wp" there too, and one of
# them every NVMe drive.
#
# Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
# SPDX-License-Identifier: GPL-2.0-only

import json
import os
import sys

# One build of every Windows the drivers are for, and the edges in between.
BUILDS = (19041, 19045, 21999, 22000, 22621, 22631, 26099, 26100, 26200, 26300)
RK3576 = (19041, 22631)


def read_inf(path):
    """{decoration build: set of IDs} of an INF's ARM64 models sections."""
    raw = open(path, 'rb').read()
    enc = 'utf-16' if raw[:2] in (b'\xff\xfe', b'\xfe\xff') else 'latin-1'
    secs, cur = {}, None
    for line in raw.decode(enc).splitlines():
        line = line.split(';', 1)[0].strip()
        if line.startswith('[') and line.endswith(']'):
            cur = secs.setdefault(line[1:-1].strip().lower(), [])
        elif cur is not None and line:
            cur.append(line)
    out = {}
    for m in secs.get('manufacturer', []):
        _, eq, v = m.partition('=')
        f = [x.strip() for x in v.split(',')]
        for dec in f[1:]:
            if not dec.lower().startswith('ntarm64'):
                continue
            # NTarm64[.major[.minor[.type[.suite[.build]]]]]
            p = dec.split('.')
            floor = int(p[5]) if len(p) > 5 and p[5].isdigit() else 0
            ids = out.setdefault(floor, set())
            for l in secs.get(f'{f[0]}.{dec}'.lower(), []):
                _, eq, v = l.partition('=')
                ids.update(x.strip().upper() for x in v.split(',')[1:] if x.strip())
    return out


def takes(infs, hwid, build):
    for models in infs:
        floors = [b for b in models if b <= build]
        if floors and hwid.upper() in models[max(floors)]:
            return True
    return False


def read_table(path):
    rows = []
    with open(path, encoding='utf-8') as f:
        for n, l in enumerate(f, 1):
            l = l.strip()
            if not l or l.startswith('#'):
                continue
            p = l.split()
            if len(p) != 4:
                sys.exit(f'{path} line {n}: want 4 columns, got {len(p)}')
            if p[2] == 'RK3576':
                lo, hi = RK3576
            else:
                a, _, b = p[2].partition('-')
                lo, hi = int(a), int(b) if b else 99999
            rows.append((n, p[0].split(','), p[1], lo, hi, p[3].split(',')))
    return rows


def has(r, board):
    return board[:-5] in r.get('base', []) if board.endswith('-base') else board in r['default']


def check(root, table):
    with open(os.path.join(root, 'manifest.json'), encoding='utf-8') as f:
        m = json.load(f)
    drivers = {d['dir']: d for d in m['drivers']}
    infs = {d: [read_inf(os.path.join(root, 'drivers', d, i)) for i in drivers[d]['infs']] for d in drivers}
    base = {b + '-base' for r in drivers.values() for b in r.get('base', [])}
    problems, named = [], {b: set() for b in m['boards'] + sorted(base)}
    for n, boards, hwid, lo, hi, want in read_table(table):
        for b in boards:
            if b not in named:
                problems.append(f'line {n}: unknown board {b}')
                continue
            named[b].update(want)
            for build in (x for x in BUILDS if lo <= x <= hi):
                got = [d for d, r in drivers.items() if has(r, b)
                       and r['builds'][0] <= build <= r['builds'][1] and takes(infs[d], hwid, build)]
                if len(got) != 1 or got[0] not in want:
                    problems.append(f"{b}, build {build}: {hwid} should be taken by {' or '.join(want)}, "
                                    f"the package has {' and '.join(got) or 'nothing'}")
    for b in named:
        for d, r in drivers.items():
            if has(r, b) and d not in named[b]:
                problems.append(f'{b}: {d} is on its list, but {os.path.basename(table)} has no device for it')
    return problems


def read_generic(path):
    """{ID: who drives it} of rk3588-ids.tsv."""
    out = {}
    with open(path, encoding='utf-8') as f:
        for n, l in enumerate(f, 1):
            if not l.strip() or l.startswith('#'):
                continue
            p = l.split(None, 3)
            if len(p) != 4 or p[1] not in ('ours', 'wp', 'inbox', 'tspi4m', 'none') or p[0].upper() in out:
                sys.exit(f'{path} line {n}: want one line per ID: id, ours|wp|inbox|tspi4m|none, boards, what')
            out[p[0].upper()] = p[1]
    return out


def check_generic(root, table, generic, board='rk3588'):
    """What is wrong with the list for boards nobody here has."""
    with open(os.path.join(root, 'manifest.json'), encoding='utf-8') as f:
        m = json.load(f)
    ids, problems = read_generic(generic), []
    ours = {i for i, by in ids.items() if by == 'ours'}
    want = {r[2].upper() for r in read_table(table) if board in r[1]}
    for i in sorted(ours - want):
        problems.append(f'{i} is ours in {os.path.basename(generic)}, but {os.path.basename(table)} names no driver for {board}')
    for i in sorted(want - ours):
        problems.append(f'{board}: {i} is in {os.path.basename(table)}, but not ours in {os.path.basename(generic)}')
    for r in m['drivers']:
        base = board in r.get('base', [])
        if not base and board not in r['default'] + r.get('optional', []):
            continue
        both = board in r['default'] + r.get('optional', [])
        # Every models section, whatever build it is for.
        taken = {i for inf in r['infs'] for s in read_inf(os.path.join(root, 'drivers', r['dir'], inf)).values() for i in s}
        for i in sorted(taken):
            if base and not both and (ids.get(i) == 'wp' or i == 'PCI\\CC_010802'):
                continue
            if i in ids and ids[i] != 'ours':
                problems.append(f"{board}: {r['dir']} takes {i}, which is {ids[i]} in {os.path.basename(generic)}")
            elif i not in ids and not i.startswith(('ACPI\\RKCP', 'SD\\VID_')):
                problems.append(f"{board}: {r['dir']} takes {i}, which any board can have")
    return problems


def main():
    if len(sys.argv) not in (3, 4):
        sys.exit('usage: check_ids.py <rk3576-drivers folder> <board-ids.tsv> [rk3588-ids.tsv]')
    problems = check(sys.argv[1], sys.argv[2])
    if len(sys.argv) == 4:
        problems += check_generic(*sys.argv[1:])
    for p in problems:
        print(f'::error::{p}')
    if problems:
        sys.exit(1)
    print('every device of every board has one driver' + (', and rk3588 takes nothing else' if len(sys.argv) == 4 else ''))


if __name__ == '__main__':
    main()
