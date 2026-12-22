/*
 * vepu580_h264.h - one H.264 I or P picture -> RK3588 VEPU580 (RKVENC v2)
 * register image, and the SPS and PPS that go in front of it
 *
 * Used by ../driver.c; the plan is in docs/VIDEO-ENCODE.md. The RK3588 has
 * two such cores, rkvenc0 at 0xFDBD0000 and rkvenc1 at 0xFDBE0000, each
 * with its own IOMMU (two instances, at +0xF000 and +0xF040).
 *
 * Same rules as the decoder libraries (vdpu383/lib): plain C, no
 * allocation, no floating point, no C library, so that the kernel driver
 * and the host test compile the same file.
 *
 * Where the values come from: "media: rockchip: Add a VEPU580 stateless
 * video encoder driver", Arun Iyengar, linux-media, 2026-11-10 (GPL-2.0,
 * an RFC its author withdrew in favour of the DRM driver in progress),
 * https://lore.kernel.org/all/20261110-rkvenc-v1-0-ea8b47122d8c@gmail.com/
 * files rkvenc-regs.h, rkvenc-vepu580.c and rkvenc-h264.c. The fields were
 * then checked against the RK3588 TRM V1.0 part 1, 5.5.28 to 5.6.8, which
 * describes the start, frame and rate control registers. It gives only the
 * place and size of the sections at 0x1700, 0x2000 and 0x2200, and leaves
 * out 0x54 and 0x304. Nothing here is copied from Rockchip's MPP, whose
 * Apache-2.0 licence does not go with GPL-2.0-only.
 *
 * Copyright (c) 2026 Arun Iyengar <aiyengar1990@gmail.com> (register
 * layout and values)
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#ifndef VEPU580_H264_H
#define VEPU580_H264_H

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------ hardware */

/* The image covers byte offsets 0 .. V580_IMAGE_BYTES-1 of the core. */
#define V580_IMAGE_BYTES        0x2C9C
#define V580_IMAGE_WORDS        (V580_IMAGE_BYTES / 4)

/*
 * Written by whoever starts the core, never part of the image (they are 0
 * there and lie outside v580_ranges): interrupt set-up, watchdog, start.
 */
#define V580_REG_ENC_STRT       0x0010      /* 1 << 8: encode one picture */
#define V580_REG_ENC_CLR        0x0014      /* bit 0 safe clear, bit 1 force clear */
#define V580_REG_INT_EN         0x0020
#define V580_REG_INT_MSK        0x0024
#define V580_REG_INT_CLR        0x0028
#define V580_REG_INT_STA        0x002C
#define V580_REG_ENC_WDG        0x0038
#define V580_REG_ST_BS_LGTH     0x4000      /* slice bytes written, after the done interrupt */
#define V580_REG_ST_QP_SUM      0x400C

#define V580_INT_ENC_DONE       0x001
#define V580_INT_SCLR_DONE      0x004
#define V580_INT_BSF_OFLW       0x010       /* the bitstream buffer is full */
#define V580_INT_WBUS_ERR       0x040
#define V580_INT_RBUS_ERR       0x080
#define V580_INT_WDG            0x100
#define V580_INT_ERROR          0x3F0

/* What to write to the core, in this order: byte offset and word count. */
typedef struct {
    unsigned short offset;
    unsigned short words;
} V580_Range;

#define V580_NUM_RANGES         7
extern const V580_Range v580_ranges[V580_NUM_RANGES];

typedef struct {
    unsigned int w[V580_IMAGE_WORDS];
} V580_Image;

/* ------------------------------------------------------------- picture */

#define V580_MIN_SIDE           64
#define V580_MAX_SIDE           4096        /* wider needs an external line buffer */

#define V580_PROFILE_BASELINE   66          /* written as constrained baseline */
#define V580_PROFILE_MAIN       77
#define V580_PROFILE_HIGH       100

/* The stream: the same for every picture until the size changes. */
typedef struct {
    unsigned int width, height;             /* visible pixels, even */
    unsigned char profile_idc;
    unsigned char level_idc;                /* 10 * level, e.g. 40 */
    unsigned char cabac;                    /* 0: CAVLC (always for baseline) */
    unsigned char transform_8x8;            /* high profile only */
    unsigned char pic_init_qp;              /* 0..51 */
    signed char   chroma_qp_offset;         /* -12..12, Cb and Cr */
    unsigned char log2_max_frame_num;       /* 4..16 */
    unsigned char log2_max_poc_lsb;         /* 4..16 */
} V580_H264Stream;

/*
 * One IDR or P picture. All addresses are what the core's IOMMU translates. The
 * TRM asks for 4 KiB alignment of the reconstruction, 1 KiB of the downscaled
 * copy and 128 bytes of the bitstream; the builder takes 4 KiB for all three,
 * and 16 bytes for the source planes, for which the TRM names no value.
 */
typedef struct {
    unsigned int luma, chroma;              /* NV12 */
    unsigned int luma_stride, chroma_stride;    /* bytes */
    unsigned int recon;                     /* v580_h264_recon_size(): compressed reconstruction */
    unsigned int thumb;                     /* v580_h264_thumb_size(): its downscaled copy */
    unsigned int bitstream;                 /* buffer the slice is written to */
    unsigned int bitstream_size;
    unsigned int header_bytes;              /* already used at its start (SPS and PPS) */

    /*
     * 0: an IDR picture. Otherwise a P picture that predicts from ref, the
     * reconstruction of the picture before it, and ref_thumb, its copy.
     */
    unsigned int   ref, ref_thumb;
    unsigned short frame_num, poc_lsb;      /* 0 for an IDR picture */
    unsigned short idr_pic_id;              /* differs between two IDR pictures in a row */
    unsigned char  src_range;               /* 0: clip the source to 16..235 (240), 1: take 0..255 as it is */

    /*
     * 0: the tuning for moving scenes, which the RFC measured 7 to 11%
     * smaller at the same quality, without adaptive QP. 1: the one for still
     * scenes, which the register captures were made with.
     */
    unsigned char  still_tuning;

    unsigned char  qp;
    /*
     * 0: every macroblock uses qp. Otherwise the core moves the QP row by
     * row, by at most qp_range (1..15) and within qp_min..qp_max, to hold
     * mb_bits_x16 (sixteenths of a bit per macroblock,
     * v580_h264_mb_bits_x16()).
     */
    unsigned char  qp_range, qp_min, qp_max;
    unsigned int   mb_bits_x16;
} V580_H264Picture;

typedef enum {
    V580_OK = 0,
    V580_BAD_SIZE,
    V580_BAD_STREAM,        /* profile, level, entropy coding, QP offset, counters */
    V580_BAD_SOURCE,        /* stride too small or too large, or no address */
    V580_BAD_BUFFER,        /* missing, misaligned, past 4 GiB or too small */
    V580_BAD_QP,
    V580_BAD_REFERENCE      /* one of the two missing, or the picture's own buffer */
} V580_Result;

/* ----------------------------------------------------------- functions */

/* 0 when the size is not one the builder takes. */
unsigned int v580_h264_recon_size(unsigned int width, unsigned int height);
unsigned int v580_h264_thumb_size(unsigned int width, unsigned int height);

/* A picture target in bits as the core counts it. */
unsigned int v580_h264_mb_bits_x16(unsigned int width, unsigned int height,
                                   unsigned long long picture_bits);

/* Fill the image for one picture. On an error the image is all 0. */
V580_Result v580_h264_build(const V580_H264Stream *s, const V580_H264Picture *p, V580_Image *image);

/*
 * Write the SPS and the PPS, each with a four byte start code. Returns the
 * bytes written, 0 when they do not fit or the stream is not valid. 64
 * bytes are always enough.
 */
unsigned int v580_h264_write_headers(const V580_H264Stream *s, unsigned char *out,
                                     unsigned int size);

#ifdef __cplusplus
}
#endif

#endif /* VEPU580_H264_H */
