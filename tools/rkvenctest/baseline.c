/*
 * baseline - the H.264 builder against its state at the commit that passed
 * the board test (run.sh fetches it): every register image and every
 * parameter set must be the same
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include <stdio.h>
#include <string.h>

#include "../../drivers/video/rkvenc/lib/vepu580_h264.h"

/* The other one, renamed by run.sh */
extern const V580_Range old_ranges[V580_NUM_RANGES];
V580_Result old_build(const V580_H264Stream *s, const V580_H264Picture *p, V580_Image *image);
unsigned int old_headers(const V580_H264Stream *s, unsigned char *out, unsigned int size);
unsigned int old_recon_size(unsigned int width, unsigned int height);
unsigned int old_thumb_size(unsigned int width, unsigned int height);
unsigned int old_mb_bits(unsigned int width, unsigned int height, unsigned long long picture_bits);

static V580_Image a, b;

int main(void)
{
    static const unsigned int sides[] = { 62, 64, 66, 98, 144, 176, 180, 322, 480, 720, 1080, 1280, 1920, 2160, 3840, 4096,
                                          4098 };
    static const unsigned char profiles[] = { 66, 77, 100 };
    static const unsigned char levels[] = { 9, 10, 11, 20, 21, 30, 40, 62 };
    const unsigned int n = sizeof(sides) / sizeof(sides[0]);
    unsigned int i, j, k, bad, images = 0;
    unsigned char ha[64], hb[64];

    bad = memcmp(old_ranges, v580_ranges, sizeof(old_ranges)) != 0;
    for (i = 0; i < n; i++)
        for (j = 0; j < n; j++) {
            const unsigned int w = sides[i], h = sides[j];

            bad += old_recon_size(w, h) != v580_h264_recon_size(w, h);
            bad += old_thumb_size(w, h) != v580_h264_thumb_size(w, h);
            for (k = 0; k < 96; k++) {
                const unsigned long long target = (unsigned long long)w * h * (k % 7 + 1) / 5;
                V580_H264Stream s;
                V580_H264Picture p;

                memset(&s, 0, sizeof(s));
                memset(&p, 0, sizeof(p));
                s.width = w;
                s.height = h;
                s.profile_idc = profiles[k % 3];
                s.level_idc = levels[k / 3 % 8];
                s.cabac = s.profile_idc != 66;
                s.transform_8x8 = s.profile_idc == 100;
                s.pic_init_qp = (unsigned char)(k % 53);
                s.chroma_qp_offset = (signed char)(k % 25 - 12);
                s.log2_max_frame_num = s.log2_max_poc_lsb = 16;
                p.luma_stride = p.chroma_stride = (w + 15) & ~15u;
                p.luma = 0x10000000;
                p.chroma = p.luma + p.luma_stride * h;
                p.recon = 0x20000000;
                p.thumb = 0x30000000;
                p.bitstream = 0x40000000;
                p.bitstream_size = 0x200000;
                p.src_range = k % 5 != 0;
                p.still_tuning = k / 2 % 2;
                p.qp = (unsigned char)((i + 5 * j + 3 * k) % 52);
                if (k & 1) {
                    p.ref = 0x50000000;
                    p.ref_thumb = 0x60000000;
                    p.frame_num = (unsigned short)(k * 257);
                    p.poc_lsb = (unsigned short)(k * 514);
                } else {
                    p.idr_pic_id = (unsigned short)k;
                }
                if (k / 4 % 2) {
                    p.qp_range = (unsigned char)(k % 15 + 1);
                    p.qp_min = p.qp / 2;
                    p.qp_max = 51;
                    p.mb_bits_x16 = v580_h264_mb_bits_x16(w, h, target);
                    bad += p.mb_bits_x16 != old_mb_bits(w, h, target);
                }
                bad += old_build(&s, &p, &a) != v580_h264_build(&s, &p, &b);
                bad += memcmp(&a, &b, sizeof(a)) != 0;
                memset(ha, 0, sizeof(ha));
                memset(hb, 0, sizeof(hb));
                bad += old_headers(&s, ha, sizeof(ha)) != v580_h264_write_headers(&s, hb, sizeof(hb));
                bad += memcmp(ha, hb, sizeof(ha)) != 0;
                images++;
            }
        }
    printf("H.264 against the builder tested on the board: %u images, %u different\n", images, bad);
    return bad != 0;
}
