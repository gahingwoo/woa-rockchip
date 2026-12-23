/*
 * hevctest - host test of drivers/video/rkvenc/lib/vepu580_hevc.c
 *
 *   hevctest                what the builder must refuse, addresses
 *   hevctest --stream DIR   small streams for a decoder: our VPS, SPS and
 *                           PPS, and slices written here whose headers say
 *                           what the register image tells the core to write
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../drivers/video/rkvenc/lib/vepu580_hevc.h"
#include "../mftenctest/hevcstream.h"

static int failures, checks;
static V580_Image im;

#define CHECK(cond, ...) do {                                   \
        checks++;                                               \
        if (!(cond)) {                                          \
            failures++;                                         \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);         \
            printf(__VA_ARGS__);                                \
            printf("\n");                                       \
        }                                                       \
    } while (0)

static unsigned int reg(unsigned int offset)
{
    return im.w[offset / 4];
}

static V580_HevcStream stream_of(unsigned int width, unsigned int height)
{
    V580_HevcStream s;

    memset(&s, 0, sizeof(s));
    s.width = width;
    s.height = height;
    s.level_idc = 41;
    s.pic_init_qp = 26;
    s.sao = s.tmvp = 1;
    return s;
}

static V580_HevcPicture picture_of(const V580_HevcStream *s)
{
    V580_HevcPicture p;

    memset(&p, 0, sizeof(p));
    p.luma_stride = p.chroma_stride = (s->width + 15) & ~15u;
    p.luma = 0x10000000;
    p.chroma = p.luma + p.luma_stride * s->height;
    p.recon = 0x20000000;
    p.thumb = 0x30000000;
    p.bitstream = 0x40000000;
    p.bitstream_size = 0x200000;
    p.src_range = 1;
    p.qp = 26;
    return p;
}

/* The core's sum of QP, over these sizes at a fixed QP on the board
 * (2026-12-23), is the QP times this many blocks. */
static void test_qp_blocks(void)
{
    static const unsigned int sizes[][3] = {
        { 176, 144, 396 }, { 322, 182, 943 }, { 1280, 720, 14400 }, { 1920, 1080, 32400 }, { 3840, 2160, 129600 },
    };
    unsigned int i;

    for (i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++)
        CHECK(v580_hevc_qp_blocks(sizes[i][0], sizes[i][1]) == sizes[i][2], "%ux%u: %u blocks", sizes[i][0],
              sizes[i][1], v580_hevc_qp_blocks(sizes[i][0], sizes[i][1]));
    CHECK(!v580_hevc_qp_blocks(62, 64), "a size the builder refuses");
}

static void test_limits(void)
{
    V580_HevcStream s = stream_of(1920, 1080), t;
    V580_HevcPicture p = picture_of(&s), q;
    unsigned int i, r;

#define REJECT(result, change) do {                                             \
        t = s; q = p; change;                                                   \
        CHECK(v580_hevc_build(&t, &q, &im) == (result), "%s", #change);         \
        for (i = 0; i < V580_IMAGE_WORDS && !im.w[i]; i++) { }                  \
        CHECK(i == V580_IMAGE_WORDS, "image not empty after %s", #change);      \
    } while (0)

    CHECK(v580_hevc_build(&s, &p, &im) == V580_OK, "1080p refused");
    REJECT(V580_BAD_SIZE, t.width = 62);
    REJECT(V580_BAD_SIZE, t.height = 4098);
    REJECT(V580_BAD_SIZE, t.width = 1919);
    REJECT(V580_BAD_STREAM, t.level_idc = 9);
    REJECT(V580_BAD_STREAM, t.pic_init_qp = 52);
    REJECT(V580_BAD_STREAM, t.pcm = 1);
    REJECT(V580_BAD_SOURCE, q.luma_stride = 1904);
    REJECT(V580_BAD_SOURCE, q.luma = 0xFFFFF000);
    REJECT(V580_BAD_BUFFER, q.recon += 16);
    REJECT(V580_BAD_BUFFER, q.recon = 0xFFFFF000);
    REJECT(V580_BAD_BUFFER, q.thumb = 0);
    REJECT(V580_BAD_BUFFER, q.header_bytes = q.bitstream_size - 4095);
    REJECT(V580_BAD_REFERENCE, q.poc_lsb = 1);                          /* a counter in an IDR picture */
    REJECT(V580_BAD_QP, q.qp = 52);
    REJECT(V580_BAD_QP, (q.qp_range = 2, q.qp_max = 51));               /* no target */
    REJECT(V580_BAD_QP, (q.qp_range = 2, q.qp_min = 30, q.qp_max = 51, q.ctu_bits_x16 = 100));
    p.ref = 0x50000000;
    p.ref_thumb = 0x60000000;
    p.poc_lsb = 0;                                                      /* after 65536 pictures */
    CHECK(v580_hevc_build(&s, &p, &im) == V580_OK, "P picture refused");
    REJECT(V580_BAD_REFERENCE, q.ref = 0);
    REJECT(V580_BAD_REFERENCE, q.ref_thumb = q.thumb);
    REJECT(V580_BAD_REFERENCE, q.ref = q.recon);

    /* The image holds nothing that is not written to the core. */
    CHECK(v580_hevc_build(&s, &p, &im) == V580_OK, "P picture refused");
    for (r = 0; r < V580_HEVC_NUM_RANGES; r++)
        for (i = 0; i < v580_hevc_ranges[r].words; i++)
            im.w[v580_hevc_ranges[r].offset / 4 + i] = 0;
    for (i = 0; i < V580_IMAGE_WORDS && !im.w[i]; i++) { }
    CHECK(i == V580_IMAGE_WORDS, "register 0x%x is outside of the ranges", 4 * i);
    CHECK(v580_hevc_ranges[V580_HEVC_ONLY_RANGE].offset == 0x1B00, "which range only HEVC has");
}

/* Motion vectors: stored by P pictures, loaded when the last one was P */
static void test_vectors(void)
{
    V580_HevcStream s = stream_of(1280, 720);
    V580_HevcPicture p = picture_of(&s);

    CHECK(v580_hevc_build(&s, &p, &im) == V580_OK && !(reg(0x374) >> 20 & 3) && !reg(0x2A0), "IDR");
    p.ref = 0x50000000;
    p.ref_thumb = 0x60000000;
    p.ref_intra = 1;
    CHECK(v580_hevc_build(&s, &p, &im) == V580_OK && (reg(0x374) >> 20 & 3) == 1, "P after IDR");
    p.ref_intra = 0;
    CHECK(v580_hevc_build(&s, &p, &im) == V580_OK && (reg(0x374) >> 20 & 3) == 3, "P after P");
    CHECK(reg(0x29C) - p.thumb == reg(0x2A0) - p.ref_thumb && reg(0x29C) > p.thumb &&
          reg(0x29C) < p.thumb + v580_hevc_thumb_size(1280, 720), "where the vectors are");
    s.tmvp = 0;
    CHECK(v580_hevc_build(&s, &p, &im) == V580_OK && !(reg(0x374) >> 20 & 3) && !reg(0x2A0), "without TMVP");
    /* adaptive QP only on request and with the row rate control */
    p.adaptive_qp = 1;
    CHECK(v580_hevc_build(&s, &p, &im) == V580_OK && !reg(0x350), "fixed QP");
    p.qp_range = 2;
    p.qp_max = 51;
    p.ctu_bits_x16 = 1000;
    CHECK(v580_hevc_build(&s, &p, &im) == V580_OK && (reg(0x350) & 7) == 7, "adaptive QP");
}

/* ------------------------------------------------------------- streams */

/* What the register image tells the core to write. */
static HevcSlice slice_of(const V580_HevcStream *s)
{
    HevcSlice h;

    memset(&h, 0, sizeof(h));
    h.width = s->width;
    h.height = s->height;
    h.pcm = s->pcm;
    h.nal_type = reg(0x3B0) & 0x3F;
    h.sps_sao = reg(0x3B4) & 1;
    h.sps_tmvp = reg(0x3B4) >> 15 & 1;
    h.poc_bits = (reg(0x3B4) >> 16 & 15) + 4;
    h.pps_qp = (int)(reg(0x3B8) >> 7 & 0x3F);
    h.type = reg(0x3BC) >> 15 & 3;
    h.pps_id = reg(0x3BC) >> 25 & 0x3F;
    h.no_output_of_prior_pics = reg(0x3BC) >> 31;
    h.sao_chroma = reg(0x3BC) >> 11 & 1;
    h.sao_luma = reg(0x3BC) >> 12 & 1;
    h.slice_tmvp = reg(0x3BC) >> 13 & 1;
    h.qp = (int)(reg(0x3C0) >> 16 & 0x3F);
    h.merge_candidates = reg(0x3C0) >> 22 & 3;
    h.poc = reg(0x3C4) & 0xFFFF;
    h.negative_pics = reg(0x3CC) >> 5 & 0x1F;
    h.used = reg(0x3CC) & 15;
    h.delta_poc_minus1[0] = reg(0x3D0) & 0xFFFF;
    /* parts of the header that hevcstream.c does not write, because the
     * parameter sets switch them off */
    CHECK(!(reg(0x3B8) & ~(0x3Fu << 7 | 1u << 13 | 3u << 19)), "PPS register 0x%x", reg(0x3B8));
    CHECK(!(reg(0x3BC) >> 10 & 1) && !(reg(0x3BC) >> 5 & 1), "references 0x%x", reg(0x3BC));
    CHECK(h.negative_pics <= 1 && !(reg(0x3CC) & 0xFFFFFC10u) && !reg(0x3C8), "reference picture set");
    return h;
}

static unsigned char bytes[1 << 22], nv12[1 << 20];

static void add(FILE *f, const V580_HevcStream *s, int content, const char *name)
{
    HevcSlice h = slice_of(s);
    unsigned int n = hevc_picture(&h, content, nv12, (s->width + 15) & ~15u, bytes, sizeof(bytes));

    CHECK(n > 0, "%s: no picture", name);
    if (fwrite(bytes, 1, n, f) != n)
        exit(2);
}

static void write_nv12(FILE *f, unsigned int w, unsigned int h, int gray)
{
    unsigned int y, x;

    for (y = 0; y < h * 3 / 2; y++)
        for (x = 0; x < w; x++)
            fputc(gray ? 128 : nv12[y * ((w + 15) & ~15u) + x], f);
}

/*
 * raw: an IDR and a P picture of raw samples, each followed by P pictures
 * that repeat it, then a second IDR picture. This needs raw samples allowed
 * in the SPS, which is the only difference to a real stream.
 * gray: exactly the parameter sets of a real stream, an IDR picture without
 * residual and P pictures that repeat it.
 */
static void write_stream(const char *dir, const char *name, V580_HevcStream s, int raw)
{
    static const char order[] = "IrrPrIr";
    unsigned int n, i, k, seed = 7, stride = (s.width + 15) & ~15u, poc = 0;
    const unsigned int size = v580_hevc_write_headers(&s, bytes, sizeof(bytes));
    V580_HevcStream real = s;
    char path[512];
    FILE *f, *y;

    CHECK(size > 0 && size <= V580_HEVC_HEADER_BYTES - 8, "%s: %u header bytes", name, size);
    CHECK(!v580_hevc_write_headers(&s, bytes, size - 1), "%s: short buffer", name);
    snprintf(path, sizeof(path), "%s/%s.h265", dir, name);
    f = fopen(path, "wb");
    snprintf(path, sizeof(path), "%s/%s.nv12", dir, name);
    y = fopen(path, "wb");
    if (!f || !y)
        exit(2);
    real.pcm = 0;
    s.pcm = (unsigned char)raw;
    for (i = 0; order[i]; i++) {
        const int idr = order[i] == 'I', repeat = order[i] == 'r' || (!raw && !idr);
        V580_HevcPicture p = picture_of(&real);

        if (raw && !repeat)
            for (k = 0; k < stride * s.height * 3 / 2; k++) {
                seed = seed * 1103515245u + 12345u;
                nv12[k] = i ? (unsigned char)(seed >> 16) : 0;      /* first: all emulation prevention */
            }
        poc = idr ? 0 : poc + 1;
        p.qp = (unsigned char)(20 + 3 * i);
        if (!idr) {
            p.ref = 0x50000000;
            p.ref_thumb = 0x60000000;
            p.poc_lsb = (unsigned short)poc;
            p.ref_intra = order[i - 1] == 'I';
        }
        CHECK(v580_hevc_build(&real, &p, &im) == V580_OK, "%s: refused", name);
        if (idr) {
            n = v580_hevc_write_headers(&s, bytes, sizeof(bytes));
            if (fwrite(bytes, 1, n, f) != n)
                exit(2);
        }
        add(f, &s, repeat ? HEVC_REPEAT : raw ? HEVC_RAW : HEVC_GRAY, name);
        write_nv12(y, s.width, s.height, !raw);
    }
    if (fclose(f) || fclose(y))
        exit(2);
}

/* What the simulated encoder of the MFT test writes */
static void write_simulated(const char *dir, const char *name, unsigned int w, unsigned int h)
{
    unsigned int n, i, k, seed = 9, stride = (w + 15) & ~15u;
    char path[512];
    FILE *f, *y;

    snprintf(path, sizeof(path), "%s/%s.h265", dir, name);
    f = fopen(path, "wb");
    snprintf(path, sizeof(path), "%s/%s.nv12", dir, name);
    y = fopen(path, "wb");
    if (!f || !y)
        exit(2);
    n = hevc_headers(w, h, 41, bytes, sizeof(bytes));
    CHECK(n > 0 && !hevc_headers(w, h, 41, bytes, n - 1), "%s: headers", name);
    if (fwrite(bytes, 1, n, f) != n)
        exit(2);
    for (i = 0; i < 4; i++) {
        for (k = 0; k < stride * h * 3 / 2; k++) {
            seed = seed * 1103515245u + 12345u;
            nv12[k] = (unsigned char)(seed >> 16);
        }
        n = hevc_raw_picture(w, h, i, nv12, stride, bytes, sizeof(bytes));
        CHECK(n > 0 && !hevc_raw_picture(w, h, i, nv12, stride, bytes, n - 1), "%s: picture", name);
        if (fwrite(bytes, 1, n, f) != n)
            exit(2);
        write_nv12(y, w, h, 0);
    }
    if (fclose(f) || fclose(y))
        exit(2);
}

static void write_streams(const char *dir)
{
    V580_HevcStream s = stream_of(192, 128);

    write_stream(dir, "raw-192x128", s, 1);
    write_stream(dir, "gray-192x128", s, 0);
    s = stream_of(322, 182);                /* cropped, blocks of every size at the edges */
    s.pic_init_qp = 40;
    write_stream(dir, "raw-322x182", s, 1);
    write_stream(dir, "gray-322x182", s, 0);
    s = stream_of(64, 66);
    s.sao = 0;
    write_stream(dir, "raw-64x66-no-sao", s, 1);
    s = stream_of(200, 120);
    s.tmvp = 0;
    write_stream(dir, "raw-200x120-no-tmvp", s, 1);
    s = stream_of(1920, 1080);
    write_stream(dir, "gray-1920x1080", s, 0);
    write_simulated(dir, "simulated-320x180", 320, 180);
    write_simulated(dir, "simulated-322x182", 322, 182);
}

int main(int argc, char **argv)
{
    if (argc == 3 && !strcmp(argv[1], "--stream")) {
        write_streams(argv[2]);
    } else {
        test_qp_blocks();
        test_limits();
        test_vectors();
    }
    printf("HEVC: %d checks, %d failed\n", checks, failures);
    return failures != 0;
}
