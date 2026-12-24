/*
 * graystream.h - a valid H.264 stream of flat grey pictures, any size
 *
 * What the test encoder returns instead of the picture it was given: every
 * picture is an IDR picture whose macroblocks are Intra 16x16 with DC
 * prediction and no residual, so all samples are 128. One byte per
 * macroblock. Written from ITU-T H.264; plain C, no C library.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef GRAYSTREAM_H
#define GRAYSTREAM_H

#ifdef __cplusplus
extern "C" {
#endif

/* Bytes that are always enough for one picture with its headers. */
unsigned int gray_max_bytes(unsigned int width, unsigned int height);

/* SPS and PPS, each with a start code. profile_idc 66 (written as
 * constrained baseline), 77 or 100. Width and height even. 0: no room. */
unsigned int gray_headers(unsigned int width, unsigned int height, unsigned int profile_idc,
                          unsigned int level_idc, unsigned char *out, unsigned int size);

/* One IDR slice with a start code; n differs between neighbours. 0: no room. */
unsigned int gray_picture(unsigned int width, unsigned int height, unsigned int n,
                          unsigned char *out, unsigned int size);

/* The same with the samples of an NV12 picture, uncompressed (I_PCM); chroma
 * right after stride * height bytes. For the headers of gray_headers(). */
unsigned int pcm_picture(unsigned int width, unsigned int height, unsigned int n, const unsigned char *nv12,
                         unsigned int stride, unsigned char *out, unsigned int size);

#ifdef __cplusplus
}
#endif

#endif
