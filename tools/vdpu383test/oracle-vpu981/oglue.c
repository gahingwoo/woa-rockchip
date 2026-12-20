/*
 * oglue.c - mainline's VPU981 AV1 code on a host context, for oracle.c:
 * one hantro_ctx, its register file, its DMA buffers at made-up addresses
 * and the names of those buffers.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */
#include "hantro.h"
#include "oglue.h"

#define MAX_SURF 32

static struct hantro_dev g_vpu;
static struct hantro_ctx g_ctx;
static struct hantro_decoded_buffer g_dst[MAX_SURF];
static struct vb2_v4l2_buffer g_src;
static uint32_t g_ref_dma[MAX_SURF];
static uint32_t g_next_dma = 0xA0000000u;

void *dma_alloc_coherent(void *dev, size_t size, dma_addr_t *dma, int gfp)
{
    (void)dev;
    (void)gfp;
    *dma = g_next_dma;
    g_next_dma += (uint32_t)((size + 0xFFFFFF) & ~(size_t)0xFFFFFF);
    return calloc(1, size);
}

void dma_free_coherent(void *dev, size_t size, void *cpu, dma_addr_t dma)
{
    (void)dev;
    (void)size;
    (void)dma;
    free(cpu);
}

void *hantro_get_ctrl(struct hantro_ctx *ctx, u32 id)
{
    if (id == V4L2_CID_STATELESS_AV1_SEQUENCE)
        return (void *)ctx->seq;
    if (id == V4L2_CID_STATELESS_AV1_FRAME)
        return (void *)ctx->frame;
    if (id == V4L2_CID_STATELESS_AV1_FILM_GRAIN)
        return (void *)ctx->fg;
    return NULL;
}

struct v4l2_ctrl *v4l2_ctrl_find(int *handler, u32 id)
{
    (void)handler;
    return id == V4L2_CID_STATELESS_AV1_TILE_GROUP_ENTRY ? &g_ctx.tge : NULL;
}

dma_addr_t hantro_get_dec_buf_addr(struct hantro_ctx *ctx, struct vb2_buffer *vb)
{
    (void)ctx;
    return g_ref_dma[vb->index];
}

int og_init(unsigned pic_w, unsigned pic_h, unsigned bit_depth, unsigned stride, const uint32_t *ref_dma,
            const uint32_t *out_dma, unsigned nsurf, uint32_t strm_dma, uint32_t strm_size)
{
    unsigned i;

    rockchip_vpu981_av1_dec_exit(&g_ctx);
    memset(&g_vpu, 0, sizeof(g_vpu));
    memset(&g_ctx, 0, sizeof(g_ctx));
    g_ctx.dev = &g_vpu;
    g_ctx.bit_depth = (int)bit_depth;
    g_ctx.dst_fmt.width = pic_w;
    g_ctx.dst_fmt.height = pic_h;
    g_ctx.dst_fmt.pixelformat = bit_depth > 8 ? V4L2_PIX_FMT_P010 : V4L2_PIX_FMT_NV12;
    g_ctx.dst_fmt.plane_fmt[0].bytesperline = stride;
    for (i = 0; i < nsurf && i < MAX_SURF; i++) {
        memset(&g_dst[i], 0, sizeof(g_dst[i]));
        g_dst[i].base.vb.vb2_buf.index = i;
        g_dst[i].base.vb.vb2_buf.dma = out_dma[i];
        g_ref_dma[i] = ref_dma[i];
    }
    memset(&g_src, 0, sizeof(g_src));
    g_src.vb2_buf.dma = strm_dma;
    g_src.vb2_buf.size = strm_size;
    return rockchip_vpu981_av1_dec_init(&g_ctx);
}

int og_run(const struct v4l2_ctrl_av1_sequence *seq, const struct v4l2_ctrl_av1_frame *frame,
           const struct v4l2_ctrl_av1_film_grain *fg, const struct v4l2_ctrl_av1_tile_group_entry *tge,
           unsigned ntge, unsigned cur, uint64_t ts, uint32_t len)
{
    g_ctx.seq = seq;
    g_ctx.frame = frame;
    g_ctx.fg = fg;
    g_ctx.tge.p_cur.p = (void *)tge;
    g_ctx.tge.elems = ntge;
    g_src.vb2_buf.timestamp = ts;
    g_src.vb2_buf.payload = len;
    g_ctx.src = &g_src;
    g_ctx.dst = &g_dst[cur].base.vb;
    return rockchip_vpu981_av1_dec_run(&g_ctx);
}

/* the decoder done: its output CDFs, rk3588_vpu981_irq(), then
 * rockchip_vpu981_av1_dec_done() */
void og_done(const uint8_t *cdf_out, size_t n)
{
    memcpy(g_ctx.av1_dec.prob_tbl_out.cpu, cdf_out, n);
    g_vpu.regs[1] = 0;
    g_vpu.regs[2] = 1u << 10;
    rockchip_vpu981_av1_dec_done(&g_ctx);
}

const uint32_t *og_regs(void)
{
    return g_vpu.regs;
}

/* a DMA address as buffer name + offset */
int og_name(uint32_t a, char *buf, size_t n)
{
    struct hantro_av1_dec_hw_ctx *d = &g_ctx.av1_dec;
    const struct { const char *name; struct hantro_aux_buf *b; } t[] = {
        { "global_model", &d->global_model }, { "tile_info", &d->tile_info }, { "film_grain", &d->film_grain },
        { "prob_tbl", &d->prob_tbl }, { "prob_tbl_out", &d->prob_tbl_out }, { "tile_buf", &d->tile_buf },
        { "db_data_col", &d->db_data_col }, { "db_ctrl_col", &d->db_ctrl_col }, { "cdef_col", &d->cdef_col },
        { "sr_col", &d->sr_col }, { "lr_col", &d->lr_col },
    };
    unsigned i;

    for (i = 0; i < sizeof(t) / sizeof(t[0]); i++)
        if (t[i].b->cpu && a >= t[i].b->dma && a < t[i].b->dma + t[i].b->size) {
            snprintf(buf, n, "%s+0x%x", t[i].name, a - t[i].b->dma);
            return 1;
        }
    return 0;
}

const uint8_t *og_buf(const char *name)
{
    struct hantro_av1_dec_hw_ctx *d = &g_ctx.av1_dec;

    if (!strcmp(name, "global_model"))
        return d->global_model.cpu;
    if (!strcmp(name, "tile_info"))
        return d->tile_info.cpu;
    if (!strcmp(name, "film_grain"))
        return d->film_grain.cpu;
    if (!strcmp(name, "prob_tbl"))
        return d->prob_tbl.cpu;
    return NULL;
}
