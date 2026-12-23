#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Put the WinPE kit together: rockchip-winpe-kit-<version>.zip.

    make-kit.py <version> <folder> <out.zip>

<folder> holds
    media/     what goes onto the medium: woa-drivers, woa-audio, woa-deploy ...
    offline/   drivers that go only into boot.wim (NVMe)
    registry/  <Windows>/<driver>.json from driver-registry.py
    image/     startnet.cmd
kit.json beside this script says which driver is for which SoC and build.

Nothing of Microsoft may be in the kit: a program or driver that names
Microsoft as its maker, and a boot.wim, BCD or .efi file, stop this script.
"""
import hashlib
import json
import os
import re
import sys
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
TOP = ('media', 'offline', 'registry', 'image')
NOT_OURS = re.compile(r'(\.(wim|esd|efi|sdi|mui|ttf|cab|msi|ppkg)|/bcd)$', re.I)
MAKER = 'CompanyName'.encode('utf-16-le')
MICROSOFT = 'Microsoft Corp'.encode('utf-16-le')


def text(b):
    return b.decode('utf-16') if b[:2] in (b'\xff\xfe', b'\xfe\xff') else b.decode('latin-1')


def main():
    if len(sys.argv) != 4:
        raise SystemExit(__doc__)
    version, src, out = sys.argv[1:]
    files = {}
    for top in TOP:
        for d, _, names in os.walk(os.path.join(src, top)):
            for n in names:
                p = os.path.join(d, n)
                files[os.path.relpath(p, src).replace(os.sep, '/')] = open(p, 'rb').read()
    for p, b in files.items():
        at = b.find(MAKER)
        if NOT_OURS.search(p) or (b[:2] == b'MZ' and at >= 0 and MICROSOFT in b[at:at + 120]):
            raise SystemExit(f'{p} is not ours to give away')

    kit = json.load(open(os.path.join(HERE, 'kit.json')))
    names = {p.lower(): p for p in files}
    if 'image/startnet.cmd' not in files:
        raise SystemExit('no image/startnet.cmd')
    for d in kit['offline']:
        n = d['dir']
        for ext in ('inf', 'sys', 'cat'):
            if f'{d["from"]}/{n}.{ext}'.lower() not in names:
                raise SystemExit(f'{d["from"]} has no {n}.{ext}')
        for r in kit['registry']:
            if d['builds'][0] <= r['builds'][1] and d['builds'][1] >= r['builds'][0]:
                if f'registry/{r["dir"]}/{n}.json' not in files:
                    raise SystemExit(f'no registry/{r["dir"]}/{n}.json')

    # What load-drivers.cmd loads in WinPE when the device is there.
    rows = []
    for d in kit.pop('drvload'):
        n = d['dir'].split('/')[-1]
        inf = names.get(f'media/{d["dir"]}/{n}.inf'.lower())
        if not inf:
            raise SystemExit(f'no {d["dir"]}/{n}.inf')
        # comments out: they may name IDs the driver does not take
        body = '\n'.join(x.split(';')[0] for x in text(files[inf]).splitlines())
        for hid in sorted(set(re.findall(r'ACPI\\(\w+)', body))):
            rows.append(f'{hid} {d["builds"][0]} {d["builds"][1]} {inf[6:].replace("/", chr(92))}')
    files['media/woa-debug/drvload.txt'] = ('\r\n'.join(rows) + '\r\n').encode()

    kit['version'] = version
    files['kit.json'] = (json.dumps(kit, indent=1) + '\n').encode()
    files['SHA256SUMS.txt'] = ''.join(f'{hashlib.sha256(files[p]).hexdigest()}  {p}\n' for p in sorted(files)).encode()
    with zipfile.ZipFile(out, 'w', zipfile.ZIP_DEFLATED) as z:
        for p in sorted(files):
            i = zipfile.ZipInfo(p, (2026, 1, 1, 0, 0, 0))
            i.compress_type = zipfile.ZIP_DEFLATED
            i.external_attr = 0o644 << 16
            z.writestr(i, files[p])
    print(f'{out}: {len(files)} files, {os.path.getsize(out)} bytes')


if __name__ == '__main__':
    main()
