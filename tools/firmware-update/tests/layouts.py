#!/usr/bin/env python3
"""Firmware images and eMMC contents with the real layouts of our boards, made
from numbers only: partition table, idblock with its SHA-256 sums, FIT with the
images, sizes and checksums of the releases, UEFI settings, and behind it a
system. The payload is a pattern. Also the test's own answer to "does this
start?", from the rules of the BootROM and the SPL and not from fwcore.c.

SPDX-License-Identifier: GPL-2.0-only
"""
import hashlib
import struct
import zlib

SEC = 512


def fnv(name, version):
    return hashlib.sha256(f'{name} {version}'.encode()).digest()


def payload(name, version, size, same=0.5):
    """A pattern in a few places, the rest zeros: like a real image, much of it is the same in two versions."""
    b = bytearray(size)
    spots = max(3, min(12, size // 16384))
    for i in range(spots):
        at = (size - SEC) * i // (spots - 1)
        v = 'same' if i < spots * same and i else version
        b[at:at + SEC] = (fnv(f'{name}{i}', v) * 16)[:min(SEC, size - at)]
    return b


class Board:
    def __init__(self, **k):
        self.__dict__.update(k)


A3576 = [('atf-1', 0, 8192), ('atf-2', 8192, 118784), ('atf-3', 126976, 7168), ('fdt', 135168, 186368),
         ('edk2', 323584, 13631488)]
BOARDS = {
    'tspi3m': Board(id='tspi3m', smbios='TaishanPi 3M', compatible='lckfb,tspi-3m-rk3576', desc='rk3576-lckfb-tspi-3m',
                    asset='TaishanPi3M-emmc-edk2-%s.img', features='TaishanPi3M', stamp='rk3576-TaishanPi3M-%s', fit=16384, total=4096,
                    images=A3576, nvname='nvdata', nv=(43648, 384), parts=[(64, 131071, 'firmware')], os_first=131072, end=65536, idb=(152, 248)),
    'cm5io': Board(id='cm5io', smbios='CM5-IO', compatible='armsom,cm5-io', desc='rk3576-armsom-cm5-io',
                   asset='CM5IO-emmc-edk2-%s.img', features='CM5IO', stamp='rk3576-CM5IO-%s', fit=16384, total=4096,
                   images=A3576, nvname='nvdata', nv=(43648, 384), parts=[(64, 131071, 'firmware')], os_first=131072, end=65536, idb=(152, 244)),
    'tspi4m': Board(id='tspi4m', smbios='TaishanPi 4M', compatible='lckfb,tspi-4m-rk3588', desc='tspi-4m',
                    asset='tspi-4m_UEFI_Release_%s.img', features='tspi4m', stamp='v1.1-tspi4m.%s', fit=2048, total=2560,
                    images=[('edk2', 0, 5242880), ('atf-1', 5242880, 135168), ('atf-2', 5378048, 9493), ('atf-3', 5387776, 8192),
                            ('optee', 5395968, 530920), ('fdt', 5926912, 7829)],
                    nvname='nvdata', nv=(15872, 384), parts=[(2048, 18431, 'uboot')], os_first=32768, end=13645, idb=(156, 256)),
    'tspi1m': Board(id='tspi1m', smbios='LCKFB TaishanPi 1M', compatible='lckfb,tspi-rk3566', desc='rk3566-lckfb-tspi',
                    asset='TAISHANPI-1M_EFI.img.gz', features='tspi1m', stamp='v2.3-tspi1m.%s', fit=20480, total=3049,
                    images=[('atf-1', 0, 106496), ('atf-2', 106496, 7764), ('atf-3', 114688, 20739), ('atf-4', 135680, 40960),
                            ('atf-5', 176640, 8192), ('atf-6', 184832, 8192), ('optee', 193024, 465320), ('fdt', 658432, 57604),
                            ('uboot', 0x100000 - 3072, 2097152)],
                    nvname=None, nv=(26368, 256), parts=[(64, 20479, 'loader'), (20480, 30719, 'uboot')], os_first=30720, end=32768, idb=(116, 268)),
}


def gpt(parts, disk):
    def guid(n):
        return hashlib.md5(str(n).encode()).digest()
    ents = bytearray(128 * 128)
    for i, (a, z, name) in enumerate(parts):
        ents[i * 128:i * 128 + 128] = guid('type' + name) + guid(i) + struct.pack('<QQQ', a, z, 0) + name.encode('utf-16le').ljust(72, b'\0')
    h = struct.pack('<8sIIIIQQQQ16sQIII', b'EFI PART', 0x10000, 92, 0, 0, 1, disk - 1, 34, disk - 34, guid('disk'), 2, 128, 128, zlib.crc32(ents))
    h = h[:16] + struct.pack('<I', zlib.crc32(h)) + h[20:]
    mbr = bytes(446) + b'\0\0\2\0\xee\xff\xff\xff\1\0\0\0' + struct.pack('<I', disk - 1) + bytes(48) + b'\x55\xaa'
    return mbr + h.ljust(SEC, b'\0') + bytes(ents)


def idblock(b, version):
    h = bytearray(2048)
    h[:4] = b'RKNS'
    struct.pack_into('<II', h, 8, 2 << 16, 1)
    body, at = b'', 4
    for i, n in enumerate(b.idb):
        d = bytes(payload('idb%d' % i, version, n * SEC))
        struct.pack_into('<I', h, 120 + 88 * i, at | n << 16)
        h[144 + 88 * i:176 + 88 * i] = hashlib.sha256(d).digest()
        body += d
        at += n
    h[0x600:0x620] = hashlib.sha256(h[:0x600]).digest()
    return bytes(h) + body


def fdt(total, tree):
    strings, out = bytearray(), bytearray()

    def emit(name, node):
        nonlocal out
        out += struct.pack('>I', 1) + name.encode() + b'\0'
        out += bytes(-len(out) % 4)
        for k, v in node.items():
            if isinstance(v, dict):
                continue
            v = struct.pack('>I', v & 0xffffffff) if isinstance(v, int) else v.encode() + b'\0' if isinstance(v, str) else v
            out += struct.pack('>III', 3, len(v), len(strings)) + v
            out += bytes(-len(out) % 4)
            strings.extend(k.encode() + b'\0')
        for k, v in node.items():
            if isinstance(v, dict):
                emit(k, v)
        out += struct.pack('>I', 2)
    emit('', tree)
    out += struct.pack('>I', 9)
    n = 56 + len(out) + len(strings)
    assert n <= total, n
    return (struct.pack('>10I', 0xd00dfeed, total, 56, 56 + len(out), 40, 17, 16, 0, len(strings), len(out)) + bytes(16) + out + strings).ljust(total, b'\0')


def make(b, version, desc=None, nv=None):
    """A release image: sectors 0 to the end."""
    img = bytearray(b.end * SEC)
    img[:34 * SEC] = gpt([p for p in b.parts], 32768)
    idb = idblock(b, version)
    img[64 * SEC:64 * SEC + len(idb)] = idb
    base, ext = b.fit * SEC, (b.total + 511) & ~511
    nv = nv or b.nv
    images = {}
    for name, off, size in b.images:
        d = payload(name, version, size)
        big = name in ('edk2', 'uboot')
        if big:
            s = (b.stamp % version).encode('utf-16le') + b'\0\0'
            d[40960:40960 + len(s)] = s
        if name == 'uboot':
            d[0x1e0000:] = b'\xff' * 0x20000
        at = base + ext + off
        img[at:at + size] = d
        images[name] = {'data-size': size, 'data-offset': off}
        # The releases of today: no checksum on EDK2, but on the 4M.
        if not big or b.id == 'tspi4m':
            images[name]['hash'] = {'value': hashlib.sha256(d).digest(), 'algo': 'sha256'}
    if b.nvname:
        images['nvdata'] = {'data-size': nv[1] * SEC, 'data-offset': nv[0] * SEC - base - ext}
        if b.end > nv[0]:       # the 4M's file ends before its settings
            img[nv[0] * SEC:(nv[0] + nv[1]) * SEC] = b'\xff' * (nv[1] * SEC)
    img[base:base + b.total] = fdt(b.total, {'images': images, 'configurations': {'default': 'conf', 'conf': {'description': desc or b.desc}}})
    return bytes(img)


def settings(b):
    s = bytearray(hashlib.sha256(b'settings').digest() * (b.nv[1] * 16))
    s[16:32] = bytes.fromhex('8d2bf1ff96768b4ca9852747075b4f50')
    s[0x28:0x2c] = b'_FVH'
    return bytes(s)


def emmc(b, version, parts=None, system=2048):
    """An eMMC with that firmware, settings of its own, a system behind it, and things of others in the gaps."""
    disk = b.os_first + system
    d = bytearray(make(b, version).ljust(disk * SEC, b'\0'))
    d[:34 * SEC] = gpt(parts or b.parts + [(b.os_first, disk - 35, 'system')], disk)
    d[b.nv[0] * SEC:(b.nv[0] + b.nv[1]) * SEC] = settings(b)
    d[b.os_first * SEC:] = hashlib.sha256(b'system').digest() * ((disk - b.os_first) * 16)
    if b.os_first > 65536:      # RK3576: the "start Armbian once" record and Armbian's U-Boot
        d[0x3fff * SEC:0x4000 * SEC] = b'REQUEST!' * 64
        d[65536 * SEC:65540 * SEC] = b'U-Boot..' * 256
    return bytes(d)


# -- does it start? ------------------------------------------------------------

def idb_at(d, lba):
    h = d[lba * SEC:lba * SEC + 2048]
    if h[:4] != b'RKNS' or hashlib.sha256(h[:0x600]).digest() != h[0x600:0x620]:
        return False
    for i in range(struct.unpack_from('<I', h, 8)[0] >> 16):
        v = struct.unpack_from('<I', h, 120 + 88 * i)[0]
        a = (lba + (v & 0xffff)) * SEC
        if hashlib.sha256(d[a:a + (v >> 16) * SEC]).digest() != h[144 + 88 * i:176 + 88 * i]:
            return False
    return True


def starts(b, d, versions, second=True):
    """'maskrom', 'no fit', 'CRASH' or the version that starts. versions: {name: release image}"""
    if not idb_at(d, 64) and not (second and idb_at(d, 1088)):
        return 'maskrom'
    base = b.fit * SEC
    if d[base:base + 4] != b'\xd0\x0d\xfe\xed':
        return 'no fit'
    nv = range(b.nv[0] * SEC, (b.nv[0] + b.nv[1]) * SEC)
    end = max(base + ((b.total + 511) & ~511) + o + s for _, o, s in b.images)
    for name, img in versions.items():      # with a mark, the whole FIT has to be one of them
        if d[base:min(end, nv.start)] == img[base:min(end, nv.start)]:
            return name
    return 'CRASH'
