/*
 * vepu580_priv.h - what the H.264 and the HEVC builder share: registers,
 * packing, the bit writer
 *
 * Register names and fields as in "media: rockchip: Add a VEPU580 stateless
 * video encoder driver", see vepu580_h264.h.
 *
 * Copyright (c) 2026 Arun Iyengar <aiyengar1990@gmail.com> (register
 * layout)
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#ifndef VEPU580_PRIV_H
#define VEPU580_PRIV_H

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
#define CMVW_ADDR               0x029C      /* HEVC: motion vectors of the picture */
#define CMVR_ADDR               0x02A0      /* HEVC: those of the reference */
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
#define SRC_PROC                0x032C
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
#define SYNT_SLI2               0x03C4
#define SYNT_REFM1              0x03CC
#define SLI_CFG                 0x03F0      /* for HEVC the tile, 0: the whole picture */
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
#define IPRD_WGT_QP(n)          (0x1800 + 4 * (n))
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

static inline u32 align_up(u32 v, u32 a)
{
    return (v + a - 1) & ~(a - 1);
}

static inline u32 min_u(u32 a, u32 b)
{
    return a < b ? a : b;
}

static inline void put(V580_Image *im, u32 offset, u32 value)
{
    im->w[offset / 4] = value;
}

static inline u32 pack4(u32 a, u32 b, u32 c, u32 d)
{
    return (a & 0xFF) | (b & 0xFF) << 8 | (c & 0xFF) << 16 | (d & 0xFF) << 24;
}

static inline u32 pack2(u32 lo, u32 hi)
{
    return (lo & 0xFFF) | (hi & 0xFFF) << 16;
}

static inline void clear(V580_Image *im)
{
    u32 i;

    for (i = 0; i < V580_IMAGE_WORDS; i++)
        im->w[i] = 0;
}

static inline int size_ok(u32 width, u32 height)
{
    return width >= V580_MIN_SIDE && width <= V580_MAX_SIDE && !(width & 1) &&
           height >= V580_MIN_SIDE && height <= V580_MAX_SIDE && !(height & 1);
}

static inline int buffer_ok(u32 address, u32 size, u32 align)
{
    return address && size && !(address & (align - 1)) && size - 1 <= 0xFFFFFFFFu - address;
}

/* ------------------------------------------- parameter sets (Annex B) */

typedef struct {
    unsigned char *out;
    u32 size, n;            /* n may pass size: then nothing fits */
    u32 zeros;
    u32 acc, bits;
} Writer;

static inline void raw_byte(Writer *w, u32 v)
{
    if (w->n < w->size)
        w->out[w->n] = (unsigned char)v;
    w->n++;
}

static inline void payload_byte(Writer *w, u32 v)
{
    if (w->zeros >= 2 && v <= 3) {
        raw_byte(w, 3);     /* emulation prevention, 7.4.1 */
        w->zeros = 0;
    }
    raw_byte(w, v);
    w->zeros = v ? 0 : w->zeros + 1;
}

static inline void u(Writer *w, u32 count, u32 value)
{
    while (count--) {
        w->acc = w->acc << 1 | (value >> count & 1);
        if (++w->bits == 8) {
            payload_byte(w, w->acc & 0xFF);
            w->acc = w->bits = 0;
        }
    }
}

static inline void ue(Writer *w, u32 value)
{
    u32 len = 0;

    while ((value + 1) >> (len + 1))
        len++;
    u(w, len, 0);
    u(w, len + 1, value + 1);
}

static inline void se(Writer *w, int value)
{
    ue(w, value > 0 ? 2 * (u32)value - 1 : 2 * (u32)-value);
}

static inline void nal_end(Writer *w)
{
    u(w, 1, 1);
    while (w->bits)
        u(w, 1, 0);
}

/* ------------------------------------------------ in vepu580_h264.c */

/* A picture at a fixed QP, or with the row rate control of the core. */
typedef struct {
    u32 qp;
    u32 range, min, max;            /* range 0: fixed */
    u32 block_bits_x16;             /* a block: a macroblock, or an HEVC CTU */
    u32 blocks_per_row;
    u32 outer;                      /* the outer thresholds, as a multiple of the inner ones */
    u32 last_adjust;
    u32 aq;                         /* adaptive QP: bits 1 and 2 of RC_CFG */
} V580_Qp;

void v580_setup_qp(V580_Image *im, const V580_Qp *q);
/* Chroma distortion weights; inter pictures start at entry 6 */
void v580_setup_chroma(V580_Image *im, u32 inter);
void v580_setup_aq(V580_Image *im, const signed char *step);

#endif /* VEPU580_PRIV_H */
