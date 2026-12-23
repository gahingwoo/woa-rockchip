/*
 * vepu580_hevc.c - see vepu580_hevc.h
 *
 * Copyright (c) 2026 Arun Iyengar <aiyengar1990@gmail.com> (register
 * layout and values)
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "vepu580_hevc.h"
#include "vepu580_priv.h"

/* Preselection of intra directions, by edge class and by edge strength */
#define PRE_INTRA_CLA(n, half)  (0x1B00 + 8 * (n) + 4 * (half))
#define I16_SOBEL_T             0x1C00
#define I16_SOBEL_A(n)          (0x1C04 + 4 * (n))
#define I16_SOBEL_C(n)          (0x1C20 + 4 * (n))
#define I16_SOBEL_D(n)          (0x1C28 + 4 * (n))
#define I16_SOBEL_E(n)          (0x1C3C + 8 * (n))
#define I32_SOBEL_T(n)          (0x1C84 + 4 * (n))
#define I32_SOBEL_A             0x1C90
#define I32_SOBEL_C             0x1CA0
#define I32_SOBEL_E(n)          (0x1CB0 + 8 * (n))
/* Mode decision, ten words for each CU size and kind of block */
#define RDO_B64_INTER           0x2004
#define RDO_B64_SKIP            0x202C
#define RDO_B32_INTRA           0x2054
#define RDO_B32_INTER           0x207C
#define RDO_B32_SKIP            0x20A4
#define RDO_B16_INTRA           0x20CC
#define RDO_B16_INTER           0x20F4
#define RDO_B16_SKIP            0x211C
#define RDO_B8_INTRA            0x2144
#define RDO_B8_INTER            0x216C
#define RDO_B8_SKIP             0x2194
#define RDO_SEGMENT_B64(n)      (0x21BC + 4 * (n))
#define RDO_SEGMENT_B32(n)      (0x21C4 + 4 * (n))
#define RDO_SEGMENT_MULTI       0x21CC
#define RDO_B16_SMEAR(n)        (0x21D0 + 4 * (n))
#define PREINTRA_B32_THD        0x21D8
#define PREINTRA_B32_WGT        0x21DC
#define PREINTRA_B16_THD        0x21E0
#define PREINTRA_B16_WGT        0x21E4

#define NAL_TRAIL_R             1
#define NAL_IDR_W_RADL          19
#define NAL_VPS                 32
#define NAL_SPS                 33
#define NAL_PPS                 34

#define LOG2_MAX_POC_LSB        16
#define QP_DELTA_DEPTH          2           /* the QP may change every 16x16 */
#define MAX_MERGE_CAND          2           /* what Rockchip's library uses; the field holds 1 to 3 */

const V580_Range v580_hevc_ranges[V580_HEVC_NUM_RANGES] = {
    { 0x0030, 2 },
    { 0x0054, 2 },
    { 0x0280, (0x03F8 - 0x0280) / 4 },
    { 0x1000, (0x10E4 - 0x1000) / 4 },
    { 0x1700, (0x19D0 - 0x1700) / 4 },
    { 0x1B00, (0x1CD8 - 0x1B00) / 4 },
    { 0x2000, (0x21E8 - 0x2000) / 4 },
    { 0x2200, (V580_IMAGE_BYTES - 0x2200) / 4 },
};

/* --------------------------------------------------------------- sizes */

static u32 ctu_cols(u32 width)
{
    return align_up(width, 64) / 64;
}

static u32 ctu_rows(u32 height)
{
    return align_up(height, 64) / 64;
}

/* The core needs one row of CTUs more than the picture has. */
static u32 buffer_ctus(u32 width, u32 height)
{
    return ctu_cols(width) * (ctu_rows(height) + 1);
}

static u32 recon_header_size(u32 width, u32 height)
{
    return align_up(buffer_ctus(width, height) * 64, 8192);
}

unsigned int v580_hevc_recon_size(unsigned int width, unsigned int height)
{
    if (!size_ok(width, height))
        return 0;
    return recon_header_size(width, height) + buffer_ctus(width, height) * (64 * 64 * 3 / 2);
}

/* Where the motion vectors start in the thumb buffer */
static u32 motion_offset(u32 width, u32 height)
{
    return align_up(buffer_ctus(width, height) * 256, 4096);
}

unsigned int v580_hevc_thumb_size(unsigned int width, unsigned int height)
{
    if (!size_ok(width, height))
        return 0;
    return motion_offset(width, height) + align_up(buffer_ctus(width, height) * 96, 4096);
}

unsigned int v580_hevc_qp_blocks(unsigned int width, unsigned int height)
{
    /* only blocks inside the picture count, not the rest of the last CTUs */
    return size_ok(width, height) ? align_up(width, 8) / 8 * (align_up(height, 8) / 8) : 0;
}

unsigned int v580_hevc_ctu_bits_x16(unsigned int width, unsigned int height,
                                    unsigned long long picture_bits)
{
    u64 v;

    if (!size_ok(width, height))
        return 0;
    if (picture_bits >> 40)
        return 0x50000;
    v = (picture_bits << 4) / (ctu_cols(width) * ctu_rows(height));
    return v >= 0x100000 ? 0x50000 : (u32)v;    /* as v580_h264_mb_bits_x16() */
}

/* -------------------------------------------------------------- checks */

static int stream_ok(const V580_HevcStream *s)
{
    return s->level_idc >= 10 && s->level_idc <= 62 && s->pic_init_qp <= 51;
}

static V580_Result check(const V580_HevcStream *s, const V580_HevcPicture *p)
{
    u32 recon, thumb;

    if (!size_ok(s->width, s->height))
        return V580_BAD_SIZE;
    if (!stream_ok(s) || s->pcm)
        return V580_BAD_STREAM;
    if (p->luma_stride < s->width || p->luma_stride > 0xFFFF ||
        p->chroma_stride < s->width || p->chroma_stride > 0xFFFF ||
        !buffer_ok(p->luma, p->luma_stride * s->height, 16) ||
        !buffer_ok(p->chroma, p->chroma_stride * (s->height / 2), 16))
        return V580_BAD_SOURCE;
    recon = v580_hevc_recon_size(s->width, s->height);
    thumb = v580_hevc_thumb_size(s->width, s->height);
    if (!buffer_ok(p->recon, recon, 4096) || !buffer_ok(p->thumb, thumb, 4096) ||
        !buffer_ok(p->bitstream, p->bitstream_size, 4096) ||
        p->bitstream_size < 4096 || p->header_bytes > p->bitstream_size - 4096)
        return V580_BAD_BUFFER;
    if (p->ref || p->ref_thumb) {
        if (!buffer_ok(p->ref, recon, 4096) || !buffer_ok(p->ref_thumb, thumb, 4096) ||
            p->ref == p->recon || p->ref_thumb == p->thumb)
            return V580_BAD_REFERENCE;
    } else if (p->poc_lsb) {
        return V580_BAD_REFERENCE;
    }
    if (p->qp > 51)
        return V580_BAD_QP;
    if (p->qp_range &&
        (p->qp_range > 15 || p->qp_max > 51 || p->qp_min > p->qp || p->qp > p->qp_max ||
         !p->ctu_bits_x16 || p->ctu_bits_x16 > 0xFFFFF))
        return V580_BAD_QP;
    return V580_OK;
}

/* ------------------------------------------------------ picture set-up */

static void setup_picture(const V580_HevcStream *s, const V580_HevcPicture *p, V580_Image *im)
{
    /* the smallest coding block is 8x8 */
    u32 wa = align_up(s->width, 8), ha = align_up(s->height, 8);
    u32 header = recon_header_size(s->width, s->height), motion = motion_offset(s->width, s->height);

    put(im, DTRNS_MAP, 7u << 12 | 1u << 27);
    put(im, DTRNS_CFG, p->ref ? 1u << 7 : 0);           /* reads of the downscaled reference */
    put(im, FUNC_EN, 7);

    put(im, ENC_RSL, (wa / 8 - 1) | (ha / 8 - 1) << 16);
    put(im, SRC_FILL, (wa - s->width) | (ha - s->height) << 16);
    put(im, SRC_FMT, 6u << 2 | (p->src_range ? 1u << 6 : 0) | 1u << 7);
    put(im, SRC_PROC, 1u << 29);                        /* txa_en, not explained anywhere */
    put(im, ADR_SRC0, p->luma);
    put(im, ADR_SRC1, p->chroma);
    put(im, SRC_STRD0, p->luma_stride);
    put(im, SRC_STRD1, p->chroma_stride);

    put(im, RFPW_H_ADDR, p->recon);
    put(im, RFPW_B_ADDR, p->recon + header);
    put(im, DSPW_ADDR, p->thumb);
    put(im, CMVW_ADDR, p->thumb + motion);
    if (p->ref) {
        put(im, RFPR_H_ADDR, p->ref);
        put(im, RFPR_B_ADDR, p->ref + header);
        put(im, DSPR_ADDR, p->ref_thumb);
        if (s->tmvp)
            put(im, CMVR_ADDR, p->ref_thumb + motion);
    }

    put(im, BSBB_ADDR, p->bitstream);
    put(im, BSBT_ADDR, (p->bitstream + p->bitstream_size - 1) & ~127u);     /* as for H.264 */
    put(im, BSBR_ADDR, p->bitstream);
    put(im, ADR_BSBS, p->bitstream + p->header_bytes);
}

/* The core writes the NAL header and the slice header from these.
 * v580_hevc_write_headers() has to describe the same stream. */
static void setup_syntax(const V580_HevcStream *s, const V580_HevcPicture *p, V580_Image *im)
{
    u32 inter = p->ref != 0, ctus = ctu_cols(s->width) * ctu_rows(s->height), log2 = 0;

    while (1u << log2 < ctus)
        log2++;
    /* HEVC, used as a reference, start code; NumPicTotalCurr; CTU address bits */
    put(im, ENC_PIC, 1 | 1u << 2 | 1u << 4 | (u32)p->qp << 8 | inter << 14 | log2 << 19);
    put(im, SYNT_NAL, inter ? NAL_TRAIL_R : NAL_IDR_W_RADL);
    put(im, SYNT_SPS, (s->sao ? 1u : 0) | (s->tmvp ? 1u << 15 : 0) | (LOG2_MAX_POC_LSB - 4u) << 16 |
                      1u << 20);                        /* strong intra smoothing */
    put(im, SYNT_PPS, (u32)s->pic_init_qp << 7 | 1u << 13 | (u32)QP_DELTA_DEPTH << 19);
    put(im, SYNT_SLI0, 1u << 2 | 1u << 3 |              /* merge from above and left */
                       (s->sao ? 3u << 11 : 0) |        /* chroma, luma */
                       (inter && s->tmvp ? 1u << 13 : 0) | 1u << 14 | (inter ? 1u : 2u) << 15);
    put(im, SYNT_SLI1, (u32)p->qp << 16 | (u32)MAX_MERGE_CAND << 22 | 1u << 26);
    put(im, SYNT_SLI2, p->poc_lsb);
    /* the reference picture set, in the slice header: the picture before */
    if (inter)
        put(im, SYNT_REFM1, 1 | 1u << 5);

    /* chroma special candidates, inter 0x6DB, intra 0xF, chroma cost weights */
    put(im, RDO_CFG, 1u << 2 | 0x6DBu << 3 | 0xFu << 19 | 1u << 23);
}

/* -------------------------------------------------------- motion search */

static void setup_motion(const V580_HevcStream *s, const V580_HevcPicture *p, V580_Image *im)
{
    const u32 cache_max = 2464;
    u32 width_mbs = align_up(s->width, 16) / 16, cols = ctu_cols(s->width);
    u32 ctu_h = align_up(s->height, 64);
    u32 range_x = 11, range_y = 7;          /* 16 pixels: 4 of the downscaled copy */
    u32 px, py, cur_w, rows, rows_max, a, b, l2;
    u32 vectors = p->ref && s->tmvp;

    if (range_x * 2 > (width_mbs * 2 + 1) / 2)
        range_x = (width_mbs * 2 + 1) / 4;
    if (range_y > ctu_h / 128 * 4)
        range_y = ctu_h / 128 * 4;

    put(im, ME_RNGE, range_x | range_y << 4 | 7u << 8 | 5u << 11 | 1u << 16);
    /* store the motion vectors for the next picture, load those of the last */
    put(im, ME_CFG, 5 | 5u << 8 | 2u << 18 | vectors << 20 | (vectors && !p->ref_intra ? 1u << 21 : 0));

    /* As for H.264, but in groups of four rows */
    px = 4 * range_x;
    py = 4 * range_y;
    cur_w = min_u((align_up(px, 16) - px + 2 * px + 15) / 16 + 1, cols);
    rows = (align_up(py, 4) - py + 2 * py + 3) / 4 + 4;
    rows_max = align_up(rows, 4);
    a = 4;
    b = rows;
    while (a < rows_max && cache_max > (a - 4) * cols * 4 + b * 4 * cur_w) {
        a += 4;
        b = b > 8 ? b - 4 : 4;
    }
    if (rows == 4) {
        a += 4;
        b = 0;
    }
    if (cache_max < (a - 4) * cols * 4 + b * 4 * cur_w)
        a -= 4;
    l2 = cols <= 8 ? 0 : cols <= 16 ? 1 : cols <= 32 ? 2 : 3;   /* 32x512 to 4x4096 */
    put(im, ME_CACH, ((a - 4) / 4 * cols + cur_w) | a << 11 | l2 << 16 | cols << 18);
}

/* -------------------------------------------------------------- tuning */

/* These double every 3 or 6 QP; the table starts at QP first. */
static u32 lambda(const u32 *base, u32 period, u32 first, u32 qp)
{
    u32 v = base[qp % period], up = qp / period, down = first / period;

    return up >= down ? v << (up - down) : (v + (1u << (down - up - 1))) >> (down - up);
}

static const u32 lambda_intra[3] = { 0x48F5C3, 0x5BEC81, 0x73D119 };                /* from QP 48 */
static const u32 lambda_inter[3] = { 112, 137, 176 };                               /* from QP 0 */
static const u32 lambda_satd[6] = { 0xC147, 0xD8F2, 0xF383, 0x11155, 0x132CE, 0x15861 };    /* from QP 42 */

static const signed char aq_step[16] = {
    -8, -7, -6, -5, -4, -3, -2, -1, 0, 1, 2, 3, 5, 7, 8, 9,
};

/* The intra directions to try, for each class of edges */
static const unsigned char pre_intra[9][10] = {
    { 10, 11, 12, 13, 14,  9, 15,  8, 16,  7 },
    { 10,  9,  8,  7,  6, 11,  5, 12,  4, 13 },
    { 18, 17, 16, 15, 14, 19, 13, 20, 12, 21 },
    { 18, 19, 20, 21, 22, 17, 23, 16, 24, 15 },
    { 25, 26, 24, 23, 22, 27, 21, 28, 20, 29 },
    { 27, 26, 28, 29, 30, 25, 31, 24, 32, 23 },
    { 34, 33, 32, 31, 30,  2, 29,  3, 28,  4 },
    { 34,  2,  3,  4,  5, 33,  6, 32,  7, 31 },
    { 10, 26, 18, 34,  6, 14, 22, 30,  2, 24 },
};

/* n values of six bits */
static u32 same6(u32 v, u32 n)
{
    u32 r = 0;

    while (n--)
        r = r << 6 | v;
    return r;
}

/* Thresholds of the coarse search, then a weight for skipped blocks and
 * four rows of three weights, in sixteenths. */
typedef struct {
    unsigned short cime[4];
    unsigned char skip, w[12];
} Weights;

static const Weights w_inter  = { { 32, 144, 300, 0 }, 0, { 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16 } };
static const Weights w_intra  = { { 24, 48, 64, 0 }, 0, { 26, 25, 25, 25, 24, 23, 21, 19, 18, 16, 16, 16 } };
static const Weights w_skip64 = { { 24, 4, 6, 8 }, 16, { 10, 10, 10, 14, 14, 15, 15, 15, 16, 16, 16, 16 } };
static const Weights w_skip32 = { { 24, 4, 6, 8 }, 18, { 11, 11, 11, 13, 13, 13, 15, 15, 15, 16, 16, 16 } };
static const Weights w_skip16 = { { 24, 24, 48, 96 }, 16, { 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16 } };

static void put_weights(V580_Image *im, u32 at, const Weights *t)
{
    u32 i;

    put(im, at, pack2(t->cime[0], t->cime[1]));
    put(im, at + 4, pack2(t->cime[2], t->cime[3]));
    for (i = 0; i < 4; i++)
        put(im, at + 8 + 4 * i, pack2(31, 400));        /* variance */
    for (i = 0; i < 4; i++)
        put(im, at + 24 + 4 * i, !i && t->skip ? pack4(t->skip, t->w[0], t->w[1], t->w[2]) :
                                                 pack4(t->w[3 * i], t->w[3 * i + 1], t->w[3 * i + 2], 0));
}

static void setup_tuning(const V580_HevcPicture *p, V580_Image *im)
{
    u32 i, j, k;

    v580_setup_chroma(im, p->ref != 0);
    put(im, MADI_CFG, 25u << 16);
    put(im, MD_SAD_THD, pack4(20, 30, 40, 0));
    put(im, MADI_THD, pack4(25, 35, 45, 0));
    v580_setup_aq(im, aq_step);

    /* Intra cost of 32x32 and 16x16 blocks */
    for (i = 0; i < 4; i += 2) {
        put(im, INTRA_CST_THD(i), pack2(2, 6));
        put(im, INTRA_CST_THD(i + 1), pack2(16, 36));
    }
    put(im, INTRA_CST_WGT(0), pack4(23, 22, 21, 20));
    put(im, INTRA_CST_WGT(1), pack4(22, 24, 26, 0));
    put(im, INTRA_CST_WGT(2), pack4(17, 17, 17, 18));
    put(im, INTRA_CST_WGT(3), pack4(17, 18, 18, 0));

    put(im, RDO_QUANT, 171 | 85u << 10);

    put(im, CIME_SQI_CFG, 1u << 2 | 3u << 8);
    put(im, CIME_SQI_THD, 32 | 80u << 10 | 128u << 20);
    put(im, CIME_SQI_MULTI0, 16 | 32u << 16);
    put(im, CIME_SQI_MULTI1, 96 | 96u << 16);
    put(im, RIME_SQI_THD, 48 | 3u << 16 | 8u << 24);
    put(im, RIME_SQI_MULTI, 16 | 16u << 10 | 128u << 20);
    put(im, FME_SQI_THD0, pack2(16, 16));
    put(im, FME_SQI_THD1, 16 | 1u << 16);

    for (i = 0; i < 52; i++) {
        put(im, IPRD_WGT_QP(i), lambda(lambda_satd, 6, 42, i));
        put(im, RDO_WGTA_QP(i), p->ref ? lambda(lambda_inter, 3, 0, i) : lambda(lambda_intra, 3, 48, i));
    }

    for (i = 0; i < 9; i++)
        for (j = 0; j < 2; j++) {
            u32 v = 0;

            for (k = 5; k--; )
                v = v << 6 | pre_intra[i][5 * j + k];
            put(im, PRE_INTRA_CLA(i, j), v);
        }
    put(im, I16_SOBEL_T, pack2(64, 200));
    put(im, I16_SOBEL_A(0), same6(32, 5));
    put(im, I16_SOBEL_A(1), same6(32, 4));
    put(im, I16_SOBEL_C(0), same6(13, 5));
    put(im, I16_SOBEL_C(1), same6(13, 4));
    for (i = 0; i < 5; i++)
        put(im, I16_SOBEL_D(i), 23750 | (i < 4 ? 23750u << 16 : 0));
    for (i = 0; i < 9; i++)
        put(im, I16_SOBEL_E(i), 20000);
    put(im, I32_SOBEL_T(0), pack2(64, 400));
    put(im, I32_SOBEL_T(1), 8);
    put(im, I32_SOBEL_T(2), pack2(100, 100));
    put(im, I32_SOBEL_A, same6(18, 5));
    put(im, I32_SOBEL_C, same6(16, 5));
    for (i = 0; i < 5; i++)
        put(im, I32_SOBEL_E(i), 20000);

    put(im, RDO_SQI_CFG, 3);                            /* segments, smear */
    put_weights(im, RDO_B64_INTER, &w_inter);
    put_weights(im, RDO_B64_SKIP, &w_skip64);
    put_weights(im, RDO_B32_INTRA, &w_intra);
    put_weights(im, RDO_B32_INTER, &w_inter);
    put_weights(im, RDO_B32_SKIP, &w_skip32);
    put_weights(im, RDO_B16_INTRA, &w_intra);
    put_weights(im, RDO_B16_INTER, &w_inter);
    put_weights(im, RDO_B16_SKIP, &w_skip16);
    put_weights(im, RDO_B8_INTRA, &w_intra);
    put_weights(im, RDO_B8_INTER, &w_inter);
    put_weights(im, RDO_B8_SKIP, &w_skip16);
    put(im, RDO_SEGMENT_B64(0), pack2(160, 96));
    put(im, RDO_SEGMENT_B64(1), 30 | 1u << 20 | 4u << 24 | 11u << 28);
    put(im, RDO_SEGMENT_B32(0), pack2(160, 96));
    put(im, RDO_SEGMENT_B32(1), 30 | 1u << 20 | 2u << 24 | 3u << 28);
    put(im, RDO_SEGMENT_MULTI, pack4(22, 22, 6, 0));
    put(im, RDO_B16_SMEAR(0), pack2(64, 32));
    put(im, RDO_B16_SMEAR(1), pack2(36, 64));
    put(im, PREINTRA_B32_THD, 9 | 4u << 16 | 5u << 29);
    put(im, PREINTRA_B32_WGT, 31 | 25u << 16);
    put(im, PREINTRA_B16_THD, 9 | 4u << 16 | 5u << 29);
    put(im, PREINTRA_B16_WGT, 31 | 25u << 16);
    /* the scaling lists stay 0: RDO_CFG selects flat ones */
}

V580_Result v580_hevc_build(const V580_HevcStream *s, const V580_HevcPicture *p, V580_Image *image)
{
    V580_Result r;
    V580_Qp q;

    clear(image);
    r = check(s, p);
    if (r != V580_OK)
        return r;
    setup_picture(s, p, image);
    setup_syntax(s, p, image);
    setup_motion(s, p, image);
    setup_tuning(p, image);
    q.qp = p->qp;
    q.range = p->qp_range;
    q.min = p->qp_min;
    q.max = p->qp_max;
    q.block_bits_x16 = p->ctu_bits_x16;
    q.blocks_per_row = ctu_cols(s->width);
    q.outer = 2;
    q.last_adjust = 0;
    q.aq = p->adaptive_qp ? 1u << 1 | 1u << 2 : 0;
    v580_setup_qp(image, &q);
    return V580_OK;
}

/* -------------------------------------- VPS, SPS and PPS (ITU-T H.265) */

static void nal_begin(Writer *w, u32 type)
{
    raw_byte(w, 0);
    raw_byte(w, 0);
    raw_byte(w, 0);
    raw_byte(w, 1);
    raw_byte(w, type << 1);                 /* nuh_layer_id 0 */
    raw_byte(w, 1);                         /* nuh_temporal_id_plus1 */
    w->zeros = w->acc = w->bits = 0;
}

static void profile_tier_level(const V580_HevcStream *s, Writer *w)
{
    u(w, 2, 0);                             /* general_profile_space */
    u(w, 1, 0);                             /* main tier */
    u(w, 5, 1);                             /* Main profile */
    u(w, 32, 0x60000000);                   /* compatible with Main and Main 10 */
    u(w, 1, 1);                             /* progressive */
    u(w, 1, 0);                             /* not interlaced */
    u(w, 1, 0);
    u(w, 1, 1);                             /* frames only */
    u(w, 32, 0);
    u(w, 12, 0);
    u(w, 8, 3u * s->level_idc);
}

/* One reference, pictures come out in decoding order. */
static void picture_buffer(Writer *w)
{
    u(w, 1, 1);                             /* sub_layer_ordering_info_present */
    ue(w, 1);                               /* max_dec_pic_buffering_minus1 */
    ue(w, 0);                               /* max_num_reorder_pics */
    ue(w, 0);                               /* max_latency_increase_plus1 */
}

static void write_vps(const V580_HevcStream *s, Writer *w)
{
    nal_begin(w, NAL_VPS);
    u(w, 4, 0);                             /* vps_video_parameter_set_id */
    u(w, 2, 3);                             /* base layer internal and available */
    u(w, 6, 0);                             /* one layer */
    u(w, 3, 0);                             /* one sub-layer */
    u(w, 1, 1);                             /* temporal_id_nesting */
    u(w, 16, 0xFFFF);
    profile_tier_level(s, w);
    picture_buffer(w);
    u(w, 6, 0);                             /* vps_max_layer_id */
    ue(w, 0);                               /* vps_num_layer_sets_minus1 */
    u(w, 1, 0);                             /* no timing */
    u(w, 1, 0);                             /* no extension */
    nal_end(w);
}

static void write_sps(const V580_HevcStream *s, Writer *w)
{
    u32 wa = align_up(s->width, 8), ha = align_up(s->height, 8);

    nal_begin(w, NAL_SPS);
    u(w, 4, 0);                             /* VPS 0 */
    u(w, 3, 0);
    u(w, 1, 1);
    profile_tier_level(s, w);
    ue(w, 0);                               /* sps_seq_parameter_set_id */
    ue(w, 1);                               /* 4:2:0 */
    ue(w, wa);
    ue(w, ha);
    if (wa != s->width || ha != s->height) {
        u(w, 1, 1);
        ue(w, 0);
        ue(w, (wa - s->width) / 2);
        ue(w, 0);
        ue(w, (ha - s->height) / 2);
    } else {
        u(w, 1, 0);
    }
    ue(w, 0);                               /* 8-bit luma */
    ue(w, 0);                               /* 8-bit chroma */
    ue(w, LOG2_MAX_POC_LSB - 4);
    picture_buffer(w);
    ue(w, 0);                               /* coding blocks from 8x8 */
    ue(w, 3);                               /* to 64x64 */
    ue(w, 0);                               /* transforms from 4x4 */
    ue(w, 3);                               /* to 32x32 */
    /* The core never splits a transform below the coding block, except 64x64
     * into 32x32. Any other value and a decoder misreads the residual. */
    ue(w, 0);                               /* max_transform_hierarchy_depth_inter */
    ue(w, 0);                               /* and intra */
    u(w, 1, 0);                             /* flat scaling */
    u(w, 1, 0);                             /* no asymmetric partitions */
    u(w, 1, s->sao ? 1 : 0);
    u(w, 1, s->pcm ? 1 : 0);
    if (s->pcm) {
        u(w, 4, 7);                         /* 8 bits */
        u(w, 4, 7);
        ue(w, 0);                           /* from 8x8 */
        ue(w, 2);                           /* to 32x32 */
        u(w, 1, 1);                         /* not filtered */
    }
    ue(w, 0);                               /* reference picture sets are in the slices */
    u(w, 1, 0);                             /* no long-term references */
    u(w, 1, s->tmvp ? 1 : 0);
    u(w, 1, 1);                             /* strong_intra_smoothing */
    u(w, 1, 0);                             /* no VUI */
    u(w, 1, 0);                             /* no extension */
    nal_end(w);
}

static void write_pps(const V580_HevcStream *s, Writer *w)
{
    nal_begin(w, NAL_PPS);
    ue(w, 0);                               /* pps_pic_parameter_set_id */
    ue(w, 0);                               /* SPS 0 */
    u(w, 1, 0);                             /* dependent_slice_segments */
    u(w, 1, 0);                             /* output_flag_present */
    u(w, 3, 0);                             /* num_extra_slice_header_bits */
    u(w, 1, 0);                             /* sign_data_hiding */
    u(w, 1, 0);                             /* cabac_init_present */
    ue(w, 0);                               /* one reference, list 0 */
    ue(w, 0);                               /* and list 1 */
    se(w, (int)s->pic_init_qp - 26);
    u(w, 1, 0);                             /* constrained_intra_pred */
    u(w, 1, 0);                             /* transform_skip */
    u(w, 1, 1);                             /* cu_qp_delta */
    ue(w, QP_DELTA_DEPTH);
    se(w, 0);                               /* Cb QP offset */
    se(w, 0);                               /* Cr */
    u(w, 1, 0);                             /* slice_chroma_qp_offsets_present */
    u(w, 1, 0);                             /* weighted_pred: no register, the core cannot */
    u(w, 1, 0);                             /* weighted_bipred */
    u(w, 1, 0);                             /* transquant_bypass */
    u(w, 1, 0);                             /* tiles */
    u(w, 1, 0);                             /* entropy_coding_sync */
    u(w, 1, 0);                             /* loop_filter_across_slices: one slice */
    u(w, 1, 0);                             /* deblocking_filter_control_present */
    u(w, 1, 0);                             /* scaling lists */
    u(w, 1, 0);                             /* lists_modification_present */
    ue(w, 0);                               /* log2_parallel_merge_level_minus2 */
    u(w, 1, 0);                             /* slice_segment_header_extension */
    u(w, 1, 0);                             /* no extension */
    nal_end(w);
}

unsigned int v580_hevc_write_headers(const V580_HevcStream *s, unsigned char *out,
                                     unsigned int size)
{
    Writer w;

    if (!size_ok(s->width, s->height) || !stream_ok(s))
        return 0;
    w.out = out;
    w.size = size;
    w.n = 0;
    write_vps(s, &w);
    write_sps(s, &w);
    write_pps(s, &w);
    return w.n <= size ? w.n : 0;
}
