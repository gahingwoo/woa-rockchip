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
windows=0 done_=0 failed=0
for p in ${WINDOWS_PARTITION:-$(lsblk -rnpo NAME,FSTYPE | awk '$2=="ntfs"{print $1}')}; do
    if findmnt -rn -S "$p" >/dev/null; then
        umount "$p" 2>/dev/null || { say "$p is in use, close its window in the file manager.  $p 正在使用，请先关掉文件管理器里的窗口。"; failed=1; continue; }
    fi
    mount -t "$type" -o ro "$p" "$m" 2>/dev/null || { say "$p: cannot be read  读不出来"; failed=1; continue; }
    store="$m/Windows/System32/DriverStore/FileRepository"
    if [ ! -d "$store" ]; then umount "$m"; continue; fi
    windows=1
    umount "$m"
    if ! mount -t "$type" "$p" "$m" 2>/dev/null || ! ( : > "$m/.gpu-off-test" ) 2>/dev/null; then
        if [ "$type" = ntfs3 ]; then
            say "$p: Windows was not shut down cleanly, and only ntfs-3g can write to it then. Connect the board to the internet and run: apt install ntfs-3g. Nothing was changed."
            say "$p：Windows 没有正常关机，这时只有 ntfs-3g 能写入。请给开发板联网，运行：apt install ntfs-3g。什么都没改。"
        else
            say "$p: Windows is hibernated or marked as in use, so nothing was changed. If this Windows is new and holds nothing of yours yet, run: ntfsfix -d $p, then this script again."
            say "$p：Windows 处于休眠或被标记为正在使用，什么都没改。如果这个 Windows 是新装的、还没有你的文件，请运行：ntfsfix -d $p，再运行本脚本。"
        fi
        umount "$m" 2>/dev/null; failed=1; continue
    fi
    rm -f "$m/.gpu-off-test"
    for d in "$store"/maliwddm.inf_*; do
        [ -f "$d/$from" ] || continue
        if mv -n "$d/$from" "$d/$to" && [ -f "$d/$to" ] && [ ! -e "$d/$from" ]; then done_=$((done_ + 1)); else failed=1; fi
    done
    sync
    umount "$m" || failed=1
done
if [ $windows = 0 ] && [ $failed = 0 ]; then say "No Windows found.  没有找到 Windows。"; exit 1; fi
if [ $failed = 1 ]; then say "Not finished, see above.  没有完成，见上面。"; exit 1; fi
if [ $done_ = 0 ]; then say "Nothing to change.  没有要改的。"; exit 0; fi
if [ "$from" = maliwddm.sys ]; then
    say "Done: the graphics driver of Windows is off. Restart and choose Windows."
    say "完成：Windows 的显卡驱动已关掉。请重启并选择 Windows。"
else
    say "Done: the graphics driver of Windows is on again.  完成：Windows 的显卡驱动已恢复。"
fi
