/*
 * fuzz_vdec.c - the register builders of the video decoders
 * (drivers/video/vdpu383/lib) with parameters of any value. They come from
 * the application, and in a browser from the page: whatever a builder
 * accepts, it wrote only its own auxiliary buffer, read only the stream it
 * was given (ASan), and gave the decoder a picture, references, tiles and a
 * stream that lie in the buffers made for them.
 *
 * Input: a byte choosing the builder, the DXVA picture parameters, for AV1
 * two tiles, then the bitstream.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */
#include "fuzz.h"
#include "../../drivers/video/vdpu383/lib/vdpu383_h264.h"
#include "../../drivers/video/vdpu383/lib/vdpu383_hevc.h"
#include "../../drivers/video/vdpu383/lib/vdpu383_vp9.h"
#include "../../drivers/video/vdpu383/lib/vdpu383_av1.h"
#include "../../drivers/video/vdpu383/lib/vdpu381_h264.h"
#include "../../drivers/video/vdpu383/lib/vdpu381_hevc.h"
#include "../../drivers/video/vdpu383/lib/vdpu381_vp9.h"
#include "../../drivers/video/vdpu383/lib/vpu981_av1.h"
#include "../../drivers/video/vdpu383/lib/vpu981_av1_regs.h"

#define W 512u                          /* the decoder's largest picture */
#define H 256u
#define SURF 0x20000000u                /* 128 surfaces of 1 MiB */
#define STRM 0x10000000u
#define AUX  0x11000000u
#define RCB  0x12000000u
#define NT   2u

static union {
    V383_DXVA_PicParams_H264 h264;
    V383_DXVA_PicParams_HEVC hevc;
    V383_DXVA_PicParams_VP9 vp9;
    V383_DXVA_PicParams_AV1 av1;
} pp;
static V383_Surface vs[128];
static V383_Av1Surface as[V383_AV1_MAX_SURFACES];
static V981_Av1Surface s9[V383_AV1_MAX_SURFACES];
static V383_HevcRpsTable rps;
static V383_RegFile rf;

static size_t pp_size(unsigned kind)
{
    static const size_t n[4] = { sizeof(pp.h264), sizeof(pp.hevc), sizeof(pp.vp9), sizeof(pp.av1) };

    return n[kind];
}

/* the picture at address a is one of the surfaces, whole */
static void surface(unsigned a, unsigned bytes)
{
    FUZZ_CHECK(a >= SURF && a < SURF + (128u << 20) && (a & 0xFFFFF) == 0 && bytes <= 0x100000 - 0x20000);
}

static void hevc_or_h264(unsigned kind, unsigned ip, const uint8_t *s, unsigned n)
{
    unsigned size = kind ? V383_HEVC_AUX_SIZE : V383_H264_AUX_SIZE, w, h, i, r0 = ip == 381 ? 164 : 170;
    uint8_t *a;
    int rc;

    if (kind) {
        if (v383_hevc_check_params(&pp.hevc))
            return;
        w = v383_hevc_width(&pp.hevc);
        h = v383_hevc_height(&pp.hevc);
    } else {
        w = (pp.h264.wFrameWidthInMbsMinus1 + 1u) * 16;
        h = (pp.h264.wFrameHeightInMbsMinus1 + 1u) * 16;
    }
    if (w > W || h > H)                 /* the caller's part (vdec.c) */
        return;
    a = malloc(size);
    if (!a)
        abort();
    if (kind) {
        V383_HevcInput in;

        memset(&in, 0, sizeof(in));
        in.pp = &pp.hevc;
        in.qm = NULL;
        in.stream_cpu = s; in.stream_dma = STRM; in.stream_len = n;
        in.aux_cpu = a; in.aux_dma = AUX; in.rcb_dma = RCB;
        in.surfaces = vs; in.num_surfaces = 128;
        in.hor_stride = W; in.ver_stride = H;
        in.rebuild_scratch = &rps;
        rc = ip == 381 ? v381_hevc_build(&in, &rf) : v383_hevc_build(&in, &rf);
    } else {
        V383_H264Input in;

        memset(&in, 0, sizeof(in));
        in.pp = &pp.h264;
        in.pps_id = V383_PPS_ID_FROM_STREAM;
        in.stream_cpu = s; in.stream_dma = STRM; in.stream_len = n;
        in.aux_cpu = a; in.aux_dma = AUX; in.rcb_dma = RCB;
        in.surfaces = vs; in.num_surfaces = 128;
        in.hor_stride = W; in.ver_stride = H;
        rc = ip == 381 ? v381_h264_build(&in, &rf) : v383_h264_build(&in, &rf);
    }
    free(a);
    if (rc)
        return;
    surface(rf.regs[ip == 381 ? 130 : 168], W * H * 3 / 2);
    for (i = 0; i < 16; i++)
        surface(rf.regs[r0 + i], W * H * 3 / 2);
}

static void vp9(unsigned ip, const uint8_t *s, unsigned n)
{
    static V383_Vp9State s3;
    static V381_Vp9State s1;
    static uint8_t *a3, *a1;            /* the tables stay from frame to frame */
    unsigned i;

    if (pp.vp9.width > W || pp.vp9.height > H || pp.vp9.BitDepthMinus8Luma)
        return;
    if (!a3) {
        a3 = calloc(1, V383_VP9_AUX_SIZE);
        a1 = calloc(1, V381_VP9_AUX_SIZE);
        if (!a3 || !a1)
            abort();
        v383_vp9_reset(&s3);
        v381_vp9_reset(&s1);
    }
    if (ip == 381) {
        V381_Vp9Input in;

        memset(&in, 0, sizeof(in));
        in.pp = &pp.vp9; in.state = &s1;
        in.stream_cpu = s; in.stream_dma = STRM; in.stream_len = n;
        in.aux_cpu = a1; in.aux_dma = AUX; in.rcb_dma = RCB;
        in.colmv_dma[0] = in.colmv_dma[1] = RCB;
        in.surfaces = vs; in.num_surfaces = 128;
        in.hor_stride = W; in.ver_stride = H;
        if (v381_vp9_build(&in, &rf))
            return;
        surface(rf.regs[130], W * H * 3 / 2);
        for (i = 0; i < 3; i++) {
            surface(rf.regs[164 + i], W * H * 3 / 2);
            FUZZ_CHECK(rf.regs[106 + 2 * i] <= W && rf.regs[107 + 2 * i] <= H);
        }
    } else {
        V383_Vp9Input in;

        memset(&in, 0, sizeof(in));
        in.pp = &pp.vp9; in.state = &s3;
        in.stream_dma = STRM; in.stream_len = n;
        in.aux_cpu = a3; in.aux_dma = AUX; in.rcb_dma = RCB;
        in.colmv_dma[0] = in.colmv_dma[1] = RCB;
        in.surfaces = vs; in.num_surfaces = 128;
        in.hor_stride = W; in.ver_stride = H;
        if (v383_vp9_build(&in, &rf))
            return;
        surface(rf.regs[168], W * H * 3 / 2);
        for (i = 0; i < 3; i++)
            surface(rf.regs[170 + i], W * H * 3 / 2);
    }
    FUZZ_CHECK((unsigned)pp.vp9.uncompressed_header_size_byte_aligned + pp.vp9.first_partition_size <= n);
}

static void av1(unsigned ip, const uint8_t *s, unsigned n)
{
    static V383_Av1State s3;
    static V981_Av1State s9s;
    static uint8_t *a3, *a9;
    unsigned size9 = v981_av1_aux_size(W, H, 8), i;
    V383_DXVA_Tile_AV1 t[NT];

    if (n < sizeof(t) || pp.av1.width > W || pp.av1.height > H || pp.av1.bitdepth != 8)
        return;
    memcpy(t, s, sizeof(t));
    n -= sizeof(t);
    if (!a3) {
        a3 = calloc(1, v383_av1_aux_size(W, H));
        a9 = calloc(1, size9);
        if (!a3 || !a9)
            abort();
        v383_av1_reset(&s3);
        v981_av1_reset(&s9s);
    }
    if (ip == 981) {
        const uint8_t *e = a9 + V981_AUX_TILE_INFO;
        V981_Av1Input in;

        memset(&in, 0, sizeof(in));
        in.pp = &pp.av1; in.tiles = t; in.num_tiles = NT; in.state = &s9s;
        in.stream_dma = STRM; in.stream_len = n; in.stream_buf_len = n + 4096;
        in.error_resilient = -1;
        in.aux_cpu = a9; in.aux_dma = AUX; in.aux_size = size9;
        in.surfaces = s9; in.num_surfaces = V383_AV1_MAX_SURFACES;
        in.pic_width = W; in.pic_height = H; in.out_stride = W;
        if (v981_av1_build(&in, &rf))
            return;
        surface(rf.regs[AV1_TILE_OUT_LU], v981_av1_ref_size(W, H, 8));
        for (i = 0; i < (unsigned)pp.av1.tiles.cols * pp.av1.tiles.rows; i++, e += 16) {
            uint32_t off = rf.regs[AV1_INPUT_STREAM] - STRM, b, c;

            memcpy(&b, e + 8, 4);
            memcpy(&c, e + 12, 4);
            FUZZ_CHECK(e[0] && e[4] && c > b && (uint64_t)off + c <= n);
        }
    } else {
        V383_Av1Input in;

        memset(&in, 0, sizeof(in));
        in.pp = &pp.av1; in.state = &s3;
        in.stream_dma = STRM; in.stream_len = n;
        in.aux_cpu = a3; in.aux_dma = AUX; in.rcb_dma = RCB;
        in.surfaces = as; in.num_surfaces = V383_AV1_MAX_SURFACES;
        in.hor_stride = W; in.ver_stride = H;
        if (v383_av1_build(&in, &rf))
            return;
        surface(rf.regs[168], W * H * 3 / 2);
    }
    FUZZ_CHECK(pp.av1.tiles.context_update_id < pp.av1.tiles.cols * pp.av1.tiles.rows);
}

int LLVMFuzzerTestOneInput(const uint8_t *in, size_t size)
{
    unsigned kind, second, i;

    if (!vs[0].dma)
        for (i = 0; i < 128; i++) {
            vs[i].dma = SURF + (i << 20);
            vs[i].colmv_dma = vs[i].dma + 0xE0000;
            if (i < V383_AV1_MAX_SURFACES) {
                as[i].dma = s9[i].ref_dma = vs[i].dma;
                as[i].colmv_dma = as[i].cdf_dma = vs[i].colmv_dma;
                s9[i].out_luma_dma = s9[i].out_chroma_dma = RCB;
            }
        }
    if (size < 1 || size - 1 < pp_size(in[0] % 4))
        return 0;
    kind = in[0] % 4;
    second = in[0] >> 2 & 1;
    memcpy(&pp, in + 1, pp_size(kind));
    in += 1 + pp_size(kind);
    size -= 1 + pp_size(kind);
    if (kind < 2)
        hevc_or_h264(kind, second ? 381 : 383, in, (unsigned)size);
    else if (kind == 2)
        vp9(second ? 381 : 383, in, (unsigned)size);
    else
        av1(second ? 981 : 383, in, (unsigned)size);
    return 0;
}

/* A plain picture of each kind, that its builder takes. */
size_t FuzzSeed(unsigned i, uint8_t *o, size_t cap)
{
    unsigned kind = i % 4, k, n;
    uint8_t *s;

    if (i >= 8)
        return 0;
    memset(&pp, 0, sizeof(pp));
    memset(o, 0, cap < 2048 ? cap : 2048);
    n = 64;
    if (kind == 0) {
        pp.h264.wFrameWidthInMbsMinus1 = 19;
        pp.h264.wFrameHeightInMbsMinus1 = 14;
        V383_PP_SET(&pp.h264, V383_PP_CHROMA_FORMAT_IDC, 2, 1);
        V383_PP_SET(&pp.h264, V383_PP_FRAME_MBS_ONLY, 1, 1);
        pp.h264.num_ref_frames = 4;
        for (k = 0; k < 16; k++)
            pp.h264.RefFrameList[k].bPicEntry = k < 2 ? (uint8_t)(k + 1) : 0xFF;
        pp.h264.UsedForReferenceFlags = 0xF;
    } else if (kind == 1) {
        pp.hevc.PicWidthInMinCbsY = 40;
        pp.hevc.PicHeightInMinCbsY = 30;
        pp.hevc.wFormatAndSequenceInfoFlags = 1 | 4 << 9;
        pp.hevc.log2_diff_max_min_luma_coding_block_size = 3;
        pp.hevc.log2_diff_max_min_transform_block_size = 3;
        pp.hevc.num_short_term_ref_pic_sets = 1;
        pp.hevc.CurrPicOrderCntVal = 4;
        memset(pp.hevc.RefPicList, 0xFF, sizeof(pp.hevc.RefPicList));
        memset(pp.hevc.RefPicSetStCurrBefore, 0xFF, 24);
        pp.hevc.RefPicList[0].bPicEntry = 1;
        pp.hevc.PicOrderCntValList[0] = 3;
        pp.hevc.RefPicSetStCurrBefore[0] = 0;
    } else if (kind == 2) {
        pp.vp9.wFormatAndPictureInfoFlags = 1 << 0 | 1 << 1 | 1 << 3 | 1 << 4;
        pp.vp9.width = 320;
        pp.vp9.height = 240;
        for (k = 0; k < 8; k++) {
            pp.vp9.ref_frame_map[k].bPicEntry = (uint8_t)(k + 1);
            pp.vp9.ref_frame_coded_width[k] = 320;
            pp.vp9.ref_frame_coded_height[k] = 240;
        }
        for (k = 0; k < 3; k++)
            pp.vp9.frame_refs[k].bPicEntry = (uint8_t)(k + 1);
        pp.vp9.base_qindex = 60;
        pp.vp9.uncompressed_header_size_byte_aligned = 16;
        pp.vp9.first_partition_size = 24;
    } else {
        pp.av1.width = pp.av1.max_width = 320;
        pp.av1.height = pp.av1.max_height = 240;
        pp.av1.superres_denom = 8;
        pp.av1.bitdepth = 8;
        pp.av1.tiles.cols = 2;
        pp.av1.tiles.rows = 1;
        pp.av1.tiles.widths[0] = 3;
        pp.av1.tiles.widths[1] = 2;
        pp.av1.tiles.heights[0] = 4;
        pp.av1.FormatAndPictureInfoFlags = V383_AV1_INTER_FRAME | 1 << 2 | 1 << 4 | 1 << 5;
        pp.av1.order_hint = 5;
        pp.av1.order_hint_bits = 7;
        for (k = 0; k < 8; k++)
            pp.av1.RefFrameMapTextureIndex[k] = (uint8_t)k;
        for (k = 0; k < 7; k++)
            pp.av1.frame_refs[k].Index = (uint8_t)(k + 1);
    }
    o[0] = (uint8_t)(kind | (i >= 4) << 2);
    memcpy(o + 1, &pp, pp_size(kind));
    s = o + 1 + pp_size(kind);
    if (kind == 0) {                    /* first_mb 0, slice_type 0, pps 0 */
        s[2] = 1; s[3] = 0x41; s[4] = 0xE0;
    } else if (kind == 1) {             /* TRAIL_R, first slice, pps 0, type P, POC lsb 4, the SPS's set */
        s[2] = 1; s[3] = 0x02; s[4] = 0x01; s[5] = 0xD0; s[6] = 0x04; s[7] = 0xC0;
    } else if (kind == 3) {
        V383_DXVA_Tile_AV1 t[NT];

        memset(t, 0, sizeof(t));
        t[0].DataSize = 20;
        t[1].DataOffset = 24;
        t[1].DataSize = 40;
        t[1].column = 1;
        memcpy(s, t, sizeof(t));
        n += sizeof(t);
    }
    return 1 + pp_size(kind) + n;
}
