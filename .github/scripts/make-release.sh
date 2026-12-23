#!/usr/bin/env bash
#
# Put together the files of a release, from what the three workflows built.
#
#   make-release.sh <version> <winpe-kit.zip> <drivers.zip> <tools dir> <out dir>
#
# <out dir> gets exactly six files:
#   rockchip-winpe-kit-V.zip          our half of WinPE (tools/winpe-kit)
#   rockchip-drivers-arm64-V.zip      and its copy  rk3576-drivers-arm64-V.zip
#   rockchip-tools-arm64-V.zip        and its copy  rk3576-tools-arm64-V.zip
#   SHA256SUMS.txt                    one line for each of the five
# The copies have the names of the releases up to 0.8.0: Maskrom Studio and
# old links look for them. There is no WinPE image: Microsoft's terms do not
# let us publish one, Maskrom Studio makes it from the user's ISO and the kit. The folders inside the zips keep their old names.
#
# SOURCE_SHA, when set, is the commit the tools must have been built from.
# CHECK_TOOLS_VERSION=1 (a release tag) also wants the version in the tools.
#
set -euo pipefail
export LC_ALL=C

[ $# -eq 5 ] || { sed -n '3,6p' "$0" >&2; exit 2; }
ver=$1 kit=$2 drivers=$3 tools=$4 out=$5
die() { echo "::error::$*" >&2; exit 1; }

[[ $ver =~ ^[0-9]+\.[0-9]+\.[0-9]+([.+-][0-9A-Za-z.-]+)?$ ]] || die "not a release version: $ver"
[ -s "$kit" ] || die "no WinPE kit: $kit"
[ -s "$drivers" ] || die "no driver package: $drivers"
[ -f "$tools/offline-install.cmd" ] || die "no tools bundle in $tools"
if [ -d "$out" ] && [ -n "$(ls -A "$out")" ]; then die "$out is not empty"; fi

# The version the package and the tools say they are.
v=$(unzip -p "$drivers" rk3576-drivers/VERSION.txt | head -n 1 | tr -d '\r')
[ "$v" = "$ver" ] || die "the driver package is version '$v', not $ver"
kv=$(unzip -p "$kit" kit.json | python3 -I -c 'import json, sys; print(json.load(sys.stdin)["version"])')
[ "$kv" = "$ver" ] || [ "${CHECK_TOOLS_VERSION:-0}" != 1 ] || die "the WinPE kit is version '$kv', not $ver"
if unzip -Z1 "$kit" | grep -iE '\.(wim|efi|sdi|img)$|/bcd$'; then die "the WinPE kit has files of Microsoft"; fi
tv=$(sed -n 1p "$tools/RK3576/VERSION.txt" | tr -d '\r')
ts=$(sed -n 2p "$tools/RK3576/VERSION.txt" | tr -d '\r')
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

cp "$kit" "$out/rockchip-winpe-kit-$ver.zip"
cp "$drivers" "$out/rockchip-drivers-arm64-$ver.zip"
cp -r "$tools" "$work/rk3576-tools"
(cd "$work" && zip -q -r -X "$out/rockchip-tools-arm64-$ver.zip" rk3576-tools)

# The copies: hard links where the file system has them, the same bytes anyway.
copy() { ln "$out/$1" "$out/$2" 2>/dev/null || cp "$out/$1" "$out/$2"; }
copy "rockchip-drivers-arm64-$ver.zip" "rk3576-drivers-arm64-$ver.zip"
copy "rockchip-tools-arm64-$ver.zip"   "rk3576-tools-arm64-$ver.zip"

cd "$out"
sha256sum -- *.zip > SHA256SUMS.txt

# What was asked for, and nothing else.
want=$(printf '%s\n' SHA256SUMS.txt \
    rockchip-winpe-kit-"$ver".zip \
    {rockchip,rk3576}-drivers-arm64-"$ver".zip \
    {rockchip,rk3576}-tools-arm64-"$ver".zip | sort)
[ "$(ls -A | sort)" = "$want" ] || die "unexpected files: $(ls -A | tr '\n' ' ')"
[ "$(wc -l < SHA256SUMS.txt)" -eq 5 ] || die "SHA256SUMS.txt does not list five files"
[ "$(cut -d' ' -f1 SHA256SUMS.txt | sort -u | wc -l)" -eq 3 ] || die "a copy differs from its original"
sha256sum -c --strict SHA256SUMS.txt
for z in rockchip-*.zip; do unzip -tq "$z"; done
unzip -l "rockchip-tools-arm64-$ver.zip" rk3576-tools/offline-install.cmd >/dev/null
unzip -l "rockchip-drivers-arm64-$ver.zip" rk3576-drivers/install.cmd >/dev/null
ls -l
cat SHA256SUMS.txt
