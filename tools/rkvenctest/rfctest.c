/*
 * rfctest - our register images against those of the RFC driver, register
 * by register, for both codecs (rfc/README.md)
 *
 * The RFC's own functions set everything but the addresses of the
 * reconstruction and the syntax registers. Those come from the V4L2 cores it
 * depends on, so they are written down here with its field names, as its
 * rkvenc-h264.c and rkvenc-hevc.c do it.
 *
 * Copyright (c) 2026 Arun Iyengar <aiyengar1990@gmail.com> (what the
 * syntax registers hold)
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include <stdio.h>

#include "rfc/rkvenc.h"
#include "../../drivers/video/rkvenc/lib/vepu580_h264.h"
#include "../../drivers/video/rkvenc/lib/vepu580_hevc.h"

#define LUMA        0x10000000u
#define RECON       0x20000000u
#define THUMB       0x30000000u
#define BITS        0x40000000u
#define BITS_SIZE   0x200000u
#define REF         0x50000000u
#define REF_THUMB   0x60000000u
#define HEADERS     90u

static V580_Image im;
static u32 shadow[VEPU580_SHADOW_SIZE / 4];
static struct device device;
static struct rkvenc_core core = { shadow, &device };
static struct rkvenc_dev dev = { &core, NULL };
static unsigned int compared, differences, images;

typedef struct {
    unsigned int w, h, inter, ref_intra, qp, range, min, max;
    u64 target;
} Case;

/* Known and harmless: */
static const char *known(u32 reg, int hevc, u32 ours, u32 theirs)
{
    if (reg >= VEPU580_SRC_UDFY && reg <= VEPU580_SRC_UDFO && !ours)
        return "RGB conversion, not used for NV12";
    if (reg == VEPU580_BSBT_ADDR && ours == (theirs & ~127u))
        return "the last byte or its 128 byte block";
    if (!hevc && reg >= VEPU580_SCL_START && (ours ^ theirs) == ((ours ^ theirs) & 0x01000100u))
        return "a bit of the flat scaling table that captures from a board have set";
    return NULL;
}

static void compare(const char *codec, const Case *c, const V580_Range *ranges, unsigned int count)
{
    static const char *said[2][8];
    int hevc = codec[1] == 'E';
    unsigned int r, i, k;

    images++;
    for (r = 0; r < count; r++)
        for (i = 0; i < ranges[r].words; i++) {
            u32 reg = ranges[r].offset + 4 * i, ours = im.w[reg / 4], theirs = shadow[reg / 4];
            const char *why;

            compared++;
            if (ours == theirs)
                continue;
            why = known(reg, hevc, ours, theirs);
            if (!why) {
                if (differences++ < 40)
                    printf("FAIL %s %ux%u %s QP %u range %u: register 0x%04x is 0x%08x, the RFC has 0x%08x\n", codec,
                           c->w, c->h, c->inter ? "P" : "I", c->qp, c->range, reg, ours, theirs);
                continue;
            }
            for (k = 0; k < 8 && said[hevc][k] && said[hevc][k] != why; k++)
                ;
            if (k < 8 && !said[hevc][k]) {
                said[hevc][k] = why;
                printf("%s, from 0x%04x on, differs as known: %s\n", codec, reg, why);
            }
        }
}

/* Everything that is the same for both codecs in the RFC */
static void common(const Case *c, unsigned int align)
{
    static const struct rkvenc_raw_fmt nv12 = { VEPU580_FMT_YUV420SP, false };
    struct rkvenc_coded_fmt_desc desc = { align, false };
    struct vb2_v4l2_buffer src = { { LUMA, 0 } }, dst = { { BITS, BITS_SIZE } };
    struct rkvenc_run run = { &src, &dst, HEADERS };
    struct rkvenc_ctx ctx;

    memset(&ctx, 0, sizeof(ctx));
    ctx.dev = &dev;
    ctx.raw_fmt = &nv12;
    ctx.coded_fmt_desc = &desc;
    ctx.coded_fmt.fmt.pix_mp.width = c->w;
    ctx.coded_fmt.fmt.pix_mp.height = c->h;
    ctx.src_fmt.fmt.pix_mp.height = c->h;
    ctx.src_fmt.fmt.pix_mp.num_planes = 1;
    ctx.src_fmt.fmt.pix_mp.plane_fmt[0].bytesperline = ALIGN(c->w, 16u);
    vepu580_setup_common(&ctx, &core, &run);
}

static void h264(const Case *c)
{
    const unsigned int mbw = DIV_ROUND_UP(c->w, 16), mbh = DIV_ROUND_UP(c->h, 16);
    const u32 header = ALIGN(ALIGN(c->w, 64u) * (ALIGN(c->h, 16u) + 16) / 64, 8192u);
    V580_H264Stream s;
    V580_H264Picture p;

    memset(&s, 0, sizeof(s));
    s.width = c->w;
    s.height = c->h;
    s.profile_idc = 100;
    s.level_idc = 40;
    s.cabac = s.transform_8x8 = 1;
    s.pic_init_qp = 26;
    s.chroma_qp_offset = -6;
    s.log2_max_frame_num = s.log2_max_poc_lsb = 16;
    memset(&p, 0, sizeof(p));
    p.luma = LUMA;
    p.luma_stride = p.chroma_stride = ALIGN(c->w, 16u);
    p.chroma = LUMA + p.luma_stride * c->h;
    p.recon = RECON;
    p.thumb = THUMB;
    p.bitstream = BITS;
    p.bitstream_size = BITS_SIZE;
    p.header_bytes = HEADERS;
    p.src_range = 1;
    p.qp = (unsigned char)c->qp;
    p.qp_range = (unsigned char)c->range;
    p.qp_min = (unsigned char)c->min;
    p.qp_max = (unsigned char)c->max;
    p.mb_bits_x16 = v580_h264_mb_bits_x16(c->w, c->h, c->target);
    p.idr_pic_id = 7;
    if (c->inter) {
        p.ref = REF;
        p.ref_thumb = REF_THUMB;
        p.frame_num = 5;
        p.poc_lsb = 10;
    }
    if (v580_h264_build(&s, &p, &im) != V580_OK) {
        printf("FAIL H.264 %ux%u refused\n", c->w, c->h);
        differences++;
        return;
    }

    common(c, 16);
    rkvenc_or(&core, VEPU580_ENC_PIC, VEPU580_ENC_PIC_CUR_FRM_REF | VEPU580_ENC_PIC_BS_SCP);
    rkvenc_set(&core, VEPU580_H264_SYNT_NAL, FIELD_PREP(VEPU580_H264_NAL_REF_IDC, c->inter ? 2 : 3) |
               FIELD_PREP(VEPU580_H264_NAL_UNIT_TYPE, c->inter ? 1 : 5));
    rkvenc_set(&core, VEPU580_H264_SYNT_SPS, FIELD_PREP(VEPU580_H264_SPS_MAX_FNUM, 12) | VEPU580_H264_SPS_DRCT_8X8 |
               FIELD_PREP(VEPU580_H264_SPS_MPOC_LM4, 12));
    rkvenc_set(&core, VEPU580_H264_SYNT_PPS, VEPU580_H264_PPS_ETPY_MODE | VEPU580_H264_PPS_TRNS_8X8 |
               FIELD_PREP(VEPU580_H264_PPS_PIC_INIT_QP, 26) | FIELD_PREP(VEPU580_H264_PPS_CB_OFST, -6 & 0x1f) |
               FIELD_PREP(VEPU580_H264_PPS_CR_OFST, -6 & 0x1f) | VEPU580_H264_PPS_DBF_CP_FLG);
    rkvenc_set(&core, VEPU580_H264_SYNT_SLI0,
               FIELD_PREP(VEPU580_H264_SLI0_SLI_TYPE, c->inter ? VEPU580_H264_SLI_TYPE_P : VEPU580_H264_SLI_TYPE_I) |
               FIELD_PREP(VEPU580_H264_SLI0_FRM_NUM, c->inter ? 5 : 0));
    rkvenc_set(&core, VEPU580_H264_SYNT_SLI1, FIELD_PREP(VEPU580_H264_SLI1_IDR_PID, c->inter ? 0xffff : 7) |
               FIELD_PREP(VEPU580_H264_SLI1_POC_LSB, c->inter ? 10 : 0));
    rkvenc_set(&core, VEPU580_RDO_CFG, VEPU580_RDO_CFG_INTER_4X4 | VEPU580_RDO_CFG_CHRM_SPCL | VEPU580_RDO_CFG_CCWA_E |
               VEPU580_RDO_CFG_ATR_E);
    rkvenc_set(&core, VEPU580_RFPW_H_ADDR, RECON);
    rkvenc_set(&core, VEPU580_RFPW_B_ADDR, RECON + header);
    rkvenc_set(&core, VEPU580_DSPW_ADDR, THUMB);
    if (c->inter) {
        rkvenc_set(&core, VEPU580_RFPR_H_ADDR, REF);
        rkvenc_set(&core, VEPU580_RFPR_B_ADDR, REF + header);
        rkvenc_set(&core, VEPU580_DSPR_ADDR, REF_THUMB);
    }
    vepu580_setup_me(&core, mbw, mbh, 40, !c->inter);
    vepu580_setup_h264_tuning(&dev, &core, !c->inter);
    if (c->range)
        vepu580_setup_row_rc(&core, &vepu580_h264_row_rc, c->qp, c->min, c->max, c->range, c->target, mbw * mbh, mbw);
    else
        vepu580_setup_fixed_qp(&core, c->qp);
    compare("H.264", c, v580_ranges, V580_NUM_RANGES);
}

static void hevc(const Case *c)
{
    static const struct vepu580_row_rc row_rc = { { -2, -1, 0, 1, 2, 0, 0, 0, 0 }, 2 };
    const unsigned int cols = DIV_ROUND_UP(c->w, 64), rows = DIV_ROUND_UP(c->h, 64), ctus = cols * (rows + 1);
    const u32 header = ALIGN(ctus * 64, 8192u), motion = ALIGN(ctus * 256, 4096u);
    unsigned int log2 = 0;
    V580_HevcStream s;
    V580_HevcPicture p;

    memset(&s, 0, sizeof(s));
    s.width = c->w;
    s.height = c->h;
    s.level_idc = 41;
    s.pic_init_qp = 26;
    s.sao = s.tmvp = 1;
    memset(&p, 0, sizeof(p));
    p.luma = LUMA;
    p.luma_stride = p.chroma_stride = ALIGN(c->w, 16u);
    p.chroma = LUMA + p.luma_stride * c->h;
    p.recon = RECON;
    p.thumb = THUMB;
    p.bitstream = BITS;
    p.bitstream_size = BITS_SIZE;
    p.header_bytes = HEADERS;
    p.src_range = 1;
    p.qp = (unsigned char)c->qp;
    p.qp_range = (unsigned char)c->range;
    p.qp_min = (unsigned char)c->min;
    p.qp_max = (unsigned char)c->max;
    p.ctu_bits_x16 = v580_hevc_ctu_bits_x16(c->w, c->h, c->target);
    if (c->inter) {
        p.ref = REF;
        p.ref_thumb = REF_THUMB;
        p.ref_intra = (unsigned char)c->ref_intra;
        p.poc_lsb = 5;
    }
    if (v580_hevc_build(&s, &p, &im) != V580_OK) {
        printf("FAIL HEVC %ux%u refused\n", c->w, c->h);
        differences++;
        return;
    }
    if (v580_hevc_recon_size(c->w, c->h) != header + ctus * 6144 ||
        v580_hevc_thumb_size(c->w, c->h) != motion + ALIGN(ctus * 96, 4096u)) {
        printf("FAIL HEVC %ux%u: buffer sizes\n", c->w, c->h);
        differences++;
    }

    while (1u << log2 < cols * rows)
        log2++;
    common(c, 8);
    rkvenc_set(&core, VEPU580_DTRNS_CFG, c->inter ? VEPU580_DTRNS_CFG_DSPR_OTSD : 0);
    rkvenc_set(&core, VEPU580_SRC_PROC, VEPU580_SRC_PROC_TXA_EN);
    rkvenc_or(&core, VEPU580_ENC_PIC, FIELD_PREP(VEPU580_ENC_PIC_ENC_STND, VEPU580_ENC_STND_HEVC) |
              VEPU580_ENC_PIC_CUR_FRM_REF | VEPU580_ENC_PIC_BS_SCP |
              FIELD_PREP(VEPU580_ENC_PIC_NUM_PIC_TOT_CUR, c->inter) | FIELD_PREP(VEPU580_ENC_PIC_LOG2_CTU_NUM, log2));
    rkvenc_set(&core, VEPU580_HEVC_SYNT_NAL, FIELD_PREP(VEPU580_HEVC_NAL_UNIT_TYPE, c->inter ? 1 : 19));
    rkvenc_set(&core, VEPU580_HEVC_SYNT_SPS, FIELD_PREP(VEPU580_HEVC_SPS_LOG2_MAX_POC_LSB, 12) |
               VEPU580_HEVC_SPS_SAO_EN | VEPU580_HEVC_SPS_TMVP_EN | VEPU580_HEVC_SPS_STRG_INTRA_SMTH);
    rkvenc_set(&core, VEPU580_HEVC_SYNT_PPS, FIELD_PREP(VEPU580_HEVC_PPS_PIC_INIT_QP, 26) |
               FIELD_PREP(VEPU580_HEVC_PPS_CU_QP_DLT_DEPTH, 2) | VEPU580_HEVC_PPS_CU_QP_DLT_EN);
    rkvenc_set(&core, VEPU580_HEVC_SYNT_SLI0, FIELD_PREP(VEPU580_HEVC_SLI0_SLI_TYPE, c->inter ? 1 : 2) |
               VEPU580_HEVC_SLI0_MRG_UP_FLG | VEPU580_HEVC_SLI0_MRG_LFT_FLG | VEPU580_HEVC_SLI0_SAO_CHRM_FLG |
               VEPU580_HEVC_SLI0_SAO_LUMA_FLG | (c->inter ? VEPU580_HEVC_SLI0_TMPRL_MVP_E : 0) |
               VEPU580_HEVC_SLI0_PIC_OUT_FLG);
    rkvenc_set(&core, VEPU580_HEVC_SYNT_SLI1, FIELD_PREP(VEPU580_HEVC_SLI1_SLI_QP, c->qp) |
               FIELD_PREP(VEPU580_HEVC_SLI1_MAX_MRG_CND, 2) | VEPU580_HEVC_SLI1_COL_FRM_L0_FLG);
    rkvenc_set(&core, VEPU580_HEVC_SYNT_SLI2, FIELD_PREP(VEPU580_HEVC_SLI2_POC_LSB, c->inter ? 5 : 0));
    if (c->inter)
        rkvenc_set(&core, VEPU580_HEVC_SYNT_REFM1, FIELD_PREP(VEPU580_HEVC_REFM1_USED_BY_S0, 1) |
                   FIELD_PREP(VEPU580_HEVC_REFM1_NUM_NEG_PICS, 1));
    rkvenc_set(&core, VEPU580_RDO_CFG, VEPU580_HEVC_RDO_CFG_CHRM_SPCL |
               FIELD_PREP(VEPU580_HEVC_RDO_CFG_CU_INTER_E, 0x6db) | FIELD_PREP(VEPU580_HEVC_RDO_CFG_CU_INTRA_E, 0xf) |
               VEPU580_HEVC_RDO_CFG_CCWA_E);
    rkvenc_set(&core, VEPU580_RFPW_H_ADDR, RECON);
    rkvenc_set(&core, VEPU580_RFPW_B_ADDR, RECON + header);
    rkvenc_set(&core, VEPU580_DSPW_ADDR, THUMB);
    rkvenc_set(&core, VEPU580_CMVW_ADDR, THUMB + motion);
    if (c->inter) {
        rkvenc_set(&core, VEPU580_RFPR_H_ADDR, REF);
        rkvenc_set(&core, VEPU580_RFPR_B_ADDR, REF + header);
        rkvenc_set(&core, VEPU580_DSPR_ADDR, REF_THUMB);
        rkvenc_set(&core, VEPU580_CMVR_ADDR, REF_THUMB + motion);
    }
    vepu580_setup_hevc_me(&core, ALIGN(c->w, 8u), ALIGN(c->h, 8u), c->inter, c->inter && !c->ref_intra);
    vepu580_setup_hevc_tuning(&core, !c->inter);
    if (c->range)
        vepu580_setup_row_rc(&core, &row_rc, c->qp, c->min, c->max, c->range, c->target, cols * rows, cols);
    else
        vepu580_setup_fixed_qp(&core, c->qp);
    rkvenc_set(&core, VEPU580_HEVC_TILE_CFG, 0);
    vepu580_setup_hevc_cime(&core, ALIGN(c->w, 8u), 0, cols);
    compare("HEVC", c, v580_hevc_ranges, V580_HEVC_NUM_RANGES);
}

int main(void)
{
    static const unsigned int sides[] = { 64, 66, 98, 128, 176, 180, 256, 322, 352, 480, 512, 576, 640, 720, 854, 1024,
                                          1080, 1280, 1440, 1920, 2048, 2160, 2560, 2688, 3840, 4096 };
    unsigned int i, j, k;

    dev.h264_scl = vepu580_gen_h264_scl(&device);
    for (i = 0; i < ARRAY_SIZE(sides); i++)
        for (j = 0; j < ARRAY_SIZE(sides); j++)
            for (k = 0; k < 6; k++) {
                Case c = { sides[i], sides[j], k & 1, k == 5, (7 * i + 11 * j + 13 * k) % 52, 0, 0, 0, 0 };

                if (k >= 2) {                               /* with row rate control */
                    c.range = 1 + (i + j) % 15;
                    c.min = c.qp / 2;
                    c.max = 51;
                    c.target = (u64)c.w * c.h * (1 + (i * j + k) % 40) / 10;
                }
                h264(&c);
                hevc(&c);
            }
    printf("RFC driver: %u images, %u registers compared, %u differ\n", images, compared, differences);
    return differences != 0;
}
