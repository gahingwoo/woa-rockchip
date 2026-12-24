#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# windows-gpu-off.sh [--undo]
# Run in Armbian on a board that also has Windows. Switches the graphics driver
# maliwddm of that Windows off, so that a first setup that stops at a white page
# (driver packages 0.8.0 and 0.8.1) can be finished with the basic display.
# It only renames maliwddm.sys. Installing driver package 0.8.3 or later in
# Windows switches the graphics driver on again.
#
# 在 Armbian 里运行：关掉同一块板上 Windows 的显卡驱动，让停在白屏的初始设置能做完。
# 只改一个文件名。之后在 Windows 里安装 0.8.3 或更新的驱动包，显卡就恢复。
set -u
from=maliwddm.sys to=maliwddm.sys.off
[ "${1:-}" = --undo ] && { from=maliwddm.sys.off; to=maliwddm.sys; }
say() { printf '%s\n' "$*"; }
[ "$(id -u)" = 0 ] || { say "Run it with sudo.  请在前面加 sudo。"; exit 2; }
type=
# ntfs-3g also writes to a Windows that was switched off hard, which is what a
# setup that hangs ends in. The kernel's ntfs3 refuses that, so it comes second.
if ! command -v ntfs-3g >/dev/null && command -v apt-get >/dev/null; then
    say "Installing ntfs-3g ...  正在安装 ntfs-3g ..."
    { apt-get update && apt-get install -y ntfs-3g; } >/dev/null 2>&1
fi
command -v ntfs-3g >/dev/null && type=ntfs-3g
[ -n "$type" ] || { modprobe ntfs3 2>/dev/null; grep -qw ntfs3 /proc/filesystems && type=ntfs3; }
[ -n "$type" ] || { say "Install ntfs-3g first: apt install ntfs-3g  请先安装：apt install ntfs-3g"; exit 1; }
m=$(mktemp -d) || exit 1
trap 'umount "$m" 2>/dev/null; rmdir "$m" 2>/dev/null' EXIT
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
windows=0 done_=0 failed=0 missing=0
for p in ${WINDOWS_PARTITION:-$(lsblk -rnpo NAME,FSTYPE | awk '$2=="ntfs"{print $1}')}; do
    if findmnt -rn -S "$p" >/dev/null; then
        umount "$p" 2>/dev/null || { say "$p is in use, close its window in the file manager.  $p 正在使用，请先关掉文件管理器里的窗口。"; failed=1; continue; }
    fi
    if ! mount -t "$type" -o ro "$p" "$m" 2>/dev/null; then
        say "$p: cannot be read  读不出来"
        [ "$type" = ntfs-3g ] || say "    Connect the board to the internet and run: apt install ntfs-3g  请给开发板联网，运行：apt install ntfs-3g"
        failed=1; continue
    fi
    store="$m/Windows/System32/DriverStore/FileRepository"
    if [ ! -d "$store" ]; then umount "$m"; continue; fi
    windows=1
    umount "$m"
    if ! writable && ! repair; then umount "$m" 2>/dev/null; failed=1; continue; fi
    changed=0 already=0
    for d in "$store"/maliwddm.inf_*; do
        if [ -f "$d/$from" ]; then
            if mv -n "$d/$from" "$d/$to" && [ -f "$d/$to" ] && [ ! -e "$d/$from" ]; then changed=$((changed + 1)); else failed=1; fi
        elif [ -f "$d/$to" ]; then
            already=$((already + 1))
        fi
    done
    done_=$((done_ + changed))
    if [ $changed = 0 ] && [ $already -gt 0 ]; then
        if [ "$from" = maliwddm.sys ]; then
            say "$p: the graphics driver is already off, nothing to do. Restart and choose Windows.  显卡驱动已经是关掉的，不用再做什么。请重启并选择 Windows。"
        else
            say "$p: the graphics driver is already on, nothing to do.  显卡驱动已经是打开的，不用再做什么。"
        fi
    elif [ $changed = 0 ]; then
        say "$p: this Windows has no graphics driver of ours (no maliwddm.sys). Folders found:"
        say "$p：这个 Windows 里没有我们的显卡驱动（没有 maliwddm.sys）。找到的文件夹："
        names=$(find "$store" -maxdepth 1 -iname '*mali*' -printf '    %f\n' | sort)
        say "${names:-    ($(find "$store" -mindepth 1 -maxdepth 1 | wc -l) drivers, none with \"mali\" in its name  个驱动，没有名字带 mali 的)}"
        missing=1
    fi
    sync
    umount "$m" || failed=1
done
if [ $windows = 0 ] && [ $failed = 0 ]; then say "No Windows found.  没有找到 Windows。"; exit 1; fi
if [ $failed = 1 ]; then say "Not finished, see above.  没有完成，见上面。"; exit 1; fi
if [ $done_ = 0 ]; then exit $missing; fi
if [ "$from" = maliwddm.sys ]; then
    say "Done: the graphics driver of Windows is off. Restart and choose Windows."
    say "完成：Windows 的显卡驱动已关掉。请重启并选择 Windows。"
else
    say "Done: the graphics driver of Windows is on again.  完成：Windows 的显卡驱动已恢复。"
fi
