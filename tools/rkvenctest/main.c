/*
 * rkvenctest - host test of drivers/video/rkvenc/lib/vepu580_h264.c
 *
 *   rkvenctest                  the checks that need no other file
 *   rkvenctest FIXTURES.rs      also compare with register images captured
 *                               from Rockchip's encoder library on an
 *                               RK3588 board (run.sh fetches them)
 *   rkvenctest --stream DIR     write small streams for a decoder to check:
 *                               our SPS and PPS and a slice of raw (I_PCM)
 *                               macroblocks written here, with a slice
 *                               header made from the register image
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../drivers/video/rkvenc/lib/vepu580_h264.h"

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

/* What the captures were made with: high profile, CABAC, 8x8 transform. */
static V580_H264Stream stream_of(unsigned int width, unsigned int height)
{
    V580_H264Stream s;

    memset(&s, 0, sizeof(s));
    s.width = width;
    s.height = height;
    s.profile_idc = V580_PROFILE_HIGH;
    s.level_idc = 40;
    s.cabac = 1;
    s.transform_8x8 = 1;
    s.pic_init_qp = 26;
    s.chroma_qp_offset = -6;
    s.log2_max_frame_num = 16;
    s.log2_max_poc_lsb = 16;
    return s;
}

static V580_H264Picture picture_of(const V580_H264Stream *s)
{
    V580_H264Picture p;

    memset(&p, 0, sizeof(p));
    p.luma_stride = p.chroma_stride = (s->width + 15) & ~15u;
    p.luma = 0x10000000;
    p.chroma = p.luma + p.luma_stride * s->height;
    p.recon = 0x20000000;
    p.thumb = 0x30000000;
    p.bitstream = 0x40000000;
    p.bitstream_size = 0x200000;
    p.header_bytes = 40;
    p.src_range = 1;
    p.qp = 26;
    return p;
}

static void test_limits(void)
{
    V580_H264Stream s = stream_of(1920, 1080), t;
    V580_H264Picture p = picture_of(&s), q;
    unsigned int i;

#define REJECT(result, change) do {                                             \
        t = s; q = p; change;                                                   \
        CHECK(v580_h264_build(&t, &q, &im) == (result), "%s", #change);     \
        for (i = 0; i < V580_IMAGE_WORDS && !im.w[i]; i++) { }                  \
        CHECK(i == V580_IMAGE_WORDS, "image not empty after %s", #change);      \
    } while (0)

    CHECK(v580_h264_build(&s, &p, &im) == V580_OK, "1080p refused");
    REJECT(V580_BAD_SIZE, t.width = 62);
    REJECT(V580_BAD_SIZE, t.width = 4098);
    REJECT(V580_BAD_SIZE, t.height = 1079);
    REJECT(V580_BAD_STREAM, t.profile_idc = 110);
    REJECT(V580_BAD_STREAM, t.profile_idc = V580_PROFILE_MAIN);         /* with 8x8 */
    REJECT(V580_BAD_STREAM, (t.profile_idc = V580_PROFILE_BASELINE, t.transform_8x8 = 0));
    REJECT(V580_BAD_STREAM, t.chroma_qp_offset = 13);
    REJECT(V580_BAD_STREAM, t.log2_max_frame_num = 17);
    REJECT(V580_BAD_SOURCE, q.luma_stride = 1904);
    REJECT(V580_BAD_SOURCE, q.luma_stride = 0x10000);
    REJECT(V580_BAD_SOURCE, q.chroma = 0);
    REJECT(V580_BAD_SOURCE, q.luma = 0xFFFFF000);                       /* runs past 4 GiB */
    REJECT(V580_BAD_BUFFER, q.recon = 0xFFFFF000);
    REJECT(V580_BAD_BUFFER, q.recon += 16);
    REJECT(V580_BAD_BUFFER, q.thumb = 0);
    REJECT(V580_BAD_BUFFER, q.header_bytes = q.bitstream_size - 4095);
    REJECT(V580_BAD_BUFFER, q.bitstream_size = 2048);
    REJECT(V580_BAD_QP, q.qp = 52);
    REJECT(V580_BAD_QP, (q.qp_range = 2, q.qp_min = 10, q.qp_max = 51));    /* no target */
    REJECT(V580_BAD_QP, (q.qp_range = 2, q.qp_min = 30, q.qp_max = 51, q.mb_bits_x16 = 100));
    REJECT(V580_BAD_QP, (q.qp_range = 16, q.qp_max = 51, q.mb_bits_x16 = 100));

    /* P pictures */
    p.ref = 0x50000000;
    p.ref_thumb = 0x60000000;
    p.frame_num = 0xFFFF;
    p.poc_lsb = 0xFFFE;
    CHECK(v580_h264_build(&s, &p, &im) == V580_OK, "P picture refused");
    REJECT(V580_BAD_REFERENCE, q.ref = 0);
    REJECT(V580_BAD_REFERENCE, q.ref_thumb = 0);
    REJECT(V580_BAD_REFERENCE, q.ref = q.recon);
    REJECT(V580_BAD_REFERENCE, q.ref_thumb = q.thumb);
    REJECT(V580_BAD_REFERENCE, q.ref += 64);
    REJECT(V580_BAD_REFERENCE, q.ref = q.ref_thumb = 0);                /* a counter in an IDR picture */
    REJECT(V580_BAD_STREAM, t.log2_max_frame_num = 15);
    REJECT(V580_BAD_STREAM, t.log2_max_poc_lsb = 15);
    p = picture_of(&s);

    /* The last byte of the address space may be used, not one more. */
    q = p;
    q.bitstream = 0u - q.bitstream_size;
    CHECK(v580_h264_build(&s, &q, &im) == V580_OK, "buffer up to 4 GiB refused");
    CHECK(reg(0x2B0) == 0xFFFFFF80u, "BSBT %#x", reg(0x2B0));
}

static void test_addresses(void)
{
    V580_H264Stream s = stream_of(1920, 1080);
    V580_H264Picture p = picture_of(&s), q;
    unsigned int r, i, covered;

    CHECK(v580_h264_build(&s, &p, &im) == V580_OK, "refused");
    CHECK(reg(0x280) == p.luma && reg(0x284) == p.chroma && !reg(0x288), "source");
    /* 1920 x (1088 + 16) / 64 = 33120, to 8 KiB */
    CHECK(reg(0x28C) == p.recon && reg(0x290) == p.recon + 40960, "reconstruction");
    CHECK(v580_h264_recon_size(1920, 1080) == 40960 + 1920 * 1104 * 3 / 2, "recon size");
    CHECK(v580_h264_thumb_size(1920, 1080) == 139264, "thumb size %u",
          v580_h264_thumb_size(1920, 1080));
    CHECK(!reg(0x294) && !reg(0x298) && !reg(0x2A8), "an IDR picture names a reference");
    q = p;
    q.ref = 0x50000000;
    q.ref_thumb = 0x60000000;
    q.frame_num = 3;
    q.poc_lsb = 6;
    CHECK(v580_h264_build(&s, &q, &im) == V580_OK, "P picture refused");
    CHECK(reg(0x294) == q.ref && reg(0x298) == q.ref + 40960 && reg(0x2A8) == q.ref_thumb &&
          reg(0x28C) == q.recon && reg(0x2A4) == q.thumb, "reference addresses");
    CHECK(reg(0x3BC) == 3u << 16 && reg(0x3C0) == (6u << 16 | 0xFFFF) && reg(0x3B0) == 6, "P slice header");
    CHECK(v580_h264_build(&s, &p, &im) == V580_OK, "refused");
    CHECK(reg(0x2A4) == p.thumb, "thumb");
    CHECK(reg(0x2B4) == p.bitstream && reg(0x2B8) == p.bitstream &&
          reg(0x2BC) == p.bitstream + 40 && reg(0x2B0) == p.bitstream + 0x1FFF80, "bitstream");
    CHECK(v580_h264_recon_size(1920, 1081) == 0, "odd height");

    /* Never less than RK3588 TRM part 1, 5.6.8.2.2 and 5.6.8.2.3, asks for. */
    for (s.width = V580_MIN_SIDE; s.width <= V580_MAX_SIDE; s.width += 62)
        for (s.height = V580_MIN_SIDE; s.height <= V580_MAX_SIDE; s.height += 14) {
            unsigned int w8 = (s.width + 15) / 16 * 2 - 1, h8 = (s.height + 15) / 16 * 2 - 1;
            unsigned int mbs = (w8 + 2) / 2 * ((h8 + 1) * 2);
            unsigned int body = mbs * 96, thumb = (w8 + 8) / 8 * ((h8 + 2) / 2) * 64;

            p = picture_of(&s);
            if (v580_h264_build(&s, &p, &im) != V580_OK ||
                reg(0x290) - reg(0x28C) < (mbs + 15) / 16 * 16 || (reg(0x290) & 4095) ||
                v580_h264_recon_size(s.width, s.height) - (reg(0x290) - reg(0x28C)) < body ||
                v580_h264_thumb_size(s.width, s.height) < thumb)
                CHECK(0, "%ux%u: buffers smaller than the TRM's", s.width, s.height);
        }
    s = stream_of(1920, 1080);
    p = picture_of(&s);
    CHECK(v580_h264_build(&s, &p, &im) == V580_OK, "refused");

    /* v580_ranges cover every word that is set, in order, without overlap,
     * and no register of the start sequence. */
    for (i = 0; i < V580_IMAGE_WORDS; i++) {
        for (r = 0, covered = 0; r < V580_NUM_RANGES; r++)
            covered += i * 4 >= v580_ranges[r].offset &&
                       i * 4 < v580_ranges[r].offset + v580_ranges[r].words * 4u;
        CHECK(covered <= 1 && (covered || !im.w[i]), "word %#x covered %u times", i * 4, covered);
        if (i * 4 < 0x30 || i * 4 == V580_REG_ENC_WDG)
            CHECK(!covered && !im.w[i], "start register %#x in the image", i * 4);
    }
}

/* What no capture covers: baseline, CAVLC, two strides, cropping. Expected
 * values from the field tables of the RK3588 TRM part 1, 5.5.29. */
static void test_baseline(void)
{
    V580_H264Stream s = stream_of(1918, 1078);
    V580_H264Picture p = picture_of(&s);

    s.profile_idc = V580_PROFILE_BASELINE;
    s.cabac = s.transform_8x8 = 0;
    s.level_idc = 40;
    p.luma_stride = 2048;
    p.chroma_stride = 1984;
    p.idr_pic_id = 0xABCD;
    CHECK(v580_h264_build(&s, &p, &im) == V580_OK, "refused");
    CHECK(reg(0x334) == 2048 && reg(0x338) == 1984, "strides");
    CHECK(reg(0x310) == (239 | 135u << 16), "ENC_RSL %#x", reg(0x310));
    CHECK(reg(0x314) == (2 | 10u << 16), "SRC_EXT %#x", reg(0x314));
    CHECK((reg(0x318) >> 2 & 15) == 6 && (reg(0x318) >> 6 & 3) == 3, "NV12, full range, 4:2:0");
    CHECK(!(reg(0x3B8) & 3), "CAVLC, no 8x8 transform");
    CHECK((reg(0x3A0) & 15) == (1u << 3 | 1u << 1), "RDO_CFG %#x", reg(0x3A0));
    CHECK(reg(0x3C0) == 0xABCD, "idr_pic_id");
    s.level_idc = 30;
    CHECK(v580_h264_build(&s, &p, &im) == V580_OK, "refused");
    CHECK((reg(0x3A0) & 15) == (1u << 3 | 1u << 1 | 1), "sub-block limit at level 3");
}

static void test_rate(void)
{
    V580_H264Stream s = stream_of(1280, 720);
    V580_H264Picture p = picture_of(&s);

    CHECK(v580_h264_mb_bits_x16(1280, 720, 1024000) == 4551, "1024000 / 3600 * 16");
    CHECK(v580_h264_mb_bits_x16(1280, 720, 1ull << 39) == 0x50000, "cap");
    CHECK(v580_h264_mb_bits_x16(1280, 720, ~0ull) == 0x50000, "no overflow");

    /* Fixed QP: rate control off, both limits at the QP. */
    p.qp = 30;
    CHECK(v580_h264_build(&s, &p, &im) == V580_OK, "refused");
    CHECK(reg(0x350) == 0 && reg(0x354) == (30u << 20 | 30u << 26), "fixed QP");
    CHECK((reg(0x300) >> 8 & 63) == 30, "picture QP");
    CHECK(reg(0x103C) == (30u | 1u << 30), "ROI limit");
}

/* ------------------------------------------------------------ captures */

/* Registers left out of the comparison, each for a reason. */
static const char *left_out(unsigned int offset)
{
    if (offset < 0x30 || offset == V580_REG_ENC_WDG)
        return "start sequence, not the builder's";
    if (offset >= 0x280 && offset < 0x2E0)
        return "address";
    if (offset == 0x304)
        return "two-core hand-over; one core per stream here";
    return NULL;
}

static void compare(unsigned int width, unsigned int height, int inter, unsigned int qp, unsigned int ebit,
                    const unsigned int *want, const unsigned char *known)
{
    V580_H264Stream s = stream_of(width, height);
    V580_H264Picture p = picture_of(&s);
    unsigned int i, same = 0, bad = 0;

    p.qp = (unsigned char)qp;
    p.qp_range = 2;
    p.qp_min = 10;
    p.qp_max = 51;
    p.mb_bits_x16 = ebit;
    p.src_range = 0;        /* the captured 2023 build leaves it 0 */
    p.still_tuning = 1;
    if (inter) {            /* the picture after the IDR picture */
        p.ref = 0x50000000;
        p.ref_thumb = 0x60000000;
        p.frame_num = 1;
        p.poc_lsb = 2;
    }
    CHECK(v580_h264_build(&s, &p, &im) == V580_OK, "%ux%u refused", width, height);
    for (i = 0; i < 0x4000 / 4; i++) {
        unsigned int got = i < V580_IMAGE_WORDS ? im.w[i] : 0;

        if (left_out(i * 4))
            continue;
        if (!known[i]) {
            CHECK(!got, "%ux%u: %#06x = %#010x, not in the capture", width, height, i * 4, got);
            continue;
        }
        if (got == want[i])
            same++;
        else
            bad++;
        CHECK(got == want[i], "%ux%u: %#06x = %#010x, captured %#010x",
              width, height, i * 4, got, want[i]);
    }
    printf("capture %4ux%-4u %c qp %u: %u registers equal, %u different\n",
           width, height, inter ? 'P' : 'I', qp, same, bad);
}

/* Reads just the shape run.sh pins by hash, not Rust. */
static void test_captures(const char *path)
{
    static unsigned int base[2][0x4000 / 4], want[0x4000 / 4];
    static unsigned char known[0x4000 / 4];
    FILE *f = fopen(path, "r");
    char line[4096];
    unsigned int width = 0, height = 0, qp = 0, ebit = 0, offset, value, captures = 0;
    int inter = 0;              /* the second picture of a capture */
    enum { NOWHERE, BASE, HEAD, PICTURE } at = NOWHERE;

    if (!f) {
        perror(path);
        exit(2);
    }
    while (fgets(line, sizeof(line), f)) {
        const char *c = line;

        if (strstr(line, "const IDR_1280X720") || strstr(line, "const P_1280X720")) {
            at = BASE;
            inter = strstr(line, "const P_") != NULL;
        } else if (strstr(line, "Capture {") && !strstr(line, "struct")) {
            at = HEAD;
            inter = 0;
        } else if (at == HEAD) {
            sscanf(line, " width: %u", &width);
            sscanf(line, " height: %u", &height);
            sscanf(line, " qp: %u", &qp);
            sscanf(line, " ctu_ebit: %u", &ebit);
            if (strstr(line, "&[")) {
                at = PICTURE;
                memcpy(want, base[inter], sizeof(want));
            }
        }
        if (at != BASE && at != PICTURE)
            continue;
        while ((c = strstr(c, "(0x")) != NULL) {
            if (sscanf(c, "(%x, %x)", &offset, &value) == 2 && offset < 0x4000) {
                (at == BASE ? base[inter] : want)[offset / 4] = value;
                known[offset / 4] = 1;
            }
            c++;
        }
        if (at == PICTURE && strchr(line, ']')) {
            compare(width, height, inter, qp, ebit, want, known);
            captures++;
            at = HEAD;
            inter = 1;
        }
    }
    fclose(f);
    CHECK(captures == 16, "%u captured pictures in %s, expected 16", captures, path);
}

/* ------------------------------------------------------------- streams */

static unsigned char bytes[1 << 20];
static unsigned int count, acc, nbits, zeros;

static void put_byte(unsigned int v)
{
    if (zeros >= 2 && v <= 3) {
        bytes[count++] = 3;
        zeros = 0;
    }
    bytes[count++] = (unsigned char)v;
    zeros = v ? 0 : zeros + 1;
}

static void put_bits(unsigned int n, unsigned int v)
{
    while (n--) {
        acc = acc << 1 | (v >> n & 1);
        if (++nbits == 8) {
            put_byte(acc & 0xFF);
            acc = nbits = 0;
        }
    }
}

static void put_ue(unsigned int v)
{
    unsigned int len = 0;

    while ((v + 1) >> (len + 1))
        len++;
    put_bits(len, 0);
    put_bits(len + 1, v + 1);
}

static unsigned int luma_at(unsigned int x, unsigned int y)
{
    return 16 + (3 * x + 5 * y) % 220;
}

static unsigned int chroma_at(unsigned int x, unsigned int y, unsigned int cr)
{
    return 16 + (7 * x + (cr ? 11 : 2) * y) % 225;
}

/* Start code, NAL header and slice header, as the register image tells the
 * core to write them. */
static void write_slice_header(void)
{
    unsigned int idr = (reg(0x3B0) >> 2 & 31) == 5;

    bytes[count++] = 0;
    bytes[count++] = 0;
    bytes[count++] = 1;
    bytes[count++] = (unsigned char)((reg(0x3B0) & 3) << 5 | (reg(0x3B0) >> 2 & 31));
    acc = nbits = zeros = 0;
    put_ue(0);                                          /* first_mb_in_slice */
    put_ue((reg(0x3BC) & 3) + 5);                       /* slice_type, whole picture */
    put_ue(reg(0x3BC) >> 2 & 0xFF);                     /* pic_parameter_set_id */
    put_bits((reg(0x3B4) & 15) + 4, reg(0x3BC) >> 16);  /* frame_num */
    if (idr)
        put_ue(reg(0x3C0) & 0xFFFF);                    /* idr_pic_id */
    put_bits((reg(0x3B4) >> 5 & 15) + 4, reg(0x3C0) >> 16); /* pic_order_cnt_lsb */
    if (idr) {
        put_bits(1, reg(0x3C8) & 1);                    /* no_output_of_prior_pics */
        put_bits(1, reg(0x3C8) >> 1 & 1);               /* long_term_reference */
    } else {
        put_bits(1, reg(0x3BC) >> 11 & 1);              /* num_ref_idx_active_override */
        put_bits(1, reg(0x3C4) >> 2 & 1);               /* ref_pic_list_modification */
        put_bits(1, reg(0x3C8) >> 2 & 1);               /* adaptive_ref_pic_marking */
    }
    put_ue(0);                                          /* slice_qp_delta 0 */
    if (reg(0x3B8) >> 24 & 1) {
        put_ue(reg(0x3C4) >> 11 & 3);                   /* disable_deblocking_filter_idc */
        put_ue(0);
        put_ue(0);
    }
}

/*
 * An IDR access unit whose slice header says what the register image tells
 * the core to write, and whose macroblocks are raw samples (CAVLC, I_PCM).
 * A decoder that returns exactly these samples has read the SPS, the PPS
 * and the header the same way. Then two P pictures of skipped macroblocks,
 * which repeat it; a wrong frame_num or reference would show.
 */
static void write_stream(const char *dir, const char *name, V580_H264Stream s)
{
    V580_H264Picture p = picture_of(&s);
    unsigned int mbw = (s.width + 15) / 16, mbh = (s.height + 15) / 16, mx, my, x, y, i, n;
    char path[512];
    FILE *f;

    s.cabac = 0;
    p.qp = s.pic_init_qp;
    p.idr_pic_id = 7;
    CHECK(v580_h264_build(&s, &p, &im) == V580_OK, "%s refused", name);
    count = v580_h264_write_headers(&s, bytes, 64);
    CHECK(count > 0, "%s: no headers", name);
    CHECK(v580_h264_write_headers(&s, bytes, count - 1) == 0, "%s: short buffer", name);
    CHECK(v580_h264_write_headers(&s, bytes, count) == count, "%s: exact buffer", name);

    snprintf(path, sizeof(path), "%s/%s.headers.h264", dir, name);
    f = fopen(path, "wb");
    if (!f || fwrite(bytes, 1, count, f) != count || fclose(f))
        exit(2);

    write_slice_header();
    for (my = 0; my < mbh; my++)
        for (mx = 0; mx < mbw; mx++) {
            put_ue(25);                                 /* I_PCM */
            while (nbits)
                put_bits(1, 0);
            for (y = 0; y < 16; y++)
                for (x = 0; x < 16; x++)
                    put_bits(8, luma_at(mx * 16 + x, my * 16 + y));
            for (i = 0; i < 2; i++)
                for (y = 0; y < 8; y++)
                    for (x = 0; x < 8; x++)
                        put_bits(8, chroma_at(mx * 8 + x, my * 8 + y, i));
        }
    put_bits(1, 1);
    while (nbits)
        put_bits(1, 0);
    for (i = 1; i <= 2; i++) {
        p.ref = 0x50000000;
        p.ref_thumb = 0x60000000;
        p.frame_num = (unsigned short)i;
        p.poc_lsb = (unsigned short)(2 * i);
        CHECK(v580_h264_build(&s, &p, &im) == V580_OK, "%s: P picture refused", name);
        write_slice_header();
        put_ue(mbw * mbh);                              /* mb_skip_run */
        put_bits(1, 1);
        while (nbits)
            put_bits(1, 0);
    }
    snprintf(path, sizeof(path), "%s/%s.h264", dir, name);
    f = fopen(path, "wb");
    if (!f || fwrite(bytes, 1, count, f) != count || fclose(f))
        exit(2);

    snprintf(path, sizeof(path), "%s/%s.yuv", dir, name);
    f = fopen(path, "wb");
    if (!f)
        exit(2);
    for (n = 0; n < 3; n++) {
        for (y = 0; y < s.height; y++)
            for (x = 0; x < s.width; x++)
                fputc((int)luma_at(x, y), f);
        for (i = 0; i < 2; i++)
            for (y = 0; y < s.height / 2; y++)
                for (x = 0; x < s.width / 2; x++)
                    fputc((int)chroma_at(x, y, i), f);
    }
    if (fclose(f))
        exit(2);
}

static void write_streams(const char *dir)
{
    V580_H264Stream s = stream_of(176, 144);

    write_stream(dir, "high-176x144", s);
    s = stream_of(322, 182);                    /* cropped on both sides */
    s.log2_max_frame_num = 4;
    s.log2_max_poc_lsb = 5;
    s.chroma_qp_offset = 3;
    write_stream(dir, "high-322x182", s);
    s = stream_of(320, 180);
    s.profile_idc = V580_PROFILE_BASELINE;
    s.cabac = s.transform_8x8 = 0;
    s.level_idc = 30;
    s.pic_init_qp = 40;
    write_stream(dir, "baseline-320x180", s);
}

int main(int argc, char **argv)
{
    if (argc == 3 && !strcmp(argv[1], "--stream")) {
        write_streams(argv[2]);
    } else {
        test_limits();
        test_addresses();
        test_baseline();
        test_rate();
        if (argc > 1)
            test_captures(argv[1]);
    }
    printf("%d checks, %d failed\n", checks, failures);
    return failures != 0;
}
