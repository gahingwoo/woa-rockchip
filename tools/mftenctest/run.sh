#!/bin/sh
# Host test of the grey stream: ffmpeg must decode it to samples of 128.
#   run.sh [BUILD_DIR]
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
B=${1:-$(mktemp -d)}
mkdir -p "$B"
gcc -std=c99 -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra -Werror \
    -o "$B/graytest" "$HERE/hosttest.c" "$HERE/graystream.c"
for c in "1920 1080 100" "1280 720 66" "322 182 77" "64 64 66"; do
    set -- $c
    "$B/graytest" "$1" "$2" "$3" "$B/gray.h264"
    ffmpeg -nostdin -v error -xerror -err_detect explode -y -i "$B/gray.h264" \
        -pix_fmt yuv420p -f rawvideo "$B/gray.yuv"
    python3 - "$B/gray.yuv" "$1" "$2" <<'PY'
import sys
d = open(sys.argv[1], "rb").read()
n = int(sys.argv[2]) * int(sys.argv[3]) * 3 // 2 * 3
assert len(d) == n and d == b"\x80" * n, (len(d), n)
PY
    echo "$1x$2 profile $3: three grey pictures"
done
