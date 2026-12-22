/*
 * run.c - a small mutating runner for the fuzz targets, for gcc with
 * ASan and UBSan: the same inputs every time for the same seed number, so
 * a failure in CI repeats at home. With clang, build the target with
 * -fsanitize=fuzzer,address instead of this file.
 *
 * usage: target [RUNS [SEED]]   or   target -f FILE
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */
#include "fuzz.h"

#define MAX_INPUT 4096

static uint64_t rng;

static uint32_t rnd(uint32_t n)
{
    rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17;
    return n ? (uint32_t)((rng >> 16) % n) : 0;
}

/* an allocation of exactly this size, so that ASan sees one byte too far */
static void one(const uint8_t *in, size_t n)
{
    uint8_t *p = malloc(n ? n : 1);

    if (p == NULL)
        abort();
    memcpy(p, in, n);
    (void)LLVMFuzzerTestOneInput(p, n);
    free(p);
}

int main(int argc, char **argv)
{
    static const uint32_t edge[] = { 0, 1, 2, 3, 4, 7, 8, 0x7F, 0x80, 0xFF, 0x100, 0x7FFF, 0x8000, 0xFFFF,
                                     0x10000, 0x7FFFFFFF, 0x80000000u, 0xFFFFFFFCu, 0xFFFFFFFFu };
    uint8_t buf[MAX_INPUT];
    unsigned long runs = 200000, i;
    unsigned seeds = 0;
    size_t n;

    if (argc == 3 && strcmp(argv[1], "-f") == 0) {
        FILE *f = fopen(argv[2], "rb");

        if (f == NULL) { perror(argv[2]); return 2; }
        n = fread(buf, 1, sizeof(buf), f);
        fclose(f);
        one(buf, n);
        return 0;
    }
    if (argc > 1) runs = strtoul(argv[1], NULL, 0);
    rng = 0x9E3779B97F4A7C15ull ^ (argc > 2 ? strtoull(argv[2], NULL, 0) : 0);
    while (FuzzSeed(seeds, buf, sizeof(buf)) != 0)
        seeds++;
    one(buf, 0);
    for (i = 0; i < seeds; i++) {       /* every seed, whole and cut at every byte */
        size_t full = FuzzSeed((unsigned)i, buf, sizeof(buf));

        for (n = 0; n <= full; n++)
            one(buf, n);
    }
    for (i = 0; i < runs; i++) {
        unsigned k = 1 + rnd(6);

        n = FuzzSeed(rnd(seeds), buf, sizeof(buf));
        while (k--) {
            size_t at = rnd((uint32_t)n);

            switch (rnd(8)) {
            case 0: buf[at] ^= (uint8_t)(1u << rnd(8)); break;
            case 1: buf[at] = (uint8_t)rnd(256); break;
            case 2: buf[at] = (uint8_t)edge[rnd(10)]; break;
            case 3: case 4: {           /* a length field: 2 or 4 bytes, either order */
                uint32_t v = edge[rnd(sizeof(edge) / sizeof(edge[0]))] + rnd(3) - 1;
                unsigned w = rnd(2) ? 2 : 4, be = rnd(2), b;
                for (b = 0; b < w && at + b < n; b++)
                    buf[at + b] = (uint8_t)(v >> 8 * (be ? w - 1 - b : b));
                break;
            }
            case 5: n = 1 + rnd((uint32_t)n); break;
            case 6: {                   /* longer, with noise */
                size_t add = rnd(200);
                while (add-- && n < sizeof(buf)) buf[n++] = (uint8_t)rnd(256);
                break;
            }
            default: {                  /* a piece copied elsewhere */
                size_t from = rnd((uint32_t)n), len = 1 + rnd(32);
                while (len-- && at < n && from < n) buf[at++] = buf[from++];
            }
            }
        }
        one(buf, n);
    }
    printf("%s: %u seeds, %lu mutated inputs\n", argv[0], seeds, runs);
    return 0;
}
