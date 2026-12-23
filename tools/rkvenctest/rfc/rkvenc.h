/*
 * rkvenc.h - just enough of the kernel to run rkvenc-vepu580.c in a test
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#ifndef RFC_RKVENC_H
#define RFC_RKVENC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

typedef unsigned char u8;
typedef signed char s8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef int s32;
typedef unsigned long long u64;
typedef unsigned int dma_addr_t;

#define BIT(n)              (1u << (n))
#define GENMASK(h, l)       ((~0u >> (31 - (h))) & (~0u << (l)))
#define FIELD_PREP(m, v)    (((u32)(v) << __builtin_ctz(m)) & (m))
#define FIELD_GET(m, v)     (((v) & (m)) >> __builtin_ctz(m))
#define ARRAY_SIZE(a)       (sizeof(a) / sizeof((a)[0]))
#define DIV_ROUND_UP(a, b)  (((a) + (b) - 1) / (b))
#define ALIGN(v, a)         (((v) + (a) - 1) & ~((__typeof__(v))(a) - 1))
#define min(a, b)           ((a) < (b) ? (a) : (b))
#define max(a, b)           ((a) > (b) ? (a) : (b))
#define div_u64(a, b)       ((a) / (b))

#define module_param_named(...) struct unused_param
#define MODULE_PARM_DESC(...)   struct unused_desc
#define GFP_KERNEL          0
#define ENOMEM              12
#define DMA_ATTR_NO_KERNEL_MAPPING 1

#include "rkvenc-regs.h"

struct device { int unused; };
#define dma_alloc_attrs(dev, size, dma, gfp, attrs)     ((void)(dma), calloc(1, size))
#define dma_free_attrs(dev, size, cpu, dma, attrs)      free(cpu)
#define devm_kcalloc(dev, n, size, gfp)                 calloc(n, size)

struct rkvenc_core { u32 *shadow; struct device *dev; };
struct rkvenc_dev { struct rkvenc_core *main_core; u32 *h264_scl; };
struct rkvenc_aux_buf { void *cpu; dma_addr_t dma; size_t size; unsigned long attrs; };
struct rkvenc_raw_fmt { unsigned int hw_fmt; bool rbuv_swap; };
struct rkvenc_coded_fmt_desc { unsigned int size_align; bool ext_line_buf; };

struct v4l2_format_info { u8 comp_planes, bpp[4], hdiv, vdiv; };
static const struct v4l2_format_info nv12_info = { 2, { 1, 2, 0, 0 }, 2, 2 };
#define v4l2_format_info(format)    (&nv12_info)

struct v4l2_pix_format_mplane {
    unsigned int width, height, pixelformat, num_planes;
    struct { unsigned int bytesperline; } plane_fmt[3];
};
struct rkvenc_format { struct { struct v4l2_pix_format_mplane pix_mp; } fmt; };

struct vb2_buffer { dma_addr_t dma; size_t size; };
struct vb2_v4l2_buffer { struct vb2_buffer vb2_buf; };
#define vb2_dma_contig_plane_dma_addr(vb, plane)    ((vb)->dma)
#define vb2_plane_size(vb, plane)                   ((vb)->size)

struct rkvenc_ctx {
    struct rkvenc_dev *dev;
    struct rkvenc_format src_fmt, coded_fmt;
    const struct rkvenc_raw_fmt *raw_fmt;
    const struct rkvenc_coded_fmt_desc *coded_fmt_desc;
    struct rkvenc_aux_buf line_buf;
};
struct rkvenc_run { struct vb2_v4l2_buffer *src, *dst; size_t hdr_bytes; };

struct vepu580_row_rc { s8 qp_adj[9]; unsigned int dthd_outer; };
extern const struct vepu580_row_rc vepu580_h264_row_rc;

static inline void rkvenc_set(struct rkvenc_core *core, u32 reg, u32 val)
{
    core->shadow[reg / 4] = val;
}

static inline void rkvenc_or(struct rkvenc_core *core, u32 reg, u32 val)
{
    core->shadow[reg / 4] |= val;
}

void vepu580_setup_common(struct rkvenc_ctx *ctx, struct rkvenc_core *core, struct rkvenc_run *run);
void vepu580_setup_me(struct rkvenc_core *core, unsigned int width_mbs, unsigned int height_mbs,
                      unsigned int level_idc, bool intra);
void vepu580_setup_h264_tuning(struct rkvenc_dev *rkvenc, struct rkvenc_core *core, bool intra);
void vepu580_setup_hevc_cime(struct rkvenc_core *core, unsigned int width, unsigned int tile_x, unsigned int tile_w);
void vepu580_setup_hevc_me(struct rkvenc_core *core, unsigned int width, unsigned int height, bool colmv_stor,
                           bool colmv_load);
void vepu580_setup_hevc_tuning(struct rkvenc_core *core, bool intra);
void vepu580_setup_row_rc(struct rkvenc_core *core, const struct vepu580_row_rc *cfg, unsigned int qp,
                          unsigned int qp_min, unsigned int qp_max, unsigned int qp_range, u64 target_bits,
                          unsigned int num_blocks, unsigned int blocks_per_row);
void vepu580_setup_fixed_qp(struct rkvenc_core *core, unsigned int qp);
u32 *vepu580_gen_h264_scl(struct device *dev);

#endif
