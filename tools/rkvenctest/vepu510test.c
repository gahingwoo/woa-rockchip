/*
 * vepu510test - the RK3576 encoder's register images against the ones traced
 * on a board (vepu510_capture.h), register by register
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include <stdio.h>
#include <string.h>

#include "../../drivers/video/rkvenc/lib/vepu510_h264.h"
#include "vepu510_capture.h"

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

static unsigned int checks, failed;
#define CHECK(c, ...) do { checks++; if (!(c)) { failed++; printf("FAIL %d: ", __LINE__); printf(__VA_ARGS__); puts(""); } } while (0)

static V580_Image im, want;
static unsigned char written[V580_IMAGE_BYTES];

static unsigned int reg(unsigned int offset) { return im.w[offset / 4]; }

/* Registers that belong to whoever starts the core (driver.c) */
static int starts(unsigned int o)
{
    return o < 0x30 || (o >= 0x38 && o < 0x54) || o == 0x74;
}

static V580_H264Stream stream(unsigned int w, unsigned int h)
{
    V580_H264Stream s;

    memset(&s, 0, sizeof(s));
    s.width = w;
    s.height = h;
    s.profile_idc = V580_PROFILE_HIGH;
    s.level_idc = 40;
    s.cabac = 1;
    s.transform_8x8 = 1;
    s.pic_init_qp = 26;
    s.chroma_qp_offset = -6;
    s.log2_max_frame_num = 16;
    s.log2_max_poc_lsb = 16;
    return s;
}

/* The buffers of the traces, but for the smear map and the motion
 * information, which have their own there and are behind the thumbnail here. */
static V580_H264Picture picture(unsigned int n, unsigned int mb_bits)
{
    static const unsigned int recon[3] = { 0xFFFE0000u, 0xFFFA0000u, 0xFFFE0000u };
    static const unsigned int thumb[3] = { 0xFFFDE000u, 0xFFF9E000u, 0xFFFDE000u };
    V580_H264Picture p;

    memset(&p, 0, sizeof(p));
    p.luma = 0xFFFF0000u;
    p.chroma = 0xFFFF0000u + 176 * 144;
    p.luma_stride = p.chroma_stride = 176;
    p.recon = recon[n];
    p.thumb = thumb[n];
    if (n) {
        p.ref = recon[n - 1];
        p.ref_thumb = thumb[n - 1];
        p.frame_num = (unsigned short)n;
        p.poc_lsb = (unsigned short)(2 * n);
    }
    p.bitstream = 0xFFFC0000u;
    p.bitstream_size = 0xD800;
    p.src_range = 1;
    p.qp = n ? 26 : 25;
    p.qp_range = n ? 2 : 1;
    p.qp_min = 10;
    p.qp_max = 51;
    p.mb_bits_x16 = mb_bits;
    return p;
}

static void against(const char *name, const Reg *diff, size_t count, unsigned int n, unsigned int mb_bits)
{
    V580_H264Stream s = stream(176, 144);
    V580_H264Picture p = picture(n, mb_bits);
    unsigned int o, equal = 0;
    size_t i, k;

    memset(&want, 0, sizeof(want));
    for (i = 0; i < COUNT(drawn_i); i++)
        want.w[drawn_i[i].offset / 4] = drawn_i[i].value;
    for (i = 0; i < count; i++)
        want.w[diff[i].offset / 4] = diff[i].value;
    want.w[V510_REG_ENC_PIC / 4] &= ~V510_ENC_PIC_SLEN_FIFO;    /* set at the start */
    want.w[V510_REG_ENC_ID / 4] = 0;                            /* as is this */

    CHECK(v510_h264_build(&s, &p, &im) == V580_OK, "%s: build", name);
    for (i = 0; i < COUNT(vepu510_written); i++)
        for (k = 0; k < vepu510_written[i].words; k++) {
            o = vepu510_written[i].offset + 4 * (unsigned int)k;
            if (starts(o) || o >= V580_IMAGE_BYTES || o == 0x2AC || o == 0x2E0 || o == 0x2E4)
                continue;
            CHECK(im.w[o / 4] == want.w[o / 4], "%s: 0x%04X is 0x%08X, traced 0x%08X", name, o, im.w[o / 4], want.w[o / 4]);
            equal++;
        }
    /* The smear map moves with the reconstruction in the trace too. */
    CHECK(reg(0x2E4) - p.thumb == reg(0x2E0) - (n ? p.ref_thumb : p.thumb), "%s: smear map", name);
    printf("%s: %u registers compared\n", name, equal);
}

/* The ranges cover what the vendor writes, and nothing the start owns. */
static void ranges(void)
{
    size_t i, k;
    unsigned int o;

    for (i = 0; i < V510_NUM_RANGES; i++)
        for (k = 0; k < v510_ranges[i].words; k++) {
            o = v510_ranges[i].offset + 4 * (unsigned int)k;
            CHECK(o < V580_IMAGE_BYTES && !written[o] && !starts(o), "range has 0x%X", o);
            written[o] = 1;
        }
    for (i = 0; i < COUNT(vepu510_written); i++)
        for (k = 0; k < vepu510_written[i].words; k++) {
            o = vepu510_written[i].offset + 4 * (unsigned int)k;
            CHECK(starts(o) || written[o], "0x%X is not in a range", o);
        }
}

/* Every address the core gets lies in the buffer it belongs to, at every
 * size, and nothing is set outside the ranges. */
static void sizes(void)
{
    static const unsigned int side[] = { 64, 66, 176, 144, 240, 320, 640, 720, 1080, 1088, 1280, 1920, 2160, 3840, 4096 };
    size_t a, b;
    unsigned int inter, o;

    for (a = 0; a < COUNT(side); a++)
        for (b = 0; b < COUNT(side); b++)
            for (inter = 0; inter < 2; inter++) {
                V580_H264Stream s = stream(side[a], side[b]);
                V580_H264Picture p;
                unsigned int w = (side[a] + 15) & ~15u, h = (side[b] + 15) & ~15u;
                unsigned int w64 = (side[a] + 63) & ~63u;
                unsigned int body = w64 * (h + 16) * 3 / 2, head = (w64 * (h + 16) / 64 + 8191) & ~8191u;
                unsigned int recon = v580_h264_recon_size(side[a], side[b]);
                unsigned int thumb = v510_h264_thumb_size(side[a], side[b]);
                unsigned int own = v580_h264_thumb_size(side[a], side[b]);
                unsigned int smear = ((w64 / 64 + 15) & ~15u) * (((h + 16) / 16 + 15) & ~15u);
                unsigned int motion = w64 / 64 * (h / 16) * 16;

                memset(&p, 0, sizeof(p));
                p.luma = 0x10000000;
                p.luma_stride = p.chroma_stride = w;
                p.chroma = p.luma + w * side[b];
                p.recon = 0x20000000;
                p.thumb = 0x30000000;
                p.bitstream = 0x40000000;
                p.bitstream_size = 0x400000;
                p.qp = 30;
                if (inter) {
                    p.ref = 0x50000000;
                    p.ref_thumb = 0x60000000;
                    p.frame_num = 7;
                    p.poc_lsb = 14;
                }
                CHECK(v510_h264_build(&s, &p, &im) == V580_OK, "%ux%u", side[a], side[b]);
                CHECK(reg(0x28C) == p.recon && reg(0x290) == p.recon + head && head + body <= recon, "recon %ux%u", side[a], side[b]);
                CHECK(reg(0x2A4) == p.thumb && reg(0x2E4) >= p.thumb + own && reg(0x2AC) >= reg(0x2E4) + smear &&
                      reg(0x2AC) + 2 * motion <= p.thumb + thumb, "thumb %ux%u", side[a], side[b]);
                CHECK(!((reg(0x2E4) | reg(0x2AC)) & 0xFFF), "alignment %ux%u", side[a], side[b]);
                CHECK(reg(0x294) == (inter ? p.ref : p.recon) && reg(0x2A8) == (inter ? p.ref_thumb : p.thumb), "reference");
                CHECK(reg(0x2B0) == 0x403FFFFF, "end of the bitstream");
                /* A fixed QP: limits closed, rate control on (0 stalls the core) */
                CHECK(reg(0x354) == (30u << 20 | 30u << 26) && (reg(0x350) & 3) == 3 && reg(0x358) && reg(0x1010), "fixed QP");
                for (o = 0; o < V580_IMAGE_BYTES; o += 4)
                    CHECK(!reg(o) || written[o], "0x%X set outside the ranges", o);
            }
}

static void refusals(void)
{
    V580_H264Stream s = stream(176, 144);
    V580_H264Picture p = picture(1, 0x1FA);

    s.level_idc = 20;
    CHECK(v510_h264_build(&s, &p, &im) == V580_BAD_STREAM && !reg(0x300), "level 2.0");
    s.level_idc = 40;
    s.width = 4098;
    CHECK(v510_h264_build(&s, &p, &im) == V580_BAD_SIZE, "too wide");
    CHECK(v510_h264_thumb_size(4098, 144) == 0, "too wide");
    s.width = 176;
    p.ref = p.recon;
    CHECK(v510_h264_build(&s, &p, &im) == V580_BAD_REFERENCE, "own buffer as the reference");
    p = picture(1, 0x1FA);
    /* room for the VEPU580's copy, but not for what this core puts behind it */
    p.thumb = 0u - v580_h264_thumb_size(176, 144);
    CHECK(v510_h264_build(&s, &p, &im) == V580_BAD_BUFFER, "past 4 GiB");
}

int main(void)
{
    ranges();
    against("drawn I", drawn_i, 0, 0, 0x127A);
    against("drawn P1", drawn_p1, COUNT(drawn_p1), 1, 0x1FA);
    against("drawn P2", drawn_p2, COUNT(drawn_p2), 2, 0x1F5);
    against("photo P1", photo_p1, COUNT(photo_p1), 1, 0x1E2);
    against("photo P2", photo_p2, COUNT(photo_p2), 2, 0x1DB);
    sizes();
    refusals();
    printf("vepu510test: %u checks, %u failed\n", checks, failed);
    return failed != 0;
}
