#!/usr/bin/env python3
# test_assemble.py - assemble.py against made-up inputs (no Windows needed).
#
#   python3 -I tools/rk3576-drivers/test_assemble.py
#
# Checks that the real drivers.tsv puts audio and the null driver on every
# board, that the board lists and the manifest agree, that the online
# install scripts are in the package, and that a missing .sys fails the
# build instead of leaving a driver out.
#
# Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
# SPDX-License-Identifier: GPL-2.0-only

import json
import os
import re
import subprocess
import sys
import tempfile
import unittest
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
ASSEMBLE = os.path.join(HERE, 'assemble.py')
TABLE = os.path.join(HERE, 'drivers.tsv')
NULLS = ('malivop', 'rk3576-null', 'rkcp0d20-ehci')
# Every board needs these; the 2026-11-26 ROCK 4D run had no audio because a
# fallback dropped it silently.
WIFI_INF = os.path.join(HERE, '..', '..', 'drivers', 'net', 'bcmwlsdio', 'bcmwlwdi.inf')
WIFI11_INF = os.path.join(HERE, '..', '..', 'drivers', 'net', 'bcmwlsdio', 'bcmwlwifi.inf')
FIRMWARE = os.path.join(HERE, '..', '..', 'drivers', 'net', 'bcmwlsdio', 'install-firmware.ps1')
EVERY_BOARD = ('dwcsdhc', 'dwcmshc', 'dwc_eqos', 'maliwddm', 'vdpu383',
               'rk3xi2sbus', 'csaudiork3x', 'es8323', 'rk3576-null')
RK3576_BOARDS = ('tspi3m', 'cm5io', 'rock4d', 'rk3576')
# Any other RK3576 board: the SoC's own blocks and what the firmware's shared
# tables describe. No radio module, touch screen or EEPROM of one board.
RK3576 = ('dwcsdhc', 'dwcmshc', 'rk3xnvme', 'rk3xgpio', 'rk3xi2c', 'pl330dma', 'dwc_eqos', 'dwc_eqos10', 'rk3xspi',
          'vdpu383', 'rk3xsaradc', 'rk3xuart', 'rk806pwrkey', 'rkled', 'rk3xi2sbus', 'csaudiork3x', 'es8323',
          'rk3576-null', 'rkvenc', 'rkusbcpd', 'maliwddm', 'malivop', 'rknpu')
# The TaishanPi 1M (RK3566): what deploy-windows.cmd installs there, plus
# its Wi-Fi and Bluetooth (AP6212) and, from 24H2, the USB 2.0 Type-A port.
TSPI1M = ('dwcsdhc', 'dwcmshc', 'rk3xgpio', 'rk3xi2c', 'pl330dma', 'dwc_eqos', 'dwc_eqos10',
          'rk3xsaradc', 'rk806pwrkey', 'rkled', 'ft5x06', 'gp7101', 'bcm4345bt', 'bcmwlwdi',
          'bcmwlwifi', 'rk3xi2sbus', 'csaudiork3x', 'rk809codec', 'rk3576-null', 'rkcp0d20-ehci', 'maliwddm')
# The TaishanPi 4M (RK3588): what it runs Windows with, worproject's SD and
# audio drivers in place of ours that share their IDs with the RK3576.
TSPI4M = ('dwcsdhc', 'wp-dwcmshc', 'rk3xgpio', 'rk3xi2c', 'pl330dma', 'dwc_eqos', 'gt9271',
          'wp-rk3xi2sbus', 'wp-csaudiork3x', 'wp-es8323', 'rkohci', 'rtw8852bewifi', 'rtkbtusb', 'maliwddm', 'rknpumcdm',
          'rknpu-kmdf', 'rk3xsaradc', 'rkled', 'rk3xhdmirx', 'vdpu383', 'rkusbcpd', 'rkcp0d20-ehci', 'rk3xnvme11',
          'rk3576-null')
# Any other RK3588 board: the SoC's own blocks only, none of worproject's
# drivers. install-online.ps1 leaves rkcp0d20-ehci out next to theirs.
RK3588 = ('maliwddm', 'vdpu383', 'rknpumcdm', 'rknpu-kmdf', 'rkcp0d20-ehci', 'rkohci', 'rk3588sdio', 'bcmwlwifi')
# What every Windows on an RK3588 needs to start, for one that is not running.
RK3588_BASE = ('dwcsdhc', 'wp-dwcmshc', 'rk3xnvme11', 'rk3xgpio', 'rk3xi2c', 'pl330dma', 'dwc_eqos', 'rkcp0d20-ehci', 'rkohci')
WP = ('dwcmshc', 'rk3xi2sbus', 'csaudiork3x', 'es8323')


def table_rows():
    return [s.split(None, 4) for s in lines(TABLE) if not s.startswith('#')]


def lines(path):
    with open(path, encoding='utf-8') as f:
        return [l.strip() for l in f if l.strip()]


def touch(path, data=b'x'):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'wb') as f:
        f.write(data)


def make_inputs(top, skip_sys=None, skip_gpu_file=None, skip_filter=False):
    woa = os.path.join(top, 'woa')
    gpu = os.path.join(top, 'gpu')
    for d, _, _, frm, _ in table_rows():
        if frm == 'woa':
            p = os.path.join(woa, 'woa-drivers', d)
            touch(os.path.join(p, d + '.inf'))
            touch(os.path.join(p, d + '.cat'))
            touch(os.path.join(p, d + '.pdb'))  # must stay out
            if d not in NULLS and d != skip_sys and d != 'bcmwlwifi':
                touch(os.path.join(p, d + '.sys'))
    # bcmwlwdi as build-woa.ps1 leaves it: the real INF (KMDF 1.31, lists
    # bwlsdflt.sys) and the lower filter next to the miniport.
    p = os.path.join(woa, 'woa-drivers', 'bcmwlwdi')
    with open(WIFI_INF, 'rb') as f:
        touch(os.path.join(p, 'bcmwlwdi.inf'), f.read())
    if not skip_filter:
        touch(os.path.join(p, 'bwlsdflt.sys'))
    # bcmwlwifi likewise: the WiFiCx INF, bcmwlsdio.sys (the binary keeps
    # its name) and the filter
    p = os.path.join(woa, 'woa-drivers', 'bcmwlwifi')
    with open(WIFI11_INF, 'rb') as f:
        touch(os.path.join(p, 'bcmwlwifi.inf'), f.read())
    touch(os.path.join(p, 'bcmwlsdio.sys'))
    if not skip_filter:
        touch(os.path.join(p, 'bwlsdflt.sys'))
    touch(os.path.join(woa, 'woa-drivers', 'signer.cer'))
    for n in ('maliwddm.cat', 'maliwddm.sys', 'maliumd.dll', 'malivk.json',
              'malivop.inf', 'malivop.cat'):
        if n != skip_gpu_file:
            touch(os.path.join(gpu, 'driver', n))
    # An INF that lists a file the extension filter does not take (the Vulkan ICD manifest).
    touch(os.path.join(gpu, 'driver', 'maliwddm.inf'),
          b'[SourceDisksFiles]\r\nmaliwddm.sys = 1\r\nmaliumd.dll = 1 ; UMD\r\nmalivk.json = 1\r\n')
    touch(os.path.join(gpu, 'wddm-mali-g52-test.cer'))
    for n in ('rknpumcdm/rknpumcdm.inf', 'rknpumcdm/rknpumcdm.cat', 'rknpumcdm/rknpumcdm.sys', 'signer.cer'):
        touch(os.path.join(top, 'npumcdm', n))
    for d in WP:
        for ext in ('.inf', '.cat', '.sys'):
            touch(os.path.join(top, 'wp', d, d + ext))
    touch(os.path.join(top, 'wp', 'signer.cer'), b'wp')
    for soc in ('rk3576', 'rk3588'):
        touch(os.path.join(top, 'acpi', soc + '-gpu.aml'), b'SSDT' + (40).to_bytes(4, 'little') + bytes(32))
    npu = os.path.join(top, 'npu.zip')
    with zipfile.ZipFile(npu, 'w') as z:
        for n in ('rknpu/rknpu.inf', 'rknpu/rknpu.cat', 'rknpu/rknpu.sys', 'signer.cer'):
            z.writestr(n, b'x')
    return woa, gpu, npu


def run(top, woa, gpu, npu, table=TABLE, driver_files=('bcmwlwdi=' + FIRMWARE, 'bcmwlwifi=' + FIRMWARE)):
    out = os.path.join(top, 'out')
    cmd = [sys.executable, '-I', ASSEMBLE, '--table', table,
           '--install', os.path.join(HERE, 'install.cmd'),
           '--script', os.path.join(HERE, 'install-online.ps1'),
           '--script', os.path.join(HERE, 'mark-reinstall.ps1'),
           '--script', os.path.join(HERE, 'verify-bound.ps1'),
           '--script', os.path.join(HERE, 'win10-nvme.cmd'),
           '--script', os.path.join(HERE, 'install-gpu-firmware.ps1'),
           '--script', os.path.join(HERE, 'rk3588.ps1'),
           '--script', os.path.join(HERE, 'uninstall-online.ps1'),
           '--script', os.path.join(HERE, 'gputable.ps1'),
           '--script', os.path.join(HERE, 'chip.ps1'),
           '--script', FIRMWARE,
           '--script', os.path.join(HERE, '..', 'wifi-fix', 'woa-wifi-fix.ps1'),
           '--readme', os.path.join(HERE, 'README.md'),
           '--woa', woa, '--gpu', gpu, '--npu', npu,
           '--npumcdm', os.path.join(top, 'npumcdm'), '--wp', os.path.join(top, 'wp'), '--acpi', os.path.join(top, 'acpi'),
           '--version', 'ci-test', '--source', 'package=test', '--out', out]
    for f in driver_files:
        cmd += ['--driver-file', f]
    return subprocess.run(cmd, capture_output=True, text=True), out


class Assemble(unittest.TestCase):
    def test_package(self):
        with tempfile.TemporaryDirectory() as top:
            r, out = run(top, *make_inputs(top))
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            root = os.path.join(out, 'rk3576-drivers')
            with open(os.path.join(root, 'manifest.json')) as f:
                m = json.load(f)
            for b in m['boards']:
                for osk, build, eth in (('', 22000, 'dwc_eqos'), ('-win10', 19045, 'dwc_eqos10')):
                    want = [d['dir'] for d in m['drivers'] if b in d['default']
                            and d['builds'][0] <= build <= d['builds'][1]]
                    got = lines(os.path.join(root, 'boards', b + osk + '.txt'))
                    self.assertEqual(want, got, b + osk)
                    if b in ('tspi1m', 'tspi4m', 'rk3588'):
                        continue
                    for d in EVERY_BOARD:
                        self.assertIn(eth if d == 'dwc_eqos' else d, got, f'{b}{osk} has no {d}')
            self.assertEqual(m['boards'], ['tspi3m', 'cm5io', 'rock4d', 'rk3576', 'tspi1m', 'tspi4m', 'rk3588'])
            self.assertEqual(sorted(d['dir'] for d in m['drivers'] if 'tspi4m' in d['default']), sorted(TSPI4M))
            # the experimental video encoder: on the TaishanPi 3M and rk3576,
            # elsewhere only with /optional, and not on the TaishanPi 1M and the generic RK3588 list
            self.assertEqual([d['dir'] for d in m['drivers'] if 'tspi4m' in d['optional']], ['rkvenc'])
            self.assertEqual([(d['default'], d['optional']) for d in m['drivers'] if d['dir'] == 'rkvenc'], [(['tspi3m', 'rk3576'], ['tspi4m', 'cm5io', 'rock4d'])])
            for n in sorted(os.listdir(os.path.join(root, 'boards'))):
                self.assertEqual('rkvenc' in [l.split('\t')[0] for l in lines(os.path.join(root, 'boards', n))],
                                 n in [b + k + 'optional.txt' for b in ('tspi4m', 'cm5io', 'rock4d') for k in ('-', '-win10-', '-builds-')] + [b + k for b in ('tspi3m', 'rk3576') for k in ('.txt', '-win10.txt', '-builds.txt')], n)
            for d in WP:
                self.assertEqual(sorted(os.listdir(os.path.join(root, 'drivers', 'wp-' + d))), [d + '.cat', d + '.inf', d + '.sys'])
            self.assertEqual(sorted(os.listdir(os.path.join(root, 'certs'))),
                             ['trust-offline.cmd', 'wddm-mali-g52.cer', 'woa-rk3576.cer', 'woa-rockchip-npu.cer', 'worproject.cer'])
            by = [l.split('\t') for l in lines(os.path.join(root, 'boards', 'tspi4m-builds.txt'))]
            self.assertIn(['rknpumcdm', '26100', '99999'], by)
            self.assertIn(['rtw8852bewifi', '22000', '99999'], by)
            self.assertIn(['rknpu-kmdf', '0', '26099'], by)
            # one NPU driver per build: rknpu (KMDF) below 26100, rknpumcdm from it
            self.assertNotIn('rknpumcdm', lines(os.path.join(root, 'boards', 'tspi4m.txt')))
            self.assertIn('rknpu-kmdf', lines(os.path.join(root, 'boards', 'tspi4m.txt')))
            self.assertEqual(sorted(os.listdir(os.path.join(root, 'drivers', 'rknpu-kmdf'))), ['rknpu.cat', 'rknpu.inf', 'rknpu.sys'])
            self.assertEqual(sorted(d['dir'] for d in m['drivers'] if 'tspi1m' in d['default']), sorted(TSPI1M))
            self.assertFalse([d['dir'] for d in m['drivers'] if 'tspi1m' in d['optional']])
            by = [l.split('\t') for l in lines(os.path.join(root, 'boards', 'tspi1m-builds.txt'))]
            self.assertIn(['rkcp0d20-ehci', '26100', '99999'], by)
            self.assertIn(['bcmwlwifi', '22000', '99999'], by)
            self.assertNotIn('rkcp0d20-ehci', lines(os.path.join(root, 'boards', 'tspi1m.txt')))
            self.assertTrue(os.path.isfile(os.path.join(root, 'drivers', 'rkcp0d20-ehci', 'rkcp0d20-ehci.inf')))
            for f in ('install.cmd', 'install-online.ps1', 'mark-reinstall.ps1', 'verify-bound.ps1', 'win10-nvme.cmd', 'install-firmware.ps1', 'woa-wifi-fix.ps1', 'install-gpu-firmware.ps1', 'rk3588.ps1', 'uninstall-online.ps1', 'gputable.ps1', 'chip.ps1', 'acpi/rk3576-gpu.aml', 'acpi/rk3588-gpu.aml', 'VERSION.txt', 'SHA256SUMS.txt'):
                self.assertTrue(os.path.isfile(os.path.join(root, f)), f)
            for f in ('install.cmd', 'win10-nvme.cmd'):
                with open(os.path.join(root, f), 'rb') as x:
                    self.assertNotIn(b'\n', x.read().replace(b'\r\n', b''), f)
            self.assertTrue(os.path.isfile(os.path.join(root, 'drivers', 'rk3576-null', 'rk3576-null.inf')))
            self.assertFalse(os.path.exists(os.path.join(root, 'drivers', 'rk3576-null', 'rk3576-null.pdb')))
            with zipfile.ZipFile(os.path.join(out, 'rk3576-drivers-arm64.zip')) as z:
                names = z.namelist()
            self.assertIn('rk3576-drivers/install-online.ps1', names)
            self.assertIn('rk3576-drivers/drivers/csaudiork3x/csaudiork3x.sys', names)

    def test_rk3576(self):
        # Any other RK3576 board: this list and no other, nothing optional and
        # nothing skipped, the storage hosts on every build (it boots from
        # them), and no driver that needs firmware for one board's module.
        with tempfile.TemporaryDirectory() as top:
            r, out = run(top, *make_inputs(top))
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            bd = os.path.join(out, 'rk3576-drivers', 'boards')
            by = {l.split('\t')[0]: l.split('\t')[1:] for l in lines(os.path.join(bd, 'rk3576-builds.txt'))}
            self.assertEqual(sorted(by), sorted(RK3576))
            self.assertEqual({d: v for d, v in by.items() if v != ['0', '99999']},
                             {'rk3xnvme': ['19041', '21999'], 'dwc_eqos': ['22000', '99999'], 'dwc_eqos10': ['0', '21999']})
            self.assertFalse(lines(os.path.join(bd, 'rk3576-builds-optional.txt')))
            self.assertFalse([l for l in lines(os.path.join(bd, 'skipped.txt')) if 'rk3576' in l.split('\t')[3].split(',')])
            # What our three boards share is on it: a new driver for all of
            # them that has no place there has to name the boards instead.
            named = [set(l.split('\t')[0] for l in lines(os.path.join(bd, b + '-builds.txt'))) for b in RK3576_BOARDS[:3]]
            self.assertFalse(set.intersection(*named) - set(by))

    def test_rk3588(self):
        # Any other RK3588 board: the SoC's own blocks, one NPU driver per
        # build, nothing optional; the USB 2.0 ports are skipped before 24H2,
        # the SDIO host and its Wi-Fi card on Windows 10. The other boards' lists are the same bytes as without it.
        with tempfile.TemporaryDirectory() as top:
            inputs = make_inputs(top)
            r, out = run(top, *inputs)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            bd = os.path.join(out, 'rk3576-drivers', 'boards')
            with open(os.path.join(out, 'rk3576-drivers', 'manifest.json')) as f:
                m = json.load(f)
            self.assertEqual(sorted(d['dir'] for d in m['drivers'] if 'rk3588' in d['default']), sorted(RK3588))
            self.assertFalse([d['dir'] for d in m['drivers'] if 'rk3588' in d['optional']])
            # /online takes none of the base drivers that are not on its own list.
            self.assertEqual(sorted(d['dir'] for d in m['drivers'] if d['base'] == ['rk3588']), sorted(RK3588_BASE))
            self.assertEqual({l.split('\t')[0]: l.split('\t')[1:] for l in lines(os.path.join(bd, 'rk3588-base-builds.txt'))},
                             {**{d: ['0', '99999'] for d in RK3588_BASE}, 'rk3xnvme11': ['22000', '99999'],
                              'dwc_eqos': ['22000', '99999'], 'rkcp0d20-ehci': ['26100', '99999']})
            by = {l.split('\t')[0]: l.split('\t')[1:] for l in lines(os.path.join(bd, 'rk3588-builds.txt'))}
            self.assertEqual(by, {'maliwddm': ['0', '99999'], 'vdpu383': ['0', '99999'],
                                  'rknpumcdm': ['26100', '99999'], 'rknpu-kmdf': ['0', '26099'],
                                  'rkcp0d20-ehci': ['26100', '99999'], 'rkohci': ['0', '99999'],
                                  'rk3588sdio': ['22000', '99999'], 'bcmwlwifi': ['22000', '99999']})
            self.assertEqual([l.split('\t')[0] for l in lines(os.path.join(bd, 'skipped.txt')) if 'rk3588' in l.split('\t')[3].split(',')],
                             ['rk3588sdio', 'bcmwlwifi', 'rkcp0d20-ehci'])

            def others():
                got = {}
                for n in sorted(os.listdir(bd)):
                    if not n.startswith('rk3588') and 'skipped' not in n:
                        with open(os.path.join(bd, n), 'rb') as f:
                            got[n] = f.read()
                return got
            now = others()
            table = os.path.join(top, 'drivers.tsv')
            with open(TABLE, encoding='utf-8') as f:
                t = f.read()
            # Out of each row; rk3588sdio is for rk3588 alone and goes with it.
            t, own = re.subn(r'(?m)^\S+ +rk3588 .*\n', '', t)
            self.assertEqual(own + t.count(',rk3588 '), len(RK3588))
            with open(table, 'w', encoding='utf-8') as f:
                f.write(t.replace(',rk3588 ', ' '))
            r, out = run(top, *inputs, table=table)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            self.assertEqual(now, others())
            self.assertEqual(len(now), 6 * 6)

    def test_kmdf_for_windows_10(self):
        # A woa driver that Windows 10 gets must not ask for more than KMDF
        # 1.31; one for Windows 11 only may. The NPU's is only warned about.
        with tempfile.TemporaryDirectory() as top:
            woa, gpu, npu = make_inputs(top)
            touch(os.path.join(woa, 'woa-drivers', 'rkled', 'rkled.inf'),
                  b'[rkled_wdfsect]\r\nKmdfLibraryVersion = 1.33\r\n')
            r, _ = run(top, woa, gpu, npu)
            self.assertNotEqual(r.returncode, 0)
            self.assertIn('rkled: rkled.inf asks for KMDF 1.33', r.stdout)
        with tempfile.TemporaryDirectory() as top:
            woa, gpu, npu = make_inputs(top)
            touch(os.path.join(woa, 'woa-drivers', 'dwc_eqos', 'dwc_eqos.inf'),
                  b'KmdfLibraryVersion = 1.33\r\n')
            touch(os.path.join(woa, 'woa-drivers', 'rkled', 'rkled.inf'),
                  b'KmdfLibraryVersion = 1.31\r\n')
            with zipfile.ZipFile(npu, 'w') as z:
                z.writestr('rknpu/rknpu.inf', b'KmdfLibraryVersion = 1.33\r\n')
                for n in ('rknpu/rknpu.cat', 'rknpu/rknpu.sys', 'signer.cer'):
                    z.writestr(n, b'x')
            r, _ = run(top, woa, gpu, npu)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            self.assertIn('::warning::rknpu: rknpu.inf asks for KMDF 1.33', r.stdout)

    def test_win10_lists(self):
        # The real table: Windows 10 takes dwc_eqos10 for dwc_eqos and adds
        # rk3xnvme (CM5-IO, ROCK 4D, rk3576) and bcmwlwdi (TaishanPi 3M, CM5-IO) and
        # drops bcmwlwifi (the same boards' Windows 11 Wi-Fi); nothing else
        # differs and nothing is skipped on either.
        with tempfile.TemporaryDirectory() as top:
            r, out = run(top, *make_inputs(top))
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            bd = os.path.join(out, 'rk3576-drivers', 'boards')
            for b in RK3576_BOARDS:
                for kind in ('', '-optional'):
                    w11 = lines(os.path.join(bd, f'{b}{kind}.txt'))
                    w10 = lines(os.path.join(bd, f'{b}-win10{kind}.txt'))
                    self.assertNotIn('rk3xnvme', w11, b + kind)
                    nvme = kind == '' and b in ('cm5io', 'rock4d', 'rk3576')
                    self.assertEqual('rk3xnvme' in w10, nvme, b + kind)
                    self.assertNotIn('bcmwlwdi', w11, b + kind)
                    wifi = kind == '' and b in ('tspi3m', 'cm5io')
                    self.assertEqual('bcmwlwdi' in w10, wifi, b + kind)
                    self.assertEqual('bcmwlwifi' in w11, wifi, b + kind)
                    self.assertNotIn('bcmwlwifi', w10, b + kind)
                    self.assertEqual([d for d in w11 if d not in ('dwc_eqos', 'bcmwlwifi')],
                                     [d for d in w10 if d not in ('dwc_eqos10', 'rk3xnvme', 'bcmwlwdi')], b + kind)
                    if not kind:
                        self.assertIn('dwc_eqos', w11)
                        self.assertNotIn('dwc_eqos10', w11)
                        self.assertIn('dwc_eqos10', w10)
                        self.assertNotIn('dwc_eqos', w10)
                by = [l.split('\t') for l in lines(os.path.join(bd, f'{b}-builds.txt'))]
                self.assertIn(['dwc_eqos', '22000', '99999'], by)
                self.assertIn(['dwc_eqos10', '0', '21999'], by)
                self.assertIn(['dwcsdhc', '0', '99999'], by)
                if b in ('cm5io', 'rock4d', 'rk3576'):
                    self.assertIn(['rk3xnvme', '19041', '21999'], by)
                if b in ('tspi3m', 'cm5io'):
                    self.assertIn(['bcmwlwdi', '19041', '21999'], by)
                    self.assertIn(['bcmwlwifi', '22000', '99999'], by)
            # The USB 2.0 ports of the RK3566 and RK3588 go without before
            # 24H2 (worproject's patched usbehci, which this package does not
            # ship). The 4M's Ethernet and Wi-Fi have no Windows 10 build;
            # its NPU is rknpu (KMDF) before 24H2, nothing is skipped there.
            self.assertEqual(lines(os.path.join(bd, 'win10-skipped.txt')),
                             ['rk3588sdio\trk3588\tSDIO host of the RK3588, for a Wi-Fi module (dwcmshc)',
                              'rk3xnvme11\ttspi4m\tNVMe on the RK3588 (rk3xnvme; stornvme hangs Windows there)',
                              'dwc_eqos\ttspi4m\tEthernet (GMAC)',
                              'bcmwlwifi\trk3588\tWi-Fi for Windows 11 (BCM43456/BCM43752/BCM43430 SDIO, WiFiCx)',
                              'rkcp0d20-ehci\ttspi1m,tspi4m,rk3588\tUSB 2.0 ports of the RK3566 and RK3588 (EHCI, inbox usbehci, INF only)',
                              'rtw8852bewifi\ttspi4m\tWi-Fi of the TaishanPi 4M (RTL8852BE PCIe, WiFiCx)'])
            self.assertEqual([l.split('\t')[:4] for l in lines(os.path.join(bd, 'skipped.txt'))],
                             [['rk3588sdio', '19041', '21999', 'rk3588'],
                              ['rk3xnvme11', '19041', '21999', 'tspi4m'],
                              ['dwc_eqos', '19041', '21999', 'tspi4m'],
                              ['bcmwlwifi', '19041', '21999', 'rk3588'],
                              ['rkcp0d20-ehci', '19041', '26099', 'tspi1m,tspi4m,rk3588'],
                              ['rtw8852bewifi', '19041', '21999', 'tspi4m']])

    def test_os_column(self):
        # A Windows 11 only driver leaves the Windows 10 lists and is named in
        # the skipped lists; its Windows 10 build is only in the Windows 10
        # lists; a build range (26100-) and a stand-in (:<dir>) are honoured.
        with tempfile.TemporaryDirectory() as top:
            table = os.path.join(top, 'drivers.tsv')
            with open(TABLE, encoding='utf-8') as f:
                t = f.read()
            t = t.replace('rk3xspi      all            -         woa    SPI',
                          'rk3xspi      all            -         woa    win11 SPI')
            t = t.replace('rkled        all,tspi1m,tspi4m -      woa    Board LEDs',
                          'rkled        all,tspi1m,tspi4m -      woa    26100- Board LEDs')
            t += 'rk3xspi10    cm5io          -         woa    win10 SPI, Windows 10 build\n'
            t += 'rkled2      all            -         woa    22000-26099:rkled Board LEDs, 23H2 build\n'
            self.assertIn('woa    win11 SPI', t)
            self.assertIn('woa    26100- Board LEDs', t)
            with open(table, 'w', encoding='utf-8') as f:
                f.write(t)
            woa, gpu, npu = make_inputs(top)
            for d in ('rk3xspi10', 'rkled2'):
                p = os.path.join(woa, 'woa-drivers', d)
                for ext in ('.inf', '.cat', '.sys'):
                    touch(os.path.join(p, d + ext))
            r, out = run(top, woa, gpu, npu, table)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            bd = os.path.join(out, 'rk3576-drivers', 'boards')
            self.assertIn('rk3xspi', lines(os.path.join(bd, 'cm5io.txt')))
            self.assertNotIn('rk3xspi10', lines(os.path.join(bd, 'cm5io.txt')))
            self.assertNotIn('rk3xspi', lines(os.path.join(bd, 'cm5io-win10.txt')))
            self.assertIn('rk3xspi10', lines(os.path.join(bd, 'cm5io-win10.txt')))
            self.assertNotIn('rk3xspi10', lines(os.path.join(bd, 'tspi3m-win10.txt')))
            # rk3xspi10 is not marked as its stand-in: rk3xspi is still named
            sk = lines(os.path.join(bd, 'win10-skipped.txt'))
            self.assertIn('rk3xspi\ttspi3m,cm5io,rock4d,rk3576\tSPI', sk)
            sk = [l.split('\t') for l in lines(os.path.join(bd, 'skipped.txt'))]
            self.assertIn(['rk3xspi', '19041', '21999', 'tspi3m,cm5io,rock4d,rk3576', 'SPI'], sk)
            # rkled: 26100-, rkled2 covers 22000-26099 on the RK3576 boards
            # only, Windows 10 has neither
            self.assertIn(['rkled', '19041', '21999', 'tspi3m,cm5io,rock4d,rk3576', 'Board LEDs'], sk)
            self.assertIn(['rkled', '19041', '26099', 'tspi1m,tspi4m', 'Board LEDs'], sk)
            self.assertFalse([x for x in sk if x[0] == 'rkled' and x[1] != '19041'])
            self.assertFalse([x for x in sk if x[0] in ('rkled2', 'rk3xspi10', 'dwc_eqos10')])
            self.assertEqual([x[3] for x in sk if x[0] == 'dwc_eqos'], ['tspi4m'])
            by = [l.split('\t') for l in lines(os.path.join(bd, 'rock4d-builds.txt'))]
            self.assertIn(['rkled', '26100', '99999'], by)
            self.assertIn(['rkled2', '22000', '26099'], by)
            with open(os.path.join(out, 'rk3576-drivers', 'manifest.json')) as f:
                m = {d['dir']: d for d in json.load(f)['drivers']}
            self.assertEqual(m['rk3xspi']['os'], 'win11')
            self.assertEqual(m['rk3xspi']['what'], 'SPI')
            self.assertEqual(m['rk3xspi10']['os'], 'win10')
            self.assertEqual(m['rkled2']['of'], 'rkled')
            self.assertEqual(m['rkled']['builds'], [26100, 99999])
            self.assertEqual(m['dwcsdhc']['os'], 'all')

    def test_unknown_stand_in_fails(self):
        with tempfile.TemporaryDirectory() as top:
            table = os.path.join(top, 'drivers.tsv')
            with open(TABLE, encoding='utf-8') as f:
                t = f.read() + 'rkled2       all            -         woa    win10:nosuch LEDs\n'
            with open(table, 'w', encoding='utf-8') as f:
                f.write(t)
            woa, gpu, npu = make_inputs(top)
            r, _ = run(top, woa, gpu, npu, table)
            self.assertNotEqual(r.returncode, 0)

    def test_wifi_package(self):
        # bcmwlwdi: its lower filter is packed, the INF's KMDF 1.31 passes
        # the Windows 10 check, and the folder has the firmware script too
        # (Maskrom Studio stages only driver folders and copies it from
        # rk3576-drivers\bcmwl*\install-firmware.ps1), the same file as the
        # root copy, both in SHA256SUMS.txt.
        with tempfile.TemporaryDirectory() as top:
            r, out = run(top, *make_inputs(top))
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            root = os.path.join(out, 'rk3576-drivers')
            got = sorted(os.listdir(os.path.join(root, 'drivers', 'bcmwlwdi')))
            self.assertEqual(got, ['bcmwlwdi.cat', 'bcmwlwdi.inf', 'bcmwlwdi.sys', 'bwlsdflt.sys', 'install-firmware.ps1'])
            with open(os.path.join(root, 'drivers', 'bcmwlwdi', 'install-firmware.ps1'), 'rb') as a, open(FIRMWARE, 'rb') as b:
                self.assertEqual(a.read(), b.read())
            self.assertTrue(os.path.isfile(os.path.join(root, 'install-firmware.ps1')))
            sums = lines(os.path.join(root, 'SHA256SUMS.txt'))
            for n in ('install-firmware.ps1', 'drivers/bcmwlwdi/install-firmware.ps1'):
                self.assertTrue(any(l.endswith('  ' + n) for l in sums), n)
            with open(os.path.join(out, 'rk3576-drivers', 'manifest.json')) as f:
                m = {d['dir']: d for d in json.load(f)['drivers']}
            self.assertEqual(m['bcmwlwdi']['builds'], [19041, 21999])
            self.assertEqual(m['bcmwlwdi']['default'], ['tspi3m', 'cm5io', 'tspi1m'])
            self.assertEqual(m['bcmwlwdi']['of'], 'bcmwlwifi')
            # bcmwlwifi: the WiFiCx INF alone (not the bring-up bcmwlsdio.inf)
            got = sorted(os.listdir(os.path.join(root, 'drivers', 'bcmwlwifi')))
            self.assertEqual(got, ['bcmwlsdio.sys', 'bcmwlwifi.cat', 'bcmwlwifi.inf', 'bwlsdflt.sys', 'install-firmware.ps1'])
            self.assertTrue(any(l.endswith('  drivers/bcmwlwifi/install-firmware.ps1') for l in sums))
            self.assertEqual(m['bcmwlwifi']['builds'], [22000, 99999])
            self.assertEqual(m['bcmwlwifi']['default'], ['tspi3m', 'cm5io', 'tspi1m', 'rk3588'])
            self.assertEqual(m['bcmwlwifi']['infs'], ['bcmwlwifi.inf'])

    def test_driver_file_needs_a_table_dir(self):
        with tempfile.TemporaryDirectory() as top:
            r, _ = run(top, *make_inputs(top), driver_files=('nosuch=' + FIRMWARE,))
            self.assertNotEqual(r.returncode, 0)
            self.assertIn('nosuch is not in the table', r.stdout)

    def test_wifi_without_filter_fails(self):
        with tempfile.TemporaryDirectory() as top:
            r, _ = run(top, *make_inputs(top, skip_filter=True))
            self.assertNotEqual(r.returncode, 0)
            self.assertIn('bcmwlwdi: bcmwlwdi.inf lists bwlsdflt.sys', r.stdout)
            self.assertIn('bcmwlwifi: bcmwlwifi.inf lists bwlsdflt.sys', r.stdout)

    def test_a_broken_table_fails(self):
        with tempfile.TemporaryDirectory() as top:
            inputs = make_inputs(top)
            touch(os.path.join(top, 'acpi', 'rk3588-gpu.aml'), b'SSDT' + (41).to_bytes(4, 'little') + bytes(32))
            r, _ = run(top, *inputs)
            self.assertNotEqual(r.returncode, 0)
            self.assertIn('is no SSDT', r.stderr)

    def test_missing_sys_fails(self):
        with tempfile.TemporaryDirectory() as top:
            r, _ = run(top, *make_inputs(top, skip_sys='es8323'))
            self.assertNotEqual(r.returncode, 0)
            self.assertIn('es8323: no .sys', r.stdout)

    def test_inf_listed_file_is_packed(self):
        with tempfile.TemporaryDirectory() as top:
            r, out = run(top, *make_inputs(top))
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            self.assertTrue(os.path.isfile(os.path.join(out, 'rk3576-drivers', 'drivers', 'maliwddm', 'malivk.json')))

    def test_inf_listed_file_missing_fails(self):
        with tempfile.TemporaryDirectory() as top:
            r, _ = run(top, *make_inputs(top, skip_gpu_file='malivk.json'))
            self.assertNotEqual(r.returncode, 0)
            self.assertIn('maliwddm: maliwddm.inf lists malivk.json', r.stdout)

    def test_check_ids(self):
        # The gaps of 2026-12-22: a driver missing from a board's list, an
        # INF without the board's ID, an INF that starts at a later build.
        inf = ('[Manufacturer]\r\n%P% = Std,NTARM64.10.0...16299,NTARM64.10.0...%d\r\n'
               '[Std.NTARM64.10.0...16299]\r\n%%A%% = A_Inst,ACPI\\RKCP0001 ; the block\r\n'
               '[Std.NTARM64.10.0...%d]\r\n%%A%% = A_Inst,ACPI\\%s\r\n').replace('%P%', '%%P%%')
        table = 'b1,b2  ACPI\\RKCP0001  19041-  one\n'

        def problems(lists, floor=22000, new_id='RKCP0001', builds=(0, 99999), table=table):
            with tempfile.TemporaryDirectory() as top:
                touch(os.path.join(top, 'drivers', 'one', 'one.inf'), (inf % (floor, floor, new_id)).encode('utf-16'))
                m = {'boards': ['b1', 'b2'], 'drivers': [{'dir': 'one', 'default': lists, 'builds': list(builds), 'infs': ['one.inf']}]}
                touch(os.path.join(top, 'manifest.json'), json.dumps(m).encode())
                t = os.path.join(top, 'ids.tsv')
                touch(t, table.encode())
                r = subprocess.run([sys.executable, '-I', os.path.join(HERE, 'check_ids.py'), top, t], capture_output=True, text=True)
                self.assertEqual(r.returncode != 0, '::error::' in r.stdout, r.stderr)
                return r.stdout
        self.assertNotIn('::error::', problems(['b1', 'b2']))
        out = problems(['b1'])
        self.assertIn('b2, build 26300: ACPI\\RKCP0001 should be taken by one, the package has nothing', out)
        self.assertNotIn('b1, build', out)
        # Windows takes the newest models section only
        out = problems(['b1', 'b2'], floor=26100, new_id='RKCP0002')
        self.assertIn('b1, build 26100', out)
        self.assertNotIn('b1, build 22631', out)
        self.assertIn('b1, build 19045', problems(['b1', 'b2'], builds=(22000, 99999)))
        self.assertIn('b2: one is on its list, but', problems(['b1', 'b2'], table=table.replace('b1,b2', 'b1')))

    def test_check_ids_generic(self):
        # The list for boards nobody here has: a device that is worproject's,
        # one of our own board only, an ID any board can have, a device of
        # ours without a driver, and the two tables apart.
        def problems(ids, generic='ACPI\\RKCP0001 ours all x\nACPI\\RKCP0002 wp all y\nACPI\\RKCP0003 tspi4m tspi-4m z\n', old=''):
            with tempfile.TemporaryDirectory() as top:
                inf = ('[Manufacturer]\n%P% = Std,NTARM64.10.0...16299,NTARM64.10.0...26100\n[Std.NTARM64.10.0...16299]\n%A% = I,'
                       + (old or ids) + '\n[Std.NTARM64.10.0...26100]\n%A% = I,' + ids + '\n')
                touch(os.path.join(top, 'drivers', 'one', 'one.inf'), inf.encode())
                m = {'boards': ['rk3588'], 'drivers': [{'dir': 'one', 'default': ['rk3588'], 'optional': [], 'builds': [0, 99999], 'infs': ['one.inf']}]}
                touch(os.path.join(top, 'manifest.json'), json.dumps(m).encode())
                t, g = os.path.join(top, 'ids.tsv'), os.path.join(top, 'generic.tsv')
                touch(t, b'rk3588 ACPI\\RKCP0001 22000- one\n')
                touch(g, generic.encode())
                r = subprocess.run([sys.executable, '-I', os.path.join(HERE, 'check_ids.py'), top, t, g], capture_output=True, text=True)
                self.assertEqual(r.returncode != 0, '::error::' in r.stdout, r.stderr)
                return r.stdout
        self.assertNotIn('::error::', problems('ACPI\\RKCP0001'))
        # another SoC's block is no danger, no RK3588 firmware has it
        self.assertNotIn('::error::', problems('ACPI\\RKCP0001,ACPI\\RKCP0383'))
        self.assertIn('one takes ACPI\\RKCP0002, which is wp', problems('ACPI\\RKCP0001,ACPI\\RKCP0002'))
        self.assertIn('one takes ACPI\\RKCP0002, which is wp', problems('ACPI\\RKCP0001', old='ACPI\\RKCP0002'))
        self.assertIn('one takes ACPI\\RKCP0003, which is tspi4m', problems('ACPI\\RKCP0001,ACPI\\RKCP0003'))
        for i in ('PCI\\VEN_10EC&DEV_B852', 'ACPI\\PNP0D20', 'CSAUDIO\\RK&CLTR'):
            self.assertIn(f'one takes {i}, which any board can have', problems('ACPI\\RKCP0001,' + i))
        self.assertIn('names no driver for rk3588', problems('ACPI\\RKCP0001', 'ACPI\\RKCP0001 ours all x\nACPI\\RKCP0004 ours all x\n'))
        self.assertIn('but not ours in', problems('ACPI\\RKCP0001', 'ACPI\\RKCP0001 none all x\n'))

    def test_check_ids_base(self):
        # A base driver may take what is worproject's elsewhere and every NVMe
        # drive; one that /online installs too may not.
        def problems(ids, online):
            with tempfile.TemporaryDirectory() as top:
                inf = '[Manufacturer]\n%P% = Std,NTARM64.10.0...22000\n[Std.NTARM64.10.0...22000]\n%A% = I,' + ids + '\n'
                touch(os.path.join(top, 'drivers', 'one', 'one.inf'), inf.encode())
                m = {'boards': ['rk3588'], 'drivers': [{'dir': 'one', 'default': ['rk3588'] if online else [], 'optional': [],
                                                        'base': ['rk3588'], 'builds': [0, 99999], 'infs': ['one.inf']}]}
                touch(os.path.join(top, 'manifest.json'), json.dumps(m).encode())
                t, g = os.path.join(top, 'ids.tsv'), os.path.join(top, 'generic.tsv')
                touch(t, b'rk3588-base ACPI\\RKCP0002 22000- one\n')
                touch(g, b'ACPI\\RKCP0002 wp all y\nACPI\\RKCP0003 tspi4m tspi-4m z\n')
                r = subprocess.run([sys.executable, '-I', os.path.join(HERE, 'check_ids.py'), top, t, g], capture_output=True, text=True)
                return r.stdout + r.stderr
        self.assertNotIn('::error::', problems('ACPI\\RKCP0002,PCI\\CC_010802', False))
        self.assertIn('which is wp', problems('ACPI\\RKCP0002', True))
        self.assertIn('which any board can have', problems('ACPI\\RKCP0002,PCI\\CC_010802', True))
        self.assertIn('which is tspi4m', problems('ACPI\\RKCP0002,ACPI\\RKCP0003', False))
        self.assertIn('which any board can have', problems('ACPI\\RKCP0002,ACPI\\PNP0D20', False))
        self.assertIn('should be taken by one', problems('ACPI\\RKCP0009', False))

    def test_every_board_has_a_chip(self):
        # chip.ps1 refuses the drivers of a board on another chip.
        import re
        sys.path.insert(0, HERE)
        from assemble import BOARDS
        with open(os.path.join(HERE, 'chip.ps1'), encoding='ascii') as f:
            t = f.read()
        self.assertEqual(sorted(re.findall(r"'(\w+)' = 'RK35\d\d'", t)), sorted(BOARDS))

    def test_board_ids_table(self):
        # board-ids.tsv names only boards and drivers of drivers.tsv.
        dirs = {r[0] for r in table_rows()}
        rows = [l.split() for l in lines(os.path.join(HERE, 'board-ids.tsv')) if not l.startswith('#')]
        self.assertFalse([r for r in rows if len(r) != 4])
        self.assertFalse([d for r in rows for d in r[3].split(',') if d not in dirs])

    def test_null_inf_names_amzn0001(self):
        with open(os.path.join(HERE, '..', '..', 'drivers', 'null', 'rk3576-null.inf'), encoding='ascii') as f:
            inf = f.read()
        for hid in ('ACPI\\HYMB0001', 'ACPI\\RKCP0806', 'ACPI\\RKCP3005', 'ACPI\\HISI0031', 'ACPI\\AMZN0001'):
            self.assertIn('= Null_Inst, ' + hid + '\n', inf)
        # The names are for three SoCs, not only the RK3576.
        self.assertNotIn('"RK3576 ', inf)
        # Never the SDIO functions 2 and 3 of the Wi-Fi chip: README.md.
        self.assertNotIn('Null_Inst, SD', inf)

    def test_offline_scripts_run_in_winpe(self):
        # WinPE has find.exe but no findstr.exe: install.cmd W:\\ <board> there
        # skipped win10-nvme.cmd (Windows 10 then stops with 0x7E on an NVMe
        # drive) and never said that the Wi-Fi firmware is still to install.
        for name in ('install.cmd', 'win10-nvme.cmd'):
            with open(os.path.join(HERE, name), encoding='ascii') as f:
                used = [l for l in f if 'findstr' in l.lower() and not l.lower().lstrip().startswith('rem')]
            self.assertFalse(used, name)


if __name__ == '__main__':
    unittest.main(verbosity=2)
