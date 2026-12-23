/*
 * vepu510_h264.c - see vepu510_h264.h
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "vepu510_h264.h"
#include "vepu580_priv.h"

/* What is at another place than in the VEPU580, or only here */
#define V510_BSBS_ADDR          0x02B8      /* where writing starts */
#define V510_BSBR_ADDR          0x02BC      /* read pointer */
#define V510_ADR_SRC2           0x0288
#define V510_MEIW_ADDR          0x02AC      /* motion information */
#define V510_RFPT_H_ADDR        0x02D0      /* the reference wraps around between a top */
#define V510_RFPT_B_ADDR        0x02D8      /* and a bottom address: all of 32 bits */
#define V510_SMEAR_RD           0x02E0
#define V510_SMEAR_WR           0x02E4
#define V510_DUAL_CORE          0x0304
#define V510_AQ_STEP(n)         (0x1054 + 4 * (n))
#define V510_MADI_ST_THD        0x1064
#define V510_MADP_ST_THD0       0x1068
#define V510_MADP_ST_THD1       0x106C
#define V510_KLUT_OFST          0x107C
#define V510_SMEAR_OPT_CFG      0x2014

/*
 * Everything the vendor's library writes for a picture, zeros included: the
 * core keeps what an earlier picture, or the boot loader, left in a register
 * that is not written.
 */
const V580_Range v510_ranges[V510_NUM_RANGES] = {
    { 0x0030, 2 },
    { 0x0054, 3 },
    { 0x0270, (0x03F8 - 0x0270) / 4 },
    { 0x1000, (0x1110 - 0x1000) / 4 },
    { 0x1700, (0x19D0 - 0x1700) / 4 },
    { 0x2000, (0x20BC - 0x2000) / 4 },
    { 0x2200, (0x2588 - 0x2200) / 4 },
};

/* --------------------------------------------------------------- sizes */

static u32 header_size(u32 width, u32 height)
{
    return align_up(align_up(width, 64) * (align_up(height, 16) + 16) / 64, 8192);
}

/* One byte per 16x16 block, in units of 16 of them each way */
static u32 smear_size(u32 width, u32 height)
{
    return align_up(align_up(align_up(width, 64) / 64, 16) *
                    align_up((align_up(height, 16) + 16) / 16, 16), 4096);
}

/* 16 bytes for each 64x16 block; Rockchip's library takes twice that for
 * some sizes, so there is room for four times. */
static u32 motion_size(u32 width, u32 height)
{
    return align_up(align_up(width, 64) / 64 * (align_up(height, 16) / 16) * 64, 4096);
}

unsigned int v510_h264_thumb_size(unsigned int width, unsigned int height)
{
    if (!size_ok(width, height))
        return 0;
    return v580_h264_thumb_size(width, height) + smear_size(width, height) + motion_size(width, height);
}

/* ------------------------------------------------------ picture set-up */

static void setup_picture(const V580_H264Stream *s, const V580_H264Picture *p, V580_Image *im)
{
    const u32 wa = align_up(s->width, 16), ha = align_up(s->height, 16);
    const u32 header = header_size(s->width, s->height);
    const u32 smear = v580_h264_thumb_size(s->width, s->height);
    const u32 motion = smear + smear_size(s->width, s->height);
    /* An I picture predicts from nothing, but the core is given addresses
     * all the same: its own, as the vendor's library does. */
    const u32 ref = p->ref ? p->ref : p->recon;
    const u32 ref_thumb = p->ref ? p->ref_thumb : p->thumb;

    put(im, DTRNS_MAP, 7u << 12);               /* bitstream bytes swapped within 64 bits */
    put(im, FUNC_EN, 3);                        /* clock gating, reset by hardware */

    put(im, ENC_RSL, (wa / 8 - 1) | (ha / 8 - 1) << 16);
    put(im, SRC_FILL, (wa - s->width) | (ha - s->height) << 16);
    put(im, SRC_FMT, 6u << 2 | 1u << 7);        /* NV12 in, 4:2:0 out */
    put(im, ADR_SRC0, p->luma);
    put(im, ADR_SRC1, p->chroma);
    put(im, V510_ADR_SRC2, p->chroma);
    put(im, SRC_STRD0, p->luma_stride);
    put(im, SRC_STRD1, p->chroma_stride);

    put(im, RFPW_H_ADDR, p->recon);
    put(im, RFPW_B_ADDR, p->recon + header);
    put(im, RFPR_H_ADDR, ref);
    put(im, RFPR_B_ADDR, ref + header);
    put(im, DSPW_ADDR, p->thumb);
    put(im, DSPR_ADDR, ref_thumb);
    put(im, V510_SMEAR_WR, p->thumb + smear);
    put(im, V510_SMEAR_RD, ref_thumb + smear);
    put(im, V510_MEIW_ADDR, p->thumb + motion);
    put(im, V510_RFPT_H_ADDR, 0xFFFFFFFFu);
    put(im, V510_RFPT_B_ADDR, 0xFFFFFFFFu);

    put(im, BSBT_ADDR, p->bitstream + p->bitstream_size - 1);
    put(im, BSBB_ADDR, p->bitstream);
    put(im, V510_BSBR_ADDR, p->bitstream);
    put(im, V510_BSBS_ADDR, p->bitstream + p->header_bytes);

    /* The handshake of the two cores: this one tells, and waits for nobody. */
    put(im, V510_DUAL_CORE, 0x14);
}

/* As in vepu580_h264.c, but for the motion information in ENC_PIC and other
 * bits in RDO_CFG. */
static void setup_syntax(const V580_H264Stream *s, const V580_H264Picture *p, V580_Image *im)
{
    const u32 chroma = (u32)(int)s->chroma_qp_offset & 0x1F;
    u32 rdo = 1u << 4 | 1u << 13 | 1u << 29;

    put(im, ENC_PIC, 1u << 2 | 1u << 3 | 1u << 4 | (u32)p->qp << 8);
    put(im, SYNT_NAL, p->ref ? 2 | 1u << 2 : 3 | 5u << 2);
    put(im, SYNT_SPS, (u32)(s->log2_max_frame_num - 4) | 1u << 4 | (u32)(s->log2_max_poc_lsb - 4) << 5);
    put(im, SYNT_PPS, (s->cabac ? 1u : 0) | (s->transform_8x8 ? 1u << 1 : 0) |
                      (u32)s->pic_init_qp << 7 | chroma << 13 | chroma << 18 | 1u << 24);
    put(im, SYNT_SLI0, (p->ref ? 0 : 2) | (u32)p->frame_num << 16);
    put(im, SYNT_SLI1, (p->ref ? 0xFFFF : p->idr_pic_id) | (u32)p->poc_lsb << 16);
    if (s->profile_idc == V580_PROFILE_BASELINE)
        rdo |= 1u << 3 | (s->level_idc <= 30 ? 1 : 0);
    put(im, RDO_CFG, rdo);
}

/* -------------------------------------------------------- rate control */

/*
 * The core stalls on an intra picture when these are 0 (the RFC's board
 * test), so a picture at a fixed QP gets the rate control too, with no room
 * to move and thresholds for an ordinary picture.
 */
static void setup_qp(const V580_H264Stream *s, const V580_H264Picture *p, V580_Image *im)
{
    V580_Qp q;

    q.qp = p->qp;
    q.range = p->qp_range ? p->qp_range : 1;
    q.min = p->qp_range ? p->qp_min : p->qp;
    q.max = p->qp_range ? p->qp_max : p->qp;
    q.block_bits_x16 = p->qp_range ? p->mb_bits_x16 : 0x400;
    q.blocks_per_row = align_up(s->width, 16) / 16;
    q.outer = 4;
    q.last_adjust = 0;
    q.aq = 1u << 1;
    v580_setup_qp(im, &q);
    if (!p->qp_range)
        put(im, RC_QP, (u32)p->qp << 20 | (u32)p->qp << 26);
}

/* -------------------------------------------------------------- tuning */

/* RDO lambda per QP */
static const u32 lambda_qp[52] = {
    9, 11, 14, 17, 22, 27, 34, 43, 54, 69, 86, 109, 137, 173, 218, 274, 345,
    435, 548, 691, 870, 1097, 1382, 1741, 2193, 2763, 3482, 5057, 6372, 8028,
    10115, 12744, 16056, 20230, 25488, 36372, 45826, 57738, 72745, 91653,
    115475, 162529, 204774, 257999, 325059, 452485, 570095, 718275, 990842,
    1248383, 1572864, 1981684,
};

static const unsigned char aq_threshold[16] = {
    0, 0, 0, 0, 3, 3, 5, 5, 8, 8, 8, 15, 15, 20, 25, 25,
};

/* Five bits each, six to a register: I pictures, P pictures */
static const signed char aq_step[2][17] = {
    { -8, -7, -6, -5, -4, -3, -2, -1, 0, 0, 1, 2, 3, 5, 7, 7, 8 },
    { -8, -7, -6, -5, -4, -2, -1, -1, 0, 0, 2, 3, 4, 6, 8, 9, 10 },
};

/* 0x2018 on; what most of it means is not known */
static const u32 sqi_2018[] = {
    0x00180000, 0x00400030, 0x00200010, 0x00600030, 0x00180030, 0x00300060, 0x03010301, 0x04010401,
    0x03000300, 0x00000301, 0x09060906, 0x08060B06, 0x14061409, 0x00001007, 0x0006000A, 0x00003151,
};

static void setup_tuning(const V580_H264Picture *p, V580_Image *im)
{
    const u32 inter = p->ref != 0;
    u32 i;

    for (i = 0; i < 4; i++)
        put(im, AQ_TTHD(i), pack4(aq_threshold[4 * i], aq_threshold[4 * i + 1],
                                  aq_threshold[4 * i + 2], aq_threshold[4 * i + 3]));
    for (i = 0; i < 17; i++)
        im->w[V510_AQ_STEP(i / 6) / 4] |= ((u32)(int)aq_step[inter][i] & 0x1F) << (5 * (i % 6));
    put(im, V510_MADI_ST_THD, pack4(5, 12, 20, 0));
    put(im, V510_MADP_ST_THD0, pack2(4 << 4, 9 << 4));
    put(im, V510_MADP_ST_THD1, 15 << 4);
    put(im, V510_KLUT_OFST, 6);

    for (i = 0; i < 6; i += 2) {
        put(im, INTRA_CST_THD(i), pack2(1, 3));
        put(im, INTRA_CST_THD(i + 1), pack2(6, 8));
    }
    put(im, INTRA_UL_CST_THD, 0xFFF);
    put(im, INTRA_CST_WGT(0), pack4(16, 16, 16, 16));
    put(im, INTRA_CST_WGT(1), pack4(16, 16, 16, 16));
    put(im, INTRA_CST_WGT(2), pack4(22, 26, 20, 22));
    put(im, INTRA_CST_WGT(3), pack4(18, 21, 20, 19));

    put(im, ATR_THD0, pack2(1, 2));
    put(im, ATR_THD1, pack2(inter ? 7 : 6, 45));
    put(im, ATR_WGT16, inter ? pack4(23, 22, 20, 0) : pack4(16, 16, 16, 0));
    put(im, ATR_WGT8, inter ? pack4(24, 24, 24, 0) : pack4(18, 17, 18, 0));
    put(im, ATR_WGT4, inter ? pack4(23, 22, 20, 0) : pack4(16, 16, 16, 0));

    /* Motion search */
    put(im, ME_RNGE, 15 | 15u << 4 | 12u << 8 | 12u << 12);
    put(im, ME_CFG, 0x00F20036);
    put(im, ME_CACH, 64);
    put(im, 0x1760, 0x103);
    put(im, 0x1764, 16 | 48u << 10 | 80u << 20);
    put(im, 0x176C, pack4(4, 4, 4, 4));
    put(im, 0x1770, 1 | 2u << 4);
    put(im, 0x1778, 4 | 4u << 10 | 4u << 20);
    put(im, 0x177C, pack4(64, 96, 128, 0));

    for (i = 0; i < 52; i++)
        put(im, RDO_WGTA_QP(i), lambda_qp[i]);

    /*
     * Bits 14:13 are 1 when this picture or the last one is an I picture,
     * 2 otherwise; bits 11:8 a QP offset that the vendor's library works out
     * from counters of the last picture: -1 and -3 in the traces.
     */
    put(im, V510_SMEAR_OPT_CFG, 16 | (inter ? 0xDu : 0xFu) << 8 | (inter && p->frame_num != 1 ? 2u : 1u) << 13);
    for (i = 0; i < sizeof(sqi_2018) / sizeof(sqi_2018[0]); i++)
        put(im, 0x2018 + 4 * i, sqi_2018[i]);
    put(im, 0x2070, 7u << 16);
    put(im, 0x2074, 15 | 25u << 16);
    put(im, 0x2078, pack4(16, 16, 16, 16));
    put(im, 0x207C, 16);
    put(im, 0x208C, pack2(20, 40));
    put(im, 0x2090, 72);
    put(im, 0x2094, pack4(16, 16, 16, 16));
    put(im, 0x20A4, pack2(8, 16));
    put(im, 0x20A8, 32);
    put(im, 0x20AC, pack4(16, 16, 16, 16));
    put(im, 0x20B4, pack4(1, 4, 1, 4));
    put(im, 0x20B8, pack4(16, 16, 8, 8));
    /* 0x2200 on, the scaling list, stays 0: flat (RDO_CFG) */
}

V580_Result v510_h264_build(const V580_H264Stream *s, const V580_H264Picture *p, V580_Image *image)
{
    /* What the VEPU580 builder takes is what this one takes. */
    V580_Result r = v580_h264_build(s, p, image);
    u32 size;

    clear(image);
    if (r != V580_OK)
        return r;
    if (s->level_idc < 21)
        return V580_BAD_STREAM;
    size = v510_h264_thumb_size(s->width, s->height);
    if (!buffer_ok(p->thumb, size, 4096))
        return V580_BAD_BUFFER;
    if (p->ref && !buffer_ok(p->ref_thumb, size, 4096))
        return V580_BAD_REFERENCE;
    setup_picture(s, p, image);
    setup_syntax(s, p, image);
    setup_qp(s, p, image);
    setup_tuning(p, image);
    return V580_OK;
}
