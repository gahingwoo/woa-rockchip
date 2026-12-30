/*
 * fwlayout_test.c - fwlayout.h on made-up disks, on Linux:
 *     gcc -Wall -Wextra -Werror -fsanitize=address,undefined -o /tmp/t fwlayout_test.c && /tmp/t [image...]
 * An image given on the command line has to be a whole edk2-rk3588 one.
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */
#include <stdio.h>
#include <stdlib.h>
#include "fwlayout.h"

#define GB 1000000000ull
static uint8_t *d;
static int bad;

static void ok(const char *what, int good)
{
    printf("%s %s\n", good ? "ok  " : "FAIL", what);
    bad += !good;
}
static void put32(uint8_t *p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
static void put64(uint8_t *p, uint64_t v) { put32(p, (uint32_t)v); put32(p + 4, v >> 32); }

static void entry(int i, uint64_t first, uint64_t last, char c)
{
    uint8_t *e = d + 1024 + i * 128;
    memset(e, 0x11 + i, 32);
    put64(e + 32, first);
    put64(e + 40, last);
    e[56] = (uint8_t)c;
}
static void header(void)
{
    uint8_t *h = d + 512;
    memset(h, 0, 512);
    memcpy(h, "EFI PART", 8);
    put32(h + 8, 0x10000);
    put32(h + 12, 92);
    put64(h + 24, 1);
    put64(h + 72, 2);
    put32(h + 80, 128);
    put32(h + 84, 128);
    put32(h + 88, FwCrc32(d + 1024, 128 * 128));
    put32(h + 16, FwCrc32(h, 92));
}
static void uefi(void)
{
    memcpy(d + 0x8000, "RKNS", 4);
    memcpy(d + 0x100000, "\xD0\x0D\xFE\xED", 4);
    memcpy(d + 0x100A00 + 40, "_FVH", 4);
    memcpy(d + 0x7C0000 + 40, "_FVH", 4);
}
static const char *plan(uint64_t bytes, uint32_t sector, FW_PLAN *p)
{
    GPT_ENTRY e[GPT_ENTRIES];
    int n = FwReadGpt(d + 512, d + 1024, 1, e, GPT_ENTRIES);
    return FwPlan(d, bytes, sector, 28 * GB, e, n, p);
}
static void clear(void) { memset(d, 0, FW_KEEP); }

int main(int argc, char **argv)
{
    FW_PLAN p;
    const char *r;
    int i;

    d = malloc(FW_KEEP);
    ok("crc32", FwCrc32((const uint8_t *)"123456789", 9) == 0xCBF43926u);

    clear();
    r = plan(64 * GB, 512, &p);
    ok("empty disk: taken, nothing kept, Windows from 16 MiB",
       !r && p.Fw == FwNone && !p.HasGpt && !p.Kept && p.EspOffset == FW_KEEP);
    ok("the partitions follow each other and end before the second GPT",
       p.MsrOffset == p.EspOffset + p.EspBytes && p.WinOffset == p.MsrOffset + MSR_BYTES &&
       p.WinOffset + p.WinBytes + 33 * 512 <= 64 * GB && p.WinBytes > 60 * GB);
    ok("too small", plan(16 * GB, 512, &p) != NULL);
    ok("4 KiB sectors without firmware: taken", plan(64 * GB, 4096, &p) == NULL);

    clear(); uefi(); entry(0, 2048, 18431, 'u'); header();
    r = plan(64 * GB, 512, &p);
    ok("the image as it is released: kept", !r && p.Fw == FwUefi && p.Kept == 1 &&
       p.Keep[0].First == 2048 && p.Keep[0].Last == 18431 && p.Keep[0].Name[0] == 'u' && p.EspOffset == FW_KEEP);
    ok("firmware on 4 KiB sectors: refused", plan(64 * GB, 4096, &p) != NULL);

    clear(); uefi(); entry(0, 2048, 133119, 'u'); entry(1, 133120, 665599, 'S'); entry(2, 700000, 100000000, 'W'); header();
    r = plan(64 * GB, 512, &p);
    ok("the TaishanPi 4M with a Windows: the first partition stays, Windows after it",
       !r && p.Kept == 1 && p.EspOffset == 65 * MIB);

    clear(); uefi(); entry(0, 2048, 18431, 'u'); entry(1, 18432, 100000000, 'L'); header();
    r = plan(64 * GB, 512, &p);
    ok("a system right behind the firmware: goes", !r && p.Kept == 1 && p.EspOffset == FW_KEEP);

    clear(); uefi();
    r = plan(64 * GB, 512, &p);
    ok("firmware without a partition table: kept", !r && p.Fw == FwUefi && !p.HasGpt && !p.Kept && p.EspOffset == FW_KEEP);

    clear(); uefi(); entry(0, 2048, 18431, 'u'); header(); d[1024 + 60] ^= 1;
    r = plan(64 * GB, 512, &p);
    ok("a damaged table is no table", !r && !p.HasGpt && !p.Kept);

    clear(); uefi(); entry(0, 2048, 100000000, 'D'); header();
    ok("a large partition on the firmware: refused", plan(64 * GB, 512, &p) != NULL);
    clear(); uefi(); entry(0, 4096, 2048, 'x'); header();
    ok("a partition that ends before it starts: refused", plan(64 * GB, 512, &p) != NULL);

    clear(); memcpy(d + 0x8000, "RKNS", 4); memcpy(d + 0x800000, "\xD0\x0D\xFE\xED", 4);
    r = plan(64 * GB, 512, &p);
    ok("U-Boot of a Linux: another loader, taken", !r && p.Fw == FwLoader && !p.Kept);
    clear(); memcpy(d + 0x88000, "RKNS", 4);
    r = plan(64 * GB, 512, &p);
    ok("only the second copy of a loader: another loader", !r && p.Fw == FwLoader);

    clear(); uefi(); d[0x8000] = 0;
    ok("a FIT without its loader: unclear, refused", plan(64 * GB, 512, &p) && p.Fw == FwUnclear);
    clear(); uefi(); d[0x100A00 + 40] = 0;
    ok("a FIT without UEFI in it: unclear, refused", plan(64 * GB, 512, &p) && p.Fw == FwUnclear);
    clear(); memcpy(d + 0x7C0000 + 40, "_FVH", 4);
    ok("only UEFI variables: unclear, refused", plan(64 * GB, 512, &p) && p.Fw == FwUnclear);

    for (i = 1; i < argc; i++) {
        FILE *f = fopen(argv[i], "rb");
        size_t n;
        clear();
        n = f ? fread(d, 1, FW_KEEP, f) : 0;
        if (f) {
            fclose(f);
        }
        r = plan(64 * GB, 512, &p);
        printf("%s: %zu bytes, kind %d, %u partition(s) kept%s%s\n", argv[i], n, p.Fw, p.Kept, r ? ", refused: " : "", r ? r : "");
        ok("a released image: whole, its partition kept", !r && p.Fw == FwUefi && p.Kept == 1);
    }

    /* Anything at all in the first 16 MiB: no crash, and never on the firmware. */
    srand(1);
    for (i = 0; i < 400; i++) {
        int k;
        clear();
        if (i & 1) {
            uefi();
        }
        for (k = 0; k < 6; k++) {
            entry(k, ((uint64_t)rand() << (rand() % 34)) & 0xFFFFFFFFFull, ((uint64_t)rand() << (rand() % 34)) & 0xFFFFFFFFFull, 'r');
        }
        header();
        if (!plan(28 * GB + (uint64_t)rand() * 400, 512, &p) && (p.EspOffset < FW_KEEP || p.WinBytes > 1000 * GB)) {
            ok("a random table", 0);
        }
    }
    printf("%s\n", bad ? "FAILED" : "all cases pass");
    free(d);
    return bad != 0;
}
