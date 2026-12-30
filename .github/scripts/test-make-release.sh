#!/usr/bin/env bash
# make-release.sh on small made-up files: the eight files, and what it refuses.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
cd "$t"
export XZ_LEVEL=0
sha=0123456789abcdef0123456789abcdef01234567

head -c 300000 /dev/urandom > winpe.img
mkdir -p rk3576-drivers tools/files
printf '9.8.7\r\n' > rk3576-drivers/VERSION.txt
echo x > rk3576-drivers/install.cmd
head -c 200000 /dev/urandom | xz -0 -c > rk3588.img.xz
zip -q -r drivers.zip rk3576-drivers
echo x > tools/offline-install.cmd
printf '9.8.7\r\nwoa-rockchip %s\r\n' "$sha" > tools/files/VERSION.txt

SOURCE_SHA=$sha CHECK_TOOLS_VERSION=1 "$here/make-release.sh" 9.8.7 winpe.img drivers.zip tools rk3588.img.xz rel >/dev/null
[ "$(find rel -type f | wc -l)" -eq 8 ]
xz -dc rel/woa-rk3576-winpe-9.8.7.img.xz | cmp - winpe.img
cmp rk3588.img.xz rel/woa-rk3588-installer-9.8.7.img.xz
# The names Maskrom Studio looks for.
find rel -type f -printf '%f\n' > names
for re in '^woa-rk3576-winpe-.*\.img\.xz$' '^rk3576-drivers-arm64.*\.zip$' '^rk3576-tools-arm64.*\.zip$' '^SHA256SUMS\.txt$'; do
    [ "$(grep -c "$re" names)" -eq 1 ] || { echo "not one file for $re"; exit 1; }
done

refuse() { if "$@" >/dev/null 2>&1; then echo "not refused: $*"; exit 1; fi; }
refuse "$here/make-release.sh" 9.8.7 winpe.img drivers.zip tools rk3588.img.xz rel
refuse "$here/make-release.sh" 9.8.6 winpe.img drivers.zip tools rk3588.img.xz out1
refuse "$here/make-release.sh" latest winpe.img drivers.zip tools rk3588.img.xz out2
refuse env SOURCE_SHA=ffff "$here/make-release.sh" 9.8.7 winpe.img drivers.zip tools rk3588.img.xz out3
printf '0.1.0+0123456\r\nwoa-rockchip %s\r\n' "$sha" > tools/files/VERSION.txt
refuse env CHECK_TOOLS_VERSION=1 "$here/make-release.sh" 9.8.7 winpe.img drivers.zip tools rk3588.img.xz out4
echo "make-release.sh: ok"
