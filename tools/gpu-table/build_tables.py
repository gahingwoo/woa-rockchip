#!/usr/bin/env python3
# build_tables.py - compile the ACPI tables of the driver package.
#
#   python3 -I tools/gpu-table/build_tables.py DIR
#
# Windows loads one table from System32\acpitabl.dat. What it can have comes
# in parts, one source each: <chip>-gpu.asl and <chip>-video.asl. (No NPU: the
# supply of the RK3588's is a regulator of the board, which no table can check.)
# This makes a table of every combination of the parts a chip has,
# DIR/<chip>-<part>-<part>.aml: the bodies of their DefinitionBlocks one after
# the other in a new one. Two parts must not use a name twice; iasl says so,
# and its warnings are errors.
#
# Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
# SPDX-License-Identifier: GPL-2.0-only

import itertools
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
CHIPS = ('rk3576', 'rk3588')
PARTS = ('gpu', 'video')    # the order in the file names (gputable.ps1)


def source(chip, part, folder=HERE):
    return os.path.join(folder, f'{chip}-{part}.asl')


def parts_of(chip, folder=HERE):
    return [p for p in PARTS if os.path.isfile(source(chip, p, folder))]


def body(text, name):
    """What is between the braces of the only DefinitionBlock."""
    t = re.sub(r'/\*.*?\*/|//[^\n]*', '', text, flags=re.S)
    m = re.fullmatch(r'\s*DefinitionBlock\s*\([^)]*\)\s*\{(.*)\}\s*', t, re.S)
    if not m:
        sys.exit(f'{name}: want one DefinitionBlock and nothing else')
    return m.group(1)


def combine(chip, texts):
    """One ASL text of several. The same External in two parts is one."""
    seen, out = set(), []
    for name, text in texts:
        lines = []
        for line in body(text, name).split('\n'):
            key = ' '.join(line.split())
            if key.startswith('External'):
                if key in seen:
                    continue
                seen.add(key)
            lines.append(line)
        out.append('\n'.join(lines))
    return f'DefinitionBlock ("", "SSDT", 2, "GAHING", "RKTBL{chip[-2:]}", 1)\n{{{"".join(out)}}}\n'


def compile_asl(path, out):
    r = subprocess.run(['iasl', '-we', '-p', out[:-4], path], capture_output=True, text=True)
    if r.returncode or not os.path.isfile(out):
        sys.exit(f'{path}:\n{r.stdout}{r.stderr}')


def build(chip, out, folder=HERE):
    """Every combination; returns the names of the files."""
    names = []
    have = parts_of(chip, folder)
    for n in range(1, len(have) + 1):
        for some in itertools.combinations(have, n):
            texts = []
            for p in some:
                with open(source(chip, p, folder), encoding='ascii') as f:
                    texts.append((source(chip, p, folder), f.read()))
            name = f'{chip}-{"-".join(some)}'
            asl = os.path.join(out, f'_{name}.asl')
            with open(asl, 'w', encoding='ascii') as f:
                f.write(combine(chip, texts))
            compile_asl(asl, os.path.join(out, name + '.aml'))
            os.remove(asl)
            names.append(name + '.aml')
    return names


def main():
    if len(sys.argv) != 2:
        sys.exit('usage: build_tables.py DIR')
    os.makedirs(sys.argv[1], exist_ok=True)
    for chip in CHIPS:
        print(chip, ' '.join(build(chip, sys.argv[1])) or 'no table')


if __name__ == '__main__':
    main()
