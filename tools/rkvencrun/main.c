/*
 * rkvencrun.exe - encode one picture with the RK3588's video encoder
 * through rkvenc.sys
 *
 *   rkvencrun info
 *   rkvencrun check                  the driver must refuse wrong requests
 *   rkvencrun encode OUT.h264 [--qp N] [--size WxH] [--profile 66|77|100]
 *                             [--in PICTURE.nv12] [--save-source SOURCE.nv12]
 *                             [--count N]
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include <windows.h>
#include <winioctl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../drivers/video/rkvenc/rkvenc_ioctl.h"
#include "../../drivers/video/rkvenc/lib/vepu580_h264.h"

static HANDLE dev;

static BOOL call(DWORD code, const void *in, DWORD in_size, void *out, DWORD out_size)
{
    DWORD got = 0;

    return DeviceIoControl(dev, code, (void *)in, in_size, out, out_size, &got, NULL) && got == out_size;
}

static int fail(const char *what)
{
    printf("FAIL: %s, error %lu\n", what, GetLastError());
    return 1;
}

static BOOL alloc_buffer(unsigned int size, RKVENC_ALLOC_OUT *b)
{
    RKVENC_ALLOC_IN in = { 0 };

    in.size = size;
    return call(IOCTL_RKVENC_ALLOC, &in, sizeof(in), b, sizeof(*b));
}

static BOOL free_buffer(unsigned int handle)
{
    RKVENC_FREE_IN in;

    in.handle = handle;
    return call(IOCTL_RKVENC_FREE, &in, sizeof(in), NULL, 0);
}

static int info(void)
{
    RKVENC_INFO i;

    if (!call(IOCTL_RKVENC_GET_INFO, NULL, 0, &i, sizeof(i)))
        return fail("GET_INFO");
    printf("version register  0x%08x (0x5060030b expected)\n", i.hw_version);
    printf("IOMMU             %s, status 0x%08x 0x%08x, %u pages mapped\n", i.iommu ? "on" : "OFF", i.mmu_status[0],
           i.mmu_status[1], i.pages);
    printf("encodes           %u, %u failed, %u resets, %u resets failed%s\n", i.encodes, i.failures, i.resets,
           i.reset_failures, i.stopped ? ", STOPPED until a restart" : "");
    printf("interrupts        %u, last 0x%x; IOMMU faults %u, last at 0x%08x\n", i.interrupts, i.last_irq,
           i.mmu_faults, i.last_fault);
    return i.hw_version && i.hw_version != 0xFFFFFFFFu && i.iommu && !i.stopped ? 0 : 1;
}

/* Bars, a ramp, a fine pattern and a disc: flat, smooth and busy areas,
 * with colour, all inside the video range. */
static void draw(unsigned char *p, unsigned int w, unsigned int h, unsigned int stride)
{
    static const unsigned char bars[8][3] = {
        { 180, 128, 128 }, { 162, 44, 142 }, { 131, 156, 44 }, { 112, 72, 58 },
        { 84, 184, 198 }, { 65, 100, 212 }, { 35, 212, 114 }, { 16, 128, 128 },
    };
    unsigned int x, y;

    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++) {
            unsigned int v;
            int dx = (int)x - (int)w / 2, dy = (int)y - (int)h / 2;

            if (y < h / 2)
                v = bars[x * 8 / w][0];
            else if (y < h * 3 / 4)
                v = 16 + x * 219 / w;
            else
                v = ((x ^ y) & 4) ? 200 : 16 + (x * 7 + y * 13) % 64;
            if ((long long)dx * dx + (long long)dy * dy < (long long)h * h / 16)
                v = 235 - (unsigned int)(((long long)dx * dx + (long long)dy * dy) * 16 * 150 / ((long long)h * h));
            p[(size_t)y * stride + x] = (unsigned char)v;
        }
    p += (size_t)stride * h;
    for (y = 0; y < h / 2; y++)
        for (x = 0; x < w / 2; x++) {
            const unsigned char *b = bars[x * 16 / w];

            p[(size_t)y * stride + 2 * x] = y < h / 4 ? b[1] : 128;
            p[(size_t)y * stride + 2 * x + 1] = y < h / 4 ? b[2] : 128;
        }
}

static const char *result_name(unsigned int r)
{
    static const char *const names[] = { "ok", "bad parameters", "not ready", "encoder error", "timeout", "IOMMU fault" };

    return r < sizeof(names) / sizeof(names[0]) ? names[r] : "?";
}

/* Wrong requests: each must be refused before the core is started. */
static int check(void)
{
    RKVENC_ALLOC_OUT src, bs, gone;
    RKVENC_ENCODE_IN good = { 0 }, in;
    RKVENC_ENCODE_OUT out;
    RKVENC_INFO before, after;
    HANDLE second;
    unsigned int i;
    int bad = 0;

    if (!call(IOCTL_RKVENC_GET_INFO, NULL, 0, &before, sizeof(before)) || !alloc_buffer(320 * 192 * 3 / 2, &src) ||
        !alloc_buffer(0x40000, &bs) || !alloc_buffer(0x1000, &gone) || !free_buffer(gone.handle))
        return fail("set-up");
    good.source = src.handle;
    good.bitstream = bs.handle;
    good.width = 320;
    good.height = 192;
    good.stride = 320;
    good.qp = 26;
    good.profile_idc = 100;
    for (i = 0; i < 14; i++) {
        static const char *const what[14] = {
            "unknown source", "unknown bitstream", "freed buffer", "one buffer for both", "source too small",
            "stride below the width", "odd stride", "huge stride", "width 62", "height 4098", "odd width", "QP 52",
            "profile 110", "handle 0",
        };

        in = good;
        switch (i) {
        case 0: in.source = 0x7FFFFFFF; break;
        case 1: in.bitstream = 0x7FFFFFFF; break;
        case 2: in.source = gone.handle; break;
        case 3: in.bitstream = in.source; break;
        case 4: in.height = 1080; break;
        case 5: in.stride = 304; break;
        case 6: in.stride = 321; break;
        case 7: in.stride = 0xFFFFFFF0u; break;
        case 8: in.width = 62; break;
        case 9: in.height = 4098; break;
        case 10: in.width = 319; break;
        case 11: in.qp = 52; break;
        case 12: in.profile_idc = 110; break;
        default: in.source = 0; break;
        }
        if (!call(IOCTL_RKVENC_ENCODE, &in, sizeof(in), &out, sizeof(out)))
            return fail("ENCODE");
        printf("%-24s %s\n", what[i], out.result == RKVENC_BAD_PARAMETERS ? "refused" : "NOT REFUSED");
        bad += out.result != RKVENC_BAD_PARAMETERS;
    }
    if (alloc_buffer(0, &gone) || alloc_buffer(0xFFFFFFFFu, &gone)) {
        printf("a buffer of 0 or 4 GiB     NOT REFUSED\n");
        bad++;
    }
    second = CreateFileW(RKVENC_USER_PATH, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    if (second != INVALID_HANDLE_VALUE) {
        printf("a second handle            NOT REFUSED\n");
        bad++;
    }
    if (!call(IOCTL_RKVENC_GET_INFO, NULL, 0, &after, sizeof(after)))
        return fail("GET_INFO");
    if (after.encodes != before.encodes) {
        printf("the core was started %u times\n", after.encodes - before.encodes);
        bad++;
    }
    printf("%s\n", bad ? "FAIL" : "PASS: every wrong request refused");
    return bad != 0;
}

static int encode(int argc, char **argv)
{
    unsigned int w = 1920, h = 1080, qp = 26, profile = 100, count = 1, n, stride, bytes;
    const char *in_name = NULL, *source_name = NULL;
    RKVENC_ALLOC_OUT src, bs;
    RKVENC_ENCODE_IN in = { 0 };
    RKVENC_ENCODE_OUT out;
    unsigned char *picture;
    unsigned long long total = 0, us = 0;
    unsigned int us_min = 0xFFFFFFFFu, us_max = 0;
    FILE *f;
    int i;

    for (i = 1; i + 1 < argc; i += 2) {
        const char *v = argv[i + 1];

        if (!strcmp(argv[i], "--qp"))
            qp = strtoul(v, NULL, 10);
        else if (!strcmp(argv[i], "--profile"))
            profile = strtoul(v, NULL, 10);
        else if (!strcmp(argv[i], "--count"))
            count = strtoul(v, NULL, 10);
        else if (!strcmp(argv[i], "--in"))
            in_name = v;
        else if (!strcmp(argv[i], "--save-source"))
            source_name = v;
        else if (strcmp(argv[i], "--size") || sscanf(v, "%ux%u", &w, &h) != 2)
            break;
    }
    if (i != argc || w < 64 || w > 4096 || h < 64 || h > 4096 || (w & 1) || (h & 1) || !count) {
        printf("wrong option\n");
        return 2;
    }
    stride = (w + 15) & ~15u;
    bytes = stride * h * 3 / 2;
    if (!alloc_buffer(bytes, &src) || !alloc_buffer(w * h * 3 / 2 + 0x10000, &bs))
        return fail("ALLOC");
    picture = (unsigned char *)(ULONG_PTR)src.user_va;
    draw(picture, w, h, stride);
    if (in_name) {                      /* tightly packed NV12 */
        unsigned int y;

        f = fopen(in_name, "rb");
        if (!f)
            return fail("open the picture");
        for (y = 0; y < h * 3 / 2; y++)
            if (fread(picture + (size_t)y * stride, 1, w, f) != w) {
                printf("FAIL: %s is shorter than one %ux%u NV12 picture\n", in_name, w, h);
                fclose(f);
                return 1;
            }
        fclose(f);
    }
    if (source_name) {
        unsigned int y;

        f = fopen(source_name, "wb");
        if (!f)
            return fail("write the source");
        for (y = 0; y < h * 3 / 2; y++)
            fwrite(picture + (size_t)y * stride, 1, w, f);
        fclose(f);
    }

    in.source = src.handle;
    in.bitstream = bs.handle;
    in.width = w;
    in.height = h;
    in.stride = stride;
    in.qp = qp;
    in.profile_idc = profile;
    f = fopen(argv[0], "wb");
    if (!f)
        return fail("write the output");
    for (n = 0; n < count; n++) {
        const unsigned char *slice = (const unsigned char *)(ULONG_PTR)bs.user_va;

        in.idr_pic_id = n & 1;
        if (!call(IOCTL_RKVENC_ENCODE, &in, sizeof(in), &out, sizeof(out))) {
            fclose(f);
            return fail("ENCODE");
        }
        if (out.result != RKVENC_OK) {
            printf("FAIL: picture %u: %s, detail 0x%x, irq 0x%x, %u us, reset %u\n", n, result_name(out.result),
                   out.detail, out.irq, out.elapsed_us, out.reset);
            fclose(f);
            return 1;
        }
        if (n < 3)
            printf("picture %u: %u bytes, QP %.2f, irq 0x%x, %u us, starts %02x %02x %02x %02x %02x\n", n,
                   out.slice_bytes, (double)out.qp_sum / (((w + 15) / 16) * ((h + 15) / 16)), out.irq, out.elapsed_us,
                   slice[0], slice[1], slice[2], slice[3], slice[4]);
        fwrite(out.headers, 1, out.header_bytes, f);
        fwrite(slice, 1, out.slice_bytes, f);
        total += out.header_bytes + out.slice_bytes;
        us += out.elapsed_us;
        if (out.elapsed_us < us_min)
            us_min = out.elapsed_us;
        if (out.elapsed_us > us_max)
            us_max = out.elapsed_us;
    }
    fclose(f);
    printf("PASS: %u picture(s) of %ux%u, %llu bytes in %s\n", count, w, h, total, argv[0]);
    printf("encoder time per picture: %llu us on average, %u to %u, %.1f pictures/s\n", us / count, us_min, us_max,
           us ? 1e6 * count / us : 0.0);
    printf("on a PC: ffmpeg -v error -i %s -frames:v 1 out.png\n", argv[0]);
    return 0;
}

int main(int argc, char **argv)
{
    int result = 2;

    setvbuf(stdout, NULL, _IONBF, 0);
    if (!(argc == 2 && (!strcmp(argv[1], "info") || !strcmp(argv[1], "check"))) &&
        !(argc >= 3 && !strcmp(argv[1], "encode"))) {
        printf("rkvencrun info | check | encode OUT.h264 [--qp N] [--size WxH] [--profile 66|77|100]\n"
               "          [--in PICTURE.nv12] [--save-source SOURCE.nv12] [--count N]\n");
        return 2;
    }
    dev = CreateFileW(RKVENC_USER_PATH, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    if (dev == INVALID_HANDLE_VALUE) {
        printf("FAIL: cannot open the encoder, error %lu%s\n", GetLastError(),
               GetLastError() == ERROR_FILE_NOT_FOUND ? " (option off in setup, or driver not installed)" :
               GetLastError() == ERROR_ACCESS_DENIED ? " (run as administrator)" : "");
        return 1;
    }
    if (!strcmp(argv[1], "info"))
        result = info();
    else if (!strcmp(argv[1], "check"))
        result = check();
    else
        result = encode(argc - 2, argv + 2);
    CloseHandle(dev);
    return result;
}
