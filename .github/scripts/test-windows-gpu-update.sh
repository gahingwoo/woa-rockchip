#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# tools/armbian/windows-gpu-update.sh on NTFS images with a made-up Windows and
# made-up driver packages. Needs root, loop devices, ntfs-3g and zip.
set -euo pipefail
here=$(cd "$(dirname "$0")/../.." && pwd)
script=$here/tools/armbian/windows-gpu-update.sh off=$here/tools/armbian/windows-gpu-off.sh
[ "$(id -u)" = 0 ] || { echo "run as root"; exit 2; }
t=$(mktemp -d)
loops=()
cleanup() {
    umount "$t/mnt" 2>/dev/null || true
    for l in "${loops[@]}"; do umount "$l" 2>/dev/null || true; losetup -d "$l" || true; done
    rm -rf --one-file-system "${t:?}"
}
trap cleanup EXIT
trap 'echo "FAILED at line $LINENO"; cat "$t/out" 2>/dev/null' ERR
cd "$t"
mkdir mnt dl
store=Windows/System32/DriverStore/FileRepository
drv=$store/maliwddm.inf_arm64_0123456789abcdef
export WOA_BACKUPS=$t/backups WOA_RELEASES=file://$t/rel WOA_API=file://$t/api.json

cat > make.py <<'PY'
import ctypes, os, struct, sys

def hive(tree):
    """A registry hive with the given keys and values, as small as it gets."""
    b = bytearray()
    def cell(data):
        at = len(b)
        size = (len(data) + 4 + 7) & ~7
        b.extend(struct.pack('<i', -size) + data + bytes(size - 4 - len(data)))
        return at
    def key(name, node, root=False):
        subs = [key(n, v) for n, v in node.items() if isinstance(v, dict)]
        vals = []
        for n, v in node.items():
            if isinstance(v, dict):
                continue
            if isinstance(v, int):
                size, off, kind = 0x80000004, v, 4
            else:
                raw = (v + '\0').encode('utf-16-le')
                size, off, kind = len(raw), cell(raw), 2
            vals.append(cell(b'vk' + struct.pack('<HIIIHH', len(n), size, off, kind, 1, 0) + n.encode()))
        # half of the lists as lh, half as ri over li, as Windows has both
        sub = 0xffffffff
        if subs and len(subs) % 2:
            sub = cell(b'lh' + struct.pack('<H', len(subs)) + b''.join(struct.pack('<II', s, 0) for s in subs))
        elif subs:
            li = cell(b'li' + struct.pack('<H', len(subs)) + b''.join(struct.pack('<I', s) for s in subs))
            sub = cell(b'ri' + struct.pack('<HI', 1, li))
        vl = cell(b''.join(struct.pack('<I', v) for v in vals)) if vals else 0xffffffff
        return cell(b'nk' + struct.pack('<HQIIIIIIIIIIIIIIIHH', 0x24 if root else 0x20, 0, 0, 0, len(subs), 0, sub,
                    0xffffffff, len(vals), vl, 0xffffffff, 0xffffffff, 0, 0, 0, 0, 0, len(name), 0) + name.encode())
    b.extend(b'hbin' + bytes(28))
    root = key('ROOT', tree, True)
    b.extend(bytes(-len(b) % 4096))
    head = bytearray(4096)
    head[:4] = b'regf'
    struct.pack_into('<II', head, 0x24, root, len(b))
    return bytes(head + b)

def sid(auth, *sub):
    return struct.pack('<BB', 1, len(sub)) + auth.to_bytes(6, 'big') + b''.join(struct.pack('<I', s) for s in sub)

def acl(path):
    """The rights maliwddm.inf gives: SYSTEM and Administrators all, users and app containers read."""
    aces = b''
    for mask, s in ((0x1f01ff, sid(5, 18)), (0x1f01ff, sid(5, 32, 544)), (0x1200a9, sid(5, 32, 545)), (0x1200a9, sid(15, 2, 1))):
        aces += struct.pack('<BBHI', 0, 0, 8 + len(s), mask) + s
    owner, group = sid(5, 18), sid(5, 18)
    dacl = struct.pack('<BBHHH', 2, 0, 8 + len(aces), 4, 0) + aces
    head = struct.pack('<BBHIIII', 1, 0, 0x9004, 20 + len(dacl), 20 + len(dacl) + len(owner), 0, 20)
    os.setxattr(path, 'system.ntfs_acl', head + dacl + owner + group)
    os.setxattr(path, 'system.ntfs_attrib', struct.pack('<I', 0x20 | 1))

def config(where, build, folder):
    services = {'disk': {'Start': 0}, 'other': {'ImagePath': 'x'}}
    if folder != '-':
        services['MaliWddm'] = {'Start': 3, 'ImagePath': '\\SystemRoot\\System32\\DriverStore\\FileRepository\\' + folder + '\\maliwddm.sys'}
    with open(where + '/SYSTEM', 'wb') as f:
        f.write(hive({'ControlSet001': {'Services': {}}, 'ControlSet002': {'Services': services}, 'Select': {'Current': 2}}))
    with open(where + '/SOFTWARE', 'wb') as f:
        f.write(hive({'Microsoft': {'Windows NT': {'CurrentVersion': {'CurrentBuild': build}}, 'Windows': {}}}))

def rights(path):
    def get(name): # os.getxattr's first try is too short for ntfs-3g
        buf = ctypes.create_string_buffer(65536)
        n = ctypes.CDLL(None).getxattr(os.fsencode(path), name, buf, ctypes.c_size_t(65536))
        assert n > 0, path
        return buf.raw[:n].hex()
    print(get(b'system.ntfs_acl'), get(b'system.ntfs_attrib'))

globals()[sys.argv[1]](*sys.argv[2:])
PY

package() { # version, folder it goes to
    local d=p/rk3576-drivers f
    rm -rf p; mkdir -p $d/drivers/maliwddm "$2"
    printf '%s\r\n' "$1" > $d/VERSION.txt
    for f in fwd arm64 x64 x86; do { printf 'MZ new %s %s' "$1" $f; head -c 1000000 /dev/urandom; } > $d/drivers/maliwddm/maliumd_$f.dll; done
    (cd $d && sha256sum drivers/maliwddm/* > SHA256SUMS.txt)
    rm -f "$2/rockchip-drivers-arm64-$1.zip"
    (cd p && zip -q -r "$t/$2/rockchip-drivers-arm64-$1.zip" rk3576-drivers)
    (cd "$2" && sha256sum -- *.zip > SHA256SUMS.txt)
}

windows() { # image name, build, DriverVer version, folder in the registry: sets dev
    local f i=0
    truncate -s 150M "$1.img"
    dev=$(losetup -f --show "$1.img"); loops+=("$dev")
    mkfs.ntfs -q -F -f "$dev" >/dev/null 2>&1
    mount -t ntfs-3g "$dev" mnt
    mkdir -p mnt/Windows/System32/config mnt/Windows/SysWOW64 "mnt/$drv"
    python3 make.py config mnt/Windows/System32/config "$2" "$4"
    printf '[Version]\r\nDriverVer = 12/22/2026,%s\r\n' "$3" > "mnt/$drv/maliwddm.inf"
    echo kernel > "mnt/$drv/maliwddm.sys"
    local names="$drv/maliumd_arm64.dll $drv/maliumd_x86.dll"
    [ "$2" -lt 22000 ] || names="$names $drv/maliumd_fwd.dll $drv/maliumd_x64.dll"
    if [ "$2" -ge 22000 ] && [ "$4" != - ]; then
        names="$names Windows/System32/maliumd.dll Windows/System32/maliumd_arm64.dll Windows/System32/maliumd_x64.dll Windows/SysWOW64/maliumd_x86.dll"
    fi
    for f in $names; do i=$((i + 1)); { printf 'MZ old %s' $i; head -c 900000 /dev/urandom; } > "mnt/$f"; python3 make.py acl "mnt/$f"; done
    umount mnt
}
state() { # every file of the image $1 with its rights
    mount -t ntfs-3g -o ro "$1" mnt
    (cd mnt && find Windows -type f | sort | while read -r f; do echo "$(sha256sum < "$f") $f $(python3 ../make.py rights "$f")"; done)
    umount mnt
}
rights() { awk '{print $3, $4, $5}'; }
run() { WINDOWS_PARTITION=$1 bash "$script" "${@:2}" > out 2>&1; }
fails() { if run "$@"; then echo "not refused: $*"; cat out; false; fi; }
has() { grep -q -- "$1" out; }
updated() { # image $1 holds the files of zip folder p in every place
    mount -t ntfs-3g -o ro "$1" mnt
    local n=p/rk3576-drivers/drivers/maliwddm f
    cmp $n/maliumd_fwd.dll mnt/Windows/System32/maliumd.dll
    cmp $n/maliumd_x86.dll mnt/Windows/SysWOW64/maliumd_x86.dll
    for f in arm64 x64; do cmp $n/maliumd_$f.dll mnt/Windows/System32/maliumd_$f.dll; done
    for f in fwd arm64 x64 x86; do cmp $n/maliumd_$f.dll "mnt/$drv/maliumd_$f.dll"; done
    [ -z "$(find mnt -name '*.gpu*')" ]
    [ -f "mnt/$drv/maliwddm.sys" ]
    umount mnt
}
folder=${drv##*/}
echo '[{"tag_name":"0.9.0","draft":false,"prerelease":false},{"tag_name":"0.8.4","draft":true,"prerelease":false},{"tag_name":"0.8.3","draft":false,"prerelease":false},{"tag_name":"0.8.1","draft":false,"prerelease":false}]' > api.json
package 0.9.0 rel/0.9.0
package 0.8.1 rel/0.8.1
package 0.8.3 rel/0.8.3
zip=$t/rel/0.8.3/rockchip-drivers-arm64-0.8.3.zip

echo "downloaded, twice, undo"
windows a 22631 13.23.16.746 "$folder"; a=$dev
state "$a" > a.before
(cd dl && run "$a" 2>/dev/null) || { cat dl/out; false; }
updated "$a"
state "$a" > a.after
cmp <(rights < a.before) <(rights < a.after)
[ -f dl/rockchip-drivers-arm64-0.8.3.zip ]
(cd dl && run "$a"); grep -q 'Nothing to change' dl/out
state "$a" | cmp - a.after
run "$a" --undo; has 'old files of the graphics driver are back'
state "$a" | cmp - a.before
run "$a" --undo; has 'Nothing to change'

echo "wrong and damaged packages"
fails "$a" "$t/none.zip"
head -c 5000000 /dev/urandom > junk.zip; fails "$a" junk.zip; has 'not a complete'
head -c 3000000 "$zip" > half.zip; fails "$a" half.zip; has 'not a complete'
fails "$a" rel/0.9.0/rockchip-drivers-arm64-0.9.0.zip; has 'does not know'
fails "$a" rel/0.8.1/rockchip-drivers-arm64-0.8.1.zip; has 'does not know'
cp "$zip" other.zip; echo x > x; zip -q other.zip x; fails "$a" other.zip; has 'not the file of release'
rm dl/*.zip; head -c 9000000 /dev/urandom > dl/rockchip-drivers-arm64-0.8.3.zip.part
if (cd dl && run "$a"); then false; fi
grep -q 'damaged' dl/out; [ ! -e dl/rockchip-drivers-arm64-0.8.3.zip.part ]
WOA_RELEASES=file://$t/nothing fails "$a"; has 'cannot be reached'
state "$a" | cmp - a.before

echo "a download that stopped goes on"
head -c 1000000 "$zip" > dl/rockchip-drivers-arm64-0.8.3.zip.part
(cd dl && run "$a"); cmp dl/rockchip-drivers-arm64-0.8.3.zip "$zip"; updated "$a"
run "$a" --undo
echo "without a network, a file from elsewhere"
WOA_RELEASES=file://$t/nothing run "$a" "$zip"; has 'only the list inside'; updated "$a"
run "$a" --undo; state "$a" | cmp - a.before

echo "the power failed between two renames"
mount -t ntfs-3g "$a" mnt
mv mnt/Windows/System32/maliumd_arm64.dll mnt/Windows/System32/maliumd_arm64.dll.gpuold
echo half > mnt/Windows/System32/maliumd_arm64.dll.gpunew
umount mnt
run "$a" "$zip"; updated "$a"
run "$a" --undo; state "$a" | cmp - a.before

echo "switched off before"
WINDOWS_PARTITION=$a bash "$off" >/dev/null
rm -rf backups; state "$a" > a.off
grep -q 'maliwddm.sys.off' a.off
run "$a" "$zip"; has 'switched on again'; updated "$a"
run "$a" --undo; state "$a" | cmp - a.off
run "$a" "$zip"; updated "$a"; run "$a" --undo
WINDOWS_PARTITION=$a bash "$off" --undo >/dev/null; state "$a" | cmp - a.before

echo "in use"
mount -t ntfs-3g "$a" mnt; exec 9< "mnt/$drv/maliwddm.inf"
fails "$a" "$zip"; has 'is in use'
exec 9<&-; umount mnt; state "$a" | cmp - a.before

echo "hibernated"
mount -t ntfs-3g "$a" mnt; { printf hibr; head -c 8188 /dev/zero; } > mnt/hiberfil.sys; umount mnt
fails "$a" "$zip"; has 'did not shut down fully'; state "$a" | cmp - a.before
mount -t ntfs-3g -o remove_hiberfile "$a" mnt; rm -f mnt/hiberfil.sys; umount mnt

echo "no space in Windows, no space for the copies"
mount -t ntfs-3g "$a" mnt; head -c $(($(df --output=avail -B1 mnt | tail -1) - 20000000)) /dev/zero > mnt/filler; umount mnt
fails "$a" "$zip"; has 'not enough space'; state "$a" | cmp - a.before
mount -t ntfs-3g "$a" mnt; rm mnt/filler; umount mnt
rm -rf backups; mkdir backups; mount -t tmpfs -o size=2m none backups
fails "$a" "$zip"; has 'cannot be copied'; state "$a" | cmp - a.before
umount backups

echo "a kernel driver that does not go with it"
windows c 22631 2.23.30.534 "$folder"; c=$dev; state "$c" > c.before
fails "$c" "$zip"; has 'does not go with'; state "$c" | cmp - c.before
echo "a Windows that has not been started yet"
windows d 22631 13.23.16.746 -; d=$dev; state "$d" > d.before
fails "$d" "$zip"; has 'has not installed the graphics driver yet'; state "$d" | cmp - d.before

echo "Windows 10: only the driver store"
windows e 19045 7.36.32.224 "$folder"; e=$dev; state "$e" > e.before
run "$e" "$zip"
mount -t ntfs-3g -o ro "$e" mnt
cmp p/rk3576-drivers/drivers/maliwddm/maliumd_arm64.dll "mnt/$drv/maliumd_arm64.dll"
cmp p/rk3576-drivers/drivers/maliwddm/maliumd_x86.dll "mnt/$drv/maliumd_x86.dll"
[ ! -e mnt/Windows/System32/maliumd_arm64.dll ]; umount mnt
run "$e" --undo; state "$e" | cmp - e.before

echo "two Windows, and one of them refused"
windows b 26100 0.15.52.631 "$folder"; b=$dev; state "$b" > b.before
run "$a $b" "$zip"; updated "$a"; updated "$b"
run "$a $b" --undo; state "$a" | cmp - a.before; state "$b" | cmp - b.before
fails "$c $b" "$zip"; updated "$b"; state "$c" | cmp - c.before

echo "a partition without Windows"
truncate -s 20M f.img; f=$(losetup -f --show f.img); loops+=("$f"); mkfs.ntfs -q -F -f "$f" >/dev/null 2>&1
fails "$f" "$zip"; has 'No Windows found'
echo "all passed"
