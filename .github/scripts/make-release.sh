#!/usr/bin/env bash
#
# Put together the files of a release, from what the three workflows built.
#
#   make-release.sh <version> <winpe.img> <drivers.zip> <tools dir> <rk3588.img.xz> <out dir>
#
# <out dir> gets exactly eight files:
#   woa-rockchip-winpe-V.img.xz       and its copy  woa-rk3576-winpe-V.img.xz
#   rockchip-drivers-arm64-V.zip      and its copy  rk3576-drivers-arm64-V.zip
#   rockchip-tools-arm64-V.zip        and its copy  rk3576-tools-arm64-V.zip
#   woa-rk3588-installer-V.img.xz     the RK3588 stick, as drivers.yml packed it.
#                                     No "winpe" in the name: Maskrom Studio takes
#                                     the image with that for the RK3576 boards
#   SHA256SUMS.txt                    one line for each of the seven
# The copies have the names of the releases up to 0.8.0: Maskrom Studio 0.3
# and old links look for them. The folder inside the driver package keeps its
# old name.
#
# SOURCE_SHA, when set, is the commit the tools must have been built from.
# CHECK_TOOLS_VERSION=1 (a release tag) also wants the version in the tools.
# XZ_LEVEL (default 6) is for quick tests.
#
set -euo pipefail
export LC_ALL=C

[ $# -eq 6 ] || { sed -n '3,6p' "$0" >&2; exit 2; }
ver=$1 img=$2 drivers=$3 tools=$4 rk3588=$5 out=$6
die() { echo "::error::$*" >&2; exit 1; }

[[ $ver =~ ^[0-9]+\.[0-9]+\.[0-9]+([.+-][0-9A-Za-z.-]+)?$ ]] || die "not a release version: $ver"
[ -s "$img" ] || die "no WinPE image: $img"
[ -s "$drivers" ] || die "no driver package: $drivers"
[ -s "$rk3588" ] || die "no RK3588 installer: $rk3588"
[ -f "$tools/offline-install.cmd" ] || die "no tools bundle in $tools"
if [ -d "$out" ] && [ -n "$(ls -A "$out")" ]; then die "$out is not empty"; fi

# The version the package and the tools say they are.
v=$(unzip -p "$drivers" rk3576-drivers/VERSION.txt | head -n 1 | tr -d '\r')
[ "$v" = "$ver" ] || die "the driver package is version '$v', not $ver"
tv=$(sed -n 1p "$tools/files/VERSION.txt" | tr -d '\r')
ts=$(sed -n 2p "$tools/files/VERSION.txt" | tr -d '\r')
if [ "${CHECK_TOOLS_VERSION:-0}" = 1 ] && [ "$tv" != "$ver" ]; then
    die "the tools bundle is version '$tv', not $ver"
fi
if [ -n "${SOURCE_SHA:-}" ] && [ "${ts##* }" != "$SOURCE_SHA" ]; then
    die "the tools bundle was built from '${ts##* }', not $SOURCE_SHA"
fi

mkdir -p "$out"
out=$(cd "$out" && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

xz -T0 "-${XZ_LEVEL:-6}" -c "$img" > "$out/woa-rockchip-winpe-$ver.img.xz"
cp "$drivers" "$out/rockchip-drivers-arm64-$ver.zip"
cp "$rk3588" "$out/woa-rk3588-installer-$ver.img.xz"
cp -r "$tools" "$work/rockchip-tools"
(cd "$work" && zip -q -r -X "$out/rockchip-tools-arm64-$ver.zip" rockchip-tools)

# The copies: hard links where the file system has them, the same bytes anyway.
copy() { ln "$out/$1" "$out/$2" 2>/dev/null || cp "$out/$1" "$out/$2"; }
copy "woa-rockchip-winpe-$ver.img.xz"  "woa-rk3576-winpe-$ver.img.xz"
copy "rockchip-drivers-arm64-$ver.zip" "rk3576-drivers-arm64-$ver.zip"
copy "rockchip-tools-arm64-$ver.zip"   "rk3576-tools-arm64-$ver.zip"

cd "$out"
sha256sum -- *.img.xz *.zip > SHA256SUMS.txt

# What was asked for, and nothing else.
want=$(printf '%s\n' SHA256SUMS.txt "woa-rk3588-installer-$ver.img.xz" \
    {woa-rockchip,woa-rk3576}-winpe-"$ver".img.xz \
    {rockchip,rk3576}-drivers-arm64-"$ver".zip \
    {rockchip,rk3576}-tools-arm64-"$ver".zip | sort)
[ "$(ls -A | sort)" = "$want" ] || die "unexpected files: $(ls -A | tr '\n' ' ')"
[ "$(wc -l < SHA256SUMS.txt)" -eq 7 ] || die "SHA256SUMS.txt does not list seven files"
[ "$(cut -d' ' -f1 SHA256SUMS.txt | sort -u | wc -l)" -eq 4 ] || die "a copy differs from its original"
sha256sum -c --strict SHA256SUMS.txt
xz -t ./*rockchip-winpe-"$ver".img.xz "woa-rk3588-installer-$ver.img.xz"
for z in rockchip-*.zip; do unzip -tq "$z"; done
unzip -l "rockchip-tools-arm64-$ver.zip" rockchip-tools/offline-install.cmd >/dev/null
unzip -l "rockchip-drivers-arm64-$ver.zip" rk3576-drivers/install.cmd >/dev/null
ls -l
cat SHA256SUMS.txt
