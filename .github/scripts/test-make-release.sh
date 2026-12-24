#!/usr/bin/env bash
# make-release.sh on small made-up files: the six files, and what it refuses.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
cd "$t"
sha=0123456789abcdef0123456789abcdef01234567

mkdir -p kit/image
echo '{"format": 1, "version": "9.8.7"}' > kit/kit.json
echo wpeinit > kit/image/startnet.cmd
(cd kit && zip -q -r ../kit.zip .)
mkdir -p rk3576-drivers tools/RK3576
printf '9.8.7\r\n' > rk3576-drivers/VERSION.txt
echo x > rk3576-drivers/install.cmd
zip -q -r drivers.zip rk3576-drivers
echo x > tools/offline-install.cmd
printf '9.8.7\r\nwoa-rk3576 %s\r\n' "$sha" > tools/RK3576/VERSION.txt

SOURCE_SHA=$sha CHECK_TOOLS_VERSION=1 "$here/make-release.sh" 9.8.7 kit.zip drivers.zip tools rel >/dev/null
[ "$(find rel -type f | wc -l)" -eq 6 ]
cmp rel/rockchip-winpe-kit-9.8.7.zip kit.zip
# The names Maskrom Studio looks for.
find rel -type f -printf '%f\n' > names
for re in '^rockchip-winpe-kit-.*\.zip$' '^rk3576-drivers-arm64.*\.zip$' '^rk3576-tools-arm64.*\.zip$' '^SHA256SUMS\.txt$'; do
    [ "$(grep -c "$re" names)" -eq 1 ] || { echo "not one file for $re"; exit 1; }
done

refuse() { if "$@" >/dev/null 2>&1; then echo "not refused: $*"; exit 1; fi; }
refuse "$here/make-release.sh" 9.8.7 kit.zip drivers.zip tools rel
refuse "$here/make-release.sh" 9.8.6 kit.zip drivers.zip tools out1
refuse "$here/make-release.sh" latest kit.zip drivers.zip tools out2
refuse env SOURCE_SHA=ffff "$here/make-release.sh" 9.8.7 kit.zip drivers.zip tools out3
printf '0.1.0+0123456\r\nwoa-rk3576 %s\r\n' "$sha" > tools/RK3576/VERSION.txt
refuse env CHECK_TOOLS_VERSION=1 "$here/make-release.sh" 9.8.7 kit.zip drivers.zip tools out4
printf '9.8.7\r\nwoa-rk3576 %s\r\n' "$sha" > tools/RK3576/VERSION.txt
mkdir -p kit/media && echo x > kit/media/boot.wim && (cd kit && zip -q -r ../bad.zip .)
refuse "$here/make-release.sh" 9.8.7 bad.zip drivers.zip tools out5
echo "make-release.sh: ok"
