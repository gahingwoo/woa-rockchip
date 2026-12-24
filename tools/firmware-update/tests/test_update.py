#!/usr/bin/env python3
"""rockchip-firmware-update on image files: every board, every refusal, and the
power cut after, during and in the middle of every single write.

    test_update.py [--quick] [board ...]    --quick: the cuts of one board only

SPDX-License-Identifier: GPL-2.0-only
"""
import gzip
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile

import layouts as L

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = [os.path.join(HERE, '..', f) for f in ('fwcore.c', 'main.c')]
SEC = L.SEC
T = tempfile.mkdtemp(prefix='rfu-')
fails = checks = 0


def ok(cond, what):
    global fails, checks
    checks += 1
    if not cond:
        fails += 1
        print('FAIL', what)


def put(name, data):
    p = os.path.join(T, name)
    with open(p, 'wb') as f:
        f.write(data)
    return p


def get(p):
    with open(p, 'rb') as f:
        return f.read()


def root(b, version, dt=False, product=None):
    """What /sys and /proc say on this board."""
    r = os.path.join(T, 'root')
    shutil.rmtree(r, ignore_errors=True)
    if dt:
        os.makedirs(r + '/proc/device-tree')
        with open(r + '/proc/device-tree/compatible', 'wb') as f:
            f.write(b.compatible.encode() + b'\0rockchip,rk\0')
    else:
        os.makedirs(r + '/sys/class/dmi/id')
        with open(r + '/sys/class/dmi/id/product_name', 'w') as f:
            f.write((product or b.smbios) + '\n')
        with open(r + '/sys/class/dmi/id/bios_version', 'w') as f:
            f.write(version + '\n')
    return r


def run(exe, *args, stdin='', **env):
    e = dict(os.environ, LC_ALL='C.UTF-8', ASAN_OPTIONS='detect_leaks=0', RFU_ROOT=os.path.join(T, 'root'), **env)
    p = subprocess.run([os.path.join(T, exe), *args], input=stdin, capture_output=True, text=True, env=e, cwd=T, timeout=120)
    return p.returncode, re.sub(r'\n?[^\n]*\d+%', '', p.stdout) + p.stderr


def release(b, version, **kw):
    """The files of a release, as a user gets them. Returns the arguments."""
    img = L.make(b, version, **kw)
    ver = version
    asset = b.asset % ver if '%s' in b.asset else b.asset
    file = put(asset[:-3] if asset.endswith('.gz') else asset, img)
    if asset.endswith('.gz'):
        put(asset, gzip.compress(img, 1))
    feat = json.dumps({'schema': 1, 'tag': ver, 'boards': {b.features: {'firmwareVersion': b.stamp % ver}}}).encode()
    put('FEATURES.json', feat)
    lines = ''.join('%s  %s\n' % (hashlib.sha256(get(os.path.join(T, n))).hexdigest(), n) for n in (asset, 'FEATURES.json'))
    sums = put('SHA256SUMS.txt', lines.encode())
    return img, ['--file', file, '--asset', os.path.join(T, asset), '--sums', sums, '--features', os.path.join(T, 'FEATURES.json'),
                 '--backup', os.path.join(T, 'old.img')]


def untouched(b, before, after, what):
    """Table, settings, gaps, other people's sectors."""
    ok(after[:64 * SEC] == before[:64 * SEC], what + ': sectors 0 to 63')
    ok(after[b.nv[0] * SEC:(b.nv[0] + b.nv[1]) * SEC] == before[b.nv[0] * SEC:(b.nv[0] + b.nv[1]) * SEC], what + ': settings')
    n = (4 + sum(b.idb))
    ok(after[(64 + n) * SEC:1088 * SEC] == before[(64 + n) * SEC:1088 * SEC], what + ': gap behind the idblock')
    ok(after[(1088 + n) * SEC:b.fit * SEC] == before[(1088 + n) * SEC:b.fit * SEC], what + ': gap before the FIT')
    e = (b.nv[0] + b.nv[1]) * SEC
    ok(after[e:] == before[e:], what + ': everything behind the firmware')


def board_tests(b):
    # with the sanitizers for the smallest image, plain for the 32 MiB ones: the same code, ten times faster
    exe = 'san' if b.id == 'tspi4m' else 'fast'
    old, new = L.emmc(b, '7'), '8'
    disk = put('disk', old)
    img, args = release(b, new)
    args += ['--disk', disk]
    root(b, b.stamp % '7')
    rc, out = run(exe, *args, '--check')
    ok(rc == 0 and 'Nothing was written' in out and (b.stamp % '7') in out and (b.stamp % '8') in out, b.id + ' check: ' + out)
    ok(get(disk) == old, b.id + ' --check wrote')
    rc, out = run(exe, *args, stdin='no\n')
    ok(rc == 4 and get(disk) == old, b.id + ' said no: ' + out)
    rc, out = run(exe, *args, stdin='yes\n')
    after = get(disk)
    ok(rc == 0 and 'Restart now' in out, b.id + ' update: ' + out)
    ok(L.starts(b, after, {'new': img}) == 'new', b.id + ' new firmware does not start')
    ok(L.idb_at(after, 64) and L.idb_at(after, 1088), b.id + ' idblock twice')
    untouched(b, old, after, b.id)
    rc, out = run(exe, *args, '--yes')
    ok(rc == 0 and 'already holds' in out, b.id + ' again: ' + out)
    # the saved copy brings the old firmware back; not before the restart
    back = ['--file', os.path.join(T, 'old.img'), '--sums', os.path.join(T, 'old.img.sha256'), '--backup', os.path.join(T, 'new.img'), '--disk', disk, '--yes']
    rc, out = run(exe, *back)
    ok(rc == 1 and 'restart first' in out and get(disk) == after, b.id + ' back before the restart: ' + out)
    root(b, b.stamp % '8')
    rc, out = run(exe, *back)
    ok(rc == 0 and L.starts(b, get(disk), {'old': old}) == 'old', b.id + ' back: ' + out)
    untouched(b, old, get(disk), b.id + ' back')
    # Linux with a device tree, Chinese
    root(b, '', dt=True)
    rc, out = run(exe, *args, '--yes', '--lang', 'zh')
    ok(rc == 0 and '完成' in out, b.id + ' device tree, zh: ' + out)
    # a write that arrives damaged is written again
    put('disk', old)
    root(b, b.stamp % '7')
    for n in range(1, 12):
        put('disk', old)
        rc, out = run('fast', *args, '--yes', RFU_BAD=str(n))
        ok(rc == 0 and L.starts(b, get(disk), {'new': img}) == 'new', b.id + ' damaged write %d: %s' % (n, out))

    # -- refusals: nothing may change
    def refuse(what, word, disk_=old, a=None, more=()):
        put('disk', disk_)
        rc_, out_ = run(exe, *(a or args), '--yes', *more)
        ok(rc_ == 1 and word in out_ and 'Nothing was written' in out_ and get(disk) == disk_, '%s %s: rc %d %s' % (b.id, what, rc_, out_))

    other = L.BOARDS['cm5io' if b.id != 'cm5io' else 'tspi3m']
    _, a = release(other, new)
    refuse('file of another board', 'Wrong firmware', a=a + ['--disk', disk])
    p = put('renamed.img', L.make(other, new))
    refuse('file of another board, renamed', 'Wrong', a=['--file', p, '--no-sums', '--disk', disk])
    _, a = release(b, new, desc='rk3588-somebody')
    refuse('unknown board in the file', 'Wrong', a=a + ['--disk', disk])
    img, _ = release(b, new)
    f = args[1]
    bad = bytearray(img)
    bad[(b.fit + 900) * SEC] ^= 1
    put(os.path.basename(f), bad)
    refuse('one wrong bit in the file', 'checksum' if not f.endswith('EFI.img') else 'not the one in the archive')
    put(os.path.basename(f), img[:len(img) // 3])
    refuse('half a file', 'damaged' if not f.endswith('EFI.img') else 'not the one in the archive')
    a = ['--file', f, '--disk', disk]
    refuse('half a file without sums', 'Wrong or damaged', a=a, more=['--no-sums'])
    put(os.path.basename(f), img)
    refuse('no sums', 'No checksums', a=a)
    bad = bytearray(img)
    bad[70 * SEC] ^= 1
    p = put('x.img', bad)
    refuse('damaged idblock', 'idblock', a=['--file', p, '--no-sums', '--disk', disk])
    put('SHA256SUMS.txt', b'')
    refuse('not listed', 'does not list')
    release(b, new)
    put('FEATURES.json', b'{"boards":{}}')
    refuse('FEATURES.json changed', 'FEATURES.json')
    release(b, new)

    sysp = (b.os_first, b.os_first + 100, 'system')
    small = [(b.parts[-1][0], b.fit + 3000, b.parts[-1][2])]
    refuse('firmware partition too small', 'not enough free space' if b.id == 'tspi4m' else 'Nothing',
           L.emmc(b, '7', parts=b.parts[:-1] + small + [sysp]))
    refuse('partition in the gap', 'not enough free space', L.emmc(b, '7', parts=b.parts + [(b.fit + 2500, b.fit + 9000, 'data')]))
    refuse('partition around it', 'not enough free space', L.emmc(b, '7', parts=b.parts + [(40, b.os_first + 100, 'data')]))
    refuse('no firmware partition', 'partition layout', L.emmc(b, '7', parts=[sysp]))
    d = bytearray(old)
    d[600] ^= 1
    refuse('damaged table', 'partition layout', bytes(d))
    refuse('empty eMMC', 'partition layout', bytes(len(old)))
    d = bytearray(old)
    o = L.make(other, '7')
    if other.fit == b.fit:
        d[b.fit * SEC:b.nv[0] * SEC] = o[b.fit * SEC:b.nv[0] * SEC]
        refuse('eMMC of another board', 'does not fit this board', bytes(d))
    d = bytearray(old)
    d[b.fit * SEC:(b.fit + 100) * SEC] = b'something'.ljust(16, b'.') * 3200
    d[b.nv[0] * SEC:(b.nv[0] + 8) * SEC] = b'else' * 1024
    refuse('foreign boot loader', 'does not hold our UEFI', bytes(d))
    root(b, b.stamp % '6')
    refuse('started from another medium', 'not the one in the eMMC')
    root(b, 'x', product='Some PC')
    refuse('another computer', 'none of the boards')
    root(b, 'x', product='ROCK 4D')
    refuse('ROCK 4D', 'Maskrom Studio')
    root(other, other.stamp % '7')
    refuse('running on another board', 'Wrong')
    # a file of a part of the image, the way the 4M's release has one
    root(b, b.stamp % '7')
    put('disk', old)
    p = put('part.img', img[34 * SEC:])
    rc, out = run(exe, '--file', p, '--no-sums', '--disk', disk, '--backup', os.path.join(T, 'old.img'), '--yes')
    ok(rc == 0 and L.starts(b, get(disk), {'new': img}) == 'new', b.id + ' file from sector 34: ' + out)
    # something unknown at the idblock's second place stays
    d = bytearray(old)
    d[1088 * SEC:1100 * SEC] = b'not yours, thank' * 32 * 12
    put('disk', d)
    rc, out = run(exe, *args, '--yes')
    after = get(disk)
    ok(rc == 0 and after[1088 * SEC:1100 * SEC] == d[1088 * SEC:1100 * SEC] and L.starts(b, after, {'new': img}) == 'new', b.id + ' second place in use: ' + out)
    if b.fit == 16384:      # a second FIT of another version does not stay
        d = bytearray(old)
        d[12288 * SEC:12296 * SEC] = img[b.fit * SEC:(b.fit + 8) * SEC]
        put('disk', d)
        rc, out = run(exe, *args, '--yes')
        after = get(disk)
        ok(rc == 0 and after[12288 * SEC:12289 * SEC] == bytes(SEC) and after[12289 * SEC:b.fit * SEC] == d[12289 * SEC:b.fit * SEC]
           and L.starts(b, after, {'new': img}) == 'new', b.id + ' second FIT: ' + out)


def cuts(b, version_of_idb='8', store=True):
    """Every write: cut after it, garbage in it, half of it. Then the update once more."""
    old = bytearray(L.emmc(b, '7'))
    if not store:
        old[b.nv[0] * SEC:(b.nv[0] + b.nv[1]) * SEC] = b'\xff' * (b.nv[1] * SEC)
    old = bytes(old)
    img, args = release(b, '8')
    args = ['--file', args[1], '--no-sums', '--backup', args[-1]]
    if version_of_idb == '7':       # the usual case: the idblock is the same
        n = (68 + sum(b.idb)) * SEC
        img = img[:64 * SEC] + old[64 * SEC:n] + img[n:]
        put(os.path.basename(args[1]), img)
    disk = os.path.join(T, 'disk')
    args += ['--disk', disk, '--yes']
    seen, versions, n = {}, {'old': old, 'new': img}, 0
    while True:
        n += 1
        finished = False
        for mode in ('', 't', 'h'):
            put('disk', old)
            root(b, b.stamp % '7')
            rc, out = run('fast', *args, RFU_CUT='%d%s' % (n, mode))
            if rc == 0:
                finished = True
                break
            what = '%s cut %d%s' % (b.id, n, mode)
            ok(rc == 99, what + ': rc %d %s' % (rc, out))
            now = get(disk)
            untouched(b, old, now, what)
            st = L.starts(b, now, versions)
            seen[st] = seen.get(st, 0) + 1
            ok(st in ('old', 'new', 'no fit'), what + ': ' + st)
            # The board is started another way (SD card) and the update runs again.
            root(b, '', dt=True)
            rc, out = run('fast', *args)
            now = get(disk)
            ok(rc == 0 and L.starts(b, now, versions, second=False) == 'new', what + ', again: rc %d %s' % (rc, out))
            untouched(b, old, now, what + ', again')
        if finished:
            break
    ok(n > 5, b.id + ': too few writes')
    ok(seen.get('no fit', 0) > 0, b.id + ': the simulation finds no window, it does not look')
    print('%-7s idblock %s: %d writes, %d cuts: %s' % (b.id, 'changes' if version_of_idb == '8' else 'the same', n - 1, sum(seen.values()),
                                                     ', '.join('%s %d' % kv for kv in sorted(seen.items()))))


def releases():
    b = L.BOARDS['tspi3m']
    base = 'https://github.com/gahingwoo/edk2-rk3576/releases/download/'

    def rel(tag, names, pre=False, url=base):
        return {'tag_name': tag, 'draft': False, 'prerelease': pre, 'body': 'text "tag_name": "9.9" \\ [}',
                'assets': [{'name': n, 'uploader': {'x': [1, {}]}, 'browser_download_url': url + tag + '/' + n} for n in names]}
    full = ['TaishanPi3M-emmc-edk2-%s.img', 'CM5IO-emmc-edk2-%s.img', 'TaishanPi3M-sdcard-edk2-%s.img', 'SHA256SUMS.txt', 'FEATURES.json']

    def names(t):
        return [n.replace('%s', t) for n in full]
    root(b, '')
    for what, rels, want in (
            ('newest', [rel('ci', names('ci'), True), rel('0.6.4', names('0.6.4')), rel('0.6.3', names('0.6.3'))], '0.6.4'),
            ('no pre-release', [rel('0.7-rc', names('0.7-rc'), True), rel('0.6.3', names('0.6.3'))], '0.6.3'),
            ('pre-release only', [rel('ci', names('ci'), True), rel('0.7-rc', names('0.7-rc'), True), rel('0.6-rc', names('0.6-rc'), True)], '0.7-rc'),
            ('no sums', [rel('0.6.4', names('0.6.4')[:3]), rel('0.6.3', names('0.6.3'))], '0.6.3'),
            ('other server', [rel('0.6.4', names('0.6.4'), url='https://example.org/'), rel('0.6.3', names('0.6.3'))], '0.6.3'),
            ('nothing', [rel('ci', names('ci'), True)], None)):
        for indent in (None, 2):
            j = put('rel.json', json.dumps(rels, indent=indent).encode())
            rc, out = run('san', '--pick', j)
            if want is None:
                ok(rc == 1, 'pick %s: %s' % (what, out))
            else:
                ok(rc == 0 and out == 'tag=%s\nimage=%s%s/TaishanPi3M-emmc-edk2-%s.img\nsums=%s%s/SHA256SUMS.txt\nfeatures=%s%s/FEATURES.json\n'
                   % (want, base, want, want, base, want, base, want), 'pick %s: %s' % (what, out))
    for n in range(0, 400, 7):      # cut off anywhere
        j = put('rel.json', json.dumps([rel('0.6.4', names('0.6.4'))]).encode()[:n])
        rc, out = run('san', '--pick', j)
        ok(rc in (0, 1), 'pick, cut JSON %d: %s' % (n, out))
    rc, out = run('san', '--identify')
    ok(rc == 0 and out.startswith('board=tspi3m\nname=TaishanPi 3M\nrepo=gahingwoo/edk2-rk3576\n'), 'identify: ' + out)


def main():
    flags = ['-std=gnu11', '-Wall', '-Wextra', '-Werror', '-DRFU_TEST']
    subprocess.run(['gcc', *flags, '-g', '-O1', '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-o', T + '/san', *SRC], check=True)
    subprocess.run(['gcc', *flags, '-O2', '-o', T + '/fast', *SRC], check=True)
    releases()
    boards = [L.BOARDS[a] for a in sys.argv[1:] if a in L.BOARDS] or L.BOARDS.values()
    for b in boards:
        board_tests(b)
    for b in boards:
        if b.id == 'tspi4m' or '--quick' not in sys.argv:
            cuts(b)
            cuts(b, version_of_idb='7', store=False)
    print('%d checks, %d failed' % (checks, fails))
    return 1 if fails else 0


if __name__ == '__main__':
    try:
        rc = main()
    finally:
        shutil.rmtree(T, ignore_errors=True)
    sys.exit(rc)
