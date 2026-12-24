#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# windows-gpu-update.sh [rockchip-drivers-arm64-X.zip]
# windows-gpu-update.sh --undo
# Run in Armbian on a board that also has Windows. Puts the user mode part of
# the graphics driver (maliumd*.dll) of a newer driver package into System32
# and SysWOW64 of that Windows; its driver store is not touched. This cures the white page in the first setup and the touch keyboard
# that hangs (packages 0.8.0 and 0.8.1). Without a file it downloads the
# package. The kernel driver stays: for a complete update run install.cmd of
# the package in Windows.
#
# 在 Armbian 里运行：把新驱动包里显卡驱动的用户态文件放进同一块板上的 Windows，
# 修好初始设置停在白屏和触摸键盘卡住。不带文件名就自动下载。--undo 换回原来的文件。
#
# WINDOWS_PARTITION=/dev/nvme0n1p3 limits it to one partition.
set -u
export LC_ALL=C.UTF-8
repo=gahingwoo/woa-rockchip
releases=${WOA_RELEASES:-https://github.com/$repo/releases/download}
api=${WOA_API:-https://api.github.com/repos/$repo/releases?per_page=30}
backups=${WOA_BACKUPS:-/var/lib/windows-gpu-update}
# The kernel drivers (DriverVer of maliwddm.inf) of 0.8.0, 0.8.1 and 0.8.3.
# Their interface to the user mode files is the same (include/maliwddm_abi.h
# of wddm-mali at the commits these were built from) and the packages of the
# 0.8 series fit it. 0.7 and later series do not: add to both lines only
# after comparing that file. ANY_KERNEL_DRIVER=1 is for developers.
kernels=' 7.36.32.224 13.23.16.746 0.15.52.631 '
series='^0\.8\.([3-9]|[1-9][0-9]+)$' first=0.8.3

say() { printf '%s\n' "$*"; }
die() { say "$@"; exit 1; }
[ "$(id -u)" = 0 ] || { say "Run it with sudo.  请在前面加 sudo。"; exit 2; }
undo=0 zip=
case ${1:-} in
    --undo) undo=1;;
    -*) say "windows-gpu-update.sh [rockchip-drivers-arm64-X.zip] | --undo"; exit 2;;
    *) zip=${1:-};;
esac
# Not the kernel's ntfs3: the access rights are copied through ntfs-3g, and
# only that writes to a Windows that was switched off hard, which is what a
# setup that hangs ends in.
need=
for c in ntfs-3g python3 curl; do command -v $c >/dev/null || need="$need $c"; done
if [ -n "$need" ]; then
    say "Installing$need ...  正在安装$need ..."
    # shellcheck disable=SC2086
    { apt-get update; apt-get install -y $need; } >/dev/null 2>&1
    for c in $need; do
        command -v "$c" >/dev/null || die "$c is missing and could not be installed, nothing was changed. Connect the board to the internet and run: apt install$need" \
            "缺少 $c，也没能自动安装，什么都没改。请给开发板联网，运行：apt install$need"
    done
fi

work=$(mktemp -d /var/tmp/windows-gpu-update.XXXXXX) || exit 1
m=$work/windows new=$work/new
mkdir "$m" "$new" || exit 1
# One file system only: never into a Windows that is still mounted.
trap 'umount "$m" 2>/dev/null; mountpoint -q "$m" || rm -rf --one-file-system "${work:?}"' EXIT
trap 'exit 1' INT TERM HUP

cat > "$work/helper.py" <<'PY'
import ctypes, hashlib, os, re, struct, sys, zipfile

def driver(zip_path, out):
    """Unpack the user mode files and check them against the list in the zip."""
    z = zipfile.ZipFile(zip_path)
    top = [n for n in z.namelist() if re.fullmatch(r'[^/]+/VERSION\.txt', n)]
    if len(top) != 1:
        sys.exit(1)
    top = top[0].split('/')[0] + '/'
    sums = {}
    for line in z.read(top + 'SHA256SUMS.txt').decode().splitlines():
        s, _, n = line.partition('  ')
        sums[n.strip()] = s.lower()
    for f in 'maliumd_fwd.dll', 'maliumd_arm64.dll', 'maliumd_x64.dll', 'maliumd_x86.dll':
        data = z.read(top + 'drivers/maliwddm/' + f)
        if data[:2] != b'MZ' or hashlib.sha256(data).hexdigest() != sums['drivers/maliwddm/' + f]:
            sys.exit(1)
        with open(os.path.join(out, f), 'wb') as o:
            o.write(data)
    print(z.read(top + 'VERSION.txt').decode('utf-8-sig').split()[0])

class Hive:
    """The little of the registry's file format that reading a value takes."""
    def __init__(self, path):
        with open(path, 'rb') as f:
            self.d = f.read()
        if self.d[:4] != b'regf':
            raise ValueError('not a hive')
        self.root = self.u32(0x24)
    def u16(self, o): return struct.unpack_from('<H', self.d, o)[0]
    def u32(self, o): return struct.unpack_from('<I', self.d, o)[0]
    def cell(self, o): return 0x1000 + o + 4
    def name(self, at, length, latin):
        return self.d[at:at + length].decode('latin-1' if latin else 'utf-16-le')
    def keys(self, o):
        c = self.cell(o)
        kind, n = self.d[c:c + 2], self.u16(c + 2)
        if kind == b'ri':
            for i in range(n):
                yield from self.keys(self.u32(c + 4 + 4 * i))
        else:
            step = 4 if kind == b'li' else 8
            for i in range(n):
                yield self.u32(c + 4 + step * i)
    def key(self, path):
        at = self.root
        for part in path.split('\\'):
            c = self.cell(at)
            for k in self.keys(self.u32(c + 0x1c)) if self.u32(c + 0x14) else ():
                s = self.cell(k)
                if self.name(s + 0x4c, self.u16(s + 0x48), self.u16(s + 2) & 0x20).lower() == part.lower():
                    at = k
                    break
            else:
                raise KeyError(path)
        return self.cell(at)
    def value(self, path, name):
        c = self.key(path)
        for i in range(self.u32(c + 0x24)):
            v = self.cell(self.u32(self.cell(self.u32(c + 0x28)) + 4 * i))
            if self.name(v + 0x14, self.u16(v + 2), self.u16(v + 0x10) & 1).lower() != name.lower():
                continue
            size = self.u32(v + 4)
            at = v + 8 if size & 0x80000000 else self.cell(self.u32(v + 8))
            data = self.d[at:at + (size & 0x7fffffff)]
            if self.u32(v + 0xc) == 4:
                return struct.unpack('<I', data)[0]
            text = data.decode('utf-16-le').rstrip('\0')
            return text.split('\0') if self.u32(v + 0xc) == 7 else text
        raise KeyError(name)

def inuse(config):
    """The driver store folder of the installed maliwddm, and where the files
    named by UserModeDriverName and UserModeDriverNameWow are loaded from: a
    bare name is one in System32 (SysWOW64 for x86), a path one in the store."""
    s = Hive(config + '/SYSTEM')
    control = 'ControlSet%03d' % s.value('Select', 'Current')
    try:
        image = s.value(control + r'\Services\maliwddm', 'ImagePath')
        folder = re.search(r'FileRepository\\(maliwddm\.inf_arm64_[0-9a-z]+)\\', image, re.I).group(1)
    except (KeyError, AttributeError):
        folder = '-'
    where = '-'
    for n in range(100): # display adapters, those of other drivers too
        adapter = control + r'\Control\Class\{4d36e968-e325-11ce-bfc1-08002be10318}\%04d' % n
        names = []
        for value in 'UserModeDriverName', 'UserModeDriverNameWow':
            try:
                v = s.value(adapter, value)
                names.append({x.lower() for x in ([v] if isinstance(v, str) else v)})
            except KeyError:
                names.append(set())
        if not any('maliumd' in x for x in names[0] | names[1]):
            continue
        if names != [{'maliumd.dll'}, {'maliumd_x86.dll'}]:
            where = 'store'
        elif where == '-':
            where = 'system32'
    print(folder, where)

def getx(path, name):
    # Not os.getxattr: it tries a buffer of 128 bytes first, which ntfs-3g
    # answers with an I/O error instead of ERANGE when the value is longer.
    buf = ctypes.create_string_buffer(65536)
    n = ctypes.CDLL(None, use_errno=True).getxattr(os.fsencode(path), name.encode(), buf, ctypes.c_size_t(65536))
    if n <= 0:
        raise OSError(ctypes.get_errno(), name)
    return buf.raw[:n]

def likeold(old, new):
    """Give the new file the access rights and the plain attributes of the old one.
    ntfs-3g gives a new file full control for everyone and nothing for app containers."""
    def get(path, name):
        v = getx(path, name)
        # read-only, hidden, system, archive, not indexed
        return v if name.endswith('acl') else struct.pack('<I', struct.unpack('<I', v)[0] & 0x2027)
    for name in 'system.ntfs_acl', 'system.ntfs_attrib':
        os.setxattr(new, name, get(old, name))
        if get(new, name) != get(old, name):
            sys.exit(1)

def pick(pattern):
    """The newest release that fits, of GitHub's list on standard input."""
    import json
    v = [r['tag_name'] for r in json.load(sys.stdin) if not r['draft'] and not r['prerelease']]
    print(max((t for t in v if re.search(pattern, t)), key=lambda t: [int(x) for x in t.split('.')]))

globals()[sys.argv[1]](*sys.argv[2:])
PY
helper() { python3 -I "$work/helper.py" "$@" 2>/dev/null; }
sum() { sha256sum < "$1" | cut -d' ' -f1; }
same() { [ -f "$1" ] && [ -f "$2" ] && cmp -s "$1" "$2"; }
fetch() { curl -fsSL --connect-timeout 15 --retry 2 "$@"; }

# --- the driver package ----------------------------------------------------
if [ $undo = 0 ]; then
    if [ -n "$zip" ]; then
        [ -f "$zip" ] || die "$zip: no such file  没有这个文件"
    else
        version=$(fetch --max-time 30 "$api" 2>/dev/null | helper pick "$series")
        version=${version:-$first}
        zip=rockchip-drivers-arm64-$version.zip
        fetch --max-time 60 -o "$work/sums" "$releases/$version/SHA256SUMS.txt" 2>/dev/null || {
            say "GitHub cannot be reached. On another computer download $zip from"
            say "https://github.com/$repo/releases/tag/$version , copy it here and run:"
            say "连不上 GitHub。请在别的电脑上从上面的网址下载 $zip，拷到这里，然后运行："
            die "    sudo bash $0 $zip"
        }
        want=$(awk -v f="$zip" '$2 == f || $2 == "*" f {print $1}' "$work/sums")
        [ -n "$want" ] || die "Release $version has no $zip.  发布 $version 里没有 $zip。"
        if [ ! -f "$zip" ] || [ "$(sum "$zip")" != "$want" ]; then
            say "Downloading $zip (about 80 MB)  正在下载（约 80 MB）"
            if [ ! -f "$zip.part" ] || [ "$(sum "$zip.part")" != "$want" ]; then
                curl -fL --connect-timeout 15 --retry 5 -C - -o "$zip.part" "$releases/$version/$zip"
                case $? in
                    0|22|33|36) ;; # done, or nothing left to resume: the sum decides
                    *) die "The download stopped. Run the same command again, it goes on from there.  下载中断。再运行一次同样的命令会接着下载。";;
                esac
            fi
            if [ ! -f "$zip.part" ] || [ "$(sum "$zip.part")" != "$want" ]; then
                rm -f "./${zip:?}.part"
                die "The download is damaged and was deleted, nothing was changed. Try again.  下载的文件是坏的，已删除，什么都没改。请重试。"
            fi
            mv -f "$zip.part" "$zip" || exit 1
        fi
    fi
    version=$(helper driver "$zip" "$new") ||
        die "$zip is not a complete driver package, nothing was changed.  $zip 不是完整的驱动包，什么都没改。"
    [[ $version =~ $series ]] ||
        die "This script does not know driver package $version ($first or later 0.8 is needed).  这个脚本不认识驱动包 $version（要 0.8 系列，$first 或更新）。"
    if [ -s "$work/sums" ] || fetch --max-time 30 -o "$work/sums" "$releases/$version/SHA256SUMS.txt" 2>/dev/null; then
        grep -q "^$(sum "$zip") " "$work/sums" ||
            die "$zip is not the file of release $version, nothing was changed.  $zip 和发布的 $version 不一致，什么都没改。"
    else
        say "GitHub cannot be reached: only the list inside the package was checked.  连不上 GitHub，只核对了包里自带的校验表。"
    fi
fi

# --- one Windows -----------------------------------------------------------
fresh() { # mount again, so that what is read next comes from the disk
    sync
    umount "$m" || return 1
    echo 3 > /proc/sys/vm/drop_caches
    mount -t ntfs-3g "$p" "$m" 2>/dev/null
}
sweep() { # the second names; the old file only when the first name is there
    local t
    for t in "${targets[@]}"; do
        rm -f "${m:?}/${t:?}.gpunew"
        [ ! -f "$m/$t" ] || rm -f "${m:?}/${t:?}.gpuold"
    done
}
back() { # a swap that stopped halfway, a power cut too: the old file's name back
    local t
    for t in "${targets[@]}"; do
        [ -e "$m/$t" ] || [ ! -f "$m/$t.gpuold" ] || mv -nT "$m/$t.gpuold" "$m/$t"
    done
}

# Puts sources[i] in the place of targets[i]. The new files are complete, on
# the disk and compared before the first name changes. Each swap is two
# renames; the old file keeps its second name until a comparison on a fresh
# mount. If the power fails between the two, back() repairs it at the next run.
replace() {
    local i t need=0 room bad=
    for t in "${sources[@]}"; do need=$((need + $(stat -c %s "$t"))); done
    room=$(df --output=avail -B1 "$m" | tail -1)
    if [ "$room" -lt $((need + 33554432)) ]; then
        say "$p: not enough space in Windows ($((need / 1048576 + 33)) MB needed), nothing was changed.  Windows 分区空间不够，什么都没改。"
        return 1
    fi
    for i in "${!targets[@]}"; do
        t=$m/${targets[i]}
        if ! cp "${sources[i]}" "$t.gpunew" 2>/dev/null || ! helper likeold "$t" "$t.gpunew"; then
            sweep
            say "$p: cannot write, nothing was changed.  写不进去，什么都没改。"
            return 1
        fi
    done
    fresh || { say "$p: cannot be mounted again, run the script again.  重新挂载失败，请再运行一次。"; return 1; }
    for i in "${!targets[@]}"; do same "${sources[i]}" "$m/${targets[i]}.gpunew" || bad=1; done
    if [ -n "$bad" ]; then
        sweep
        say "$p: a file came back different from the disk, nothing was changed.  写入后核对不一致，什么都没改。"
        return 1
    fi
    for t in "${targets[@]}"; do
        mv -T "$m/$t" "$m/$t.gpuold" && mv -T "$m/$t.gpunew" "$m/$t" || break
    done
    back
    fresh || { say "$p: cannot be mounted again, run the script again.  重新挂载失败，请再运行一次。"; return 1; }
    for i in "${!targets[@]}"; do same "${sources[i]}" "$m/${targets[i]}" || bad=1; done
    if [ -n "$bad" ]; then
        for t in "${targets[@]}"; do [ ! -f "$m/$t.gpuold" ] || mv -fT "$m/$t.gpuold" "$m/$t"; done
        sweep
        say "$p: the check failed, the old files are back.  核对不一致，已换回原来的文件。"
        return 1
    fi
    sweep
}

windows() { # $m is mounted for writing
    local s32=Windows/System32 store=Windows/System32/DriverStore/FileRepository
    local folder where ver ready change keep i t off
    read -r folder where < <(helper inuse "$m/$s32/config")
    if [ "${folder:--}" = - ] || [ "$where" = - ]; then
        # After a hard power off the last changes are only in the registry's
        # log, which is not read here. The driver is installed all the same
        # when System32 has the OpenGL files of one folder of the store:
        # maliwddm.inf copies them there with the others and only then gives
        # the names without a path.
        t=0
        for i in "$m/$store"/maliwddm.inf_*; do
            same "$m/$s32/maligl_arm64.dll" "$i/maligl_arm64.dll" && same "$m/$s32/maligl_x64.dll" "$i/maligl_x64.dll" || continue
            t=$((t + 1)) folder=${i##*/} where=system32
        done
        [ $t = 1 ] || folder=${folder:+-}
    fi
    [ -n "${folder:-}" ] || { say "$p: the registry of Windows cannot be read, nothing was changed.  读不出 Windows 的注册表，什么都没改。"; return 1; }
    [ "$folder" = - ] || folder=$(find "$m/$store" -maxdepth 1 -iname "$folder" -printf '%f\n' | head -1)
    if [ -n "$folder" ] && [ "$where" = store ]; then
        # Windows 10. Files in the store must stay as they were signed.
        say "$p: this Windows loads the graphics files from its driver store, which must not be changed from outside. Nothing was changed."
        say "    Install the driver package in Windows (install.cmd /online <board>), or switch the graphics driver off with windows-gpu-off.sh."
        say "$p：这个 Windows 直接从驱动库加载显卡文件，驱动库不能从外面改，所以什么都没改。"
        say "    请在 Windows 里安装驱动包（install.cmd /online <板子>），或者用 windows-gpu-off.sh 关掉显卡驱动。"
        return 1
    fi
    # The files Windows loads. The copies in the driver store stay as they
    # were signed. The four go together: a program of one architecture shares
    # pictures with one of another. OpenGL, Vulkan and OpenCL are files of
    # their own and stay.
    targets=() sources=() ready=
    if [ -n "$folder" ] && [ "$folder" != - ]; then
        ready=1
        targets=("$s32/maliumd.dll" "$s32/maliumd_arm64.dll" "$s32/maliumd_x64.dll" Windows/SysWOW64/maliumd_x86.dll)
        sources=("$new"/maliumd_{fwd,arm64,x64,x86}.dll)
        back
        for t in "${targets[@]}"; do { [ -f "$m/$t" ] && [ ! -L "$m/$t" ]; } || ready=; done
    fi
    if [ -z "$ready" ]; then
        say "$p: this Windows has not installed the graphics driver yet, nothing was changed. Start Windows once and come back,"
        say "    or switch the graphics driver off with windows-gpu-off.sh."
        say "$p：这个 Windows 还没有装好显卡驱动，什么都没改。请先启动一次 Windows 再来，或者用 windows-gpu-off.sh 关掉显卡驱动。"
        return 1
    fi
    i=$(blkid -p -s UUID -o value "$p")
    [ -n "$i" ] || { say "$p: no serial number  没有序列号"; return 1; }
    keep=$backups/$i/$folder

    if [ $undo = 1 ]; then
        [ -f "$keep/list" ] || { say "$p: nothing to undo.  没有可以换回的文件。"; return 0; }
        targets=() sources=()
        while read -r i t; do
            [ "$(sum "$keep/files/$t" 2>/dev/null)" = "$i" ] || { say "$keep: the copy of $t is damaged, nothing was changed.  备份损坏，什么都没改。"; return 1; }
            same "$keep/files/$t" "$m/$t" || { targets+=("$t"); sources+=("$keep/files/$t"); }
        done < "$keep/list"
        if [ ${#targets[@]} -gt 0 ]; then replace || return 1; changed=1; fi
        t=$m/$store/$folder/maliwddm.sys
        if [ -f "$keep/was-off" ] && [ -f "$t" ] && [ ! -e "$t.off" ]; then
            mv -T "$t" "$t.off" || return 1
            rm -f "${keep:?}/was-off"
            changed=1
            say "$p: the graphics driver is switched off, as it was.  显卡驱动又关上了，和原来一样。"
        fi
        return 0
    fi

    ver=$(tr -d '\r' < "$m/$store/$folder/maliwddm.inf" | sed -n 's/^DriverVer *= *[^,]*, *\([0-9.]*\).*/\1/p' | head -1)
    if [[ $kernels != *" $ver "* ]] && [ "${ANY_KERNEL_DRIVER:-}" != 1 ]; then
        say "$p: graphics driver $ver in this Windows does not go with the files of $version, nothing was changed."
        say "    Install the driver package in Windows: install.cmd /online <board>"
        say "$p：这个 Windows 的显卡驱动 $ver 和 $version 的文件不配套，什么都没改。请在 Windows 里安装驱动包：install.cmd /online <板子>"
        return 1
    fi
    change=
    for i in "${!targets[@]}"; do same "${sources[i]}" "$m/${targets[i]}" || change=1; done
    off=$(find "$m/$store" -mindepth 2 -maxdepth 2 -path '*/maliwddm.inf_*/maliwddm.sys.off')
    if [ -n "$change" ]; then
        if [ ! -f "$keep/list" ]; then # the first copy stays: --undo goes back to it
            rm -rf --one-file-system "${keep:?}.tmp"
            for t in "${targets[@]}"; do
                if ! mkdir -p "$keep.tmp/files/${t%/*}" || ! cp "$m/$t" "$keep.tmp/files/$t" ||
                   ! same "$m/$t" "$keep.tmp/files/$t" ||
                   ! printf '%s %s\n' "$(sum "$keep.tmp/files/$t")" "$t" >> "$keep.tmp/list"; then
                    rm -rf --one-file-system "${keep:?}.tmp"
                    say "The old files cannot be copied to $backups, nothing was changed.  原来的文件备份不了，什么都没改。"
                    return 1
                fi
            done
            sync
            mv -T "$keep.tmp" "$keep" || return 1
            sync
        fi
        replace || return 1
        changed=1
        say "$p: the old files are in $keep  原来的文件在这个文件夹里"
    else
        sweep
    fi
    while IFS= read -r t; do
        [ -n "$t" ] && [ ! -e "${t%.off}" ] || continue
        [ ! -d "$keep" ] || : > "$keep/was-off" # for --undo
        mv -T "$t" "${t%.off}" || return 1
        changed=1
        say "$p: the graphics driver is switched on again.  显卡驱动已重新打开。"
    done <<< "$off"
}

type=ntfs-3g
writable() { # mounts $p on $m for writing
    mount -t "$type" "$p" "$m" 2>/dev/null && ( : > "$m/.gpu-test" ) 2>/dev/null && rm -f "${m:?}/.gpu-test"
}
# Windows 10 and 11 keep changes in the journal of the file system while they
# run. After a hard power off ntfs-3g refuses to write until ntfsfix has
# emptied that journal. A hibernated Windows is never touched.
repair() {
    local answer=
    mountpoint -q "$m" || mount -t "$type" -o ro "$p" "$m" 2>/dev/null
    case $(head -c 4 "$m/hiberfil.sys" 2>/dev/null | tr -d '\0') in
        hibr|HIBR)
            say "$p: Windows is hibernated (Fast Startup does that too), nothing was changed. Start Windows, choose Restart, then start Armbian and come back."
            say "$p：Windows 处于休眠状态（快速启动也算），什么都没改。请启动 Windows，选「重启」，再进 Armbian 重试。"
            return 1;;
    esac
    umount "$m" 2>/dev/null
    if ! command -v ntfsfix >/dev/null; then
        say "$p: Windows was not shut down cleanly, and only ntfs-3g can write to it then. Connect the board to the internet and run: apt install ntfs-3g. Nothing was changed."
        say "$p：Windows 没有正常关机，这时只有 ntfs-3g 能写入。请给开发板联网，运行：apt install ntfs-3g。什么都没改。"
        return 1
    fi
    say "$p: Windows was not shut down cleanly (the power was cut). To write to it, its journal has to be emptied with ntfsfix -d."
    say "    What Windows wrote in the last moments before the power was cut can be lost. That does no harm in a new Windows without files of yours."
    say "$p：Windows 没有正常关机（直接断了电）。要写入，得先用 ntfsfix -d 清空它的日志。"
    say "    断电前最后写的内容可能会丢。如果是新装的、还没有你的文件的 Windows，就没有关系。"
    printf 'Go on?  继续吗？ [y/N] '
    read -r answer
    say
    case $answer in y|Y|yes|YES) ;; *) say "$p: nothing was changed.  什么都没改。"; return 1;; esac
    if ! ntfsfix -d "$p" >/dev/null 2>&1 || ! writable; then
        say "$p: still cannot be written to. Start Windows, choose Restart, then start Armbian and come back."
        say "$p：还是不能写入。请启动 Windows，选「重启」，再进 Armbian 重试。"
        return 1
    fi
}

# --- every Windows on the board --------------------------------------------
found=0 changed=0 failed=0
for p in ${WINDOWS_PARTITION:-$(lsblk -rnpo NAME,FSTYPE | awk '$2=="ntfs"{print $1}')}; do
    if findmnt -rn -S "$p" >/dev/null; then
        umount "$p" 2>/dev/null || { say "$p is in use, close its window in the file manager.  $p 正在使用，请先关掉文件管理器里的窗口。"; failed=1; continue; }
    fi
    mount -t ntfs-3g -o ro "$p" "$m" 2>/dev/null || { say "$p: cannot be read  读不出来"; failed=1; continue; }
    if [ ! -d "$m/Windows/System32/DriverStore/FileRepository" ]; then umount "$m"; continue; fi
    found=1
    umount "$m"
    if ! writable && ! repair; then umount "$m" 2>/dev/null; failed=1; continue; fi
    windows || failed=1
    sync
    if mountpoint -q "$m"; then umount "$m" || { failed=1; break; }; fi
done
if [ $found = 0 ] && [ $failed = 0 ]; then die "No Windows found.  没有找到 Windows。"; fi
[ $failed = 0 ] || die "Not finished, see above.  没有完成，见上面。"
if [ $changed = 0 ]; then say "Nothing to change.  没有要改的。"; exit 0; fi
if [ $undo = 1 ]; then
    say "Done: the old files of the graphics driver are back.  完成：已换回原来的显卡驱动文件。"
else
    say "Done: Windows has the graphics files of $version. Restart and choose Windows."
    say "完成：Windows 已换上 $version 的显卡驱动文件。请重启并选择 Windows。"
fi
