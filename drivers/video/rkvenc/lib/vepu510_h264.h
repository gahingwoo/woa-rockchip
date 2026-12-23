/*
 * vepu510_h264.h - one H.264 I or P picture -> RK3576 VEPU510 register
 * image
 *
 * The RK3576 has two such cores, rkvenc0 at 0x27A00000 and rkvenc1 at
 * 0x27A10000, each with its own IOMMU (one instance, at +0xF000). The core
 * is the RK3588 VEPU580's next generation: the same picture, source, syntax
 * and rate control registers, other tuning ones, and two buffers more per
 * picture. So the stream, picture and image types and the SPS and PPS are
 * those of vepu580_h264.h, and the same rules hold: plain C, no allocation,
 * no C library.
 *
 * There is no manual. Where the values come from: the register writes of
 * Rockchip's own encoder library on an RK3576, traced on a board for an I and
 * two P pictures ("[RFC 0/3] VEPU510 H.264 encoder for RK3576", linux-media,
 * 2026-07-22, GPL-2.0), which tools/rkvenctest/vepu510test.c compares with
 * this builder's, and the names and fields of that RFC.
 *
 * Intra pictures encoded on a board with these values (Linux, that RFC); its
 * P pictures stopped the core. What this driver does otherwise is in
 * ../README.md.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#ifndef VEPU510_H264_H
#define VEPU510_H264_H

#include "vepu580_h264.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Written by whoever starts the core, like the V580_REG_ ones, which this
 * core has at the same places. */
#define V510_REG_ENC_PIC        0x0300      /* also in the image, without the bit below */
#define V510_ENC_PIC_SLEN_FIFO  (1u << 30)  /* slice lengths go into the FIFO at 0x4038 */
#define V510_REG_HOLD           0x0074      /* V510_HOLD_*: the core stops at the end of a picture */
#define V510_HOLD_VALUE         0x23u
#define V510_REG_ENC_ID         0x0308
#define V510_ENC_ID_HOLD        0x50000u
#define V510_REG_ST_SLICE_NUM   0x4034      /* bits 5:0: entries in the FIFO */
#define V510_REG_ST_SLICE_LEN   0x4038      /* bit 31: the last slice of the picture */

#define V510_INT_SLICE_DONE     0x008
#define V510_INT_ERROR          0x1D0       /* bitstream full, encoder, source, watchdog */

#define V510_NUM_RANGES         7
extern const V580_Range v510_ranges[V510_NUM_RANGES];

/*
 * The reconstruction is v580_h264_recon_size(). V580_H264Picture.thumb is
 * the downscaled copy and, behind it, what this core also writes for each
 * picture: the smear map, which the next picture reads, and the motion
 * information, which nobody does. 0 for a size the builder does not take.
 */
unsigned int v510_h264_thumb_size(unsigned int width, unsigned int height);

/*
 * As v580_h264_build(). Differences: levels below 2.1 are refused, because
 * the search window is fixed and larger than their motion vectors may be;
 * still_tuning and src_range change nothing.
 */
V580_Result v510_h264_build(const V580_H264Stream *s, const V580_H264Picture *p, V580_Image *image);

#ifdef __cplusplus
}
#endif

#endif /* VEPU510_H264_H */
