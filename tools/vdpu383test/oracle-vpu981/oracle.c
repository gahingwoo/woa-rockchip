/*
 * oracle.c - lib/vpu981_av1.c against mainline Linux's own code for the
 * RK3588 AV1 decoder, off the board.
 *
 * Every frame of an IVF stream goes through both: the library, given what
 * a D3D11 host gives a decoder (DXVA_PicParams_AV1 and the tiles), and
 * mainline's rockchip_vpu981_hw_av1_dec.c (built on the host by oglue.c),
 * given the V4L2 controls a V4L2 client would pass, made here from the
 * parser's view of the stream (sequence header, reference slots,
 * refresh_frame_flags, error_resilient_mode, SkipModeFrame, TileSizeBytes,
 * the tiles' offsets in the frame's OBUs). Compared after each frame: the
 * whole register file (as the hardware holds it, fields a frame does not
 * write included; buffer addresses by buffer and offset) and the contents
 * of the global motion, tile, film grain and input CDF buffers. After each
 * frame the same made-up "adapted CDFs" go to both as the decoder's
 * output, so the CDF bookkeeping (per slot in mainline, per surface in the
 * library) is compared too.
 *
 *   oracle981 STREAM.ivf [--dxva-only] [-v]
 *
 * --dxva-only: the library works out TileSizeBytes and error_resilient_mode
 * itself, as it has to under D3D11 (otherwise it is given the parser's).
 * Build: see build.sh (needs a Linux tree for the mainline sources).
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../av1parse.h"
#include "../../../drivers/video/vdpu383/lib/vpu981_av1.h"
#include "../../../drivers/video/vdpu383/vdpu383_ioctl.h"
#include "../../../drivers/video/vdpu383/vdpu383_check.h"
#include "oglue.h"

#define NSURF       AV1_MAX_SLOTS
#define STRM_DMA    0x10000000u
#define AUX_DMA     0x20000000u
#define REF_DMA(i)  (0x30000000u + (i) * 0x01000000u)
#define OUT_DMA(i)  (0x50000000u + (i) * 0x01000000u)
#define STRM_SIZE   (8u << 20)
#define FG_BYTES    (768 + 8192 + 4096)

typedef struct Run {
    Av1Parser *p;
    V981_Av1State *st;
    V981_Av1Surface surf[NSURF];
    uint8_t *aux;
    unsigned aux_size, pic_w, pic_h, bd, stride;
    unsigned long long surf_ts[NSURF];
    int dxva_only, verbose;
    unsigned frames, bad_frames, bad_regs, bad_bufs;
    uint8_t *strm;
} Run;

static unsigned align_up(unsigned v, unsigned a) { return (v + a - 1) & ~(a - 1); }

/* the library's buffers by name (its aux layout, the column buffers as
 * the builder lays them out for this frame) */
static int lib_name(const Run *r, const V383_DXVA_PicParams_AV1 *pp, uint32_t a, char *buf, size_t n)
{
    unsigned h64 = align_up(pp->height, 64), hsb = h64 / 64, stripes = ((h64 + 8) + 63) / 64, cols = pp->tiles.cols;
    unsigned bd = r->bd, off;
    struct { const char *name; unsigned off, size; } t[11];
    unsigned i, k = 0;

    t[k].name = "global_model"; t[k].off = V981_AUX_GLOBAL_MODEL; t[k++].size = 2048;
    t[k].name = "tile_info"; t[k].off = V981_AUX_TILE_INFO; t[k++].size = 2048;
    t[k].name = "tile_buf"; t[k].off = V981_AUX_TILE_BUF; t[k++].size = 4096;
    t[k].name = "film_grain"; t[k].off = V981_AUX_FILM_GRAIN; t[k++].size = 14336;
    t[k].name = "prob_tbl"; t[k].off = V981_AUX_PROB_TBL; t[k++].size = 12288;
    t[k].name = "prob_tbl_out"; t[k].off = V981_AUX_PROB_TBL_OUT; t[k++].size = 12288;
    off = V981_AUX_COLS;
    t[k].name = "db_data_col"; t[k].off = off; t[k].size = align_up(h64 * 12 * bd / 8, 128) * cols; off += t[k++].size;
    t[k].name = "db_ctrl_col"; t[k].off = off; t[k].size = align_up(h64 * 2 * 16 / 4, 128) * cols; off += t[k++].size;
    t[k].name = "cdef_col"; t[k].off = off; t[k].size = align_up(hsb * 44 * bd * 16 / 8, 128) * cols; off += t[k++].size;
    t[k].name = "sr_col"; t[k].off = off; t[k].size = align_up(hsb * (3040 + 1280), 128) * cols; off += t[k++].size;
    t[k].name = "lr_col"; t[k].off = off; t[k].size = align_up(stripes * 1536 * bd / 8, 128) * cols; k++;
    for (i = 0; i < k; i++)
        if (a >= AUX_DMA + t[i].off && a < AUX_DMA + t[i].off + t[i].size) {
            snprintf(buf, n, "%s+0x%x", t[i].name, a - AUX_DMA - t[i].off);
            return 1;
        }
    return 0;
}

static void fake_cdf(uint8_t *p, unsigned frame)
{
    uint32_t x = 0x9E3779B9u ^ (frame * 0x85EBCA6Bu);
    unsigned i;

    for (i = 0; i < V981_AV1_CDFS_BYTES; i++) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        p[i] = (uint8_t)x;
    }
}

/* the V4L2 controls a V4L2 client would pass for this frame */
static void make_v4l2(Run *r, const Av1Picture *pic, struct v4l2_ctrl_av1_sequence *seq,
                      struct v4l2_ctrl_av1_frame *f, struct v4l2_ctrl_av1_film_grain *fg,
                      struct v4l2_ctrl_av1_tile_group_entry *tge, const V383_DXVA_Tile_AV1 *tiles)
{
    const V383_DXVA_PicParams_AV1 *pp = &pic->pp;
    const Av1Seq *s = &r->p->seq;
    unsigned i, j, ft = V383_AV1_FRAME_TYPE(pp), uses_lr = 0;

    memset(seq, 0, sizeof(*seq));
    seq->flags = (s->sb128 ? V4L2_AV1_SEQUENCE_FLAG_USE_128X128_SUPERBLOCK : 0) |
                 (s->filter_intra ? V4L2_AV1_SEQUENCE_FLAG_ENABLE_FILTER_INTRA : 0) |
                 (s->intra_edge ? V4L2_AV1_SEQUENCE_FLAG_ENABLE_INTRA_EDGE_FILTER : 0) |
                 (s->interintra ? V4L2_AV1_SEQUENCE_FLAG_ENABLE_INTERINTRA_COMPOUND : 0) |
                 (s->masked_compound ? V4L2_AV1_SEQUENCE_FLAG_ENABLE_MASKED_COMPOUND : 0) |
                 (s->warped_motion ? V4L2_AV1_SEQUENCE_FLAG_ENABLE_WARPED_MOTION : 0) |
                 (s->dual_filter ? V4L2_AV1_SEQUENCE_FLAG_ENABLE_DUAL_FILTER : 0) |
                 (s->order_hint ? V4L2_AV1_SEQUENCE_FLAG_ENABLE_ORDER_HINT : 0) |
                 (s->jnt_comp ? V4L2_AV1_SEQUENCE_FLAG_ENABLE_JNT_COMP : 0) |
                 (s->ref_frame_mvs ? V4L2_AV1_SEQUENCE_FLAG_ENABLE_REF_FRAME_MVS : 0) |
                 (s->superres ? V4L2_AV1_SEQUENCE_FLAG_ENABLE_SUPERRES : 0) |
                 (s->cdef ? V4L2_AV1_SEQUENCE_FLAG_ENABLE_CDEF : 0) |
                 (s->restoration ? V4L2_AV1_SEQUENCE_FLAG_ENABLE_RESTORATION : 0) |
                 (s->film_grain_present ? V4L2_AV1_SEQUENCE_FLAG_FILM_GRAIN_PARAMS_PRESENT : 0);
    seq->order_hint_bits = (unsigned char)s->order_hint_bits;
    seq->bit_depth = (unsigned char)s->bit_depth;

    memset(f, 0, sizeof(*f));
    f->tile_info.tile_cols = pp->tiles.cols;
    f->tile_info.tile_rows = pp->tiles.rows;
    f->tile_info.context_update_tile_id = (unsigned char)pp->tiles.context_update_id;
    for (i = 0; i < pp->tiles.cols; i++)
        f->tile_info.width_in_sbs_minus_1[i] = pp->tiles.widths[i] - 1u;
    for (i = 0; i < pp->tiles.rows; i++)
        f->tile_info.height_in_sbs_minus_1[i] = pp->tiles.heights[i] - 1u;
    f->tile_info.tile_size_bytes = pic->extra.tile_size_bytes;

    f->quantization.base_q_idx = pp->quantization.base_qindex;
    f->quantization.delta_q_y_dc = pp->quantization.y_dc_delta_q;
    f->quantization.delta_q_u_dc = pp->quantization.u_dc_delta_q;
    f->quantization.delta_q_u_ac = pp->quantization.u_ac_delta_q;
    f->quantization.delta_q_v_dc = pp->quantization.v_dc_delta_q;
    f->quantization.delta_q_v_ac = pp->quantization.v_ac_delta_q;
    f->quantization.delta_q_res = (unsigned char)V383_AV1_DELTA_Q_RES(pp);
    if (pp->quantization.qm_y != 0xFF) {
        f->quantization.flags |= V4L2_AV1_QUANTIZATION_FLAG_USING_QMATRIX;
        f->quantization.qm_y = pp->quantization.qm_y;
        f->quantization.qm_u = pp->quantization.qm_u;
        f->quantization.qm_v = pp->quantization.qm_v;
    }
    if (V383_AV1_DELTA_Q_PRESENT(pp))
        f->quantization.flags |= V4L2_AV1_QUANTIZATION_FLAG_DELTA_Q_PRESENT;

    f->superres_denom = pp->superres_denom;
    f->segmentation.flags = (V383_AV1_SEG_ENABLED(pp) ? V4L2_AV1_SEGMENTATION_FLAG_ENABLED : 0) |
                            (V383_AV1_SEG_UPDATE_MAP(pp) ? V4L2_AV1_SEGMENTATION_FLAG_UPDATE_MAP : 0) |
                            (V383_AV1_SEG_TEMPORAL(pp) ? V4L2_AV1_SEGMENTATION_FLAG_TEMPORAL_UPDATE : 0) |
                            (V383_AV1_SEG_UPDATE_DATA(pp) ? V4L2_AV1_SEGMENTATION_FLAG_UPDATE_DATA : 0);
    for (i = 0; i < 8; i++) {
        f->segmentation.feature_enabled[i] = pp->segmentation.feature_mask[i];
        for (j = 0; j < 8; j++)
            f->segmentation.feature_data[i][j] = pp->segmentation.feature_data[i][j];
    }

    f->loop_filter.flags = (V383_AV1_LF_DELTA_ENABLED(pp) ? V4L2_AV1_LOOP_FILTER_FLAG_DELTA_ENABLED : 0) |
                           (V383_AV1_LF_DELTA_UPDATE(pp) ? V4L2_AV1_LOOP_FILTER_FLAG_DELTA_UPDATE : 0) |
                           (V383_AV1_DELTA_LF_PRESENT(pp) ? V4L2_AV1_LOOP_FILTER_FLAG_DELTA_LF_PRESENT : 0) |
                           (V383_AV1_DELTA_LF_MULTI(pp) ? V4L2_AV1_LOOP_FILTER_FLAG_DELTA_LF_MULTI : 0);
    f->loop_filter.level[0] = pp->loop_filter.filter_level[0];
    f->loop_filter.level[1] = pp->loop_filter.filter_level[1];
    f->loop_filter.level[2] = pp->loop_filter.filter_level_u;
    f->loop_filter.level[3] = pp->loop_filter.filter_level_v;
    f->loop_filter.sharpness = pp->loop_filter.sharpness_level;
    for (i = 0; i < 8; i++)
        f->loop_filter.ref_deltas[i] = pp->loop_filter.ref_deltas[i];
    f->loop_filter.mode_deltas[0] = pp->loop_filter.mode_deltas[0];
    f->loop_filter.mode_deltas[1] = pp->loop_filter.mode_deltas[1];
    f->loop_filter.delta_lf_res = pp->loop_filter.delta_lf_res;

    /* the spec's secondary strengths: coded 3 is 4 */
    f->cdef.damping_minus_3 = (unsigned char)V383_AV1_CDEF_DAMPING_M3(pp);
    f->cdef.bits = (unsigned char)V383_AV1_CDEF_BITS(pp);
    for (i = 0; i < 8; i++) {
        unsigned ys = V383_AV1_CDEF_SEC(pp->cdef.y_strengths[i]), us = V383_AV1_CDEF_SEC(pp->cdef.uv_strengths[i]);
        f->cdef.y_pri_strength[i] = (unsigned char)V383_AV1_CDEF_PRI(pp->cdef.y_strengths[i]);
        f->cdef.y_sec_strength[i] = (unsigned char)(ys == 3 ? 4 : ys);
        f->cdef.uv_pri_strength[i] = (unsigned char)V383_AV1_CDEF_PRI(pp->cdef.uv_strengths[i]);
        f->cdef.uv_sec_strength[i] = (unsigned char)(us == 3 ? 4 : us);
    }

    f->skip_mode_frame[0] = (unsigned char)pic->skip_mode_frame[0];
    f->skip_mode_frame[1] = (unsigned char)pic->skip_mode_frame[1];
    f->primary_ref_frame = pp->primary_ref_frame;

    for (i = 0; i < 3; i++) {
        f->loop_restoration.frame_restoration_type[i] = pp->loop_filter.frame_restoration_type[i];
        uses_lr |= pp->loop_filter.frame_restoration_type[i] != 0;
    }
    if (uses_lr) {
        f->loop_restoration.flags |= V4L2_AV1_LOOP_RESTORATION_FLAG_USES_LR;
        f->loop_restoration.lr_unit_shift = (unsigned char)(pp->loop_filter.log2_restoration_unit_size[0] - 6);
        f->loop_restoration.lr_uv_shift = (unsigned char)(pp->loop_filter.log2_restoration_unit_size[0] -
                                                          pp->loop_filter.log2_restoration_unit_size[1]);
    }

    for (i = 0; i < 7; i++) {
        f->global_motion.type[1 + i] = V383_AV1_WM_TYPE(pp->frame_refs[i]);
        for (j = 0; j < 6; j++)
            f->global_motion.params[1 + i][j] = pp->frame_refs[i].wmmat[j];
    }

    f->flags = (V383_AV1_SHOW_FRAME(pp) ? V4L2_AV1_FRAME_FLAG_SHOW_FRAME : 0) |
               (V383_AV1_SHOWABLE_FRAME(pp) ? V4L2_AV1_FRAME_FLAG_SHOWABLE_FRAME : 0) |
               (pic->error_resilient ? V4L2_AV1_FRAME_FLAG_ERROR_RESILIENT_MODE : 0) |
               (V383_AV1_DISABLE_CDF_UPDATE(pp) ? V4L2_AV1_FRAME_FLAG_DISABLE_CDF_UPDATE : 0) |
               (V383_AV1_SCREEN_CONTENT(pp) ? V4L2_AV1_FRAME_FLAG_ALLOW_SCREEN_CONTENT_TOOLS : 0) |
               (V383_AV1_INTEGER_MV(pp) ? V4L2_AV1_FRAME_FLAG_FORCE_INTEGER_MV : 0) |
               (V383_AV1_INTRABC(pp) ? V4L2_AV1_FRAME_FLAG_ALLOW_INTRABC : 0) |
               (V383_AV1_SUPERRES(pp) ? V4L2_AV1_FRAME_FLAG_USE_SUPERRES : 0) |
               (V383_AV1_HIGH_PRECISION_MV(pp) ? V4L2_AV1_FRAME_FLAG_ALLOW_HIGH_PRECISION_MV : 0) |
               (V383_AV1_SWITCHABLE_MOTION(pp) ? V4L2_AV1_FRAME_FLAG_IS_MOTION_MODE_SWITCHABLE : 0) |
               (V383_AV1_USE_REF_FRAME_MVS(pp) ? V4L2_AV1_FRAME_FLAG_USE_REF_FRAME_MVS : 0) |
               (V383_AV1_DISABLE_END_CDF(pp) ? V4L2_AV1_FRAME_FLAG_DISABLE_FRAME_END_UPDATE_CDF : 0) |
               (V383_AV1_WARPED_MOTION(pp) ? V4L2_AV1_FRAME_FLAG_ALLOW_WARPED_MOTION : 0) |
               (V383_AV1_REFERENCE_MODE(pp) ? V4L2_AV1_FRAME_FLAG_REFERENCE_SELECT : 0) |
               (V383_AV1_REDUCED_TX_SET(pp) ? V4L2_AV1_FRAME_FLAG_REDUCED_TX_SET : 0) |
               (pic->skip_mode_frame[0] ? V4L2_AV1_FRAME_FLAG_SKIP_MODE_ALLOWED : 0) |
               (V383_AV1_SKIP_MODE(pp) ? V4L2_AV1_FRAME_FLAG_SKIP_MODE_PRESENT : 0);
    f->frame_type = (enum v4l2_av1_frame_type)ft;
    f->order_hint = pp->order_hint;
    f->upscaled_width = pp->width;
    f->interpolation_filter = (enum v4l2_av1_interpolation_filter)pp->interp_filter;
    f->tx_mode = (enum v4l2_av1_tx_mode)V383_AV1_TX_MODE(pp);
    {
        unsigned w = pp->width, d = pp->superres_denom;
        if (V383_AV1_SUPERRES(pp) && d > 8)
            w = (pp->width * 8 + d / 2) / d;
        f->frame_width_minus_1 = w - 1;
    }
    f->frame_height_minus_1 = pp->height - 1;
    for (i = 0; i < 7; i++) {
        unsigned slot = pic->extra.ref_frame_idx[i] & 7;
        f->ref_frame_idx[i] = (signed char)slot;
        f->order_hints[1 + i] = r->p->ref[slot].order_hint;
    }
    for (i = 0; i < 8; i++) {
        int sf = r->p->ref[i].surface;
        f->reference_frame_ts[i] = sf >= 0 ? r->surf_ts[sf] : 0;
    }
    f->refresh_frame_flags = (unsigned char)pic->refresh_frame_flags;

    memset(fg, 0, sizeof(*fg));
    if (V383_AV1_FG_APPLY(pp)) {
        fg->flags = V4L2_AV1_FILM_GRAIN_FLAG_APPLY_GRAIN |
                    (V383_AV1_FG_CHROMA_FROM_LUMA(pp) ? V4L2_AV1_FILM_GRAIN_FLAG_CHROMA_SCALING_FROM_LUMA : 0) |
                    (V383_AV1_FG_OVERLAP(pp) ? V4L2_AV1_FILM_GRAIN_FLAG_OVERLAP : 0) |
                    (V383_AV1_FG_CLIP_RESTRICTED(pp) ? V4L2_AV1_FILM_GRAIN_FLAG_CLIP_TO_RESTRICTED_RANGE : 0);
        fg->grain_seed = pp->film_grain.grain_seed;
        fg->num_y_points = pp->film_grain.num_y_points;
        for (i = 0; i < 14; i++) {
            fg->point_y_value[i] = pp->film_grain.scaling_points_y[i][0];
            fg->point_y_scaling[i] = pp->film_grain.scaling_points_y[i][1];
        }
        fg->num_cb_points = pp->film_grain.num_cb_points;
        fg->num_cr_points = pp->film_grain.num_cr_points;
        for (i = 0; i < 10; i++) {
            fg->point_cb_value[i] = pp->film_grain.scaling_points_cb[i][0];
            fg->point_cb_scaling[i] = pp->film_grain.scaling_points_cb[i][1];
            fg->point_cr_value[i] = pp->film_grain.scaling_points_cr[i][0];
            fg->point_cr_scaling[i] = pp->film_grain.scaling_points_cr[i][1];
        }
        fg->grain_scaling_minus_8 = (unsigned char)V383_AV1_FG_SCALING_SHIFT_M8(pp);
        fg->ar_coeff_lag = (unsigned char)V383_AV1_FG_AR_COEFF_LAG(pp);
        for (i = 0; i < 24; i++)
            fg->ar_coeffs_y_plus_128[i] = pp->film_grain.ar_coeffs_y[i];
        for (i = 0; i < 25; i++) {
            fg->ar_coeffs_cb_plus_128[i] = pp->film_grain.ar_coeffs_cb[i];
            fg->ar_coeffs_cr_plus_128[i] = pp->film_grain.ar_coeffs_cr[i];
        }
        fg->ar_coeff_shift_minus_6 = (unsigned char)V383_AV1_FG_AR_SHIFT_M6(pp);
        fg->grain_scale_shift = (unsigned char)V383_AV1_FG_GRAIN_SCALE_SHIFT(pp);
        fg->cb_mult = pp->film_grain.cb_mult;
        fg->cb_luma_mult = pp->film_grain.cb_luma_mult;
        fg->cr_mult = pp->film_grain.cr_mult;
        fg->cr_luma_mult = pp->film_grain.cr_luma_mult;
        fg->cb_offset = (unsigned short)pp->film_grain.cb_offset;
        fg->cr_offset = (unsigned short)pp->film_grain.cr_offset;
    }

    /* tile group entries, by tile id */
    memset(tge, 0, sizeof(*tge) * AV1_MAX_TILES);
    for (i = 0; i < pic->num_tiles; i++) {
        unsigned id = tiles[i].row * pp->tiles.cols + tiles[i].column;
        tge[id].tile_offset = tiles[i].DataOffset;
        tge[id].tile_size = tiles[i].DataSize;
        tge[id].tile_row = tiles[i].row;
        tge[id].tile_col = tiles[i].column;
    }
}

static int dec_cb(void *ctx, const Av1Picture *pic)
{
    Run *r = (Run *)ctx;
    const V383_DXVA_PicParams_AV1 *pp = &pic->pp;
    static struct v4l2_ctrl_av1_tile_group_entry tge[AV1_MAX_TILES];
    static V383_DXVA_Tile_AV1 tiles[AV1_MAX_TILES];
    struct v4l2_ctrl_av1_sequence seq;
    struct v4l2_ctrl_av1_frame f;
    struct v4l2_ctrl_av1_film_grain fg;
    V981_Av1Input in;
    V383_RegFile rf;
    unsigned cur = pp->CurrPicTextureIndex, i, reg, bad_r = 0, bad_b = 0;
    size_t from = 0;
    int rc;
    const uint32_t *oregs;
    uint8_t cdf[V981_AV1_CDFS_BYTES];

    /* the tiles' offsets in the frame's OBUs: the same stream for both */
    memcpy(tiles, pic->tiles, sizeof(tiles[0]) * pic->num_tiles);
    for (i = 0; i < pic->num_tiles; i++) {
        const uint8_t *t = pic->tile_data + pic->tiles[i].DataOffset;
        size_t n = pic->tiles[i].DataSize, k;
        for (k = from; k + n <= pic->obu_len; k++)
            if (!memcmp(pic->obu + k, t, n))
                break;
        if (k + n > pic->obu_len) {
            fprintf(stderr, "frame %u: tile %u not found in the OBUs\n", pic->decode_index, i);
            return -1;
        }
        tiles[i].DataOffset = (unsigned)k;
        from = k + n;
    }

    memset(&in, 0, sizeof(in));
    in.pp = pp;
    in.tiles = tiles;
    in.num_tiles = pic->num_tiles;
    in.state = r->st;
    in.stream_dma = STRM_DMA;
    in.stream_len = (unsigned)pic->obu_len;
    in.stream_buf_len = STRM_SIZE;
    in.tile_size_bytes = r->dxva_only ? 0 : pic->extra.tile_size_bytes;
    in.error_resilient = r->dxva_only ? -1 : (int)pic->error_resilient;
    in.aux_cpu = r->aux;
    in.aux_dma = AUX_DMA;
    in.aux_size = r->aux_size;
    in.surfaces = r->surf;
    in.num_surfaces = NSURF;
    in.pic_width = r->pic_w;
    in.pic_height = r->pic_h;
    in.out_stride = r->stride;
    rc = v981_av1_build(&in, &rf);
    if (rc) {
        fprintf(stderr, "frame %u: library builder failed (%d)\n", pic->decode_index, rc);
        return -1;
    }

    make_v4l2(r, pic, &seq, &f, &fg, tge, tiles);
    r->surf_ts[cur] = 1000u + pic->decode_index;
    rc = og_run(&seq, &f, &fg, tge, pic->num_tiles, cur, r->surf_ts[cur], (uint32_t)pic->obu_len);
    if (rc) {
        fprintf(stderr, "frame %u: mainline run failed (%d)\n", pic->decode_index, rc);
        return -1;
    }
    oregs = og_regs();

    for (reg = 0; reg < 512; reg++) {
        uint32_t o = oregs[reg], m = reg < V981_REG_SLOT_394 ? r->st->regs[reg] : reg == 394 ? r->st->regs[383] : 0;
        char on[64], mn[64];
        unsigned idx = reg == 394 ? 383 : reg;

        if (o == m)
            continue;
        if (o && m && idx < V383_NUM_REGS && v981_is_addr_reg(idx) && og_name(o, on, sizeof(on)) &&
            lib_name(r, pp, m, mn, sizeof(mn)) && !strcmp(on, mn))
            continue;
        if (bad_r++ < 12 && r->verbose)
            printf("  frame %u reg %u: mainline 0x%08x library 0x%08x\n", pic->decode_index, reg, o, m);
    }
    {
        static const struct { const char *name; unsigned off, size; } bufs[] = {
            { "global_model", V981_AUX_GLOBAL_MODEL, 2048 },
            { "tile_info", V981_AUX_TILE_INFO, 2048 },
            { "prob_tbl", V981_AUX_PROB_TBL, V981_AV1_CDFS_BYTES },
            { "film_grain", V981_AUX_FILM_GRAIN, FG_BYTES },
        };
        for (i = 0; i < 4; i++) {
            const uint8_t *o = og_buf(bufs[i].name);
            if (i == 3 && !V383_AV1_FG_APPLY(pp))
                continue;
            if (memcmp(o, r->aux + bufs[i].off, bufs[i].size)) {
                unsigned k = 0;
                while (o[k] == r->aux[bufs[i].off + k])
                    k++;
                if (bad_b++ < 4 && r->verbose)
                    printf("  frame %u %s differs from byte %u\n", pic->decode_index, bufs[i].name, k);
            }
        }
    }
    r->frames++;
    if (bad_r || bad_b) {
        r->bad_frames++;
        r->bad_regs += bad_r;
        r->bad_bufs += bad_b;
        if (r->verbose)
            printf("frame %u (%s%s, q %u, prim %u, refresh 0x%02x): %u registers, %u buffers differ\n",
                   pic->decode_index, (const char *[]){ "key", "inter", "intra-only", "switch" }[V383_AV1_FRAME_TYPE(pp)],
                   V383_AV1_SHOW_FRAME(pp) ? "" : " hidden", pp->quantization.base_qindex, pp->primary_ref_frame,
                   pic->refresh_frame_flags, bad_r, bad_b);
    }

    /* the decoder's adapted CDFs, the same for both */
    fake_cdf(cdf, r->frames);
    memcpy(r->aux + V981_AUX_PROB_TBL_OUT, cdf, sizeof(cdf));
    og_done(cdf, sizeof(cdf));
    return 0;
}

int main(int argc, char **argv)
{
    Run r;
    FILE *fp;
    uint8_t *data;
    long len;
    int i, rc;
    const char *path = NULL;

    memset(&r, 0, sizeof(r));
    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--dxva-only"))
            r.dxva_only = 1;
        else if (!strcmp(argv[i], "-v"))
            r.verbose = 1;
        else
            path = argv[i];
    }
    if (!path || !(fp = fopen(path, "rb"))) {
        fprintf(stderr, "usage: oracle981 STREAM.ivf [--dxva-only] [-v]\n");
        return 1;
    }
    fseek(fp, 0, SEEK_END);
    len = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    data = (uint8_t *)malloc((size_t)len);
    if (fread(data, 1, (size_t)len, fp) != (size_t)len)
        return 1;
    fclose(fp);

    r.p = (Av1Parser *)calloc(1, sizeof(*r.p));
    r.st = (V981_Av1State *)calloc(1, sizeof(*r.st));
    av1_init(r.p, NULL, NULL);
    if (av1_run(r.p, data, (size_t)len, 0, NULL, NULL)) {
        fprintf(stderr, "%s\n", r.p->err);
        return 1;
    }
    r.bd = r.p->max_bit_depth;
    r.pic_w = align_up(r.p->max_width, 16);
    r.pic_h = align_up(r.p->max_height, 16);
    r.stride = r.pic_w * (r.bd > 8 ? 2 : 1);
    r.aux_size = v981_av1_aux_size(r.p->max_width, r.p->max_height, r.bd);
    r.aux = (uint8_t *)calloc(1, r.aux_size);
    {
        uint32_t ref[NSURF], out[NSURF];
        for (i = 0; i < NSURF; i++) {
            r.surf[i].ref_dma = ref[i] = REF_DMA(i);
            r.surf[i].out_luma_dma = out[i] = OUT_DMA(i);
            r.surf[i].out_chroma_dma = OUT_DMA(i) + r.stride * r.pic_h;
        }
        if (og_init(r.pic_w, r.pic_h, r.bd, r.stride, ref, out, NSURF, STRM_DMA, STRM_SIZE)) {
            fprintf(stderr, "mainline init failed\n");
            return 1;
        }
    }
    v981_av1_reset(r.st);
    av1_init(r.p, NULL, NULL);
    rc = av1_run(r.p, data, (size_t)len, 0, dec_cb, &r);
    if (rc)
        fprintf(stderr, "%s\n", r.p->err);
    printf("%s: %u frames, %u differ (%u register words, %u buffers)%s\n", path, r.frames, r.bad_frames, r.bad_regs,
           r.bad_bufs, r.dxva_only ? " [dxva-only]" : "");
    return (rc || r.bad_frames) ? 2 : 0;
}
