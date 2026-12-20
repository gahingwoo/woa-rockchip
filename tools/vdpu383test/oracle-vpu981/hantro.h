/*
 * hantro.h - just enough of mainline's hantro driver for
 * rockchip_vpu981_hw_av1_dec.c, rockchip_av1_entropymode.c and
 * rockchip_av1_filmgrain.c to build on a host, for oracle.c. The register
 * file is an array; DMA buffers are host memory at made-up addresses.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */
#ifndef ORACLE_HANTRO_H
#define ORACLE_HANTRO_H

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <stddef.h>
#include <stdbool.h>
#include <stdio.h>
#include <linux/videodev2.h>
#include <linux/v4l2-controls.h>

#include "ktypes.h"
typedef uint32_t dma_addr_t;
#ifndef V4L2_PIX_FMT_NV15
#define V4L2_PIX_FMT_NV15 v4l2_fourcc('N', 'V', '1', '5')
#endif

#define BIT(n)                  (1UL << (n))
#define ALIGN(x, a)             (((x) + (a) - 1) & ~((__typeof__(x))(a) - 1))
#define DIV_ROUND_UP(n, d)      (((n) + (d) - 1) / (d))
#define S16_MIN                 (-32768)
#define S16_MAX                 32767
#define clamp(v, lo, hi)        ((v) < (lo) ? (lo) : (v) > (hi) ? (hi) : (v))
#define clamp_val(v, lo, hi)    clamp((__typeof__(v))(v), (__typeof__(v))(lo), (__typeof__(v))(hi))
#define max(a, b)               ((a) > (b) ? (a) : (b))
#define min_t(t, a, b)          ((t)(a) < (t)(b) ? (t)(a) : (t)(b))
#define WARN_ON(x)              (x)
#define pr_warn(...)            fprintf(stderr, __VA_ARGS__)
#define GFP_KERNEL              0
#define kzalloc(n, f)           calloc(1, (n))
#define kfree(p)                free(p)
#define container_of(p, t, m)   ((t *)((char *)(p) - offsetof(t, m)))
#define abs(x)                  ((x) < 0 ? -(x) : (x))

#include "rockchip_av1_entropymode.h"
#include "rockchip_av1_filmgrain.h"

struct hantro_reg {
    u32 base;
    u32 shift;
    u32 mask;
};

struct hantro_aux_buf {
    void *cpu;
    dma_addr_t dma;
    size_t size;
    unsigned long attrs;
};

#define AV1_MAX_FRAME_BUF_COUNT (V4L2_AV1_TOTAL_REFS_PER_FRAME + 1)

struct hantro_av1_dec_ctrls {
    const struct v4l2_ctrl_av1_sequence *sequence;
    const struct v4l2_ctrl_av1_tile_group_entry *tile_group_entry;
    const struct v4l2_ctrl_av1_frame *frame;
    const struct v4l2_ctrl_av1_film_grain *film_grain;
};

struct vb2_buffer {
    unsigned int index;
    u64 timestamp;
    dma_addr_t dma;
    unsigned long payload, size;
};
struct vb2_v4l2_buffer {
    struct vb2_buffer vb2_buf;
};
struct v4l2_m2m_buffer {
    struct vb2_v4l2_buffer vb;
};
struct hantro_av1_decoded_buffer_info {
    size_t chroma_offset;
    size_t mv_offset;
};
struct hantro_decoded_buffer {
    struct v4l2_m2m_buffer base;
    struct hantro_av1_decoded_buffer_info av1;
};

struct hantro_av1_frame_ref {
    int width;
    int height;
    int mi_cols;
    int mi_rows;
    u64 timestamp;
    enum v4l2_av1_frame_type frame_type;
    bool used;
    u32 order_hint;
    u32 order_hints[V4L2_AV1_TOTAL_REFS_PER_FRAME];
    struct vb2_v4l2_buffer *vb2_ref;
};

struct hantro_av1_dec_hw_ctx {
    struct hantro_aux_buf db_data_col;
    struct hantro_aux_buf db_ctrl_col;
    struct hantro_aux_buf cdef_col;
    struct hantro_aux_buf sr_col;
    struct hantro_aux_buf lr_col;
    struct hantro_aux_buf global_model;
    struct hantro_aux_buf tile_info;
    struct hantro_aux_buf segment;
    struct hantro_aux_buf film_grain;
    struct hantro_aux_buf prob_tbl;
    struct hantro_aux_buf prob_tbl_out;
    struct hantro_aux_buf tile_buf;
    struct hantro_av1_dec_ctrls ctrls;
    struct hantro_av1_frame_ref frame_refs[AV1_MAX_FRAME_BUF_COUNT];
    u32 ref_frame_sign_bias[V4L2_AV1_TOTAL_REFS_PER_FRAME];
    unsigned int num_tile_cols_allocated;
    struct av1cdfs *cdfs;
    struct mvcdfs  *cdfs_ndvc;
    struct av1cdfs default_cdfs;
    struct mvcdfs  default_cdfs_ndvc;
    struct av1cdfs cdfs_last[NUM_REF_FRAMES];
    struct mvcdfs  cdfs_last_ndvc[NUM_REF_FRAMES];
    int current_frame_index;
};

struct hantro_dev {
    void *dev;
    u32 regs[512];
};

struct v4l2_ctrl {
    unsigned int elems;
    union {
        void *p;
    } p_cur;
};

struct hantro_ctx {
    struct hantro_dev *dev;
    struct hantro_av1_dec_hw_ctx av1_dec;
    struct v4l2_pix_format_mplane dst_fmt;
    int bit_depth;
    int ctrl_handler;
    /* the oracle's */
    const void *seq, *frame, *fg;
    struct v4l2_ctrl tge;
    struct vb2_v4l2_buffer *src, *dst;
};

struct hantro_postproc_ops {
    void (*enable)(struct hantro_ctx *ctx);
    void (*disable)(struct hantro_ctx *ctx);
};
extern const struct hantro_postproc_ops rockchip_vpu981_postproc_ops;

#define VB2_BUF_STATE_DONE  0
#define VB2_BUF_STATE_ERROR 1

static inline void vdpu_write(struct hantro_dev *vpu, u32 val, u32 reg)
{
    vpu->regs[reg / 4] = val;
}

static inline u32 vdpu_read(struct hantro_dev *vpu, u32 reg)
{
    return vpu->regs[reg / 4];
}

static inline void hantro_reg_write(struct hantro_dev *vpu, const struct hantro_reg *reg, u32 val)
{
    u32 v = vdpu_read(vpu, reg->base);

    v &= ~(reg->mask << reg->shift);
    v |= ((val & reg->mask) << reg->shift);
    vdpu_write(vpu, v, reg->base);
}

static inline void hantro_write_addr(struct hantro_dev *vpu, unsigned long offset, dma_addr_t addr)
{
    vdpu_write(vpu, addr & 0xffffffff, offset);
}

void *dma_alloc_coherent(void *dev, size_t size, dma_addr_t *dma, int gfp);
void dma_free_coherent(void *dev, size_t size, void *cpu, dma_addr_t dma);

void *hantro_get_ctrl(struct hantro_ctx *ctx, u32 id);
struct v4l2_ctrl *v4l2_ctrl_find(int *handler, u32 id);

static inline struct vb2_v4l2_buffer *hantro_get_src_buf(struct hantro_ctx *ctx) { return ctx->src; }
static inline struct vb2_v4l2_buffer *hantro_get_dst_buf(struct hantro_ctx *ctx) { return ctx->dst; }
static inline struct hantro_decoded_buffer *vb2_to_hantro_decoded_buf(struct vb2_buffer *buf)
{
    return container_of(buf, struct hantro_decoded_buffer, base.vb.vb2_buf);
}
dma_addr_t hantro_get_dec_buf_addr(struct hantro_ctx *ctx, struct vb2_buffer *vb);
static inline dma_addr_t vb2_dma_contig_plane_dma_addr(struct vb2_buffer *vb, int plane) { (void)plane; return vb->dma; }
static inline unsigned long vb2_get_plane_payload(struct vb2_buffer *vb, int plane) { (void)plane; return vb->payload; }
static inline unsigned long vb2_plane_size(struct vb2_buffer *vb, int plane) { (void)plane; return vb->size; }
static inline void hantro_start_prepare_run(struct hantro_ctx *ctx) { rockchip_vpu981_postproc_ops.enable(ctx); }
static inline void hantro_end_prepare_run(struct hantro_ctx *ctx) { (void)ctx; }
static inline void hantro_irq_done(struct hantro_dev *vpu, int state) { (void)vpu; (void)state; }

int rockchip_vpu981_av1_dec_init(struct hantro_ctx *ctx);
void rockchip_vpu981_av1_dec_exit(struct hantro_ctx *ctx);
int rockchip_vpu981_av1_dec_run(struct hantro_ctx *ctx);
void rockchip_vpu981_av1_dec_done(struct hantro_ctx *ctx);

#endif
