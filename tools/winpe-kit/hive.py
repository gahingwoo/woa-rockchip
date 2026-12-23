#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Read a registry hive file on any system: read_hive(path) gives
{key path: {value name: (type, bytes)}}, the default value under ""."""
import struct


def read_hive(path):
    b = open(path, 'rb').read()
    if b[:4] != b'regf':
        raise SystemExit(f'{path}: not a registry hive')
    if b[4:8] != b[8:12]:
        raise SystemExit(f'{path}: not closed properly')

    def u32(o):
        return struct.unpack_from('<I', b, o)[0]

    def u16(o):
        return struct.unpack_from('<H', b, o)[0]

    def cell(off):
        at = off + 0x1000
        size = -struct.unpack_from('<i', b, at)[0]
        if size <= 4:
            raise SystemExit(f'{path}: a free cell in use at {at:#x}')
        return at + 4, size - 4

    def text(at, n, ascii_):
        return b[at:at + n].decode('latin-1' if ascii_ else 'utf-16-le')

    def kids(off):
        at, _ = cell(off)
        sig, n = b[at:at + 2], u16(at + 2)
        if sig in (b'lf', b'lh'):
            return [u32(at + 4 + 8 * i) for i in range(n)]
        got = [u32(at + 4 + 4 * i) for i in range(n)]
        return got if sig == b'li' else [k for g in got for k in kids(g)]

    def data(vk):
        n = u32(vk + 4)
        if n & 0x80000000:
            return b[vk + 8:vk + 8 + (n & 0x7fffffff)]
        if not n:
            return b''
        at, _ = cell(u32(vk + 8))
        if n > 16344 and b[at:at + 2] == b'db':
            parts, out = cell(u32(at + 4))[0], b''
            for i in range(u16(at + 2)):
                out += b[(p := cell(u32(parts + 4 * i))[0]):p + 16344]
            return out[:n]
        return b[at:at + n]

    out = {}

    def walk(off, name):
        nk, _ = cell(off)
        vals = out[name] = {}
        if u32(nk + 36):
            lst, _ = cell(u32(nk + 40))
            for i in range(u32(nk + 36)):
                vk, _ = cell(u32(lst + 4 * i))
                vals[text(vk + 20, u16(vk + 2), u16(vk + 16) & 1)] = (u32(vk + 12), data(vk))
        if u32(nk + 20):
            for k in kids(u32(nk + 28)):
                c, _ = cell(k)
                n = text(c + 76, u16(c + 72), u16(c + 2) & 0x20)
                walk(k, f'{name}\\{n}' if name else n)

    walk(u32(36), '')
    return out
