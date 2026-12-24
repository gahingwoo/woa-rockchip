#!/bin/sh
# Host test of the RK3588 encoder register builders, H.264 and HEVC, of the
# RK3576 one, H.264
# (drivers/video/rkvenc/lib) and of the rate control (tools/rkvencmft).
# Needs gcc; curl for the captured register images, ffmpeg for the streams.
#   run.sh [BUILD_DIR]
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
LIB="$HERE/../../drivers/video/rkvenc/lib"
B=${1:-$(mktemp -d)}
mkdir -p "$B"

for c in vepu580_h264 vepu580_hevc vepu510_h264; do
    gcc -std=c99 -ffreestanding -nostdinc -fno-builtin -mgeneral-regs-only -Wall -Wextra -Werror \
        -c "$LIB/$c.c" -o /dev/null 2>"$B/kernel.log" || {
        # x86 gcc before 11 has no -mgeneral-regs-only
        gcc -std=c99 -ffreestanding -nostdinc -fno-builtin -Wall -Wextra -Werror \
            -c "$LIB/$c.c" -o /dev/null
    }
done
gcc -std=c99 -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra -Werror \
    -o "$B/rkvenctest" "$HERE/main.c" "$LIB/vepu580_h264.c"
gcc -std=c99 -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra -Werror \
    -o "$B/vepu510test" "$HERE/vepu510test.c" "$LIB/vepu510_h264.c" "$LIB/vepu580_h264.c"
"$B/vepu510test"
gcc -std=c99 -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra -Werror \
    -o "$B/hevctest" "$HERE/hevctest.c" "$HERE/../mftenctest/hevcstream.c" "$LIB/vepu580_hevc.c" "$LIB/vepu580_h264.c"
"$B/hevctest"

# Both builders against the registers that the RFC driver sets (rfc/)
mkdir -p "$B/inc/linux"
for h in bits bitfield dma-mapping minmax moduleparam slab; do : >"$B/inc/linux/$h.h"; done
gcc -std=gnu99 -g -O1 -w -I "$B/inc" -c "$HERE/rfc/rkvenc-vepu580.c" -o "$B/rfc.o"
gcc -std=gnu99 -g -O1 -Wall -Werror -I "$B/inc" -o "$B/rfctest" "$HERE/rfctest.c" "$B/rfc.o" \
    "$LIB/vepu580_hevc.c" "$LIB/vepu580_h264.c"
"$B/rfctest"

# The H.264 builder against itself as it passed the board test on 2026-12-22
OLD=0c3ecec0be11eca9039ea2712081b9e3dfe2b27d
mkdir -p "$B/old"
for f in vepu580_h264.c vepu580_h264.h; do
    [ -f "$B/old/$f" ] || curl -fsSL -o "$B/old/$f" \
        "https://raw.githubusercontent.com/gahingwoo/woa-rockchip/$OLD/drivers/video/rkvenc/lib/$f"
done
gcc -std=c99 -g -O1 -Wall -Wextra -Werror -Dv580_ranges=old_ranges -Dv580_h264_build=old_build \
    -Dv580_h264_write_headers=old_headers -Dv580_h264_recon_size=old_recon_size \
    -Dv580_h264_thumb_size=old_thumb_size -Dv580_h264_mb_bits_x16=old_mb_bits \
    -c "$B/old/vepu580_h264.c" -o "$B/old.o"
gcc -std=c99 -g -O1 -Wall -Wextra -Werror -o "$B/baseline" "$HERE/baseline.c" "$LIB/vepu580_h264.c" "$B/old.o"
"$B/baseline"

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

mkdir -p "$B/hevc"
"$B/hevctest" --stream "$B/hevc"
for y in "$B"/hevc/*.nv12; do
    n=${y%.nv12}
    ffmpeg -nostdin -v error -xerror -err_detect explode -y -i "$n.h265" -pix_fmt nv12 -f rawvideo "$n.dec"
    cmp "$y" "$n.dec"
    echo "decoded HEVC $(basename "$n"): equal"
done
