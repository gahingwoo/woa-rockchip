#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""CI: get WinPE as it is in a Windows ISO, without the 4 GB of Windows.

    fetch-pe.py <19045|22631|26100|26100-zh> <out.esd>

Microsoft's media creation tool downloads one .esd, whose first three images
are the files of the ISO, WinPE, and WinPE with Setup (boot.wim). They stand
at its start, so only that part and the tables are downloaded, into a sparse
file of the full size: images 1 to 3 can be used, the editions cannot.
"""
import os
import struct
import subprocess
import sys
import urllib.request

BASE = 'http://dl.delivery.mp.microsoft.com/filestreamingservice/files/'
ESD = {
    '19045': '0796d7b4-b59c-4aac-9b29-64666728c3e3/19045.3803.231204-0204.22h2_release_svc_refresh_CLIENTCONSUMER_RET_A64FRE_en-us.esd',
    '22631': '48c0db41-e529-47bb-8049-b8d2f2708271/22631.2861.231204-0538.23H2_NI_RELEASE_SVC_REFRESH_CLIENTCONSUMER_RET_A64FRE_en-us.esd',
    '26100': '37acc189-7f4f-4e07-976c-1cf0a099ec79/26100.4349.250607-1500.ge_release_svc_refresh_CLIENTCONSUMER_RET_A64FRE_en-us.esd',
    '26100-zh': 'e8cb0820-53b3-437e-b13d-e4f133a4a686/26100.4349.250607-1500.ge_release_svc_refresh_CLIENTCONSUMER_RET_A64FRE_zh-cn.esd',
}
SOLID = 0x10


def res(b):
    return (int.from_bytes(b[:7], 'little'), b[7], *struct.unpack('<QQ', b[8:24]))


def main():
    url, out = BASE + ESD[sys.argv[1]], sys.argv[2]

    def get(a, b):
        r = urllib.request.Request(url, headers={'Range': f'bytes={a}-{b - 1}'})
        return urllib.request.urlopen(r, timeout=120)

    size = int(urllib.request.urlopen(urllib.request.Request(url, method='HEAD')).headers['Content-Length'])
    head = get(0, 208).read()
    table = res(head[48:72])
    rows = get(table[2], table[2] + table[0]).read()
    solid = sorted(r[2] for r in (res(rows[i:i + 24]) for i in range(0, len(rows), 50)) if r[1] & SOLID and r[3] == 1 << 32)
    # The fourth solid block is the Windows editions; of the later ones only the start, which describes them.
    parts = [(0, solid[3]), *((s, min(s + (1 << 18), size)) for s in solid[3:]), (table[2], size)]
    with open(out, 'wb') as f:
        if os.name == 'nt':
            subprocess.run(['fsutil', 'sparse', 'setflag', out], check=True)
        f.truncate(size)
        for a, b in parts:
            f.seek(a)
            r = get(a, b)
            while chunk := r.read(1 << 20):
                f.write(chunk)
            if f.tell() != b:
                raise SystemExit(f'{url}: ended early')
    print(f'{out}: {sum(b - a for a, b in parts) >> 20} MB of {size >> 20} MB')


if __name__ == '__main__':
    main()
