/*
 * hosttest.c - writes grey and uncompressed streams for ffmpeg to decode
 * (run.sh)
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <stdio.h>
#include <stdlib.h>

#include "graystream.h"

/* W H PROFILE OUT.h264 SOURCE.nv12: three uncompressed pictures of noise */
static int pcm(unsigned int w, unsigned int h, unsigned int profile, const char *stream, const char *source)
{
    unsigned int stride = (w + 15) & ~15u, size = 3 * stride * (h + 16) + 4096, n, i, k, seed = 1;
    unsigned char *b = (unsigned char *)malloc(size), *p = (unsigned char *)malloc(stride * h * 3 / 2);
    FILE *f = fopen(stream, "wb"), *s = fopen(source, "wb");

    if (!b || !p || !f || !s)
        return 2;
    for (i = 0; i < 3; i++) {
        for (k = 0; k < stride * h * 3 / 2; k++) {
            seed = seed * 1103515245u + 12345u;
            p[k] = i ? (unsigned char)(seed >> 16) : 0;         /* first: all emulation prevention */
        }
        for (k = 0; k < h * 3 / 2; k++)
            fwrite(p + k * stride, 1, w, s);
        n = gray_headers(w, h, profile, 40, b, size);
        fwrite(b, 1, n, f);
        n = pcm_picture(w, h, i, p, stride, b, size);
        if (!n || pcm_picture(w, h, i, p, stride, b, n - 1))
            return 1;
        fwrite(b, 1, n, f);
    }
    free(b);
    free(p);
    return fclose(f) || fclose(s) ? 1 : 0;
}

int main(int argc, char **argv)
{
    unsigned int w, h, profile, size, n, i;
    unsigned char *b;
    FILE *f;

    if (argc == 6)
        return pcm((unsigned int)atoi(argv[1]), (unsigned int)atoi(argv[2]), (unsigned int)atoi(argv[3]), argv[4],
                   argv[5]);
    if (argc != 5)
        return 2;
    w = (unsigned int)atoi(argv[1]);
    h = (unsigned int)atoi(argv[2]);
    profile = (unsigned int)atoi(argv[3]);
    size = gray_max_bytes(w, h);
    b = (unsigned char *)malloc(size);
    f = fopen(argv[4], "wb");
    if (!b || !f)
        return 2;
    for (i = 0; i < 3; i++) {
        n = gray_headers(w, h, profile, 40, b, size);
        if (!n || gray_headers(w, h, profile, 40, b, n - 1))
            return 1;
        fwrite(b, 1, n, f);
        /* the picture has to fit behind the headers */
        n = gray_picture(w, h, i, b, size - n);
        if (!n || gray_picture(w, h, i, b, n - 1))
            return 1;
        n = gray_picture(w, h, i, b, n);
        fwrite(b, 1, n, f);
    }
    free(b);
    return fclose(f) ? 1 : 0;
}
