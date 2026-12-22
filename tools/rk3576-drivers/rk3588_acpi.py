#!/usr/bin/env python3
# rk3588_acpi.py - which ACPI devices does each board of edk2-rk3588 have,
# and does rk3588-ids.tsv still say so?
#
#   rk3588_acpi.py <edk2-rk3588 checkout> [rk3588-ids.tsv]
#
# Reads the sources, no firmware build needed: for every configs/*.conf the
# board's DSDT and optional SSDTs with their includes, the board's defines
# and its fixed PCDs. Needs cpp. A device an SSDT describes (GPU, NPU, video
# decoder) counts for every board that carries the table, whatever the
# setup option is set to. Prints one line per ID with its boards; with the
# table it prints the differences instead and fails if there are any. Run it
# by hand when the firmware's ACPI tables change.
#
# Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
# SPDX-License-Identifier: GPL-2.0-only

import glob
import os
import re
import subprocess
import sys

SOC = 'Silicon/Rockchip/RK3588'
# Nothing to drive: containers, resources and what the inbox drivers of the
# ACPI and PCI buses take on every Windows on ARM machine.
SKIP = re.compile(r'(ACPI|PNP0A|PNP0C)')


def expand(path, common):
    """The file's lines with its include ("x.asl") files in place."""
    out = []
    for l in open(path, encoding='utf-8'):
        m = re.match(r'\s*include\s*\(?\s*"([^"]+)"', l, re.I)
        if m:
            hit = [q for q in (os.path.join(d, m[1]) for d in (os.path.dirname(path), common)) if os.path.exists(q)]
            if not hit:
                sys.exit(f'{path}: no {m[1]}')
            out += expand(hit[0], common)
        elif not l.startswith('#include'):
            out.append(l)
    return out


def read_dsc(root, path):
    t = ''
    for l in open(path, encoding='utf-8'):
        m = re.match(r'\s*!include\s+(\S+)', l)
        q = os.path.join(root, m[1]) if m else ''
        t += read_dsc(root, q) if m and os.path.exists(q) else l
    return t


def pcd(name, *texts):
    for t in texts:
        v = re.findall(r'^\s*g\w+\.' + name + r'\s*\|\s*([^\s|]+)', t, re.M)
        if v:
            return {'TRUE': '1', 'FALSE': '0'}.get(v[-1], v[-1] if v[-1].isalnum() else '0')
    return '0'


def ids(path, common, dsc, dec):
    text = re.sub(r'(?:FixedPcdGet\w+|_PCD_GET_\w+)\s*\(\s*(\w+)\s*\)', lambda m: pcd(m[1], dsc, dec), ''.join(expand(path, common)))
    r = subprocess.run(['cpp', '-P', '-undef', '-nostdinc'], input=text, capture_output=True, text=True)
    if r.returncode:
        sys.exit(f'{path}: {r.stderr}')
    return set(re.findall(r'Name\s*\(\s*_HID\s*,\s*"([^"]+)"', r.stdout))


def boards(top):
    root = os.path.join(top, 'edk2-rockchip')
    common = os.path.join(root, SOC, 'AcpiTables')
    dec = open(os.path.join(root, SOC, 'RK3588.dec'), encoding='utf-8').read()
    got = {}
    for conf in sorted(glob.glob(os.path.join(top, 'configs', '*.conf'))):
        m = re.search(r'^DSC_FILE=edk2-rockchip/(\S+)', open(conf).read(), re.M)
        if not m:
            continue
        dsc = read_dsc(root, os.path.join(root, m[1]))
        d = os.path.dirname(re.search(r'^\s*(\S+AcpiTables\.inf)', dsc, re.M)[1])
        d = os.path.join(root, d.replace('$(PLATFORM_DIRECTORY)', os.path.dirname(m[1])))
        inf = open(os.path.join(d, 'AcpiTables.inf'), encoding='utf-8').read()
        for s in re.findall(r'^\s*(\S+\.asl)\s*$', inf, re.M):
            p = os.path.join(common if s.startswith('$(RK_COMMON') else d, os.path.basename(s))
            for i in ids(p, common, dsc, dec):
                if not SKIP.match(i):
                    got.setdefault(i, set()).add(os.path.basename(conf)[:-5])
        got.setdefault('', set()).add(os.path.basename(conf)[:-5])
    return got.pop(''), got


def names(every, some):
    """A boards column: "all", "all,-x" or a list, whichever is short."""
    rest = every - some
    if not rest:
        return 'all'
    return 'all,' + ','.join('-' + b for b in sorted(rest)) if len(rest) < len(some) else ','.join(sorted(some))


def main():
    if len(sys.argv) not in (2, 3):
        sys.exit('usage: rk3588_acpi.py <edk2-rk3588 checkout> [rk3588-ids.tsv]')
    every, got = boards(sys.argv[1])
    got = {'ACPI\\' + i: names(every, b) for i, b in got.items()}
    if len(sys.argv) == 2:
        print(f'{len(every)} boards')
        for i in sorted(got):
            print(f'{i:<16}{got[i]}')
        return
    have = {p[0]: p[2] for p in (l.split(None, 3) for l in open(sys.argv[2], encoding='utf-8')) if p and p[0].startswith('ACPI\\')}
    bad = [f'{i}: the firmware has it on {got.get(i, "no board")}, the table says {have.get(i, "nothing")}'
           for i in sorted(set(got) | set(have)) if got.get(i) != have.get(i)]
    if bad:
        sys.exit('\n'.join(bad))
    print(f'rk3588-ids.tsv agrees with the {len(every)} boards of the firmware')


if __name__ == '__main__':
    main()
