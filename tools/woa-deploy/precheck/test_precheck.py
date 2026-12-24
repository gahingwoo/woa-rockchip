#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Tests of woa-precheck against a synthetic Windows tree.

Every hive and every PE file here is written by this test; no Microsoft
file is used.  Usage: test_precheck.py <path to woa-precheck>"""
import os
import shutil
import struct
import subprocess
import sys
import tempfile

SZ, DWORD, BIN = 1, 4, 3


def hive(tree):
    """tree = (values, subkeys); values {name: int | str | bytes}."""
    data = bytearray(b'\0' * 0x20)          # the hbin header

    def alloc(payload):
        off = len(data)
        size = (len(payload) + 4 + 7) & ~7
        data.extend(struct.pack('<i', -size) + payload)
        data.extend(b'\0' * (size - 4 - len(payload)))
        return off

    def value(name, v):
        if isinstance(v, int):
            typ, size, ptr = DWORD, 0x80000004, v
        else:
            typ, raw = (SZ, (v + '\0').encode('utf-16-le')) if isinstance(v, str) else (BIN, v)
            size, ptr = len(raw), alloc(raw)
        n = name.encode()
        return alloc(b'vk' + struct.pack('<HIIIHH', len(n), size, ptr, typ, 1, 0) + n)

    def key(name, node):
        values, subkeys = node
        kids = [(k, key(k, subkeys[k])) for k in sorted(subkeys, key=str.upper)]
        vals = [value(k, v) for k, v in values.items()]
        vl = alloc(b''.join(struct.pack('<I', v) for v in vals)) if vals else 0xffffffff
        sl = 0xffffffff
        if kids:
            sl = alloc(b'lf' + struct.pack('<H', len(kids)) +
                       b''.join(struct.pack('<I4s', o, k.encode()[:4].ljust(4, b'\0')) for k, o in kids))
        n = name.encode()
        return alloc(b'nk' + struct.pack('<HQIIIIIIIIIIIIIIIHH', 0x20, 0, 0, 0, len(kids), 0, sl,
                                         0xffffffff, len(vals), vl, 0xffffffff, 0xffffffff,
                                         0, 0, 0, 0, 0, len(n), 0) + n)

    root = key('ROOT', tree)
    data.extend(b'\0' * (-len(data) % 4096))
    data[0:12] = b'hbin' + struct.pack('<II', 0, len(data))
    head = bytearray(4096)
    head[0:4] = b'regf'
    struct.pack_into('<II', head, 4, 1, 1)
    struct.pack_into('<II', head, 0x24, root, len(data))
    return bytes(head + data)


def pe(machine=0xaa64, exports=(), imports=()):
    """imports = [(module, [names])]"""
    rva0 = 0x1000
    sec = bytearray()
    dirs = [(0, 0)] * 16
    if exports:
        names = sorted(exports)
        sec = bytearray(40 + 4 * len(names))
        for i, n in enumerate(names):
            struct.pack_into('<I', sec, 40 + 4 * i, rva0 + len(sec))
            sec += n.encode() + b'\0'
        struct.pack_into('<II', sec, 24, len(names), 0)
        struct.pack_into('<I', sec, 32, rva0 + 40)
        dirs[0] = (rva0, len(sec))
    if imports:
        sec = bytearray(20 * (len(imports) + 1))
        for i, (mod, names) in enumerate(imports):
            hints = []
            for n in names:
                hints.append(rva0 + len(sec))
                sec += b'\0\0' + n.encode() + b'\0'
            sec += b'\0' * (-len(sec) % 8)
            thunks = rva0 + len(sec)
            sec += b''.join(struct.pack('<Q', h) for h in hints) + b'\0' * 8
            name = rva0 + len(sec)
            sec += mod.encode() + b'\0'
            struct.pack_into('<IIIII', sec, 20 * i, thunks, 0, 0, name, thunks)
        dirs[1] = (rva0, len(sec))
    sec += b'\0' * 16
    out = bytearray(0x400)
    out[0:2] = b'MZ'
    struct.pack_into('<I', out, 0x3c, 0x40)
    out[0x40:0x44] = b'PE\0\0'
    struct.pack_into('<HHIIIHH', out, 0x44, machine, 1, 0, 0, 0, 240, 0x2022)
    opt = 0x58
    struct.pack_into('<H', out, opt, 0x20b)
    struct.pack_into('<I', out, opt + 108, 16)
    for i, (r, s) in enumerate(dirs):
        struct.pack_into('<II', out, opt + 112 + 8 * i, r, s)
    st = opt + 240
    out[st:st + 8] = b'.rdata\0\0'
    struct.pack_into('<IIII', out, st + 8, len(sec), rva0, len(sec), 0x400)
    return bytes(out + sec)


def svc(start, image=None, typ=1, group=None):
    v = {'Start': start, 'Type': typ}
    if image:
        v['ImagePath'] = image
    if group:
        v['Group'] = group
    return (v, {})


class Tree:
    """A deployment that starts; each test breaks one thing."""

    def __init__(self):
        self.build = '22631'
        self.services = {
            'sdstor': svc(0),
            'sdbus': svc(4),
            'dwcsdhc': svc(0, r'\SystemRoot\System32\drivers\dwcsdhc.sys'),
            'disk': svc(0, r'System32\drivers\disk.sys'),
            'WdBoot': svc(0, None, group='Early-Launch'),
            'Themes': svc(2, typ=0x20),
        }
        self.packages = {'dwcsdhc.inf_arm64_0123456789abcdef': ({}, {})}
        self.acpi = {'RKCP0D40': ({'oem0.inf': b'\x01\xff\0\0'}, {})}
        self.files = {
            'System32/ntoskrnl.exe': pe(exports=['IoCreateDevice', 'KeBugCheckEx', 'ExAllocatePool2']),
            'System32/DRIVERS/sdport.sys': pe(exports=['SdPortInitialize', 'SdPortCompleteRequest']),
            'System32/DRIVERS/sdstor.sys': pe(imports=[('ntoskrnl.exe', ['IoCreateDevice'])]),
            'System32/DRIVERS/disk.sys': pe(imports=[('ntoskrnl.exe', ['IoCreateDevice'])]),
            'System32/DRIVERS/WdBoot.sys': pe(),
            # the registry says drivers, the disk says DRIVERS: Windows does not care
            'System32/DRIVERS/dwcsdhc.sys': pe(imports=[('ntoskrnl.exe', ['KeBugCheckEx']),
                                                        ('sdport.sys', ['SdPortInitialize'])]),
        }
        self.testsigning = b'\x01'
        # the format of small-boot-set's boot-set.tsv
        self.boot_set = ('# soc\tboard\tpackage\tinf\twhere\treason\n'
                         'all\tall\tdwcsdhc\tdwcsdhc.inf\twinpe,offline\teMMC host (boot-start).\n'
                         'RK3588\ttspi4m\trk3xnvme11\trk3xnvme.inf\twinpe,offline\tNVMe on the RK3588\n'
                         'all\tall\tmaliwddm\tmaliwddm.inf\tafter-sign-in\tGPU.\n')
        self.tsv = ('# soc\tservice\tinf\tstart\tminbuild\tmaxbuild\tnote\n'
                    '*\tsdstor\t-\t0\t-\t-\tinbox SD disk\n'
                    '*\tsdbus\t-\t4\t-\t-\tkept off the eMMC\n'
                    'RK3576\tdwcsdhc\tdwcsdhc.inf\t0\t19041\t-\teMMC host\n'
                    'RK3588\tstornvme\t-\t4\t-\t-\thangs on RK3588\n')

    def write(self, root):
        win = os.path.join(root, 'Windows')
        for rel, data in self.files.items():
            p = os.path.join(win, rel)
            os.makedirs(os.path.dirname(p), exist_ok=True)
            open(p, 'wb').write(data)
        cfg = os.path.join(win, 'System32', 'config')
        os.makedirs(cfg, exist_ok=True)
        system = ({}, {
            'Select': ({'Current': 1}, {}),
            'ControlSet001': ({}, {'Services': ({}, self.services)}),
            'DriverDatabase': ({}, {'DriverPackages': ({}, self.packages),
                                    'DeviceIds': ({}, {'ACPI': ({}, self.acpi)})}),
        })
        open(os.path.join(cfg, 'SYSTEM'), 'wb').write(hive(system))
        software = ({}, {'Microsoft': ({}, {'Windows NT': ({}, {'CurrentVersion': (
            {'CurrentBuildNumber': self.build}, {})})})})
        open(os.path.join(cfg, 'SOFTWARE'), 'wb').write(hive(software))
        elements = {'12000004': ({'Element': 'Windows'}, {})}
        if self.testsigning is not None:
            elements['16000049'] = ({'Element': self.testsigning}, {})
        bcd = ({}, {'Objects': ({}, {
            '{9dea862c-5cdd-4e70-acc1-f32b344d4795}': ({}, {'Description': ({'Type': 0x10100002}, {})}),
            '{11111111-2222-3333-4444-555555555555}': ({}, {'Description': ({'Type': 0x10200003}, {}),
                                                         'Elements': ({}, elements)}),
        })})
        open(os.path.join(root, 'BCD'), 'wb').write(hive(bcd))
        open(os.path.join(root, 'services.tsv'), 'w', newline='\n').write(self.tsv)
        open(os.path.join(root, 'boot-set.tsv'), 'w', newline='\n').write(self.boot_set)


def run(exe, t, soc='RK3576'):
    root = tempfile.mkdtemp(prefix='precheck-')
    try:
        t.write(root)
        r = subprocess.run([exe, '--windows', os.path.join(root, 'Windows'), '--bcd', os.path.join(root, 'BCD'),
                            '--services', os.path.join(root, 'services.tsv'), '--boot-set', os.path.join(root, 'boot-set.tsv'),
                            '--soc', soc,
                            '--out', os.path.join(root, 'report.txt')], capture_output=True, text=True, encoding='utf-8')
        assert open(os.path.join(root, 'report.txt'), encoding='utf-8').read() == r.stdout
        lines = [line for line in r.stdout.splitlines() if '\t' in line]
        assert (len(lines) != len(r.stdout.splitlines())) == (r.returncode == 2), r.stdout
        return r.returncode, [tuple(line.split('\t')) for line in lines]
    finally:
        shutil.rmtree(root)


CASES = []


def case(level, ident, subject=None, soc='RK3576'):
    def deco(fn):
        CASES.append((fn, level, ident, subject, soc))
        return fn
    return deco


@case(None, None)
def good(t):
    pass


@case('block', 'BCD-TESTSIGNING')
def testsigning_absent(t):
    t.testsigning = None


@case('block', 'BCD-TESTSIGNING')
def testsigning_off(t):
    t.testsigning = b'\0'


@case('block', 'START-TYPE', 'sdstor')
def sdstor_demand_start(t):
    t.services['sdstor'] = svc(3)


@case('block', 'START-TYPE', 'sdbus')
def sdbus_on(t):
    t.services['sdbus'] = svc(3)


@case('block', 'START-TYPE', 'dwcsdhc')
def host_not_boot_start(t):
    t.services['dwcsdhc'] = svc(3, r'\SystemRoot\System32\drivers\dwcsdhc.sys')


@case('block', 'SERVICE-MISSING', 'dwcsdhc')
def host_not_installed(t):
    del t.services['dwcsdhc']


@case('block', 'NOT-STAGED', 'dwcsdhc')
def not_in_driver_database(t):
    t.packages = {'dwcsdhcx.inf_arm64_0123456789abcdef': ({}, {})}
    t.boot_set = '# the service list alone must catch it\n'


@case('block', 'IMAGE-MISSING', 'dwcsdhc')
def file_missing(t):
    del t.files['System32/DRIVERS/dwcsdhc.sys']


@case('block', 'WRONG-ARCH', 'dwcsdhc')
def x64_driver(t):
    t.files['System32/DRIVERS/dwcsdhc.sys'] = pe(machine=0x8664)


@case('block', 'IMPORT-MISSING', 'dwcsdhc')
def import_of_a_newer_build(t):
    t.files['System32/DRIVERS/dwcsdhc.sys'] = pe(imports=[('ntoskrnl.exe', ['KeBugCheckEx', 'ExAllocatePool3'])])


@case('block', 'IMPORT-MISSING', 'dwcsdhc')
def sdport_too_old(t):
    t.files['System32/DRIVERS/dwcsdhc.sys'] = pe(imports=[('sdport.sys', ['SdPortInitialize', 'SdPortNewThing'])])


@case('block', 'IMPORT-MODULE', 'dwcsdhc')
def import_from_absent_file(t):
    t.files['System32/DRIVERS/dwcsdhc.sys'] = pe(imports=[('wificx.sys', ['WifiCxSomething'])])


@case('block', 'BUILD-TOO-OLD', 'dwcsdhc')
def build_too_old(t):
    t.build = '18363'


@case('block', 'BUILD-TOO-NEW', 'dwcsdhc')
def build_too_new(t):
    t.build = '26100'
    t.tsv = t.tsv.replace('19041\t-\teMMC', '19041\t22631\teMMC')


@case('block', 'BOOTSTART-FILE-MISSING', 'othervendor')
def critical_boot_start_without_file(t):
    t.services['othervendor'] = svc(0, r'System32\drivers\othervendor.sys')
    t.services['othervendor'][0]['ErrorControl'] = 3


@case('warn', 'BOOTSTART-FILE-MISSING', 'othervendor')
def boot_start_without_file(t):
    t.services['othervendor'] = svc(0, r'System32\drivers\othervendor.sys')


@case('warn', 'ELAM-THIRD-PARTY', 'otherelam')
def foreign_elam(t):
    t.services['otherelam'] = svc(0, r'System32\drivers\disk.sys', group='Early-Launch')


@case('warn', 'ACPI-ID-TWICE', 'RKCP0D40')
def two_packages_one_acpi_id(t):
    t.acpi['RKCP0D40'][0]['oem7.inf'] = b'\x01\xff\0\0'


@case('warn', 'STORNVME-ON-RK3588', 'stornvme', soc='RK3588')
def stornvme_beside_rk3xnvme(t):
    t.tsv = t.tsv.replace('RK3588\tstornvme\t-\t4', 'RK3588\tsdbus\t-\t4')    # no line for it: the warning alone
    t.services['stornvme'] = svc(0, r'System32\drivers\disk.sys')
    t.services['rk3xnvme'] = svc(0, r'System32\drivers\disk.sys')
    t.packages['rk3xnvme.inf_arm64_0123456789abcdef'] = ({}, {})


@case('block', 'START-TYPE', 'stornvme', soc='RK3588')
def stornvme_rule_of_the_service_list(t):
    t.services['stornvme'] = svc(0, r'System32\drivers\disk.sys')
    t.packages['rk3xnvme.inf_arm64_0123456789abcdef'] = ({}, {})


@case('warn', 'BOOT-SET-NOT-STAGED', 'gt9271')
def boot_set_package_absent(t):
    t.boot_set += 'RK3576\ttspi3m\tgt9271\tgt9271.inf\toffline\tTouch on the setup pages\n'


@case('block', 'NOT-ARM64-WINDOWS')
def x64_windows(t):
    t.files['System32/ntoskrnl.exe'] = pe(machine=0x8664, exports=['IoCreateDevice', 'KeBugCheckEx'])


@case('warn', 'PENDING-ACTIONS')
def pending_xml(t):
    t.files['WinSxS/pending.xml'] = b'<x/>'


@case('block', 'SERVICE-LIST-FORMAT')
def bad_tsv(t):
    t.tsv += 'RK3576 dwcsdhc with spaces\n'


def main():
    exe = sys.argv[1]
    bad = 0
    for fn, level, ident, subject, soc in CASES:
        t = Tree()
        fn(t)
        rc, found = run(exe, t, soc)
        want_rc = 2 if level == 'block' else 0
        # the good tree must give no finding at all; a broken one exactly its own
        hit = [f for f in found if f[0] == level and f[1] == ident and subject in (None, f[2])]
        others = [f for f in found if f not in hit]
        ok = rc == want_rc and (not found if level is None else len(hit) == 1 and not others)
        ok = ok and all(len(f) == 5 and f[3] and f[4] for f in found)
        print(('ok   ' if ok else 'FAIL ') + fn.__name__)
        if not ok:
            bad += 1
            print(f'  rc={rc}, wanted {want_rc} and {level} {ident} {subject}')
            for f in found:
                print('  ' + ' | '.join(f[:4]))
    print(f'{len(CASES) - bad} of {len(CASES)} passed')
    sys.exit(1 if bad else 0)


if __name__ == '__main__':
    main()
