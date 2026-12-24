#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""What DISM /Add-Driver wrote into the SYSTEM hive for our storage drivers.

    driver-registry.py <SYSTEM before> <SYSTEM after> <out folder>

The two hives are of the same WinPE, before and after DISM added the drivers.
One <driver>.json per driver comes out: the keys and values that are about
it, for Maskrom Studio to write into the boot.wim of the user's own ISO
(src/woa/winpe-local.ts there). Our drivers and what their INFs say are in
it, and nothing of Windows.

The number in oemN.inf depends on the image, so it is written "oem#.inf".
The Tag of a service and its place in GroupOrderList, OemInfMap and the date
are the image's own: they are left out here and made by whoever writes the
values. Anything else that changed and belongs to no driver is an error, so
that nothing DISM does is missed.
"""
import json
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hive import read_hive  # noqa: E402

TEXT = {1, 2, 7}
SERVICES = 'ControlSet001\\Services\\'
DB = 'DriverDatabase\\'


def is_text(kind):
    # device property types (0xffff0012 is a string, 0xffff0019 an indirect one)
    return kind in TEXT or kind & 0xffff0fff in (0xffff0012, 0xffff0019)


def extract(before, after):
    changed = {}
    for key, vals in after.items():
        new = {n: v for n, v in vals.items() if before.get(key, {}).get(n) != v}
        if new or key not in before:
            changed[key] = new
    drivers = {}
    for key, vals in changed.items():
        m = re.fullmatch(r'DriverDatabase\\DriverInfFiles\\(oem\d+\.inf)', key, re.I)
        if m:
            drivers[m[1].lower()] = {'package': vals['Active'][1].decode('utf-16-le').rstrip('\0'), 'keys': {}}
    if not drivers:
        raise SystemExit('DISM added no driver')
    services = {}
    for key, vals in changed.items():
        if key.startswith(SERVICES) and 'Owners' in vals:
            owner = vals['Owners'][1].decode('utf-16-le').split('\0')[0].lower()
            services[key.lower()] = owner
            # what the INF says about its messages in the event log
            services[f'{SERVICES}EventLog\\System\\{key[len(SERVICES):]}'.lower()] = owner

    left = []
    for key, vals in sorted(changed.items()):
        low = key.lower()
        owner = next((o for o, d in drivers.items()
                      if low == f'driverdatabase\\driverinffiles\\{o}'
                      or (low + '\\').startswith(f'{DB}driverpackages\\{d["package"]}\\'.lower())), None)
        owner = owner or next((o for s, o in services.items() if (low + '\\').startswith(s + '\\')), None)
        if owner:
            drivers[owner]['keys'][key] = vals
            continue
        for name, v in list(vals.items()):
            if low.startswith('driverdatabase\\deviceids\\') and name.lower() in drivers:
                drivers[name.lower()]['keys'].setdefault(key, {})[name] = v
                del vals[name]
        if low.startswith('setup\\setupcl'):
            continue  # the time DISM last opened the hive
        for name in vals:
            if low == 'driverdatabase' and name in ('OemInfMap', 'UpdateDate'):
                continue
            if low == 'controlset001\\control\\grouporderlist':
                continue
            left.append(f'{key}\\{name}')
        if not vals and not any(key in d['keys'] or k.startswith(key + '\\') for d in drivers.values() for k in d['keys']):
            left.append(key)
    if left:
        raise SystemExit('DISM also changed:\n  ' + '\n  '.join(left))

    out = {}
    for oem, d in drivers.items():
        keys = []
        for key, vals in d['keys'].items():
            row = []
            for name, (kind, data) in sorted(vals.items()):
                if name == 'Tag' and key.startswith(SERVICES):
                    continue
                if name == 'ImportDate':
                    continue
                if is_text(kind):
                    data = re.sub(re.escape(oem), 'oem#.inf', data.decode('utf-16-le'), flags=re.I).encode('utf-16-le')
                row.append([re.sub(f'^{re.escape(oem)}$', 'oem#.inf', name, flags=re.I), kind, data.hex()])
            keys.append([re.sub(re.escape(oem) + '$', 'oem#.inf', key, flags=re.I), row])
        inf = d['package'].split('_arm64_')[0]
        out[inf[:-4].lower()] = {'format': 1, 'package': d['package'], 'inf': inf, 'keys': keys}
    return out


def main():
    if len(sys.argv) != 4:
        raise SystemExit(__doc__)
    os.makedirs(sys.argv[3], exist_ok=True)
    for name, d in extract(read_hive(sys.argv[1]), read_hive(sys.argv[2])).items():
        with open(os.path.join(sys.argv[3], name + '.json'), 'w', newline='\n') as f:
            json.dump(d, f, indent=1)
            f.write('\n')
        print(f'{name}: {len(d["keys"])} keys')


if __name__ == '__main__':
    main()
