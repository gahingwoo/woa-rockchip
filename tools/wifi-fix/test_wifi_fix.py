#!/usr/bin/env python3
# test_wifi_fix.py - install-firmware.ps1's sources and woa-wifi-fix.ps1 on
# any machine with Windows PowerShell 5.1 or pwsh; no Wi-Fi and no internet.
#
# install-firmware.ps1 runs from a copy whose pins are those of made-up files,
# against servers on this machine: one that works, one that takes the
# connection and never answers (GitHub from a network that blocks it), one
# with wrong bytes. woa-wifi-fix.ps1 runs with -TestHooks: made-up devices.
#
# Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
# SPDX-License-Identifier: GPL-2.0-only
import hashlib
import http.server
import json
import os
import re
import shutil
import socket
import subprocess
import tempfile
import threading
import time
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.join(HERE, '..', '..')
BCM = os.path.join(ROOT, 'drivers', 'net', 'bcmwlsdio', 'install-firmware.ps1')
RTL = os.path.join(ROOT, 'drivers', 'net', 'rtw8852be', 'install-firmware.ps1')
FIX = os.path.join(HERE, 'woa-wifi-fix.ps1')
PS = os.environ.get('TEST_PWSH') or shutil.which('powershell') or shutil.which('pwsh')
FILES = {n: (n.encode() + b'\n') * 5000 for n in
         ('brcmfmac43456-sdio.bin', 'brcmfmac43456-sdio.clm_blob', 'brcmfmac43456-sdio.txt', 'BCM4345C5.hcd')}
WIFI = [n for n in FILES if not n.endswith('.hcd')]


class Server(http.server.ThreadingHTTPServer):
    def __init__(self, answer):
        self.asked = []
        outer = self

        class Handler(http.server.BaseHTTPRequestHandler):
            def do_GET(self):
                outer.asked.append(self.path)
                body = answer(self.path.rsplit('/', 1)[-1])
                self.send_response(200 if body is not None else 404)
                self.send_header('Content-Length', str(len(body or b'')))
                self.end_headers()
                self.wfile.write(body or b'')

            def log_message(self, *_):
                pass
        super().__init__(('127.0.0.1', 0), Handler)
        threading.Thread(target=self.serve_forever, daemon=True).start()
        self.url = 'http://127.0.0.1:%d' % self.server_address[1]


def silent_server():
    """Takes the connection, never answers."""
    s = socket.socket()
    s.bind(('127.0.0.1', 0))
    s.listen(16)
    return s, 'http://127.0.0.1:%d' % s.getsockname()[1]


def closed_port():
    s = socket.socket()
    s.bind(('127.0.0.1', 0))
    url = 'http://127.0.0.1:%d' % s.getsockname()[1]
    s.close()
    return url


def read(path):
    with open(path, encoding='ascii') as f:
        return f.read()


def run(script, *args):
    p = subprocess.run([PS, '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', script, *args],
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=300)
    return p.returncode, p.stdout.decode('utf-8', 'replace')


class Case(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix='wifi-fix-')
        self.addCleanup(shutil.rmtree, self.tmp, True)
        self.win = os.path.join(self.tmp, 'Windows')
        os.makedirs(os.path.join(self.win, 'System32', 'config'))
        open(os.path.join(self.win, 'System32', 'config', 'SYSTEM'), 'w').close()
        self.brcm = os.path.join(self.win, 'System32', 'drivers', 'brcm')
        self.script = os.path.join(self.tmp, 'install-firmware.ps1')
        text = read(BCM)
        for n, data in FILES.items():
            text, k = re.subn(r"(Name = '%s'.*?Size = )\d+(.*?Sha256 = ')[0-9A-F]{64}" % re.escape(n),
                              lambda m: m[1] + str(len(data)) + m[2] + hashlib.sha256(data).hexdigest().upper(), text, count=1, flags=re.S)
            self.assertEqual(k, 1, n)
        with open(self.script, 'w') as f:
            f.write(text)
        self.good = Server(FILES.get)
        self.bad = Server(lambda n: b'<html>please sign in</html>')
        self.addCleanup(self.good.server_close)
        self.addCleanup(self.good.shutdown)
        self.addCleanup(self.bad.server_close)
        self.addCleanup(self.bad.shutdown)

    def fetch(self, github, mirror, *args, local='none'):
        return run(self.script, '-WindowsDir', self.win, '-GitHub', github, '-Mirror', mirror, '-LocalDir', local, *args)

    def stick(self, sub='', files=FILES):
        d = os.path.join(self.tmp, 'stick')
        os.makedirs(os.path.join(d, sub), exist_ok=True)
        for n in files:
            with open(os.path.join(d, sub, n), 'wb') as f:
                f.write(FILES[n])
        return d

    def assert_installed(self, names=FILES):
        self.assertEqual(sorted(os.listdir(self.brcm)), sorted(names))
        for n in names:
            with open(os.path.join(self.brcm, n), 'rb') as f:
                self.assertEqual(f.read(), FILES[n], n)


class Firmware(Case):
    def test_github_first_then_kept(self):
        rc, out = self.fetch(self.good.url, self.bad.url)
        self.assertEqual(rc, 0, out)
        self.assert_installed()
        self.assertEqual(self.bad.asked, [])
        self.good.asked.clear()
        rc, out = self.fetch(self.good.url, self.bad.url)
        self.assertEqual((rc, out.count('is already in place (SHA-256 ok)'), self.good.asked), (0, 4, []), out)

    def test_github_blocked(self):
        s, url = silent_server()
        self.addCleanup(s.close)
        t = time.time()
        rc, out = self.fetch(url, self.good.url)
        self.assertEqual(rc, 0, out)
        self.assert_installed()
        # Asked once, not once per file.
        self.assertEqual(out.count('Not from'), 1, out)
        self.assertLess(time.time() - t, 40)
        # jsDelivr's form of the address.
        self.assertIn('/armbian/firmware@db8cc456dad5ad511b04f8a5130acda392cad20b/brcm/brcmfmac43456-sdio.bin', self.good.asked)
        self.assertIn('/armbian/firmware@6b6f053f6089e08dd2a675cda1ec813de2e842e2/brcm/BCM4345C5.hcd', self.good.asked)

    def test_wrong_hash(self):
        rc, out = self.fetch(self.bad.url, self.good.url)
        self.assertEqual(rc, 0, out)
        self.assertIn('does not match', out)
        self.assert_installed()

    def test_wrong_hash_everywhere(self):
        os.makedirs(self.brcm)
        with open(os.path.join(self.brcm, WIFI[0]), 'wb') as f:
            f.write(FILES[WIFI[0]])
        rc, out = self.fetch(self.bad.url, self.bad.url)
        self.assertEqual(rc, 1, out)
        self.assertEqual(os.listdir(self.brcm), [WIFI[0]])   # the right one stays, nothing half done

    def test_no_network_names_files_and_folder(self):
        rc, out = self.fetch(closed_port(), closed_port())
        self.assertEqual(rc, 1, out)
        for n in FILES:
            self.assertIn(n, out)
        self.assertIn('brcm', out.rsplit('Not installed:', 1)[1])

    def test_stick(self):
        for sub in ('', 'brcm'):
            with self.subTest(sub=sub):
                shutil.rmtree(self.brcm, True)
                rc, out = self.fetch(closed_port(), closed_port(), local=self.stick(sub))
                self.assertEqual(rc, 0, out)
                self.assert_installed()
                self.assertNotIn('Downloading', out)
                shutil.rmtree(os.path.join(self.tmp, 'stick'))

    def test_stick_with_a_wrong_file(self):
        d = self.stick()
        with open(os.path.join(d, WIFI[0]), 'wb') as f:
            f.write(b'something else')
        rc, out = self.fetch(self.good.url, closed_port(), local=d)
        self.assertEqual(rc, 0, out)
        self.assert_installed()
        self.assertEqual(len(self.good.asked), 1)

    def test_list_changes_nothing(self):
        rc, out = self.fetch(self.bad.url, self.bad.url, '-List')
        self.assertEqual(rc, 0, out)
        o = json.loads(out)
        self.assertEqual([f['name'] for f in o['files'] if f['required']], WIFI)
        self.assertFalse(any(f['ok'] for f in o['files']))
        self.assertEqual(self.bad.asked, [])
        self.assertFalse(os.path.exists(self.brcm))

    def test_the_two_scripts_agree(self):
        b, r = read(BCM), read(RTL)
        block = re.compile(r'# >>> firmware sources.*?# <<< firmware sources', re.S)
        self.assertEqual(block.search(b)[0], block.search(r)[0])
        for n in ('rtw8852b_fw-2.bin', 'rtw8852b_fw-1.bin'):
            pin = re.search(r"'%s' = '([0-9a-f]{64})'" % re.escape(n), r)[1]
            self.assertRegex(b, r"'%s', \d+, '%s'" % (re.escape(n), pin.upper()))
        commit = re.search(r"\$commit = '([0-9a-f]{40})'", r)[1]
        self.assertIn("$lf = '%s'" % commit, b)

    def test_rtl_stick(self):
        d = os.path.join(self.tmp, 'stick')
        os.makedirs(os.path.join(d, 'rtw89'))
        text = read(RTL)
        for n in ('rtw8852b_fw-2.bin', 'rtw8852b_fw-1.bin'):
            with open(os.path.join(d, 'rtw89', n), 'wb') as f:
                f.write(n.encode())
            text = re.sub(r"('%s' = ')[0-9a-f]{64}" % re.escape(n), lambda m: m[1] + hashlib.sha256(n.encode()).hexdigest(), text)
        s = os.path.join(self.tmp, 'rtl.ps1')
        with open(s, 'w') as f:
            f.write(text)
        for args in (['-LocalDir', d], ['-Dir', os.path.join(d, 'rtw89')]):
            rc, out = run(s, '-WindowsDir', self.win, *args)
            self.assertEqual(rc, 0, out)
            self.assertEqual(len(os.listdir(os.path.join(self.win, 'System32', 'drivers', 'rtw89'))), 2)
            shutil.rmtree(os.path.join(self.win, 'System32', 'drivers', 'rtw89'))


BCM43456 = 'SD\\VID_02D0&PID_A9BF&FN_1\\4&SECRETSERIAL&0'

# Made-up Windows: $W is the machine, each action changes it as the real one would.
HOOKS = r'''
$LogDir = '@LOG@'
$W = Get-Content -Raw -LiteralPath '@STATE@' | ConvertFrom-Json
function Test-Admin { $W.admin }
function Get-Devices {
    [pscustomobject]@{ InstanceId = 'ACPI\RKCP3004\0'; Code = 0; Service = 'x' }
    if ($W.id) { [pscustomobject]@{ InstanceId = $W.id; Code = [int]$W.code; Service = $W.service } }
}
function Get-DriverValues { if ($W.code -eq 10) { [ordered]@{ FwState = 'failed'; FileMissing = 'brcmfmac43456-sdio.bin' } } else { [ordered]@{} } }
function Test-Files { @('bin', 'txt', 'clm_blob' | Where-Object { -not (Test-Path -LiteralPath (Join-Path '@BRCM@' "brcmfmac43456-sdio.$_")) }).Count -eq 0 }
function Invoke-Pnputil([string] $Arguments) {
    [Console]::Error.WriteLine("PNPUTIL $Arguments")
    if ($W.hang) { return $null }
    if ($Arguments -like '/add-driver*') { $W.service = 'bcmwlsdio'; $W.code = 10 }
    if (-not $W.stuck -and ((Test-Files) -or $W.id -notlike 'SD*')) { $W.code = 0 } elseif ($W.code -eq 22) { $W.code = 10 }
    return 0
}
function Get-StagedInfs { if ($W.staged) { 'C:\store\bcmwlwifi.inf' } }
function Get-FirmwareScript { '@SCRIPT@' }
$RealFirmware = ${function:Invoke-FirmwareScript}
function Invoke-FirmwareScript([string[]] $Arguments) {
    if ($Arguments -notcontains '-LocalDir') { $Arguments += '-LocalDir', 'none' }
    & $RealFirmware ($Arguments + @('-WindowsDir', '@WIN@', '-GitHub', '@GITHUB@', '-Mirror', '@MIRROR@'))
}
function Get-WlanService { [pscustomobject]@{ Status = $W.wlansvc; StartType = 'Automatic' } }
function Start-WlanService { $W.wlansvc = 'Running' }
function Get-BootId { $W.boot }
function Get-WlanGuid { [guid]::Empty }
function Get-Radio { [int]$W.radio }
function Set-RadioOn { if ($W.airplane) { 1 } else { 0 } }
function Start-Scan { }
function Get-NetworkCount { [int]$W.networks }
function Wait-Seconds { }
function Show-Result { [Console]::Error.WriteLine('BOX'); $false }
function Restart-Windows { throw 'restart' }
'''


class Fix(Case):
    def fix(self, *args, github=None, mirror=None, **state):
        w = dict(admin=True, id=BCM43456, code=0, service='bcmwlsdio', wlansvc='Running', radio=0, networks=7, boot=5)
        w.update(state)
        sp, hp, log = (os.path.join(self.tmp, n) for n in ('state.json', 'hooks.ps1', 'Logs'))
        os.makedirs(log, exist_ok=True)
        with open(sp, 'w') as f:
            json.dump(w, f)
        h = HOOKS
        for k, v in dict(LOG=log, STATE=sp, BRCM=self.brcm, SCRIPT=self.script, WIN=self.win,
                         GITHUB=github or self.good.url, MIRROR=mirror or self.good.url).items():
            h = h.replace('@%s@' % k, v)
        with open(hp, 'w') as f:
            f.write(h)
        p = subprocess.run([PS, '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', FIX, '-TestHooks', hp, *(args or ('-Json',))],
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=300)
        self.out, self.err = p.stdout.decode('utf-8', 'replace'), p.stderr.decode('utf-8', 'replace')
        self.assertNotIn('BOX', self.err)
        if not args or '-Json' in args:
            r = json.loads(self.out)   # nothing else on stdout
            self.assertEqual((r['schema'], r['exitCode']), (1, p.returncode))
            self.assertTrue(self.out.isascii())
            return r
        return p.returncode

    def log(self):
        with open(os.path.join(self.tmp, 'Logs', 'woa-wifi-fix.log'), encoding='utf-8-sig') as f:
            return f.read()

    def test_works(self):
        r = self.fix()
        self.assertEqual((r['status'], r['exitCode'], r['chip'], r['networks'], r['found']), ('ok', 0, 'BCM43456', 7, []), self.err)
        self.assertNotIn('PNPUTIL', self.err)
        self.assertEqual(self.good.asked, [])   # a device that runs keeps its files

    def test_files_missing_fixed(self):
        s, url = silent_server()
        self.addCleanup(s.close)
        r = self.fix(github=url, code=10)
        self.assertEqual((r['status'], r['found'], r['done']),
                         ('fixed', ['device-error', 'files-missing'], ['files-installed', 'device-restarted']), self.err)
        self.assertIn('/restart-device "%s"' % BCM43456, self.err)
        self.assert_installed()
        self.assertNotIn('SECRETSERIAL', self.log() + self.out)

    def test_files_missing_no_network(self):
        r = self.fix('-Json', '-Lang', 'zh-CN', github=closed_port(), mirror=closed_port(), code=10)
        self.assertEqual((r['status'], r['exitCode'], r['missingFiles'], r['stickFolder']), ('files-missing', 2, WIFI, 'brcm'), self.err)
        for n in WIFI:
            self.assertIn(n, r['message'])
        self.assertIn('U 盘', r['message'])
        self.assertIn(r['folder'], r['message'])
        self.assertNotIn('PNPUTIL', self.err)
        self.assertIn('SHA-256', self.log())

    def test_files_from_a_folder(self):
        r = self.fix('-Json', '-Dir', self.stick('brcm'), github=closed_port(), mirror=closed_port(), code=10)
        self.assertEqual(r['status'], 'fixed', self.err)

    def test_only_the_patchram_missing_does_not_stop_wifi(self):
        d = self.stick(files=WIFI)
        r = self.fix('-Json', '-Dir', d, github=closed_port(), mirror=closed_port(), code=10)
        self.assertEqual(r['status'], 'fixed', self.err)

    def test_check_changes_nothing(self):
        r = self.fix('-Json', '-Check', code=10, admin=False)
        self.assertEqual((r['status'], r['exitCode'], r['missingFiles']), ('needs-fix', 7, WIFI), self.err)
        self.assertNotIn('PNPUTIL', self.err)
        self.assertFalse(os.path.exists(self.brcm))

    def test_disabled(self):
        r = self.fix(code=22)
        self.assertEqual((r['status'], r['found'][0]), ('fixed', 'device-disabled'), self.err)
        self.assertIn('/enable-device', self.err)

    def test_restart_needed_then_device_error(self):
        for k in ({'stuck': True}, {'hang': True}):
            with self.subTest(**k):
                r = self.fix(code=10, **k)
                self.assertEqual((r['status'], r['exitCode'], r['restartNeeded']), ('restart', 3, True), self.err)
        self.assertEqual(self.fix(code=10, stuck=True)['status'], 'restart')
        r = self.fix(code=10, stuck=True, boot=6)   # after the restart, still not
        self.assertEqual((r['status'], r['exitCode']), ('device-error', 1), self.err)

    def test_driver(self):
        r = self.fix(code=28, service='')
        self.assertEqual((r['status'], r['exitCode']), ('driver-missing', 4), self.err)
        r = self.fix(code=28, service='', staged=True)
        self.assertEqual((r['status'], r['done'][:2]), ('fixed', ['files-installed', 'driver-installed']), self.err)

    def test_other_chips(self):
        self.assertEqual(self.fix(id='')['status'], 'no-chip')
        r = self.fix(id='USB\\VID_A69C&PID_8D81\\1', code=28, service='')
        self.assertEqual((r['status'], r['exitCode'], r['chip']), ('no-driver', 4, 'AIC8800'))
        r = self.fix(id='PCI\\VEN_10EC&DEV_B852&SUBSYS_1\\1', service='rtw8852bewifi')
        self.assertEqual((r['status'], r['chip']), ('ok', 'RTL8852BE'))

    def test_service_and_radio(self):
        r = self.fix(wlansvc='Stopped', radio=1)
        self.assertEqual((r['status'], r['done']), ('fixed', ['service-started', 'radio-on']), self.err)
        self.assertEqual(self.fix(radio=1, airplane=True)['status'], 'radio-off')
        self.assertEqual(self.fix(radio=2)['status'], 'radio-off')

    def test_networks(self):
        r = self.fix(networks=0)
        self.assertEqual((r['status'], r['exitCode']), ('no-networks', 6))
        r = self.fix(networks=-5)   # location services off
        self.assertEqual((r['status'], r['networks']), ('ok', None))

    def test_no_admin_and_quiet(self):
        self.assertEqual(self.fix(admin=False)['exitCode'], 5)
        jf = os.path.join(self.tmp, 'r.json')
        self.assertEqual(self.fix('-Quiet', '-Lang', 'en', '-JsonFile', jf), 0)
        self.assertIn('Nothing needed fixing', self.out)
        with open(jf) as f:
            self.assertEqual(json.load(f)['status'], 'ok')

    def test_script_text(self):
        with open(FIX, 'rb') as f:
            raw = f.read()
        self.assertTrue(raw.startswith(b'\xef\xbb\xbf'))   # 5.1 reads the Chinese text right
        self.assertNotRegex(raw.decode('utf-8'), '[\u2013\u2014]')


if __name__ == '__main__':
    unittest.main(verbosity=2)
