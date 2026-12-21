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
# One deliberate change: the reference picture's row takes the row's bits
# rounded up to 128, as MPP (hal_av1d_vdpu.c, vdpu_av1d_setup_tile_bufs():
# out_w = MPP_ALIGN(dxva->max_width * dxva->bitdepth, 16 * 8) / 8), not
# width * bit_depth / 8 as mainline (10-bit 352 wide decodes wrong on the
# board with mainline's). lib/vpu981_av1.c v981_av1_ref_row_bytes().
F="$D/rockchip_vpu981_hw_av1_dec.c"
OLD='return ctx->dst_fmt.width * ctx->dst_fmt.height * ctx->bit_depth / 8;'
NEW='return ALIGN(ctx->dst_fmt.width * ctx->bit_depth, 128) / 8 * ctx->dst_fmt.height;'
grep -qF "$OLD" "$F" || { echo "fetch.sh: mainline luma size line not found" >&2; exit 1; }
OLD="$OLD" NEW="$NEW" perl -pi -e 's/\Q$ENV{OLD}\E/$ENV{NEW}/' "$F"
grep -qF "$NEW" "$F"
cp "$(dirname "$0")/hantro.h" "$(dirname "$0")/hantro_v4l2.h" "$(dirname "$0")/ktypes.h" "$D/"
