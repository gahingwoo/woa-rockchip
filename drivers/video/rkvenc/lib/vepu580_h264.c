/*
 * vepu580_h264.c - see vepu580_h264.h
 *
 * Copyright (c) 2026 Arun Iyengar <aiyengar1990@gmail.com> (register
 * layout and values)
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "vepu580_h264.h"

typedef unsigned int u32;
typedef unsigned long long u64;

/* Control */
#define DTRNS_MAP               0x0030
#define DTRNS_CFG               0x0034
#define FUNC_EN                 0x0054
/* Frame: addresses */
#define ADR_SRC0                0x0280
#define ADR_SRC1                0x0284
#define RFPW_H_ADDR             0x028C      /* reconstruction: compression headers */
#define RFPW_B_ADDR             0x0290      /* reconstruction: compressed blocks */
#define RFPR_H_ADDR             0x0294      /* the reference, as the two above */
#define RFPR_B_ADDR             0x0298
#define DSPW_ADDR               0x02A4
#define DSPR_ADDR               0x02A8
#define BSBT_ADDR               0x02B0      /* end of the bitstream buffer, bits 31:7 */
#define BSBB_ADDR               0x02B4      /* its first byte */
#define BSBR_ADDR               0x02B8      /* read pointer */
#define ADR_BSBS                0x02BC      /* where writing starts */
/* Frame: control */
#define ENC_PIC                 0x0300
#define ENC_RSL                 0x0310
#define SRC_FILL                0x0314
#define SRC_FMT                 0x0318
#define SRC_STRD0               0x0334
#define SRC_STRD1               0x0338
#define RC_CFG                  0x0350
#define RC_QP                   0x0354
#define RC_TGT                  0x0358
#define ME_RNGE                 0x0370
#define ME_CFG                  0x0374
#define ME_CACH                 0x0378
#define RDO_CFG                 0x03A0
#define IPRD_CSTS               0x03A4
#define SYNT_NAL                0x03B0
#define SYNT_SPS                0x03B4
#define SYNT_PPS                0x03B8
#define SYNT_SLI0               0x03BC
#define SYNT_SLI1               0x03C0
#define SLI_CFG                 0x03F0
/* Rate control and chroma weights */
#define RC_ADJ0                 0x1000
#define RC_ADJ1                 0x1004
#define RC_DTHD(n)              (0x1008 + 4 * (n))
#define ROI_QTHD(n)             (0x1030 + 4 * (n))
#define MADI_CFG                0x1040
#define AQ_TTHD(n)              (0x1044 + 4 * (n))
#define AQ_STEP(n)              (0x1054 + 4 * (n))
#define MD_SAD_THD              0x1070
#define MADI_THD                0x1074
#define KLUT_OFST               0x1080
#define KLUT_WGT(n)             (0x1084 + 4 * (n))
#define KLUT_WGT_NUM            24
/* Mode decision and motion search tuning */
#define INTRA_CST_THD(n)        (0x1700 + 4 * (n))  /* two per size: 32, 16, 8 */
#define INTRA_UL_CST_THD        0x1718
#define INTRA_CST_WGT(n)        (0x171C + 4 * (n))
#define RDO_QUANT               0x1730
#define ATR_THD0                0x1740
#define ATR_THD1                0x1744
#define ATR_WGT16               0x1750
#define ATR_WGT8                0x1754
#define ATR_WGT4                0x1758
#define CIME_SQI_CFG            0x1760
#define CIME_SQI_THD            0x1764
#define CIME_SQI_MULTI0         0x1768
#define CIME_SQI_MULTI1         0x176C
#define RIME_SQI_THD            0x1770
#define RIME_SQI_MULTI          0x1774
#define FME_SQI_THD0            0x1778
#define FME_SQI_THD1            0x177C
#define RDO_WGTA_QP(n)          (0x1900 + 4 * (n))
#define RDO_SQI_CFG             0x2000
#define RDO_INTRA_CIME_THD0     0x20CC
#define RDO_INTRA_CIME_THD1     0x20D0
#define RDO_INTRA_VAR_THD(n)    (0x20D4 + 4 * (n))
#define RDO_INTRA_ATF_WGT(n)    (0x20E4 + 4 * (n))
#define RDO_SKIP_CIME_THD0      0x211C
#define RDO_SKIP_CIME_THD1      0x2120
#define RDO_SKIP_VAR_THD(n)     (0x2124 + 4 * (n))
#define RDO_SKIP_ATF_WGT(n)     (0x2134 + 4 * (n))
#define SCALING                 0x2200

/*
 * The classes of the RFC, with the control class cut where the start
 * sequence owns a register: 0x30 and 0x34, then 0x54 to 0x5c.
 */
const V580_Range v580_ranges[V580_NUM_RANGES] = {
    { 0x0030, 2 },
    { 0x0054, 2 },
    { 0x0280, (0x03F8 - 0x0280) / 4 },
    { 0x1000, (0x10E4 - 0x1000) / 4 },
    { 0x1700, (0x19D0 - 0x1700) / 4 },
    { 0x2000, (0x21E8 - 0x2000) / 4 },
    { 0x2200, (V580_IMAGE_BYTES - 0x2200) / 4 },
};

static u32 align_up(u32 v, u32 a)
{
    return (v + a - 1) & ~(a - 1);
}

static u32 min_u(u32 a, u32 b)
{
    return a < b ? a : b;
}

static void put(V580_Image *im, u32 offset, u32 value)
{
    im->w[offset / 4] = value;
}

static u32 pack4(u32 a, u32 b, u32 c, u32 d)
{
    return (a & 0xFF) | (b & 0xFF) << 8 | (c & 0xFF) << 16 | (d & 0xFF) << 24;
}

static u32 pack2(u32 lo, u32 hi)
{
    return (lo & 0xFFF) | (hi & 0xFFF) << 16;
}

static void clear(V580_Image *im)
{
    u32 i;

    for (i = 0; i < V580_IMAGE_WORDS; i++)
        im->w[i] = 0;
}

/* --------------------------------------------------------------- sizes */

static int size_ok(u32 width, u32 height)
{
    return width >= V580_MIN_SIDE && width <= V580_MAX_SIDE && !(width & 1) &&
           height >= V580_MIN_SIDE && height <= V580_MAX_SIDE && !(height & 1);
}

/* The reconstruction is compressed in 64 pixel wide units and the core
 * needs 16 more lines than the picture has. */
static u32 recon_header_size(u32 width, u32 height)
{
    return align_up(align_up(width, 64) * (align_up(height, 16) + 16) / 64, 8192);
}

unsigned int v580_h264_recon_size(unsigned int width, unsigned int height)
{
    if (!size_ok(width, height))
        return 0;
    return recon_header_size(width, height) +
           align_up(width, 64) * (align_up(height, 16) + 16) * 3 / 2;
}

unsigned int v580_h264_thumb_size(unsigned int width, unsigned int height)
{
    if (!size_ok(width, height))
        return 0;
    return align_up((align_up(width, 64) / 64) *
                    (align_up(align_up(height, 16) + 16, 64) / 64) * 256, 8192);
}

unsigned int v580_h264_mb_bits_x16(unsigned int width, unsigned int height,
                                   unsigned long long picture_bits)
{
    u64 v;

    if (!size_ok(width, height))
        return 0;
    if (picture_bits >> 40)
        return 0x50000;
    v = (picture_bits << 4) / ((align_up(width, 16) / 16) * (align_up(height, 16) / 16));
    /* The field has 20 bits; past them MPP and the RFC use 20480 bits. */
    return v >= 0x100000 ? 0x50000 : (u32)v;
}

/* -------------------------------------------------------------- checks */

static int stream_ok(const V580_H264Stream *s)
{
    if (s->profile_idc != V580_PROFILE_BASELINE && s->profile_idc != V580_PROFILE_MAIN &&
        s->profile_idc != V580_PROFILE_HIGH)
        return 0;
    if (s->level_idc < 10 || s->level_idc > 62)
        return 0;
    if (s->profile_idc == V580_PROFILE_BASELINE && s->cabac)
        return 0;
    if (s->profile_idc != V580_PROFILE_HIGH && s->transform_8x8)
        return 0;
    if (s->pic_init_qp > 51 || s->chroma_qp_offset < -12 || s->chroma_qp_offset > 12)
        return 0;
    return s->log2_max_frame_num >= 4 && s->log2_max_frame_num <= 16 &&
           s->log2_max_poc_lsb >= 4 && s->log2_max_poc_lsb <= 16;
}

static int buffer_ok(u32 address, u32 size, u32 align)
{
    return address && size && !(address & (align - 1)) && size - 1 <= 0xFFFFFFFFu - address;
}

static V580_Result check(const V580_H264Stream *s, const V580_H264Picture *p)
{
    if (!size_ok(s->width, s->height))
        return V580_BAD_SIZE;
    if (!stream_ok(s))
        return V580_BAD_STREAM;
    if (p->luma_stride < s->width || p->luma_stride > 0xFFFF ||
        p->chroma_stride < s->width || p->chroma_stride > 0xFFFF ||
        !buffer_ok(p->luma, p->luma_stride * s->height, 16) ||
        !buffer_ok(p->chroma, p->chroma_stride * (s->height / 2), 16))
        return V580_BAD_SOURCE;
    if (!buffer_ok(p->recon, v580_h264_recon_size(s->width, s->height), 4096) ||
        !buffer_ok(p->thumb, v580_h264_thumb_size(s->width, s->height), 4096) ||
        !buffer_ok(p->bitstream, p->bitstream_size, 4096) ||
        p->bitstream_size < 4096 || p->header_bytes > p->bitstream_size - 4096)
        return V580_BAD_BUFFER;
    if (p->ref || p->ref_thumb) {
        if (!buffer_ok(p->ref, v580_h264_recon_size(s->width, s->height), 4096) ||
            !buffer_ok(p->ref_thumb, v580_h264_thumb_size(s->width, s->height), 4096) ||
            p->ref == p->recon || p->ref_thumb == p->thumb)
            return V580_BAD_REFERENCE;
        if (p->frame_num >> s->log2_max_frame_num || p->poc_lsb >> s->log2_max_poc_lsb)
            return V580_BAD_STREAM;
    } else if (p->frame_num || p->poc_lsb) {
        return V580_BAD_REFERENCE;
    }
    if (p->qp > 51)
        return V580_BAD_QP;
    if (p->qp_range &&
        (p->qp_range > 15 || p->qp_max > 51 || p->qp_min > p->qp || p->qp > p->qp_max ||
         !p->mb_bits_x16 || p->mb_bits_x16 > 0xFFFFF))
        return V580_BAD_QP;
    return V580_OK;
}

/* ------------------------------------------------------ picture set-up */

static void setup_picture(const V580_H264Stream *s, const V580_H264Picture *p, V580_Image *im)
{
    u32 wa = align_up(s->width, 16), ha = align_up(s->height, 16);

    /* Bitstream bytes are swapped within 64 bits; 1 << 27 is for compressed input. */
    put(im, DTRNS_MAP, 7u << 12 | 1u << 27);
    put(im, DTRNS_CFG, 1u << 7);
    put(im, FUNC_EN, 7);

    put(im, ENC_RSL, (wa / 8 - 1) | (ha / 8 - 1) << 16);
    put(im, SRC_FILL, (wa - s->width) | (ha - s->height) << 16);
    /* NV12 (format 6) in, 4:2:0 out */
    put(im, SRC_FMT, 6u << 2 | (p->src_range ? 1u << 6 : 0) | 1u << 7);
    put(im, ADR_SRC0, p->luma);
    put(im, ADR_SRC1, p->chroma);
    put(im, SRC_STRD0, p->luma_stride);
    put(im, SRC_STRD1, p->chroma_stride);

    put(im, RFPW_H_ADDR, p->recon);
    put(im, RFPW_B_ADDR, p->recon + recon_header_size(s->width, s->height));
    put(im, DSPW_ADDR, p->thumb);
    if (p->ref) {
        put(im, RFPR_H_ADDR, p->ref);
        put(im, RFPR_B_ADDR, p->ref + recon_header_size(s->width, s->height));
        put(im, DSPR_ADDR, p->ref_thumb);
    }

    put(im, BSBB_ADDR, p->bitstream);
    /* The TRM calls this the first address past the buffer, in steps of 128
     * bytes; the RFC passes the last byte, which the core rounds down. The
     * rounded value is safe either way and can end at 4 GiB. */
    put(im, BSBT_ADDR, (p->bitstream + p->bitstream_size - 1) & ~127u);
    put(im, BSBR_ADDR, p->bitstream);
    put(im, ADR_BSBS, p->bitstream + p->header_bytes);

    /* One slice, deblocked across its edges. */
    put(im, SLI_CFG, 1u << 31);
}

/* The core writes the slice's start code, NAL header and slice header
 * from these. v580_h264_write_headers() has to describe the same stream. */
static void setup_syntax(const V580_H264Stream *s, const V580_H264Picture *p, V580_Image *im)
{
    u32 chroma = (u32)(int)s->chroma_qp_offset & 0x1F;
    u32 rdo;

    /* H.264, used as a reference, start code in front of the slice */
    put(im, ENC_PIC, 1u << 2 | 1u << 4 | (u32)p->qp << 8);
    if (p->ref)
        put(im, SYNT_NAL, 2 | 1u << 2);                 /* nal_ref_idc 2, non-IDR slice */
    else
        put(im, SYNT_NAL, 3 | 5u << 2);                 /* nal_ref_idc 3, IDR slice */
    put(im, SYNT_SPS, (u32)(s->log2_max_frame_num - 4) | 1u << 4 |
                      (u32)(s->log2_max_poc_lsb - 4) << 5);
    put(im, SYNT_PPS, (s->cabac ? 1u : 0) | (s->transform_8x8 ? 1u << 1 : 0) |
                      (u32)s->pic_init_qp << 7 | chroma << 13 | chroma << 18 |
                      1u << 24);                        /* deblocking control present */
    put(im, SYNT_SLI0, (p->ref ? 0 : 2) | (u32)p->frame_num << 16);     /* P or I slice, PPS 0 */
    put(im, SYNT_SLI1, (p->ref ? 0xFFFF : p->idr_pic_id) | (u32)p->poc_lsb << 16);

    rdo = 1u << 1 | 1u << 4 | 1u << 13 | 1u << 15 | (p->still_tuning ? 1u << 19 : 0);
    if (s->profile_idc == V580_PROFILE_BASELINE) {
        rdo |= 1u << 3;                                 /* CAVLC level limits */
        if (s->level_idc <= 30)
            rdo |= 1;                                   /* 8x8 sub-block limits */
    }
    put(im, RDO_CFG, rdo);
}

/* -------------------------------------------------------- motion search */

/*
 * An intra picture searches nothing, but the vendor library and the RFC
 * program the search window and its cache for every picture.
 */
static void setup_motion(const V580_H264Stream *s, const V580_H264Picture *p, V580_Image *im)
{
    const u32 cache_max = 2464;
    u32 width_mbs = align_up(s->width, 16) / 16;
    u32 ctu_h = align_up(s->height, 64);
    u32 cols = align_up(s->width, 64) / 64;
    u32 range_x = 11, range_y = s->level_idc == 10 ? 3 : 7;     /* 16 pixels: 4 of the downscaled copy */
    u32 mv_limit = s->level_idc > 20 ? 2 : s->level_idc >= 11 ? 1 : 0;
    u32 px, py, cur_w, rows, a, b;

    if (range_x * 2 > (width_mbs * 2 + 1) / 2)
        range_x = (width_mbs * 2 + 1) / 4;
    if (range_y > ctu_h / 128 * 4)
        range_y = ctu_h / 128 * 4;

    put(im, ME_RNGE, range_x | range_y << 4 | 7u << 8 | 5u << 11);
    put(im, ME_CFG, (p->ref ? 5 | 5u << 8 : 0) | mv_limit << 16 | 2u << 18);

    /* Split the search cache between whole rows and the current window. */
    px = 4 * range_x;
    py = 4 * range_y;
    cur_w = min_u((align_up(px, 16) - px + 2 * px + 15) / 16 + 1, cols);
    rows = (align_up(py, 4) - py + 2 * py + 3) / 4 + 1;
    a = 1;
    b = rows;
    while (a < rows && cache_max > (a - 1) * cols * 4 + b * 4 * cur_w) {
        a++;
        b = b > 2 ? b - 1 : 1;
    }
    if (rows == 1) {
        a++;
        b = 0;
    }
    if (cache_max < (a - 1) * cols * 4 + b * 4 * cur_w)
        a--;
    put(im, ME_CACH, ((a - 1) * cols + cur_w) | a << 11 | cols << 18);
}

/* -------------------------------------------------------------- tuning */

/* RDO lambda, times 2^(1/3) per QP. QP 0 is the second entry with the still
 * tuning, as in the captures, and the first otherwise: 3 to 4% smaller. */
static const u32 lambda_qp[53] = {
    11, 14, 18, 22, 28, 36, 45, 57, 72, 91, 115, 145, 182, 230, 290, 365, 460,
    580, 731, 921, 1161, 1462, 1843, 2322, 2925, 3686, 4644, 5851, 7372,
    9289, 11703, 14745, 18578, 23407, 29491, 37156, 46814, 58982, 74313,
    93628, 117964, 148626, 187257, 235929, 297252, 374514, 471859, 594505,
    749029, 943718, 1189010, 1498059, 1887436,
};

/* Chroma distortion weights, 16 * 2^(k/3), three to a pair of registers. P
 * pictures of the still tuning start six further. */
static const u32 chroma_weight[KLUT_WGT_NUM / 2 * 3 + 6] = {
    16, 20, 25, 32, 40, 50, 64, 80, 101, 128, 161, 203, 256, 322, 406, 512,
    645, 812, 1024, 1290, 1625, 2048, 2580, 3250, 4096, 5160, 6501, 8192,
    10321, 13003, 16384, 20642, 26007, 32768, 41285, 52015, 65535, 82570,
    104030, 131070, 165141, 208896,
};

static const unsigned char aq_threshold[16] = {
    0, 0, 0, 0, 3, 3, 5, 5, 8, 8, 8, 15, 15, 20, 25, 35,
};

static const signed char aq_step[16] = {        /* 7 instead of 6 for P pictures */
    -8, -7, -6, -5, -4, -3, -2, -1, 0, 1, 2, 3, 4, 5, 6, 8,
};

/* 8x8 forward quantisation multipliers for QP % 6, by coefficient class. */
static const unsigned short quant8[6][6] = {
    { 13107, 11428, 20972, 12222, 16777, 15481 },
    { 11916, 10826, 19174, 11058, 14980, 14290 },
    { 10082,  8943, 15978,  9675, 12710, 11985 },
    {  9362,  8228, 14913,  8931, 11984, 11259 },
    {  8192,  7346, 13159,  7740, 10486,  9777 },
    {  7282,  6428, 11570,  6830,  9118,  8640 },
};

static u32 quant8_class(u32 i, u32 j)
{
    if ((i & 1) && (j & 1))
        return 1;
    if ((i & 1) || (j & 1))
        return ((i & 1 ? j : i) & 3) ? 5 : 3;       /* the even one: 2 or 0 mod 4 */
    if (!(i & 3) && !(j & 3))
        return 0;
    return (i & 3) && (j & 3) ? 2 : 4;
}

/*
 * Flat scaling: the multipliers of six 8x8 tables, then their low bytes,
 * then their high bytes, two 16-bit entries to a word. Register images
 * captured on a board also have bit 8 set in the last group for QP % 6 of
 * 2 and 3, which the RFC does not. What it means is not known; the
 * captures are followed (tools/rkvenctest). RDO_CFG selects flat scaling,
 * so the core may not read this table at all.
 */
static void setup_scaling(V580_Image *im)
{
    u32 group, q, i, j, n = 0;

    for (group = 0; group < 3; group++)
        for (q = 0; q < 6; q++)
            for (i = 0; i < 8; i++)
                for (j = 0; j < 8; j++, n++) {
                    u32 v = quant8[q][quant8_class(i, j)];

                    if (group == 1)
                        v &= 0xFF;
                    else if (group == 2)
                        v = v >> 8 | (q == 2 || q == 3 ? 0x100 : 0);
                    im->w[SCALING / 4 + n / 2] |= v << (n & 1 ? 16 : 0);
                }
}

/*
 * Mode decision and motion search. Rockchip's library has two sets and
 * chooses per picture. The one for still scenes (the RFC's patch 2) prefers
 * intra and skipped blocks and no motion; the captures check it. The one
 * for moving scenes (its patch 6) is neutral. The first skip weight is 16 in
 * both, as in the captures (20 in patch 2).
 */
static void setup_tuning(const V580_H264Picture *p, V580_Image *im)
{
    const u32 still = p->still_tuning, inter = p->ref != 0;
    const u32 *klut = &chroma_weight[still && inter ? 6 : 0];
    u32 i;

    if (still)
        put(im, IPRD_CSTS, 9 | 63u << 16);

    put(im, KLUT_OFST, still && inter ? 3 : 0);
    for (i = 0; i < KLUT_WGT_NUM; i += 2) {
        const u32 *w = &klut[i / 2 * 3];

        put(im, KLUT_WGT(i), (w[0] & 0x3FFFF) | (w[1] & 0x1FF) << 23);
        put(im, KLUT_WGT(i + 1), w[1] >> 9 | w[2] << 14);
    }

    put(im, MADI_CFG, 25u << 16);
    put(im, MD_SAD_THD, pack4(4, 9, 15, 0));
    put(im, MADI_THD, pack4(4, 9, 15, 0));
    for (i = 0; i < 4; i++) {
        put(im, AQ_TTHD(i), pack4(aq_threshold[4 * i], aq_threshold[4 * i + 1],
                                  aq_threshold[4 * i + 2], aq_threshold[4 * i + 3]));
        put(im, AQ_STEP(i), pack4((u32)aq_step[4 * i] & 0x3F, (u32)aq_step[4 * i + 1] & 0x3F,
                                  ((u32)aq_step[4 * i + 2] & 0x3F) + (i == 3 ? inter : 0),
                                  (u32)aq_step[4 * i + 3] & 0x3F));
    }

    for (i = 0; i < 6; i += 2) {
        put(im, INTRA_CST_THD(i), pack2(1, 4));
        put(im, INTRA_CST_THD(i + 1), pack2(9, 36));
    }
    put(im, INTRA_UL_CST_THD, still ? 0 : 2501);
    put(im, INTRA_CST_WGT(0), pack4(48, 60, 40, 48));
    put(im, INTRA_CST_WGT(1), pack4(48, 60, 40, 48));
    put(im, INTRA_CST_WGT(2), pack4(48, 60, 40, 48));
    put(im, INTRA_CST_WGT(3), pack4(36, 42, 28, 32));

    /* Quantiser rounding, 1/1024: intra blocks, then inter blocks. */
    put(im, RDO_QUANT, (inter ? 583 : 683) | (still ? 171u : 341u) << 10);

    if (inter) {
        put(im, ATR_THD0, pack2(4, 16));
        put(im, ATR_THD1, 81 | (still ? 45u : 51u) << 16);
        put(im, ATR_WGT16, still ? pack4(22, 19, 16, 0) : pack4(20, 20, 20, 0));
        put(im, ATR_WGT8, still ? pack4(22, 19, 18, 0) : pack4(20, 20, 20, 0));
        put(im, ATR_WGT4, still ? pack4(22, 19, 16, 0) : pack4(20, 20, 20, 0));
    } else {
        put(im, ATR_THD0, pack2(1, 4));
        put(im, ATR_THD1, 36 | (still ? 45u : 51u) << 16);
        put(im, ATR_WGT16, pack4(16, 16, 16, 0));
        put(im, ATR_WGT8, pack4(22, 21, 20, 0));
        put(im, ATR_WGT4, pack4(20, 18, 16, 0));
    }

    put(im, CIME_SQI_CFG, 1u << 1 | (still ? 1u << 2 : 0) | 3u << 8);
    put(im, CIME_SQI_THD, 32 | 80u << 10 | 128u << 20);
    put(im, CIME_SQI_MULTI0, still ? 4 | 7u << 16 : 4 | 4u << 16);
    put(im, CIME_SQI_MULTI1, still ? 20 | 20u << 16 : 4 | 4u << 16);
    put(im, RIME_SQI_THD, (still ? 50 : 0) | 3u << 16 | 8u << 24);
    put(im, RIME_SQI_MULTI, still ? 4 | 16u << 10 | 64u << 20 : 4 | 4u << 10 | 4u << 20);
    put(im, FME_SQI_THD0, still ? 2 : 0);
    put(im, FME_SQI_THD1, (still ? 1u : 8u) << 16);

    for (i = 0; i < 52; i++)
        put(im, RDO_WGTA_QP(i), lambda_qp[i + (still ? 1 : 0)]);

    put(im, RDO_SQI_CFG, still);
    put(im, RDO_INTRA_CIME_THD0, pack2(28, 44));
    put(im, RDO_INTRA_CIME_THD1, pack2(72, 0));
    put(im, RDO_SKIP_CIME_THD0, pack2(10, 8));
    put(im, RDO_SKIP_CIME_THD1, pack2(15, 25));
    for (i = 0; i < 4; i++) {
        put(im, RDO_INTRA_VAR_THD(i), i < 2 ? pack2(25, 64) : pack2(70, 100));
        put(im, RDO_SKIP_VAR_THD(i), i < 2 ? pack2(25, 40) : pack2(70, 100));
        put(im, RDO_SKIP_ATF_WGT(i), pack4(16, 16, 16, i ? 0 : 16));
        put(im, RDO_INTRA_ATF_WGT(i), still && i < 3 ? pack4(22 - i, 21 - i, 20 - i, 0) :
                                                       pack4(16, 16, 16, 0));
    }

    setup_scaling(im);
}

/* -------------------------------------------------------- rate control */

static void setup_qp(const V580_H264Stream *s, const V580_H264Picture *p, V580_Image *im)
{
    static const signed char adjust[9] = { -2, -1, 0, 1, 2, 0, 0, 0, 1 };
    u32 lo = p->qp_range ? p->qp_min : p->qp;
    u32 hi = p->qp_range ? p->qp_max : p->qp;
    u32 row_mbs = align_up(s->width, 16) / 16;
    u32 i;

    put(im, RC_QP, (u32)p->qp_range << 16 | hi << 20 | lo << 26);

    /* The eight regions of interest are off, but their limits must still
     * hold the picture's; bit 30 of the last is qpmap_mode. */
    put(im, ROI_QTHD(0), lo | hi << 6 | lo << 12 | hi << 18 | lo << 24);
    put(im, ROI_QTHD(1), hi | lo << 6 | hi << 12 | lo << 18 | hi << 24);
    put(im, ROI_QTHD(2), lo | hi << 6 | lo << 12 | hi << 18 | lo << 24);
    put(im, ROI_QTHD(3), hi | 1u << 30);

    if (!p->qp_range)
        return;

    /* At the end of a row, how far the bits spent are from the target
     * picks one of the adjustments; the last thresholds are out of reach. */
    {
        int row_bits = (int)((u64)p->mb_bits_x16 * row_mbs >> 4);
        int step = 5 * row_bits / 16;

        put(im, RC_CFG, 1 | (p->still_tuning ? 1u << 1 : 0) | row_mbs << 12);     /* bit 1: adaptive QP */
        put(im, RC_TGT, p->mb_bits_x16);
        for (i = 0; i < 9; i++)
            im->w[(i < 5 ? RC_ADJ0 : RC_ADJ1) / 4] |=
                ((u32)(int)adjust[i] & 0x1F) << (5 * (i < 5 ? i : i - 5));
        put(im, RC_DTHD(0), (u32)(-4 * step));
        put(im, RC_DTHD(1), (u32)-step);
        put(im, RC_DTHD(2), (u32)step);
        put(im, RC_DTHD(3), (u32)(4 * step));
        for (i = 4; i < 9; i++)
            put(im, RC_DTHD(i), 0x7FFFFFFF);
    }
}

V580_Result v580_h264_build(const V580_H264Stream *s, const V580_H264Picture *p, V580_Image *image)
{
    V580_Result r;

    clear(image);
    r = check(s, p);
    if (r != V580_OK)
        return r;
    setup_picture(s, p, image);
    setup_syntax(s, p, image);
    setup_motion(s, p, image);
    setup_tuning(p, image);
    setup_qp(s, p, image);
    return V580_OK;
}

/* ------------------------------------------- SPS and PPS (ITU-T H.264) */

typedef struct {
    unsigned char *out;
    u32 size, n;            /* n may pass size: then nothing fits */
    u32 zeros;
    u32 acc, bits;
} Writer;

static void raw_byte(Writer *w, u32 v)
{
    if (w->n < w->size)
        w->out[w->n] = (unsigned char)v;
    w->n++;
}

static void payload_byte(Writer *w, u32 v)
{
    if (w->zeros >= 2 && v <= 3) {
        raw_byte(w, 3);     /* emulation prevention, 7.4.1 */
        w->zeros = 0;
    }
    raw_byte(w, v);
    w->zeros = v ? 0 : w->zeros + 1;
}

static void u(Writer *w, u32 count, u32 value)
{
    while (count--) {
        w->acc = w->acc << 1 | (value >> count & 1);
        if (++w->bits == 8) {
            payload_byte(w, w->acc & 0xFF);
            w->acc = w->bits = 0;
        }
    }
}

static void ue(Writer *w, u32 value)
{
    u32 len = 0;

    while ((value + 1) >> (len + 1))
        len++;
    u(w, len, 0);
    u(w, len + 1, value + 1);
}

static void se(Writer *w, int value)
{
    ue(w, value > 0 ? 2 * (u32)value - 1 : 2 * (u32)-value);
}

static void nal_begin(Writer *w, u32 header)
{
    raw_byte(w, 0);
    raw_byte(w, 0);
    raw_byte(w, 0);
    raw_byte(w, 1);
    raw_byte(w, header);
    w->zeros = w->acc = w->bits = 0;
}

static void nal_end(Writer *w)
{
    u(w, 1, 1);
    while (w->bits)
        u(w, 1, 0);
}

static void write_sps(const V580_H264Stream *s, Writer *w)
{
    u32 wa = align_up(s->width, 16), ha = align_up(s->height, 16);
    u32 constraints = s->profile_idc == V580_PROFILE_BASELINE ? 0xC0 :
                      s->profile_idc == V580_PROFILE_MAIN ? 0x40 : 0;

    nal_begin(w, 0x67);
    u(w, 8, s->profile_idc);
    u(w, 8, constraints);
    u(w, 8, s->level_idc);
    ue(w, 0);                               /* seq_parameter_set_id */
    if (s->profile_idc == V580_PROFILE_HIGH) {
        ue(w, 1);                           /* 4:2:0 */
        ue(w, 0);                           /* 8-bit luma */
        ue(w, 0);                           /* 8-bit chroma */
        u(w, 1, 0);                         /* no transform bypass */
        u(w, 1, 0);                         /* flat scaling */
    }
    ue(w, s->log2_max_frame_num - 4u);
    ue(w, 0);                               /* pic_order_cnt_type */
    ue(w, s->log2_max_poc_lsb - 4u);
    ue(w, 1);                               /* max_num_ref_frames */
    u(w, 1, 0);                             /* no gaps in frame_num */
    ue(w, wa / 16 - 1);
    ue(w, ha / 16 - 1);
    u(w, 1, 1);                             /* frame_mbs_only_flag */
    u(w, 1, 1);                             /* direct_8x8_inference_flag */
    if (wa != s->width || ha != s->height) {
        u(w, 1, 1);
        ue(w, 0);
        ue(w, (wa - s->width) / 2);
        ue(w, 0);
        ue(w, (ha - s->height) / 2);
    } else {
        u(w, 1, 0);
    }
    /* VUI: only that pictures come out in decoding order, so that a
     * decoder shows each one at once. */
    u(w, 1, 1);
    u(w, 1, 0);                             /* aspect_ratio_info */
    u(w, 1, 0);                             /* overscan_info */
    u(w, 1, 0);                             /* video_signal_type */
    u(w, 1, 0);                             /* chroma_loc_info */
    u(w, 1, 0);                             /* timing_info */
    u(w, 1, 0);                             /* nal_hrd_parameters */
    u(w, 1, 0);                             /* vcl_hrd_parameters */
    u(w, 1, 0);                             /* pic_struct */
    u(w, 1, 1);                             /* bitstream_restriction */
    u(w, 1, 1);                             /* motion_vectors_over_pic_boundaries */
    ue(w, 0);                               /* max_bytes_per_pic_denom: no limit */
    ue(w, 0);                               /* max_bits_per_mb_denom: no limit */
    ue(w, 16);                              /* log2_max_mv_length_horizontal */
    ue(w, 16);                              /* log2_max_mv_length_vertical */
    ue(w, 0);                               /* max_num_reorder_frames */
    ue(w, 1);                               /* max_dec_frame_buffering */
    nal_end(w);
}

static void write_pps(const V580_H264Stream *s, Writer *w)
{
    nal_begin(w, 0x68);
    ue(w, 0);                               /* pic_parameter_set_id */
    ue(w, 0);                               /* seq_parameter_set_id */
    u(w, 1, s->cabac ? 1 : 0);
    u(w, 1, 0);                             /* bottom_field_pic_order_in_frame_present */
    ue(w, 0);                               /* one slice group */
    ue(w, 0);                               /* one reference, list 0 */
    ue(w, 0);                               /* and list 1 */
    u(w, 1, 0);                             /* weighted_pred */
    u(w, 2, 0);                             /* weighted_bipred */
    se(w, (int)s->pic_init_qp - 26);
    se(w, 0);                               /* pic_init_qs */
    se(w, s->chroma_qp_offset);
    u(w, 1, 1);                             /* deblocking_filter_control_present */
    u(w, 1, 0);                             /* constrained_intra_pred */
    u(w, 1, 0);                             /* redundant_pic_cnt_present */
    if (s->profile_idc == V580_PROFILE_HIGH) {
        u(w, 1, s->transform_8x8 ? 1 : 0);
        u(w, 1, 0);                         /* flat scaling */
        se(w, s->chroma_qp_offset);
    }
    nal_end(w);
}

unsigned int v580_h264_write_headers(const V580_H264Stream *s, unsigned char *out,
                                     unsigned int size)
{
    Writer w;

    if (!size_ok(s->width, s->height) || !stream_ok(s))
        return 0;
    w.out = out;
    w.size = size;
    w.n = 0;
    write_sps(s, &w);
    write_pps(s, &w);
    return w.n <= size ? w.n : 0;
}
