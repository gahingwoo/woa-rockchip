/*
 * rkvencrun.exe - encode pictures with the RK3588's video encoder through
 * rkvenc.sys, without Media Foundation
 *
 *   rkvencrun info
 *   rkvencrun check                  the driver must refuse wrong requests
 *   rkvencrun encode OUT.h264 [options, see README.md]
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
#include "../rkvencmft/ratecontrol.h"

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
    printf("version register  0x%08x (0x50603312 on the RK3588)\n", i.hw_version);
    printf("IOMMU             %s, status 0x%08x 0x%08x, %u pages mapped\n", i.iommu ? "on" : "OFF", i.mmu_status[0],
           i.mmu_status[1], i.pages);
    printf("encodes           %u, %u failed, %u resets, %u resets failed%s\n", i.encodes, i.failures, i.resets,
           i.reset_failures, i.stopped ? ", STOPPED until a restart" : "");
    printf("interrupts        %u, last 0x%x; IOMMU faults %u, last at 0x%08x\n", i.interrupts, i.last_irq,
           i.mmu_faults, i.last_fault);
    return i.hw_version && i.hw_version != 0xFFFFFFFFu && i.iommu && !i.stopped ? 0 : 1;
}

/* Bars, a ramp, a fine pattern and a disc: flat, smooth and busy areas,
 * with colour, all inside the video range. With n the bars scroll, the
 * pattern moves diagonally and the disc goes round, all by whole and odd
 * steps; each scene is another picture. */
static void draw(unsigned char *p, unsigned int w, unsigned int h, unsigned int stride, unsigned int n,
                 unsigned int scene)
{
    static const unsigned char bars[8][3] = {
        { 180, 128, 128 }, { 162, 44, 142 }, { 131, 156, 44 }, { 112, 72, 58 },
        { 84, 184, 198 }, { 65, 100, 212 }, { 35, 212, 114 }, { 16, 128, 128 },
    };
    static const int around[8][2] = { { 4, 0 }, { 3, 3 }, { 0, 4 }, { -3, 3 }, { -4, 0 }, { -3, -3 }, { 0, -4 }, { 3, -3 } };
    unsigned int x, y, shift = 3 * n + scene * 5 * w / 16;
    int cx = (int)w / 2, cy = (int)h / 2;
    long long rr = (long long)h * h / 16;

    for (x = 0; x < n; x++) {           /* where the disc is by now */
        cx += around[x / 16 % 8][0];
        cy += around[x / 16 % 8][1] / 2;
    }
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++) {
            unsigned int v;
            long long dx = (int)x - cx, dy = (int)y - cy, dd = dx * dx + dy * dy;

            if (dd < rr)
                v = 235 - (unsigned int)(dd * 150 / rr);
            else if (y < h / 2)
                v = bars[(x + shift) * 8 / w % 8][0];
            else if (y < h * 3 / 4)
                v = scene & 1 ? 235 - x * 219 / w : 16 + x * 219 / w;
            else
                v = (((x + n) ^ (y + shift)) & 4) ? 200 : 16 + ((x + n) * 7 + (y + shift) * 13) % 64;
            p[(size_t)y * stride + x] = (unsigned char)v;
        }
    p += (size_t)stride * h;
    for (y = 0; y < h / 2; y++)
        for (x = 0; x < w / 2; x++) {
            const unsigned char *b = bars[(2 * x + shift) * 8 / w % 8];

            p[(size_t)y * stride + 2 * x] = y < h / 4 ? b[1] : 128;
            p[(size_t)y * stride + 2 * x + 1] = y < h / 4 ? b[2] : 128;
        }
}

/* Up to +-amount on every luma sample, new in every picture: without it the
 * scene above is so easy that no bit rate worth testing is ever reached. */
static void add_noise(unsigned char *p, unsigned int w, unsigned int h, unsigned int stride, unsigned int n,
                      unsigned int amount)
{
    unsigned int x, y, seed = 2463534242u + n * 7919u;

    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++) {
            int v;

            seed ^= seed << 13;         /* xorshift */
            seed ^= seed >> 17;
            seed ^= seed << 5;
            v = p[(size_t)y * stride + x] + (int)((seed >> 8) % (2 * amount + 1)) - (int)amount;
            p[(size_t)y * stride + x] = (unsigned char)(v < 16 ? 16 : v > 235 ? 235 : v);
        }
}

static const char *result_name(unsigned int r)
{
    static const char *const names[] = { "ok", "bad parameters", "not ready", "encoder error", "timeout", "IOMMU fault",
                                         "IDR picture needed" };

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
    good.flags = RKVENC_FLAG_IDR;
    for (i = 0; i < 19; i++) {
        static const char *const what[19] = {
            "unknown source", "unknown bitstream", "freed buffer", "one buffer for both", "source too small",
            "stride below the width", "odd stride", "huge stride", "width 62", "height 4098", "odd width", "QP 52",
            "profile 110", "handle 0", "an unknown flag", "IDR and REDO", "QP range 16", "QP outside its range",
            "level 9",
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
        case 13: in.source = 0; break;
        case 14: in.flags |= 0x100; break;
        case 15: in.flags |= RKVENC_FLAG_REDO; break;
        case 16: in.qp_range = 16; in.qp_max = 51; in.target_bits = 100000; break;
        case 17: in.qp_range = 2; in.qp_min = 30; in.qp_max = 51; in.target_bits = 100000; break;
        default: in.level_idc = 9; break;
        }
        if (!call(IOCTL_RKVENC_ENCODE, &in, sizeof(in), &out, sizeof(out)))
            return fail("ENCODE");
        printf("%-24s %s\n", what[i], out.result == RKVENC_BAD_PARAMETERS ? "refused" : "NOT REFUSED");
        bad += out.result != RKVENC_BAD_PARAMETERS;
    }
    for (i = 0; i < 2; i++) {
        in = good;
        in.flags = i ? RKVENC_FLAG_REDO : 0;
        if (!call(IOCTL_RKVENC_ENCODE, &in, sizeof(in), &out, sizeof(out)))
            return fail("ENCODE");
        printf("%-24s %s\n", i ? "REDO of nothing" : "P picture first", out.result == RKVENC_NEED_IDR ? "refused" : "NOT REFUSED");
        bad += out.result != RKVENC_NEED_IDR;
    }
    if (alloc_buffer(0, &gone) || alloc_buffer(0xFFFFFFFFu, &gone)) {
        printf("a buffer of 0 or 4 GiB     NOT REFUSED\n");
        bad++;
    }
    /* another stream must not reach the buffers of this one */
    second = CreateFileW(RKVENC_USER_PATH, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    if (second == INVALID_HANDLE_VALUE)
        return fail("open a second handle");
    {
        HANDLE first = dev;
        BOOL sent;

        dev = second;
        sent = call(IOCTL_RKVENC_ENCODE, &good, sizeof(good), &out, sizeof(out));
        i = sent && out.result == RKVENC_BAD_PARAMETERS && !free_buffer(src.handle);
        dev = first;
        CloseHandle(second);
    }
    printf("%-24s %s\n", "another handle's buffer", i ? "refused" : "NOT REFUSED");
    bad += !i;
    if (!call(IOCTL_RKVENC_GET_INFO, NULL, 0, &after, sizeof(after)))
        return fail("GET_INFO");
    if (after.encodes != before.encodes) {
        printf("the core was started %u times\n", after.encodes - before.encodes);
        bad++;
    }
    printf("%s\n", bad ? "FAIL" : "PASS: every wrong request refused");
    return bad != 0;
}

typedef struct {
    unsigned int w, h, count, fps, gop, scene, noise, qp, profile, bitrate;
    int still, low_latency, vbr;
    const char *in, *source, *log;
} Options;

static int options(int argc, char **argv, Options *o)
{
    int i;

    memset(o, 0, sizeof(*o));
    o->w = 1920;
    o->h = 1080;
    o->qp = 26;
    o->profile = 100;
    o->count = 1;
    o->fps = 30;
    for (i = 1; i < argc; i++) {
        const char *a = argv[i], *v;

        if (!strcmp(a, "--still")) {
            o->still = 1;
            continue;
        }
        if (!strcmp(a, "--low-latency")) {
            o->low_latency = 1;
            continue;
        }
        if (!strcmp(a, "--vbr")) {
            o->vbr = 1;
            continue;
        }
        if (++i >= argc)
            return 0;
        v = argv[i];
        if (!strcmp(a, "--qp"))
            o->qp = strtoul(v, NULL, 10);
        else if (!strcmp(a, "--profile"))
            o->profile = strtoul(v, NULL, 10);
        else if (!strcmp(a, "--count"))
            o->count = strtoul(v, NULL, 10);
        else if (!strcmp(a, "--fps"))
            o->fps = strtoul(v, NULL, 10);
        else if (!strcmp(a, "--gop"))
            o->gop = strtoul(v, NULL, 10);
        else if (!strcmp(a, "--scene"))
            o->scene = strtoul(v, NULL, 10);
        else if (!strcmp(a, "--noise"))
            o->noise = strtoul(v, NULL, 10);
        else if (!strcmp(a, "--bitrate"))
            o->bitrate = 1000 * strtoul(v, NULL, 10);
        else if (!strcmp(a, "--in"))
            o->in = v;
        else if (!strcmp(a, "--save-source"))
            o->source = v;
        else if (!strcmp(a, "--log"))
            o->log = v;
        else if (strcmp(a, "--size") || sscanf(v, "%ux%u", &o->w, &o->h) != 2)
            return 0;
    }
    return o->w >= 64 && o->w <= 4096 && o->h >= 64 && o->h <= 4096 && !(o->w & 1) && !(o->h & 1) && o->count &&
           o->qp <= 51 && o->noise <= 64 && o->fps && o->fps <= 1000;
}

static int encode(int argc, char **argv)
{
    Options o;
    RKVENC_ALLOC_OUT src, bs;
    RKVENC_ENCODE_IN in = { 0 };
    RKVENC_ENCODE_OUT out;
    RkRateConfig cfg = { 0 };
    RkRatePicture pic;
    RkRate rate;
    unsigned char *picture;
    unsigned long long total = 0, us = 0, type_bytes[2] = { 0, 0 };
    unsigned int us_min = 0xFFFFFFFFu, us_max = 0, type_count[2] = { 0, 0 }, redone = 0, n, stride, bytes, y;
    unsigned int mbs;
    FILE *f = NULL, *source = NULL, *csv = NULL;
    int result = 1;

    if (!options(argc, argv, &o)) {
        printf("wrong option\n");
        return 2;
    }
    stride = (o.w + 15) & ~15u;
    mbs = stride / 16 * ((o.h + 15) / 16);
    bytes = stride * o.h * 3 / 2;
    picture = malloc(bytes);
    if (!picture || !alloc_buffer(bytes, &src) || !alloc_buffer(o.w * o.h * 3 / 2 + 0x10000, &bs))
        return fail("ALLOC");
    if (o.in) {                         /* tightly packed NV12, one picture */
        f = fopen(o.in, "rb");
        if (!f)
            return fail("open the picture");
        for (y = 0; y < o.h * 3 / 2; y++)
            if (fread(picture + (size_t)y * stride, 1, o.w, f) != o.w) {
                printf("FAIL: %s is shorter than one %ux%u NV12 picture\n", o.in, o.w, o.h);
                fclose(f);
                return 1;
            }
        fclose(f);
    }
    f = fopen(argv[0], "wb");
    if (o.source)
        source = fopen(o.source, "wb");
    if (o.log)
        csv = fopen(o.log, "w");
    if (!f || (o.source && !source) || (o.log && !csv))
        return fail("write the output");
    if (csv)
        fprintf(csv, "picture,idr,qp,qp_average,target_bits,bits,us,redone\n");

    cfg.mode = !o.bitrate ? RK_RATE_QP : o.vbr ? RK_RATE_VBR : RK_RATE_CBR;
    cfg.qp = (int)o.qp;
    cfg.width = o.w;
    cfg.height = o.h;
    cfg.fps = o.fps;
    cfg.bitrate = o.bitrate;
    cfg.low_latency = o.low_latency;
    cfg.all_idr = o.gop == 1;
    rk_rate_config(&rate, &cfg, 1);
    in.source = src.handle;
    in.bitstream = bs.handle;
    in.width = o.w;
    in.height = o.h;
    in.stride = stride;
    in.profile_idc = o.profile;
    for (n = 0; n < o.count; n++) {
        const unsigned char *slice = (const unsigned char *)(ULONG_PTR)bs.user_va;
        unsigned int idr = !n || (o.gop && n % o.gop == 0), redo = 0;

        if (!o.in)
            draw(picture, o.w, o.h, stride, n, o.scene ? n / o.scene : 0);
        if (o.noise && !o.in)
            add_noise(picture, o.w, o.h, stride, n, o.noise);
        memcpy((void *)(ULONG_PTR)src.user_va, picture, bytes);
        for (y = 0; source && y < o.h * 3 / 2; y++)
            fwrite(picture + (size_t)y * stride, 1, o.w, source);

        rk_rate_start(&rate, (int)idr, &pic);
        for (;;) {
            in.flags = (redo ? RKVENC_FLAG_REDO : idr ? RKVENC_FLAG_IDR : 0) | (o.still ? RKVENC_FLAG_STILL : 0);
            in.qp = pic.qp;
            in.qp_range = pic.qp_range;
            in.qp_min = pic.qp_min;
            in.qp_max = pic.qp_max;
            in.target_bits = pic.target_bits;
            if (!call(IOCTL_RKVENC_ENCODE, &in, sizeof(in), &out, sizeof(out))) {
                fail("ENCODE");
                goto done;
            }
            if (out.result != RKVENC_OK) {
                printf("FAIL: picture %u%s: %s, detail 0x%x, irq 0x%x, %u us, reset %u\n", n, idr ? " (IDR)" : "",
                       result_name(out.result), out.detail, out.irq, out.elapsed_us, out.reset);
                goto done;
            }
            us += out.elapsed_us;
            if (out.elapsed_us < us_min)
                us_min = out.elapsed_us;
            if (out.elapsed_us > us_max)
                us_max = out.elapsed_us;
            if (n < 3)
                printf("picture %u: %s, %u bytes, QP %u, average %.2f, irq 0x%x, %u us, starts %02x %02x %02x %02x %02x\n",
                       n, out.idr ? "IDR" : "P", out.slice_bytes, in.qp, (double)out.qp_sum / mbs, out.irq,
                       out.elapsed_us, slice[0], slice[1], slice[2], slice[3], slice[4]);
            if (csv)
                fprintf(csv, "%u,%u,%u,%.2f,%u,%u,%u,%u\n", n, out.idr, in.qp, (double)out.qp_sum / mbs,
                        in.target_bits, 8 * out.slice_bytes, out.elapsed_us, redo);
            if (!rk_rate_done(&rate, 8 * (out.header_bytes + out.slice_bytes), (double)out.qp_sum / mbs, &pic))
                break;
            redo = 1;
            redone++;
        }
        fwrite(out.headers, 1, out.header_bytes, f);
        fwrite(slice, 1, out.slice_bytes, f);
        total += out.header_bytes + out.slice_bytes;
        type_bytes[out.idr != 0] += out.slice_bytes;
        type_count[out.idr != 0]++;
    }
    printf("PASS: %u picture(s) of %ux%u, %llu bytes in %s\n", o.count, o.w, o.h, total, argv[0]);
    printf("%u IDR pictures of %llu bytes, %u P pictures of %llu bytes on average, %u done again\n", type_count[1],
           type_count[1] ? type_bytes[1] / type_count[1] : 0, type_count[0],
           type_count[0] ? type_bytes[0] / type_count[0] : 0, redone);
    printf("rate at %u pictures/s: %.0f kbit/s, asked for %u\n", o.fps, total * 8.0 * o.fps / o.count / 1000,
           o.bitrate / 1000);
    printf("encoder time per picture: %llu us on average, %u to %u, %.1f pictures/s\n", us / (o.count + redone), us_min,
           us_max, us ? 1e6 * o.count / us : 0.0);
    result = 0;
done:
    if (csv)
        fclose(csv);
    if (source)
        fclose(source);
    fclose(f);
    free(picture);
    return result;
}

int main(int argc, char **argv)
{
    int result = 2;

    setvbuf(stdout, NULL, _IONBF, 0);
    if (!(argc == 2 && (!strcmp(argv[1], "info") || !strcmp(argv[1], "check"))) &&
        !(argc >= 3 && !strcmp(argv[1], "encode"))) {
        printf("rkvencrun info | check | encode OUT.h264 [--size WxH] [--count N] [--gop N] [--qp N]\n"
               "          [--bitrate KBIT] [--vbr] [--low-latency] [--fps N] [--profile 66|77|100] [--still]\n"
               "          [--scene N] [--noise N] [--in PICTURE.nv12] [--save-source SOURCE.nv12] [--log PICTURES.csv]\n");
        return 2;
    }
    dev = CreateFileW(RKVENC_USER_PATH, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    if (dev == INVALID_HANDLE_VALUE) {
        printf("FAIL: cannot open the encoder, error %lu%s\n", GetLastError(),
               GetLastError() == ERROR_FILE_NOT_FOUND ? " (option off in setup, or driver not installed)" :
               GetLastError() == ERROR_ACCESS_DENIED ? " (run as administrator, or see UserAccess)" : "");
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
