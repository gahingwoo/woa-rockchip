/*
 * vepu580_hevc.h - one HEVC I or P picture -> RK3588 VEPU580 (RKVENC v2)
 * register image, and the VPS, SPS and PPS that go in front of it
 *
 * Main profile, 8 bit. The same rules as vepu580_h264.h, whose image,
 * results and size limits are used here.
 *
 * Where it comes from: the coding structure, the register values and the
 * buffer sizes are those of Arun Iyengar's RFC, which ran on an RK3588:
 *   "media: rockchip: rkvenc: Add HEVC encoding", linux-media, 2026-11-10,
 *   patches 4, 5, 9 and 10 (GPL-2.0),
 *   https://lore.kernel.org/all/20261110-rkvenc-v1-0-ea8b47122d8c@gmail.com/
 *   files rkvenc-hevc.c, rkvenc-vepu580.c and rkvenc-regs.h.
 * His correction of 2026-11-13 in that thread is in the SPS here
 * (max_transform_hierarchy_depth 0). The fields of the HEVC registers were
 * compared with Rockchip's kernel library, which is GPL-2.0+ OR MIT, and
 * agree (vcodec/mpp/hal/rkenc/h265e/hal_h265e_vepu580_reg.h,
 * https://github.com/ticklab/rockchip-kmpp). Nothing here is copied from
 * Rockchip's MPP, whose Apache-2.0 licence does not go with GPL-2.0-only.
 *
 * Copyright (c) 2026 Arun Iyengar <aiyengar1990@gmail.com> (register
 * layout and values)
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#ifndef VEPU580_HEVC_H
#define VEPU580_HEVC_H

#include "vepu580_h264.h"

#ifdef __cplusplus
extern "C" {
#endif

/* What to write to the core, in this order. One range more than H.264 has:
 * 0x1B00 to 0x1CD4, the preselection of intra directions. */
#define V580_HEVC_NUM_RANGES    8
extern const V580_Range v580_hevc_ranges[V580_HEVC_NUM_RANGES];
#define V580_HEVC_ONLY_RANGE    5           /* index of that range */

#define V580_HEVC_HEADER_BYTES  128         /* always enough for VPS, SPS and PPS */

/* The stream: the same for every picture until the size changes. */
typedef struct {
    unsigned int width, height;             /* visible pixels, even */
    unsigned char level_idc;                /* 10 * level, e.g. 41 */
    unsigned char pic_init_qp;              /* 0..51 */
    unsigned char sao;                      /* sample adaptive offset */
    unsigned char tmvp;                     /* temporal motion vector prediction */
    /* Only for streams that tests write themselves: the SPS allows raw
     * samples. The core does not make them, so v580_hevc_build() refuses. */
    unsigned char pcm;
} V580_HevcStream;

/* One IDR or P picture. Addresses and alignment as in V580_H264Picture. */
typedef struct {
    unsigned int luma, chroma;              /* NV12 */
    unsigned int luma_stride, chroma_stride;
    unsigned int recon;                     /* v580_hevc_recon_size() */
    unsigned int thumb;                     /* v580_hevc_thumb_size(): downscaled copy, motion vectors */
    unsigned int bitstream;
    unsigned int bitstream_size;
    unsigned int header_bytes;

    /* 0: an IDR picture. Otherwise a P picture that predicts from the
     * picture before it. */
    unsigned int   ref, ref_thumb;
    unsigned char  ref_intra;               /* that one was an IDR picture: it has no motion vectors */
    unsigned short poc_lsb;                 /* 0 for an IDR picture, else one more than the last */
    unsigned char  src_range;               /* as in V580_H264Picture */

    /* 1: adaptive QP inside the picture, only together with qp_range. The
     * RFC measured 0.3 to 0.7 dB less PSNR with it at the same rate. */
    unsigned char  adaptive_qp;

    unsigned char  qp;
    unsigned char  qp_range, qp_min, qp_max;    /* as in V580_H264Picture, by CTU row */
    unsigned int   ctu_bits_x16;            /* v580_hevc_ctu_bits_x16() */
} V580_HevcPicture;

/* 0 when the size is not one the builder takes. */
unsigned int v580_hevc_recon_size(unsigned int width, unsigned int height);
unsigned int v580_hevc_thumb_size(unsigned int width, unsigned int height);

/* The 8x8 blocks that V580_REG_ST_QP_SUM is a sum over. */
unsigned int v580_hevc_qp_blocks(unsigned int width, unsigned int height);

unsigned int v580_hevc_ctu_bits_x16(unsigned int width, unsigned int height,
                                    unsigned long long picture_bits);

/* Fill the image for one picture. On an error the image is all 0. */
V580_Result v580_hevc_build(const V580_HevcStream *s, const V580_HevcPicture *p, V580_Image *image);

/* Write the VPS, the SPS and the PPS, each with a four byte start code.
 * Returns the bytes written, 0 when they do not fit or the stream is not
 * valid. */
unsigned int v580_hevc_write_headers(const V580_HevcStream *s, unsigned char *out,
                                     unsigned int size);

#ifdef __cplusplus
}
#endif

#endif /* VEPU580_HEVC_H */
