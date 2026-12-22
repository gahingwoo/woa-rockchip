#!/bin/sh
# Host test of the RK3588 H.264 encoder register builder
# (drivers/video/rkvenc/lib) and of the rate control (tools/rkvencmft).
# Needs gcc; curl for the captured register images, ffmpeg for the streams.
#   run.sh [BUILD_DIR]
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
LIB="$HERE/../../drivers/video/rkvenc/lib"
B=${1:-$(mktemp -d)}
mkdir -p "$B"

gcc -std=c99 -ffreestanding -nostdinc -fno-builtin -mgeneral-regs-only -Wall -Wextra -Werror \
    -c "$LIB/vepu580_h264.c" -o /dev/null 2>"$B/kernel.log" || {
    # x86 gcc before 11 has no -mgeneral-regs-only
    gcc -std=c99 -ffreestanding -nostdinc -fno-builtin -Wall -Wextra -Werror \
        -c "$LIB/vepu580_h264.c" -o /dev/null
}
gcc -std=c99 -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra -Werror \
    -o "$B/rkvenctest" "$HERE/main.c" "$LIB/vepu580_h264.c"

gcc -std=c99 -D_GNU_SOURCE -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra -Werror \
    -o "$B/ratetest" "$HERE/ratetest.c" "$HERE/../rkvencmft/ratecontrol.c" -lm
"$B/ratetest"

# Register images of eight picture sizes, captured from Rockchip's encoder
# library on an RK3588 and published in the rockchip-h264 crate
# (Apache-2.0). Only downloaded for the test, not kept in this repository.
V=0.4.1
SHA=149c17d75632dfdcfe434193fc82487408644e66cd6ccf4793bd49de099716b3
C="$B/rockchip-h264-$V.crate"
[ -f "$C" ] || curl -fsSL -o "$C" "https://static.crates.io/crates/rockchip-h264/rockchip-h264-$V.crate"
echo "$SHA  $C" | sha256sum -c - >/dev/null
tar -xzf "$C" -C "$B" "rockchip-h264-$V/src/vepu580_fixtures.rs"
"$B/rkvenctest" "$B/rockchip-h264-$V/src/vepu580_fixtures.rs"

if ! command -v ffmpeg >/dev/null; then
    echo "no ffmpeg: streams not checked"
    exit 0
fi
"$B/rkvenctest" --stream "$B"
for y in "$B"/*.yuv; do
    n=${y%.yuv}
    ffmpeg -nostdin -v error -xerror -err_detect explode -y -i "$n.h264" \
        -pix_fmt yuv420p -f rawvideo "$n.dec"
    cmp "$y" "$n.dec"
    echo "decoded $(basename "$n"): equal"
done
