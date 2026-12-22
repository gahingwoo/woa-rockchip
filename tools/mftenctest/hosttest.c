/*
 * hosttest.c - writes grey streams for ffmpeg to decode (run.sh)
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: MIT
 */

#include <stdio.h>
#include <stdlib.h>

#include "graystream.h"

int main(int argc, char **argv)
{
    unsigned int w, h, profile, size, n, i;
    unsigned char *b;
    FILE *f;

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
