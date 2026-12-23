/*
 * hevcstream.c - see hevcstream.h
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "hevcstream.h"

/* ---------------------------------------------------------------- bits */

typedef struct Bits {
    unsigned char *out;
    unsigned int size, n, zeros, acc, count;
} Bits;

static void raw(Bits *b, unsigned int v)
{
    if (b->n < b->size)
        b->out[b->n] = (unsigned char)v;
    b->n++;
}

static void put(Bits *b, unsigned int count, unsigned int v)
{
    while (count--) {
        b->acc = b->acc << 1 | (v >> count & 1);
        if (++b->count == 8) {
            unsigned int byte = b->acc & 0xFF;

            if (b->zeros >= 2 && byte <= 3) {
                raw(b, 3);                      /* emulation prevention */
                b->zeros = 0;
            }
            raw(b, byte);
            b->zeros = byte ? 0 : b->zeros + 1;
            b->acc = b->count = 0;
        }
    }
}

static void ue(Bits *b, unsigned int v)
{
    unsigned int len = 0;

    while ((v + 1) >> (len + 1))
        len++;
    put(b, len, 0);
    put(b, len + 1, v + 1);
}

static void se(Bits *b, int v)
{
    ue(b, v > 0 ? 2 * (unsigned int)v - 1 : 2 * (unsigned int)-v);
}

static void begin(Bits *b, unsigned int type)
{
    raw(b, 0);
    raw(b, 0);
    raw(b, 0);
    raw(b, 1);
    raw(b, type << 1);
    raw(b, 1);
    b->zeros = b->acc = b->count = 0;
}

static void align(Bits *b)
{
    while (b->count)
        put(b, 1, 0);
}

static void end(Bits *b)
{
    put(b, 1, 1);
    align(b);
}

/* ---------------------------------------------------- CABAC (9.3 of H.265) */

/* rangeTabLps */
static const unsigned char range_lps[64][4] = {
    { 128, 176, 208, 240 }, { 128, 167, 197, 227 }, { 128, 158, 187, 216 }, { 123, 150, 178, 205 },
    { 116, 142, 169, 195 }, { 111, 135, 160, 185 }, { 105, 128, 152, 175 }, { 100, 122, 144, 166 },
    { 95, 116, 137, 158 }, { 90, 110, 130, 150 }, { 85, 104, 123, 142 }, { 81, 99, 117, 135 },
    { 77, 94, 111, 128 }, { 73, 89, 105, 122 }, { 69, 85, 100, 116 }, { 66, 80, 95, 110 },
    { 62, 76, 90, 104 }, { 59, 72, 86, 99 }, { 56, 69, 81, 94 }, { 53, 65, 77, 89 },
    { 51, 62, 73, 85 }, { 48, 59, 69, 80 }, { 46, 56, 66, 76 }, { 43, 53, 63, 72 },
    { 41, 50, 59, 69 }, { 39, 48, 56, 65 }, { 37, 45, 54, 62 }, { 35, 43, 51, 59 },
    { 33, 41, 48, 56 }, { 32, 39, 46, 53 }, { 30, 37, 43, 50 }, { 29, 35, 41, 48 },
    { 27, 33, 39, 45 }, { 26, 31, 37, 43 }, { 24, 30, 35, 41 }, { 23, 28, 33, 39 },
    { 22, 27, 32, 37 }, { 21, 26, 30, 35 }, { 20, 24, 29, 33 }, { 19, 23, 27, 31 },
    { 18, 22, 26, 30 }, { 17, 21, 25, 28 }, { 16, 20, 23, 27 }, { 15, 19, 22, 25 },
    { 14, 18, 21, 24 }, { 14, 17, 20, 23 }, { 13, 16, 19, 22 }, { 12, 15, 18, 21 },
    { 12, 14, 17, 20 }, { 11, 14, 16, 19 }, { 11, 13, 15, 18 }, { 10, 12, 15, 17 },
    { 10, 12, 14, 16 }, { 9, 11, 13, 15 }, { 9, 11, 12, 14 }, { 8, 10, 12, 14 },
    { 8, 9, 11, 13 }, { 7, 9, 11, 12 }, { 7, 9, 10, 12 }, { 7, 8, 10, 11 },
    { 6, 8, 9, 11 }, { 6, 7, 9, 10 }, { 6, 7, 8, 9 }, { 2, 2, 2, 2 },
};

/* transIdxLps; after the likelier symbol the state goes up by one, to 62 */
static const unsigned char next_lps[64] = {
    0, 0, 1, 2, 2, 4, 4, 5, 6, 7, 8, 9, 9, 11, 11, 12,
    13, 13, 15, 15, 16, 16, 18, 18, 19, 19, 21, 21, 22, 22, 23, 24,
    24, 25, 26, 26, 27, 27, 28, 29, 29, 30, 30, 30, 31, 32, 32, 33,
    33, 33, 34, 34, 35, 35, 35, 36, 36, 36, 37, 37, 37, 38, 38, 63,
};

/* The context models used here: initValue for I pictures, for P pictures */
enum {
    C_SAO_MERGE, C_SAO_TYPE, C_SPLIT, C_SKIP = C_SPLIT + 3, C_PRED_MODE = C_SKIP + 3, C_PART_MODE, C_MPM, C_CHROMA_MODE,
    C_CBF_LUMA, C_CBF_CHROMA = C_CBF_LUMA + 2, C_MERGE_IDX, C_COUNT
};

static const unsigned char init_value[2][C_COUNT] = {
    { 153, 200, 139, 141, 157, 154, 154, 154, 154, 184, 184, 63, 111, 141, 94, 154 },
    { 153, 185, 107, 139, 126, 197, 185, 201, 149, 154, 154, 152, 153, 111, 149, 122 },
};

typedef struct Coder {
    Bits *b;
    unsigned int low, range, outstanding, first;
    unsigned char state[C_COUNT], mps[C_COUNT];
} Coder;

static void start(Coder *c)
{
    c->low = 0;
    c->range = 510;
    c->outstanding = 0;
    c->first = 1;
}

static void init(Coder *c, Bits *b, int qp, int inter)
{
    int i;

    c->b = b;
    for (i = 0; i < C_COUNT; i++) {
        int v = init_value[inter][i], slope = (v >> 4) * 5 - 45, offset = ((v & 15) << 3) - 16;
        int pre = ((slope * qp) >> 4) + offset;

        pre = pre < 1 ? 1 : pre > 126 ? 126 : pre;
        c->mps[i] = pre > 63;
        c->state[i] = (unsigned char)(pre > 63 ? pre - 64 : 63 - pre);
    }
    start(c);
}

static void put_bit(Coder *c, unsigned int bit)
{
    if (c->first)
        c->first = 0;
    else
        put(c->b, 1, bit);
    while (c->outstanding) {
        put(c->b, 1, !bit);
        c->outstanding--;
    }
}

static void renorm(Coder *c)
{
    while (c->range < 256) {
        if (c->low < 256) {
            put_bit(c, 0);
        } else if (c->low >= 512) {
            c->low -= 512;
            put_bit(c, 1);
        } else {
            c->low -= 256;
            c->outstanding++;
        }
        c->range <<= 1;
        c->low <<= 1;
    }
}

static void bin(Coder *c, int ctx, unsigned int v)
{
    unsigned int lps = range_lps[c->state[ctx]][c->range >> 6 & 3];

    c->range -= lps;
    if (v != c->mps[ctx]) {
        c->low += c->range;
        c->range = lps;
        if (!c->state[ctx])
            c->mps[ctx] = !c->mps[ctx];
        c->state[ctx] = next_lps[c->state[ctx]];
    } else if (c->state[ctx] < 62) {
        c->state[ctx]++;
    }
    renorm(c);
}

static void bypass(Coder *c, unsigned int v)
{
    c->low <<= 1;
    if (v)
        c->low += c->range;
    if (c->low >= 1024) {
        put_bit(c, 1);
        c->low -= 1024;
    } else if (c->low < 512) {
        put_bit(c, 0);
    } else {
        c->low -= 512;
        c->outstanding++;
    }
}

/* 1 ends the arithmetic code; its last bit is then the stop bit of the
 * slice, or the one in front of raw samples. */
static void terminate(Coder *c, unsigned int v)
{
    c->range -= 2;
    if (!v) {
        renorm(c);
        return;
    }
    c->low += c->range;
    c->range = 2;
    renorm(c);
    put_bit(c, c->low >> 9 & 1);
    put(c->b, 2, (c->low >> 7 & 3) | 1);
}

/* --------------------------------------------------------- slice data */

typedef struct Picture {
    const HevcSlice *s;
    const unsigned char *nv12;
    unsigned int stride, w, h;              /* w and h: whole 8x8 blocks */
    int content;
    /* of the blocks to the left and above, in units of 8 */
    unsigned char left_depth[8], left_skip[8], above_depth[HEVC_MAX_SIDE / 8], above_skip[HEVC_MAX_SIDE / 8];
} Picture;

static void samples(const Picture *p, Coder *c, unsigned int x0, unsigned int y0, unsigned int size)
{
    const unsigned int width = p->s->width, height = p->s->height;
    const unsigned char *chroma = p->nv12 + (unsigned long long)p->stride * height;
    unsigned int x, y, k;

    align(c->b);
    /* past the right and bottom edge: the last sample again */
    for (y = y0; y < y0 + size; y++)
        for (x = x0; x < x0 + size; x++)
            put(c->b, 8, p->nv12[(unsigned long long)p->stride * (y < height ? y : height - 1) +
                                 (x < width ? x : width - 1)]);
    for (k = 0; k < 2; k++)
        for (y = y0 / 2; y < (y0 + size) / 2; y++)
            for (x = x0 / 2; x < (x0 + size) / 2; x++)
                put(c->b, 8, chroma[(unsigned long long)p->stride * (y < height / 2 ? y : height / 2 - 1) +
                                    2 * (x < width / 2 ? x : width / 2 - 1) + k]);
    start(c);
}

static void coding_unit(Picture *p, Coder *c, unsigned int x, unsigned int y, unsigned int log2)
{
    const int inter = p->s->type == HEVC_P, skip = p->content == HEVC_REPEAT;
    const unsigned int size = 1u << log2, bx = x / 8, by = y / 8 % 8;
    unsigned int i;

    if (inter) {
        bin(c, C_SKIP + (x && p->left_skip[by]) + (y && p->above_skip[bx]), (unsigned int)skip);
        if (skip) {
            if (p->s->merge_candidates > 1)
                bin(c, C_MERGE_IDX, 0);     /* the motion of the neighbours: none */
        } else {
            bin(c, C_PRED_MODE, 1);
        }
    }
    if (!skip) {
        if (log2 == 3)
            bin(c, C_PART_MODE, 1);         /* 2Nx2N */
        if (p->content == HEVC_RAW) {
            terminate(c, 1);                /* pcm_flag */
            samples(p, c, x, y, size);
        } else {
            if (p->s->pcm && log2 <= 5)
                terminate(c, 0);
            /* DC prediction: every block to the left and above has it too,
             * or is outside of the picture, so it is the second of three. */
            bin(c, C_MPM, 1);
            bypass(c, 1);
            bypass(c, 0);
            bin(c, C_CHROMA_MODE, 0);       /* as luma */
            bin(c, C_CBF_CHROMA, 0);
            bin(c, C_CBF_CHROMA, 0);
            /* 64x64 is split into four transforms without saying so. No
             * other split is said either: the hierarchy depth is 0. */
            for (i = 0; i < (log2 == 6 ? 4u : 1u); i++)
                bin(c, C_CBF_LUMA + (log2 != 6), 0);
        }
    }
    for (i = 0; i < size / 8; i++) {
        p->left_depth[by + i] = p->above_depth[bx + i] = (unsigned char)(6 - log2);
        p->left_skip[by + i] = p->above_skip[bx + i] = (unsigned char)skip;
    }
}

static void quadtree(Picture *p, Coder *c, unsigned int x, unsigned int y, unsigned int log2)
{
    const unsigned int size = 1u << log2, half = size / 2, depth = 6 - log2;
    unsigned int split;

    if (x + size <= p->w && y + size <= p->h) {
        split = p->content == HEVC_RAW && log2 > 5;     /* raw blocks: 32x32 at most */
        if (log2 > 3)
            bin(c, C_SPLIT + (x && p->left_depth[y / 8 % 8] > depth) + (y && p->above_depth[x / 8] > depth), split);
    } else {
        split = 1;                          /* over the edge: not said */
    }
    if (!split) {
        coding_unit(p, c, x, y, log2);
        return;
    }
    quadtree(p, c, x, y, log2 - 1);
    if (x + half < p->w)
        quadtree(p, c, x + half, y, log2 - 1);
    if (y + half < p->h)
        quadtree(p, c, x, y + half, log2 - 1);
    if (x + half < p->w && y + half < p->h)
        quadtree(p, c, x + half, y + half, log2 - 1);
}

static void slice_header(Bits *b, const HevcSlice *s)
{
    const int idr = s->nal_type == 19 || s->nal_type == 20;

    begin(b, s->nal_type);
    put(b, 1, 1);                           /* first_slice_segment_in_pic */
    if (s->nal_type >= 16 && s->nal_type <= 23)
        put(b, 1, s->no_output_of_prior_pics);
    ue(b, s->pps_id);
    ue(b, s->type);
    if (!idr) {
        unsigned int i;

        put(b, s->poc_bits, s->poc);
        put(b, 1, 0);                       /* the reference picture set is here */
        ue(b, s->negative_pics);
        ue(b, 0);
        for (i = 0; i < s->negative_pics; i++) {
            ue(b, s->delta_poc_minus1[i]);
            put(b, 1, s->used >> i & 1);
        }
        if (s->sps_tmvp)
            put(b, 1, s->slice_tmvp);
    }
    if (s->sps_sao) {
        put(b, 1, s->sao_luma);
        put(b, 1, s->sao_chroma);
    }
    if (s->type == HEVC_P) {
        put(b, 1, 0);                       /* num_ref_idx_active_override */
        ue(b, 5 - s->merge_candidates);
    }
    se(b, s->qp - s->pps_qp);
    end(b);
}

unsigned int hevc_picture(const HevcSlice *s, int content, const unsigned char *nv12, unsigned int stride,
                          unsigned char *out, unsigned int size)
{
    Picture p;
    Coder c;
    Bits b = { 0 };
    unsigned int x, y, i;

    if (s->width > HEVC_MAX_SIDE || s->height > HEVC_MAX_SIDE || (content == HEVC_REPEAT && s->type != HEVC_P) ||
        (content == HEVC_GRAY && s->type != HEVC_I))
        return 0;
    p.s = s;
    p.nv12 = nv12;
    p.stride = stride;
    p.content = content;
    p.w = (s->width + 7) & ~7u;
    p.h = (s->height + 7) & ~7u;
    for (i = 0; i < 8; i++)
        p.left_depth[i] = p.left_skip[i] = 0;
    for (i = 0; i < HEVC_MAX_SIDE / 8; i++)
        p.above_depth[i] = p.above_skip[i] = 0;
    b.out = out;
    b.size = size;
    slice_header(&b, s);
    init(&c, &b, s->qp, s->type == HEVC_P);
    for (y = 0; y < p.h; y += 64)
        for (x = 0; x < p.w; x += 64) {
            /* no sample adaptive offset in any CTU */
            if (s->sao_luma || s->sao_chroma) {
                if (x)
                    bin(&c, C_SAO_MERGE, 0);
                if (y)
                    bin(&c, C_SAO_MERGE, 0);
                if (s->sao_luma)
                    bin(&c, C_SAO_TYPE, 0);
                if (s->sao_chroma)
                    bin(&c, C_SAO_TYPE, 0);
            }
            quadtree(&p, &c, x, y, 6);
            terminate(&c, x + 64 >= p.w && y + 64 >= p.h);
        }
    align(&b);
    return b.n <= size ? b.n : 0;
}

/* --------------------------------------------------- the simulated encoder */

static void profile(Bits *b, unsigned int level)
{
    put(b, 8, 1);                           /* Main profile, main tier */
    put(b, 32, 0x60000000);
    put(b, 4, 9);                           /* progressive, frames only */
    put(b, 32, 0);
    put(b, 12, 0);
    put(b, 8, 3 * level);
}

unsigned int hevc_headers(unsigned int width, unsigned int height, unsigned int level, unsigned char *out,
                          unsigned int size)
{
    const unsigned int w = (width + 7) & ~7u, h = (height + 7) & ~7u;
    Bits b = { 0 };

    b.out = out;
    b.size = size;
    begin(&b, 32);
    put(&b, 16, 0x0C01);                    /* VPS 0, one layer */
    put(&b, 16, 0xFFFF);
    profile(&b, level);
    put(&b, 1, 1);
    ue(&b, 1);
    ue(&b, 0);
    ue(&b, 0);
    put(&b, 6, 0);
    ue(&b, 0);
    put(&b, 2, 0);
    end(&b);

    begin(&b, 33);
    put(&b, 8, 1);
    profile(&b, level);
    ue(&b, 0);
    ue(&b, 1);
    ue(&b, w);
    ue(&b, h);
    put(&b, 1, 1);                          /* conformance window */
    ue(&b, 0);
    ue(&b, (w - width) / 2);
    ue(&b, 0);
    ue(&b, (h - height) / 2);
    ue(&b, 0);
    ue(&b, 0);
    ue(&b, 4);                              /* 8 bits of the picture order count */
    put(&b, 1, 1);
    ue(&b, 1);
    ue(&b, 0);
    ue(&b, 0);
    ue(&b, 0);                              /* coding blocks 8 to 64 */
    ue(&b, 3);
    ue(&b, 0);                              /* transforms 4 to 32 */
    ue(&b, 3);
    ue(&b, 0);
    ue(&b, 0);
    put(&b, 3, 0);
    put(&b, 1, 1);                          /* raw samples, 8 to 32, not filtered */
    put(&b, 8, 0x77);
    ue(&b, 0);
    ue(&b, 2);
    put(&b, 1, 1);
    ue(&b, 0);
    put(&b, 5, 0);
    end(&b);

    begin(&b, 34);
    ue(&b, 0);
    ue(&b, 0);
    put(&b, 7, 0);
    ue(&b, 0);
    ue(&b, 0);
    se(&b, 0);                              /* QP 26 */
    put(&b, 3, 0);
    se(&b, 0);
    se(&b, 0);
    put(&b, 10, 0);
    ue(&b, 0);
    put(&b, 2, 0);
    end(&b);
    return b.n <= size ? b.n : 0;
}

unsigned int hevc_raw_picture(unsigned int width, unsigned int height, unsigned int poc, const unsigned char *nv12,
                              unsigned int stride, unsigned char *out, unsigned int size)
{
    HevcSlice s = { 0 };

    s.width = width;
    s.height = height;
    s.nal_type = poc ? 1 : 19;
    s.type = poc ? HEVC_P : HEVC_I;
    s.poc = poc & 0xFF;
    s.poc_bits = 8;
    s.negative_pics = 1;
    s.used = 1;
    s.merge_candidates = 1;
    s.qp = s.pps_qp = 26;
    s.pcm = 1;
    return hevc_picture(&s, HEVC_RAW, nv12, stride, out, size);
}
