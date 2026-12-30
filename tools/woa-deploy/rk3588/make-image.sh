#!/usr/bin/env bash
#
# make-image.sh <media folder> <out.img> [MiB for Windows]
#
# The RK3588 stick as one image to write: a FAT32 partition WINPE with the
# files of build-stick.ps1, and an empty exFAT partition WINDOWS, onto which
# the user copies install.wim. exFAT because Windows, macOS and Linux all write
# it, and install.wim is too big for FAT32. 8 GiB of it, so that the image fits
# on every 16 GB stick. Plain data partitions: Windows gives an EFI system
# partition on a stick no letter, and the firmware looks for the FAT file system.
#
# Needs root (loop devices), sgdisk, mkfs.vfat and mkfs.exfat.
#
# SPDX-License-Identifier: GPL-2.0-only
#
set -euo pipefail
media=$1 img=$2 win=${3:-8192}
[ -s "$media/EFI/Boot/bootaa64.efi" ] && [ -s "$media/sources/boot.wim" ] || { echo "no WinPE in $media" >&2; exit 1; }
[ ! -e "$img" ] || { echo "$img is there already" >&2; exit 1; }

pe=$(( $(du -sm --apparent-size "$media" | cut -f1) + 200 ))
truncate -s "$((1 + pe + win + 1))M" "$img"
sgdisk -o -n "1:1M:+${pe}M" -t 1:0700 -c 1:WINPE -n "2:0:+${win}M" -t 2:0700 -c 2:WINDOWS "$img" >/dev/null
loop=$(losetup --find --show -P "$img")
mnt=$(mktemp -d)
trap 'umount "$mnt" 2>/dev/null || true; losetup -d "$loop"; rmdir "$mnt"' EXIT
mkfs.vfat -F 32 -n WINPE "${loop}p1" >/dev/null
mkfs.exfat -L WINDOWS "${loop}p2" >/dev/null
mount "${loop}p1" "$mnt"
cp -r "$media"/. "$mnt/"
sync
diff -r "$media" "$mnt" || { echo "the copy differs" >&2; exit 1; }
ls -la "$mnt"
umount "$mnt"
fsck.exfat -n "${loop}p2"
sgdisk -v -p "$img"
