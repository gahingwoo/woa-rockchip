#!/bin/sh
# Build oracle981: build.sh LINUX_TREE [BUILD_DIR]. The mainline sources are
# copied into BUILD_DIR (fetch.sh), not kept in this repository.
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT="$HERE/../../.."
B="${2:-$HERE/build}"
"$HERE/fetch.sh" "$1" "$B"
L="$ROOT/drivers/video/vdpu383/lib"
for f in rockchip_vpu981_hw_av1_dec rockchip_av1_entropymode rockchip_av1_filmgrain; do
    gcc -std=gnu11 -O1 -w -I"$B" -c "$B/$f.c" -o "$B/$f.o"
done
gcc -std=gnu11 -O1 -Wall -I"$B" -c "$HERE/oglue.c" -o "$B/oglue.o"
gcc -std=c11 -D_POSIX_C_SOURCE=200809L -O1 -g -Wall -Wextra -fsanitize=address,undefined -I"$HERE" \
    -o "$B/oracle981" "$HERE/oracle.c" "$ROOT/tools/vdpu383test/av1parse.c" \
    "$L/vpu981_av1.c" "$L/vpu981_av1_cdf.c" "$L/vdpu383_av1.c" "$L/vdpu383_av1_cdf.c" \
    "$B/oglue.o" "$B"/rockchip_*.o -fsanitize=address,undefined
echo "$B/oracle981"
