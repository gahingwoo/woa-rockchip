/*
 * graystream.c - see graystream.h
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "graystream.h"

typedef struct Bits {
    unsigned char *out;
    unsigned int size, n, zeros, acc, count;
} Bits;

static void raw(Bits *b, unsigned int v)
{
    if (b->n < b->size)
        b->out[b->n] = (unsigned char)v;
    b->n++;
}

static void put(Bits *b, unsigned int count, unsigned int v)
{
    while (count--) {
        b->acc = b->acc << 1 | (v >> count & 1);
        if (++b->count == 8) {
            unsigned int byte = b->acc & 0xFF;

            if (b->zeros >= 2 && byte <= 3) {
                raw(b, 3);                      /* emulation prevention */
                b->zeros = 0;
            }
            raw(b, byte);
            b->zeros = byte ? 0 : b->zeros + 1;
            b->acc = b->count = 0;
        }
    }
}

static void ue(Bits *b, unsigned int v)
{
    unsigned int len = 0;

    while ((v + 1) >> (len + 1))
        len++;
    put(b, len, 0);
    put(b, len + 1, v + 1);
}

static void begin(Bits *b, unsigned int header)
{
    raw(b, 0);
    raw(b, 0);
    raw(b, 0);
    raw(b, 1);
    raw(b, header);
    b->zeros = b->acc = b->count = 0;
}

static void end(Bits *b)
{
    put(b, 1, 1);
    while (b->count)
        put(b, 1, 0);
}

unsigned int gray_max_bytes(unsigned int width, unsigned int height)
{
    /* no emulation prevention in the macroblocks: none of them is 0 */
    return ((width + 15) / 16) * ((height + 15) / 16) + 128;
}

unsigned int gray_headers(unsigned int width, unsigned int height, unsigned int profile_idc,
                          unsigned int level_idc, unsigned char *out, unsigned int size)
{
    unsigned int mbw = (width + 15) / 16, mbh = (height + 15) / 16;
    Bits b = { 0 };

    b.out = out;
    b.size = size;
    begin(&b, 0x67);
    put(&b, 8, profile_idc);
    put(&b, 8, profile_idc == 66 ? 0xC0 : profile_idc == 77 ? 0x40 : 0);
    put(&b, 8, level_idc);
    ue(&b, 0);                                  /* seq_parameter_set_id */
    if (profile_idc == 100) {
        ue(&b, 1);                              /* 4:2:0 */
        ue(&b, 0);                              /* 8 bits */
        ue(&b, 0);
        put(&b, 2, 0);                          /* no bypass, flat scaling */
    }
    ue(&b, 0);                                  /* frame_num: 4 bits */
    ue(&b, 0);                                  /* pic_order_cnt_type 0 */
    ue(&b, 0);                                  /* 4 bits */
    ue(&b, 1);                                  /* max_num_ref_frames */
    put(&b, 1, 0);
    ue(&b, mbw - 1);
    ue(&b, mbh - 1);
    put(&b, 2, 3);                              /* frame_mbs_only, direct_8x8 */
    if (mbw * 16 != width || mbh * 16 != height) {
        put(&b, 1, 1);
        ue(&b, 0);
        ue(&b, (mbw * 16 - width) / 2);
        ue(&b, 0);
        ue(&b, (mbh * 16 - height) / 2);
    } else {
        put(&b, 1, 0);
    }
    put(&b, 1, 1);                              /* VUI: only bitstream_restriction */
    put(&b, 8, 0);
    put(&b, 2, 3);
    ue(&b, 0);
    ue(&b, 0);
    ue(&b, 16);
    ue(&b, 16);
    ue(&b, 0);                                  /* no reordering */
    ue(&b, 1);
    end(&b);

    begin(&b, 0x68);
    ue(&b, 0);
    ue(&b, 0);
    put(&b, 2, 0);                              /* CAVLC */
    ue(&b, 0);
    ue(&b, 0);
    ue(&b, 0);
    put(&b, 3, 0);
    ue(&b, 0);                                  /* QP 26 */
    ue(&b, 0);
    ue(&b, 0);
    put(&b, 3, 0);
    end(&b);
    return b.n <= size ? b.n : 0;
}

static void slice(Bits *b, unsigned int n)
{
    begin(b, 0x65);
    ue(b, 0);                                   /* first_mb_in_slice */
    ue(b, 7);                                   /* I, the whole picture */
    ue(b, 0);
    put(b, 4, 0);                               /* frame_num */
    ue(b, n & 1);                               /* idr_pic_id */
    put(b, 4, 0);                               /* pic_order_cnt_lsb */
    put(b, 2, 0);
    ue(b, 0);                                   /* slice_qp_delta */
}

unsigned int gray_picture(unsigned int width, unsigned int height, unsigned int n,
                          unsigned char *out, unsigned int size)
{
    unsigned int mbs = ((width + 15) / 16) * ((height + 15) / 16);
    Bits b = { 0 };

    b.out = out;
    b.size = size;
    slice(&b, n);
    while (mbs--)
        put(&b, 8, 0x27);                       /* I_16x16_2_0_0, chroma DC, QP + 0, no coefficients */
    end(&b);
    return b.n <= size ? b.n : 0;
}

unsigned int pcm_picture(unsigned int width, unsigned int height, unsigned int n, const unsigned char *nv12,
                         unsigned int stride, unsigned char *out, unsigned int size)
{
    unsigned int mbw = (width + 15) / 16, mbh = (height + 15) / 16, mx, my, x, y, c;
    const unsigned char *chroma = nv12 + (unsigned long long)stride * height;
    Bits b = { 0 };

    b.out = out;
    b.size = size;
    slice(&b, n);
    for (my = 0; my < mbh; my++)
        for (mx = 0; mx < mbw; mx++) {
            ue(&b, 25);                         /* I_PCM */
            while (b.count)
                put(&b, 1, 0);
            /* past the right and bottom edge: the last sample again */
            for (y = 16 * my; y < 16 * my + 16; y++)
                for (x = 16 * mx; x < 16 * mx + 16; x++)
                    put(&b, 8, nv12[(unsigned long long)stride * (y < height ? y : height - 1) +
                                    (x < width ? x : width - 1)]);
            for (c = 0; c < 2; c++)
                for (y = 8 * my; y < 8 * my + 8; y++)
                    for (x = 8 * mx; x < 8 * mx + 8; x++)
                        put(&b, 8, chroma[(unsigned long long)stride * (y < height / 2 ? y : height / 2 - 1) +
                                          2 * (x < width / 2 ? x : width / 2 - 1) + c]);
        }
    end(&b);
    return b.n <= size ? b.n : 0;
}
