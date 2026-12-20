#!/bin/sh
# Copy the mainline sources the oracle compiles (GPL-2.0, not kept in this
# repository) from a Linux tree into the build directory, with the types
# header redirected to the oracle's hantro.h.
#   fetch.sh LINUX_TREE BUILD_DIR
set -e
K="$1/drivers/media/platform/verisilicon"
D="$2"
mkdir -p "$D"
for f in rockchip_vpu981_hw_av1_dec.c rockchip_vpu981_regs.h rockchip_av1_entropymode.c \
         rockchip_av1_entropymode.h rockchip_av1_filmgrain.c rockchip_av1_filmgrain.h; do
    sed -e 's|#include <linux/types.h>|#include "ktypes.h"|' -e 's|#include <media/v4l2-mem2mem.h>||' "$K/$f" > "$D/$f"
done
cp "$(dirname "$0")/hantro.h" "$(dirname "$0")/hantro_v4l2.h" "$(dirname "$0")/ktypes.h" "$D/"
