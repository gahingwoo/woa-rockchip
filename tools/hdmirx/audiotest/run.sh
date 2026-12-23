#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Host test of the HDMI IN sound: the driver's arithmetic (audio_math.c) and
# the PL330 microcode of the capture channel (dma.c). Needs gcc.
#   run.sh [BUILD_DIR]
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
SRC="$HERE/../../../drivers"
B=${1:-$(mktemp -d)}
mkdir -p "$B"

gcc -std=c99 -ffreestanding -nostdinc -fno-builtin -Wall -Wextra -Wconversion -Werror \
    -c "$SRC/video/rk3xhdmirx/audio_math.c" -o /dev/null
gcc -std=gnu99 -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra -Werror \
    -o "$B/audiotest" "$HERE/main.c" "$SRC/video/rk3xhdmirx/audio_math.c" -lm
"$B/audiotest"

# The PL330 programs, with the driver's own insn.c
mkdir -p "$B/pl330"
for f in insn.c pl330.h opcodes.h; do cp "$SRC/dma/pl330dma/$f" "$B/pl330/"; done
cp "$HERE/stub_driver.h" "$B/pl330/driver.h"
cp "$HERE/dma.c" "$HERE/golden.inc" "$B/pl330/"
gcc -std=gnu11 -g -O1 -w -fsanitize=address -o "$B/dmatest" "$B/pl330/dma.c" "$B/pl330/insn.c"
"$B/dmatest"
