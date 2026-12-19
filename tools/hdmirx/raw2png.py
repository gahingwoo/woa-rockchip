#!/usr/bin/env python3
"""Turn rk3xhdmirx's one-frame dump (C:\\Windows\\Temp\\hdmirx-frame.raw) into a PNG.

The layout comes from Device Parameters: CaptureWidth, CaptureHeight,
CapturePixFmt (0 RGB stored as 3 bytes per pixel, 1 YUV422 as NV16, 2 YUV444
as NV24, 3 YUV420 as NV12), CaptureStrideY, CaptureStrideUV, CaptureUVOffset.
YUV is taken as BT.709 limited range. Standard library only.

    raw2png.py hdmirx-frame.raw out.png W H PIXFMT STRIDEY STRIDEUV UVOFFSET [--swap-uv] [--rgb]

Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
SPDX-License-Identifier: GPL-2.0-only
"""
import struct
import sys
import zlib


def clamp(v):
    return 0 if v < 0 else 255 if v > 255 else int(v)


def yuv(y, u, v):
    c, d, e = 1.164 * (y - 16), u - 128, v - 128
    return clamp(c + 1.793 * e), clamp(c - 0.213 * d - 0.533 * e), clamp(c + 2.112 * d)


def main(a):
    if len(a) < 8:
        sys.exit(__doc__)
    raw = open(a[0], 'rb').read()
    out = a[1]
    w, h, fmt, sy, suv, uvo = (int(x, 0) for x in a[2:8])
    swap = '--swap-uv' in a
    rgb_order = '--rgb' in a
    rows = []
    for yy in range(h):
        row = bytearray(b'\0')
        if fmt == 0:
            line = raw[yy * sy: yy * sy + w * 3]
            for x in range(w):
                p, q, r = line[3 * x: 3 * x + 3]
                row += bytes((p, q, r) if rgb_order else (r, q, p))
        else:
            ly = raw[yy * sy: yy * sy + w]
            uvrow = yy // 2 if fmt == 3 else yy
            luv = raw[uvo + uvrow * suv: uvo + uvrow * suv + suv]
            for x in range(w):
                if fmt == 2:
                    u, v = luv[2 * x], luv[2 * x + 1]
                else:
                    u, v = luv[x & ~1], luv[(x & ~1) + 1]
                if swap:
                    u, v = v, u
                row += bytes(yuv(ly[x], u, v))
        rows.append(bytes(row))
    png = b'\x89PNG\r\n\x1a\n'

    def chunk(t, d):
        return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)

    png += chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0))
    png += chunk(b'IDAT', zlib.compress(b''.join(rows), 6))
    png += chunk(b'IEND', b'')
    open(out, 'wb').write(png)


if __name__ == '__main__':
    main(sys.argv[1:])
