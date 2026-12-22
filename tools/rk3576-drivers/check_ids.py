#!/usr/bin/env python3
# check_ids.py - does each board's list in the built package have a driver
# for every device of that board (board-ids.tsv)?
#
#   check_ids.py <package>\rk3576-drivers board-ids.tsv
#
# For each line of board-ids.tsv and each Windows build it names, exactly
# one driver of the board's list must take the ID, and it must be one the
# line names. INFs are read as Windows reads them: of the models sections
# for ARM64, the one with the highest build that is not above the target's.
# A driver on a board's list that no line of the board names fails too:
# either the board does not need it or its device is missing in the table.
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


def check(root, table):
    with open(os.path.join(root, 'manifest.json'), encoding='utf-8') as f:
        m = json.load(f)
    drivers = {d['dir']: d for d in m['drivers']}
    infs = {d: [read_inf(os.path.join(root, 'drivers', d, i)) for i in drivers[d]['infs']] for d in drivers}
    problems, named = [], {b: set() for b in m['boards']}
    for n, boards, hwid, lo, hi, want in read_table(table):
        for b in boards:
            if b not in named:
                problems.append(f'line {n}: unknown board {b}')
                continue
            named[b].update(want)
            for build in (x for x in BUILDS if lo <= x <= hi):
                got = [d for d, r in drivers.items() if b in r['default']
                       and r['builds'][0] <= build <= r['builds'][1] and takes(infs[d], hwid, build)]
                if len(got) != 1 or got[0] not in want:
                    problems.append(f"{b}, build {build}: {hwid} should be taken by {' or '.join(want)}, "
                                    f"the package has {' and '.join(got) or 'nothing'}")
    for b in named:
        for d, r in drivers.items():
            if b in r['default'] and d not in named[b]:
                problems.append(f'{b}: {d} is on its list, but {os.path.basename(table)} has no device for it')
    return problems


def main():
    if len(sys.argv) != 3:
        sys.exit('usage: check_ids.py <rk3576-drivers folder> <board-ids.tsv>')
    problems = check(sys.argv[1], sys.argv[2])
    for p in problems:
        print(f'::error::{p}')
    if problems:
        sys.exit(1)
    print('every device of every board has one driver')


if __name__ == '__main__':
    main()
