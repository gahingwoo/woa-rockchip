#!/usr/bin/env python3
# cxstruct.py - is every structure for WiFiCx followed by zeros?
#
#   cxstruct.py [--known known.txt] <driver folder> ...
#   cxstruct.py --selftest
#
# WiFiCx of Windows 11 26100 reads past the end of a structure of an older
# version, without a look at Size (drivers/include/cx_padded.h). A WIFI_
# structure with a Size field, declared as a plain variable or a member, is
# reported; CX_PADDED<...> and a reference or pointer to one are right.
#
# SPDX-License-Identifier: GPL-2.0-only

import glob
import os
import re
import sys

# Every WIFI_ structure with a Size in wificx.h 1.0 to 1.2 (WDK 26100) ends
# in one of these; WIFI_BAND_INFO and WIFI_PHY_INFO have none and no version.
PLAIN = re.compile(r'(?<![<\w])(WIFI_\w*(?:_CAPABILITIES|_CONFIG|_TX_DEMUX|_LIST))[ \t\r\n]+(\w+)[ \t\r\n]*(?=[;,=\[{])')


def clean(text):
    """Without comments and strings; line numbers stay."""
    keep = lambda m: '\n' * m[0].count('\n') + ' '
    return re.sub(r'/\*.*?\*/|//[^\n]*|"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'', keep, text, flags=re.S)


def check(path, text):
    text = clean(text)
    return [f'{path}:{text.count(chr(10), 0, m.start(1)) + 1}: {m[1]} {m[2]}: '
            f'needs zeros behind it, CX_PADDED<{m[1]}> (drivers/include/cx_padded.h)'
            for m in PLAIN.finditer(text)]


def selftest():
    wrong = ['WIFI_STATION_CAPABILITIES sta;', 'static WIFI_DEVICE_CAPABILITIES dev = {};',
             'struct X {\n    WIFI_BAND_CAPABILITIES\n  caps; };', 'WIFI_DEVICE_CONFIG a, b;',
             'WIFI_ADAPTER_TX_DEMUX demux[2];', 'WIFI_PHY_CAPABILITIES caps{};']
    right = ['CX_PADDED<WIFI_STATION_CAPABILITIES> staPad;', 'WIFI_STATION_CAPABILITIES &sta = staPad.Value;',
             'WIFI_STATION_CAPABILITIES *p;', '// WIFI_STATION_CAPABILITIES sta;', 'x = sizeof(WIFI_STATION_CAPABILITIES);',
             'WIFI_BAND_INFO bands[2];', 'NET_ADAPTER_TX_CAPABILITIES tx;', 'WIFI_DEVICE_CONFIG_INIT(&cfg, 1);']
    bad = [t for t in wrong if not check('t', t)] + [t for t in right if check('t', t)]
    if len(check('t', '\n\nWIFI_DEVICE_CONFIG cfg;')) != 1 or ':3:' not in check('t', '\n\nWIFI_DEVICE_CONFIG cfg;')[0]:
        bad.append('line number')
    for t in bad:
        print('selftest:', repr(t))
    return 1 if bad else 0


def main(argv):
    if argv == ['--selftest']:
        return selftest()
    known = []
    if argv[:1] == ['--known']:
        with open(argv[1], encoding='utf-8') as f:
            known = [s.strip() for s in f if s.strip() and not s.startswith('#')]
        argv = argv[2:]
    files = sorted(p for d in argv for e in ('c', 'cpp', 'h', 'hpp')
                   for p in glob.glob(os.path.join(d, '**', '*.' + e), recursive=True))
    if not files:
        print('no sources')
        return 1
    failed = 0
    for p in files:
        with open(p, encoding='utf-8', errors='replace') as f:
            for m in check(p, f.read()):
                if any(k in m for k in known):
                    print('known:', m)
                else:
                    print(m)
                    failed = 1
    return failed


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
