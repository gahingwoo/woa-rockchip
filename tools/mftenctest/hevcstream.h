/*
 * hevcstream.h - writes simple HEVC pictures without an encoder, so that a
 * decoder can check parameter sets and slice headers
 *
 * Written from ITU-T H.265; plain C, no C library. Main profile, coding
 * blocks from 8x8 to 64x64, transforms from 4x4 to 32x32, no transform
 * hierarchy: the structure of the RK3588's encoder.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HEVCSTREAM_H
#define HEVCSTREAM_H

#ifdef __cplusplus
extern "C" {
#endif

#define HEVC_MAX_SIDE   4096

enum { HEVC_P = 1, HEVC_I = 2 };            /* slice_type */

/* What the picture shows */
enum {
    HEVC_RAW,                               /* the samples of an NV12 picture (pcm in the SPS) */
    HEVC_REPEAT,                            /* P only: the picture before, all blocks skipped */
    HEVC_GRAY,                              /* I only: DC prediction, no residual: 128 */
};

/* The slice header and the parts of the parameter sets that it depends on */
typedef struct HevcSlice {
    unsigned int width, height;             /* visible */
    unsigned int nal_type, type, pps_id;
    unsigned int no_output_of_prior_pics;
    unsigned int poc, poc_bits;
    unsigned int negative_pics, delta_poc_minus1[4], used;
    unsigned int sps_tmvp, slice_tmvp;
    unsigned int sps_sao, sao_luma, sao_chroma;
    unsigned int merge_candidates;
    int          qp, pps_qp;
    unsigned int pcm;                       /* the SPS allows raw samples */
} HevcSlice;

/* One picture as one slice with a start code. nv12: chroma right after
 * stride * height bytes. 0: no room, or not possible. */
unsigned int hevc_picture(const HevcSlice *s, int content, const unsigned char *nv12, unsigned int stride,
                          unsigned char *out, unsigned int size);

/* For the simulated encoder: VPS, SPS and PPS, and a picture of raw samples
 * for them. poc 0 is an IDR picture, any other a P picture without motion. */
unsigned int hevc_headers(unsigned int width, unsigned int height, unsigned int level, unsigned char *out,
                          unsigned int size);
unsigned int hevc_raw_picture(unsigned int width, unsigned int height, unsigned int poc, const unsigned char *nv12,
                              unsigned int stride, unsigned char *out, unsigned int size);

#ifdef __cplusplus
}
#endif

#endif
