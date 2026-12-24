#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# rockchip-firmware-update.sh [--check] [--file x.img --sums SHA256SUMS.txt] [--other-firmware]
# Update the UEFI firmware in the eMMC of a TaishanPi 1M, 3M, 4M or a CM5-IO
# from the Linux that runs on it. Without a file it takes the newest release.
# The program in tools/firmware-update checks, asks, saves the old firmware and
# writes; this script fetches the files.
#
# 在板子上的 Linux 里更新 eMMC 中的 UEFI 固件（泰山派 1M、3M、4M 和 CM5-IO）。
# 不给文件时下载最新发布。写入前会询问，并先保存旧固件。
set -u
umask 077
say() { printf '%s\n' "$*"; }
die() { say "$*"; say "Nothing was written.  没有写入任何内容。"; exit 1; }
file='' sums='' pass=()
while [ $# -gt 0 ]; do
    case "$1" in
    --file) file=${2:-}; shift ;;
    --sums) sums=${2:-}; shift ;;
    --lang) pass+=(--lang "${2:-en}"); shift ;;
    --check | --other-firmware | --yes) pass+=("$1") ;;
    *) sed -n '3,10s/^# \{0,1\}//p' "$0"; exit 2 ;;
    esac
    shift || break
done
[ "$(id -u)" = 0 ] || die "Run it with sudo.  请在前面加 sudo。"
here=$(cd "$(dirname "$0")" && pwd) || exit 1
dir=/var/lib/rockchip-firmware-update
new=$dir/new
rm -rf -- "$new"
mkdir -p "$new" || die "$dir"

exe=$here/rockchip-firmware-update
if [ ! -x "$exe" ]; then        # from the repository: build it here
    src=$here/../firmware-update
    [ -f "$src/main.c" ] || die "The program rockchip-firmware-update is missing, unpack the whole archive.  缺少 rockchip-firmware-update 程序，请解压整个压缩包。"
    command -v gcc >/dev/null || die "Install gcc first: apt install gcc libc6-dev  请先安装：apt install gcc libc6-dev"
    exe=$dir/rockchip-firmware-update
    gcc -std=gnu11 -O2 -o "$exe" "$src/fwcore.c" "$src/main.c" || die "gcc failed.  编译失败。"
fi

val() { sed -n "s/^$1=//p" <<<"$2"; }
id=$("$exe" --identify)
repo=$(val repo "$id")
[ -n "$repo" ] || { "$exe" ${pass[@]+"${pass[@]}"} --file none; exit 1; }

get() {
    if command -v curl >/dev/null; then curl -fsSL --proto '=https' --retry 3 -o "$2" "$1"; else wget -q --https-only -O "$2" "$1"; fi ||
        die "The download failed: $1. Check the network and the clock.  下载失败，请检查网络和系统时间。"
}
features=()
if [ -z "$file" ]; then
    get "https://api.github.com/repos/$repo/releases?per_page=30" "$new/releases.json"
    rel=$("$exe" ${pass[@]+"${pass[@]}"} --pick "$new/releases.json") || { say "$rel"; exit 1; }
    say "Newest release  最新发布: $(val tag "$rel")  https://github.com/$repo/releases"
    say "Downloading ...  正在下载……"
    url=$(val image "$rel")
    file=$new/${url##*/}
    sums=$new/SHA256SUMS.txt
    get "$url" "$file"
    get "$(val sums "$rel")" "$sums"
    url=$(val features "$rel")
    if [ -n "$url" ]; then
        get "$url" "$new/FEATURES.json"
        features=(--features "$new/FEATURES.json")
    fi
fi
[ -n "$sums" ] || sums=$(dirname -- "$file")/SHA256SUMS.txt
[ -f "$file" ] && [ -f "$sums" ] || die "Not found  找不到: $file, $sums"
image=$file
case "$file" in
*.gz)
    image=$new/$(basename -- "$file" .gz)
    gzip -dc -- "$file" >"$image" || die "The file is damaged.  文件已损坏。"
    ;;
esac

# no sleep and no shutdown while it writes
hold=()
command -v systemd-inhibit >/dev/null && [ -d /run/systemd/system ] &&
    hold=(systemd-inhibit --what=shutdown:sleep:handle-power-key --who=rockchip-firmware-update "--why=firmware update" --mode=block)
${hold[@]+"${hold[@]}"} "$exe" ${pass[@]+"${pass[@]}"} --file "$image" --asset "$file" --sums "$sums" ${features[@]+"${features[@]}"} \
    --backup "$dir/old-firmware-$(date +%Y%m%d-%H%M%S).img"
rc=$?
[ "$rc" = 3 ] || rm -rf -- "$new"
exit "$rc"
