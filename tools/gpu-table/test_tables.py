#!/usr/bin/env python3
# test_tables.py - compile the GPU tables here (<chip>-gpu.asl) and run them against made-up
# registers, with iasl and acpiexec (Debian and Ubuntu: acpica-tools).
#
#   python3 -I tools/gpu-table/test_tables.py
#
# acpiexec keeps every SystemMemory region as plain memory, zero at first. So
# a state of the hardware is a set of values, and what a table wrote can be
# read back. Where the hardware has to answer, a copy of the table is built in
# which Stall () calls a method that answers as the PMU does.
#
# Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
# SPDX-License-Identifier: GPL-2.0-only

import os
import re
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from build_tables import build, combine, compile_asl, parts_of  # noqa: E402

G = '\\_SB.RKG0.'
CHIPS = [c for c in ('rk3576', 'rk3588') if 'gpu' in parts_of(c)]
# The registers of a GPU that is off: domain off, clocks off, bus idle. What
# its PMU does when asked, once per Stall ().
OFF = {
    'rk3588': {'PREP': 0, 'CGAT': 0xD2, 'PACK': 1, 'PIDL': 1},
    'rk3576': {'PSTS': 0x02000000, 'PREP': 0, 'CGAT': 0x10A, 'PACK': 1, 'PIDL': 1},
}
ON = {
    'rk3588': {'PREP': 2, 'CGAT': 0, 'PACK': 0, 'PIDL': 0, 'CSEL': 0x4000},
    'rk3576': {'PSTS': 0, 'PREP': 0x02000000, 'CGAT': 0, 'PACK': 0, 'PIDL': 0, 'CSEL': 0x40},
}
PMU = {
    'rk3588': '''If (PPWR == 0x00010000) { PREP = 2 }
        If (PREQ == 0x00010000) { PACK = 0 If (SIM1) { PIDL = 0 } SIM1 = 1 }''',
    # The bus answers only with the clocks and the PMU's ungate bit on.
    'rk3576': '''If (PPWR == 0x02000000) { PSTS = 0 PREP = 0x02000000 }
        If ((PREQ == 0x00010000) && (PUNG == 0x00010001) && (CGAT == 0x010A0000)) { PACK = 0 PIDL = 0 }''',
}
FIRMWARE = {
    'none': None,
    'name': 'Device (GPU0) { Name (_HID, "RKCP0000") Name (_STA, 0xF) }',
    'method': 'Device (GPU0) { Name (_HID, "RKCP0000") Method (_STA) { Return (0xF) } }',
    'no _STA': 'Device (GPU0) { Name (_HID, "RKCP0000") }',
    'hidden': 'Device (GPU0) { Name (_HID, "RKCP0000") Name (_STA, 0) }',
}


class Tables(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.dir = cls.tmp.name
        for soc in CHIPS:
            src = os.path.join(HERE, f'{soc}-gpu.asl')
            compile_asl(src, os.path.join(cls.dir, f'{soc}.aml'))
            with open(src, encoding='ascii') as f:
                t = f.read()
            t = t.replace('Stall (100)', 'RKSM ()')
            t, n = re.subn(r'(?=\n *Name \(GUPS, 0\))', lambda m: '''
            Name (SIM1, 0)
            Method (RKSM, 0, Serialized)
            {
        %s
            }''' % PMU[soc], t)
            assert n == 1
            assert t.count('RKSM') == 4 and 'SIM1, 0' in t
            p = os.path.join(cls.dir, f'{soc}-sim.asl')
            with open(p, 'w', encoding='ascii') as f:
                f.write(t)
            compile_asl(p, p[:-4] + '.aml')
        for name, body in FIRMWARE.items():
            if body:
                for dev in 'GPU0', 'DSP0':
                    p = os.path.join(cls.dir, f'fw-{dev}-{name.replace(" ", "")}.asl')
                    with open(p, 'w', encoding='ascii') as f:
                        f.write('DefinitionBlock ("", "SSDT", 2, "RKCP  ", "FW%s", 1) { Scope (\\_SB) { %s } }' % (dev, body.replace('GPU0', dev)))
                    compile_asl(p, p[:-4] + '.aml')

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def run_table(self, soc, regs, ask, sim=False, fw=(), at=G):
        """The values of the names in ask, after the evaluations before them."""
        ini = os.path.join(self.dir, 'init')
        with open(ini, 'w') as f:
            f.writelines(f'{at}{k} {v}\n' for k, v in regs.items())
        names = [n if n.startswith('\\') else G + n for n in ask]
        r = subprocess.run(['acpiexec', '-di', '-fi', ini, '-b', ';'.join('evaluate ' + n for n in names)] +
                           [os.path.join(self.dir, f'fw-{d}-{n.replace(" ", "")}.aml') for d, n in fw] +
                           [os.path.join(self.dir, soc + ('-sim' if sim else '') + '.aml')], capture_output=True, text=True)
        self.assertNotRegex(r.stdout + r.stderr, r'AE_|Exception|Error', r.stdout + r.stderr)
        got = [int(x, 16) for x in re.findall(r'^\s+\[Integer\] = ([0-9A-F]+)', r.stdout, re.M)]
        self.assertEqual(len(got), len(names), r.stdout)
        return got

    WRITTEN = {'rk3588': ['CSEL', 'CGAT', 'PPWR', 'PREQ'], 'rk3576': ['CSEL', 'CGAT', 'PPWR', 'PREQ', 'PUNG']}

    def test_a_gpu_that_is_on_is_left_alone(self):
        for soc in CHIPS:
            got = self.run_table(soc, ON[soc], ['_STA'] + self.WRITTEN[soc])
            self.assertEqual(got, [0xF, ON[soc]['CSEL'], 0, 0, 0] + [0] * (len(got) - 5), soc)

    def test_a_gpu_that_is_off_is_powered(self):
        want = {'rk3588': [0xF, 0x40000000, 0x00D20000, 0x00010000, 0x00010000],
                # the PMU's ungate bit is taken back
                'rk3576': [0xF, 0x00FF0005, 0x010A0000, 0x02000000, 0x00010000, 0x00010000]}
        for soc in CHIPS:
            self.assertEqual(self.run_table(soc, OFF[soc], ['_STA'] + self.WRITTEN[soc], sim=True), want[soc], soc)

    def test_a_gpu_with_its_clocks_off_keeps_its_domain(self):
        # Domain on, clocks off: the domain's power register is not written.
        for soc in CHIPS:
            regs = dict(ON[soc], CGAT=OFF[soc]['CGAT'])
            got = self.run_table(soc, regs, ['_STA', 'CGAT', 'PPWR'])
            self.assertEqual(got, [0xF, OFF[soc]['CGAT'] << 16, 0], soc)

    def test_every_wait_ends_and_hides_the_gpu(self):
        # Nothing answers: the domain, the acknowledge, the idle bit.
        for soc in CHIPS:
            for stuck in ('PREP', 'PACK', 'PIDL') + (('PSTS',) if soc == 'rk3576' else ()):
                regs = dict(ON[soc], **{stuck: OFF[soc][stuck]})
                # asked twice: the second answer is the first one's
                got = self.run_table(soc, regs, ['_STA', 'GUPS', '_STA'] + self.WRITTEN[soc][-1:])
                self.assertEqual(got[:3], [0, 2, 0], f'{soc} {stuck}')
                if soc == 'rk3576':
                    self.assertEqual(got[3], 0x00010000, stuck)
                    self.assertEqual(self.run_table(soc, regs, ['\\_SB.RKD0._STA']), [0])

    def test_the_firmwares_own_gpu_goes_first(self):
        for soc in CHIPS:
            for name in FIRMWARE:
                fw = [('GPU0', name)] if FIRMWARE[name] else []
                sta = 0xF if name in ('none', 'hidden') else 0
                # one that is off is not powered for a firmware that has its own
                got = self.run_table(soc, OFF[soc], ['_STA', 'PPWR'], sim=True, fw=fw)
                self.assertEqual(got[0], sta, f'{soc}, firmware: {name}')
                self.assertEqual(got[1] != 0, sta != 0, f'{soc}, firmware: {name}')

    def test_the_parts_go_into_one_table(self):
        # The GPU of the RK3576 and a made-up part: every combination, and each
        # part keeps its own guard.
        with tempfile.TemporaryDirectory() as d:
            with open(os.path.join(HERE, 'rk3576-gpu.asl'), encoding='ascii') as f:
                gpu = f.read()
            made = 'DefinitionBlock ("", "SSDT", 2, "X", "%s", 1)\n{\n    External (\\_SB, DeviceObj)\n    Scope (\\_SB) { Device (RK%s) { Name (_HID, "RKCP0000") Name (_UID, 9) Name (_STA, %s) } }\n}\n'
            for part, text in (('gpu', gpu), ('video', '// a part\n' + made % ('V', 'V0', '0xF'))):
                with open(os.path.join(d, f'rk3576-{part}.asl'), 'w', encoding='ascii') as f:
                    f.write(text)
            names = build('rk3576', d, d)
            self.assertEqual(sorted(names), sorted('rk3576-' + n + '.aml' for n in ('gpu', 'video', 'gpu-video')))
            os.replace(os.path.join(d, 'rk3576-gpu-video.aml'), os.path.join(self.dir, 'all.aml'))
            off = dict(ON['rk3576'], PREP=0)
            self.assertEqual(self.run_table('all', off, ['_STA', '\\_SB.RKV0._STA']), [0, 0xF])
            self.assertEqual(self.run_table('all', ON['rk3576'], ['_STA', '\\_SB.RKV0._STA']), [0xF, 0xF])
            # the same name in two parts does not compile
            twice = os.path.join(d, 'twice.asl')
            with open(twice, 'w', encoding='ascii') as f:
                f.write(combine('rk3576', [('a', gpu), ('b', gpu)]))
            with self.assertRaises(SystemExit):
                compile_asl(twice, twice[:-4] + '.aml')

    def test_the_rules_for_every_table(self):
        for soc in CHIPS:
            ids = []
            for part in parts_of(soc):
                with open(os.path.join(HERE, f'{soc}-{part}.asl'), encoding='ascii') as f:
                    t = re.sub(r'/\*.*?\*/|//[^\n]*', '', f.read(), flags=re.S)
                devices = re.findall(r'\bDevice \((\w+)\)', t)
                self.assertTrue(devices and all(d.startswith('RK') for d in devices), devices)
                hids, uids = re.findall(r'_HID, "(\w+)"', t), re.findall(r'_UID, ([^)]*)\)', t)
                self.assertEqual((len(hids), len(uids)), (len(devices), len(devices)), soc)
                # Windows stops with 0xA5 at its start when two devices with
                # one _HID have the same _UID, or one that is no plain number.
                self.assertTrue(all(re.fullmatch(r'\d+', u) for u in uids), uids)
                self.assertIn('9', uids)
                ids += zip(hids, uids)
                # The firmware's own block: its _STA is asked before its name,
                # a hidden one is none; or the name alone is enough.
                for own in re.findall(r'External \(\\_SB\.(\w+), DeviceObj\)', t):
                    self.assertRegex(t, r'If \(CondRefOf \(\\_SB\.%s\)\)' % own)
                    if f'External (\\_SB.{own}._STA' in t:
                        self.assertRegex(t, r'CondRefOf \(\\_SB\.%s\._STA\)[^\n]*\n\s*If \(CondRefOf \(\\_SB\.%s\)\)' % (own, own))
            self.assertEqual(len(set(ids)), len(ids), ids)
            self.assertNotIn(('RKCP0000', '9'), ids)

    # The decoders of the RK3588. Off: the core domains off, their memories off,
    # clocks on and at the rates of the reset.
    VOFF = {'PSTA': 0, 'PREP': 0, 'PMST': 0x170000, 'SL89': 0x8100, 'SL90': 0x1801, 'SL91': 1, 'SL93': 0x300, 'SL94': 0xE0, 'S163': 2}
    VWRITTEN = ['PPWR', 'GW40', 'PREQ']

    @unittest.skipUnless('video' in parts_of('rk3588'), 'no table')
    def test_rk3588_decoders(self):
        with open(os.path.join(HERE, 'rk3588-video.asl'), encoding='ascii') as f:
            src = f.read()
        # A PMU that answers: each domain has its repair bit after its power bit.
        sim = src.replace('          Stall (100)\n', '          VSIM ()\n').replace('      Name (VUPS, 0) ', '''      Method (VSIM, 0, Serialized) {
        If (PPWR == 0x04000000) { PREP = 0x200 }
        If (PPWR == 0x01000000) { PREP = 0x280 }
        If (PPWR == 0x02000000) { PREP = 0x380 }
        If (PPWR == 0x10000000) { PREP = 0xB80 }
      }
      Name (VUPS, 0) ''')
        self.assertEqual(sim.count('VSIM'), 2)
        for name, text in (('v', src), ('v-sim', sim)):
            p = os.path.join(self.dir, name + '.asl')
            with open(p, 'w', encoding='ascii') as f:
                f.write(text)
            compile_asl(p, p[:-4] + '.aml')
        V = '\\_SB.RKV0.'
        ask = [V + '_STA'] + [V + n for n in self.VWRITTEN]

        def run(table, regs, names=ask, fw=()):
            return self.run_table(table, regs, names, fw=fw, at=V)
        # powered, the AV1 domain last
        self.assertEqual(run('v-sim', self.VOFF), [0xF, 0x10000000, 0x03FF0000, 0x02000000])
        # nothing answers: closed again, no device, and not tried twice
        self.assertEqual(run('v', self.VOFF, [V + '_STA', V + 'VUPS', V + '_STA', V + 'PPWR']), [0, 1, 0, 0x04000400])
        # clocks nobody here chose, or resets that are held: nothing is written
        for odd in ({'SL89': 0}, {'SL94': 0x81}, {'S163': 0}, {'SR40': 0x8}):
            self.assertEqual(run('v-sim', dict(self.VOFF, **odd)), [0, 0, 0, 0], odd)
        # usable already: left as it is
        self.assertEqual(run('v', dict(self.VOFF, PREP=0x380)), [0xF, 0, 0, 0])
        # a firmware that describes a decoder, hidden or not, has it
        for body in ('Name (_STA, 0xF)', 'Name (_STA, 0)', ''):
            for dev in 'VDEC', 'AV1D':
                p = os.path.join(self.dir, 'fw-VID-x.asl')
                with open(p, 'w', encoding='ascii') as f:
                    f.write('DefinitionBlock ("", "SSDT", 2, "RKCP  ", "FWVID", 1) { Scope (\\_SB) { Device (%s) { Name (_HID, "RKCP0000") %s } } }' % (dev, body))
                compile_asl(p, p[:-4] + '.aml')
                self.assertEqual(run('v-sim', self.VOFF, fw=[('VID', 'x')]), [0, 0, 0, 0], (dev, body))

    @unittest.skipUnless('video' in parts_of('rk3588'), 'no table')
    def test_a_decoder_that_fails_leaves_the_gpu(self):
        with tempfile.TemporaryDirectory() as d:
            build('rk3588', d)
            os.replace(os.path.join(d, 'rk3588-gpu-video.aml'), os.path.join(self.dir, 'both.aml'))
            self.assertEqual(self.run_table('both', ON['rk3588'], ['\\_SB.RKV0._STA', '\\_SB.RKV1._STA', '_STA']), [0, 0, 0xF])

    def test_rk3576_display(self):
        for name in FIRMWARE:
            fw = [('DSP0', name)] if FIRMWARE[name] else []
            got = self.run_table('rk3576', ON['rk3576'], ['\\_SB.RKD0._STA', '_STA'], fw=fw)
            self.assertEqual(got, [0xF if name in ('none', 'hidden') else 0, 0xF], name)
        # neither is shown twice when the firmware has only the GPU
        self.assertEqual(self.run_table('rk3576', ON['rk3576'], ['\\_SB.RKD0._STA'], fw=[('GPU0', 'name')]), [0])


if __name__ == '__main__':
    unittest.main(verbosity=2)
