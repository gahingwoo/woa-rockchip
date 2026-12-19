/*
 * rtkfwtest - run drivers/bluetooth/rtkbtusb/rtkfw.c over a real patch file
 *
 *   rtkfwtest FW [CFG] ROM KEY [EXPECT_LEN] [--dump OUT]
 *
 * Prints what the driver would download for ROM version ROM and key id KEY
 * and exits 0 when the image builds (and is EXPECT_LEN bytes, if given).
 * --dump writes the image. Also checks the fragment walk: every byte
 * exactly once, the index sequence btrtl uses, bit 7 on the last fragment.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../drivers/bluetooth/rtkbtusb/rtkfw.h"

static unsigned char *g_fw, *g_cfg, *g_out;

static void FreeAll(void)
{
    free(g_fw);
    free(g_cfg);
    free(g_out);
}

static unsigned char *Load(const char *path, unsigned int *len)
{
    FILE *f = fopen(path, "rb");
    unsigned char *b;
    long n;

    if (!f) {
        perror(path);
        exit(2);
    }
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    b = malloc(n ? (size_t)n : 1);
    if (!b || fread(b, 1, (size_t)n, f) != (size_t)n) {
        fprintf(stderr, "%s: read failed\n", path);
        exit(2);
    }
    fclose(f);
    *len = (unsigned int)n;
    return b;
}

static int CheckFrags(unsigned int len)
{
    unsigned int n = rtk_frag_count(len), i, covered = 0, j = 0;

    for (i = 0; i < n; i++) {
        rtk_u8 idx, want;
        rtk_u32 off, fl;

        /* btrtl: index = j++; if (index == 0x7f) j = 1 */
        want = (rtk_u8)j++;
        if (want == 0x7f) {
            j = 1;
        }
        if (i == n - 1) {
            want |= 0x80;
        }
        rtk_frag(len, i, &idx, &off, &fl);
        if (idx != want || off != covered || fl > RTK_FRAG_LEN) {
            printf("fragment %u: index %02x (want %02x) offset %u (want %u) len %u\n", i, idx, want, off, covered, fl);
            return 1;
        }
        covered += fl;
    }
    if (covered != len) {
        printf("fragments cover %u of %u bytes\n", covered, len);
        return 1;
    }
    return 0;
}

int main(int argc, char **argv)
{
    unsigned char *fw, *cfg = NULL, *out;

    unsigned int fwLen, cfgLen = 0, outLen, outLen2;
    const char *dump = NULL;
    long expect = -1;
    int a = 2, rom, key, rc;
    RTK_FW_INFO info;
    unsigned int sizes[] = { 0, 1, 251, 252, 253, 504, 32003, 0x7f * 252, 0x80 * 252 + 7, 300 * 252 };
    unsigned int s;

    for (s = 0; s < sizeof(sizes) / sizeof(sizes[0]); s++) {
        if (CheckFrags(sizes[s])) {
            printf("fragment walk wrong for %u bytes\n", sizes[s]);
            return 1;
        }
    }
    if (argc >= 3 && strcmp(argv[argc - 2], "--dump") == 0) {
        dump = argv[argc - 1];
        argc -= 2;
    }
    if (argc < 4) {
        fprintf(stderr, "usage: rtkfwtest FW [CFG] ROM KEY [EXPECT_LEN] [--dump OUT]\n");
        return 2;
    }
    atexit(FreeAll);
    fw = g_fw = Load(argv[1], &fwLen);
    if (argc >= 5 && strchr(argv[2], '.')) {
        cfg = g_cfg = Load(argv[2], &cfgLen);
        a = 3;
    }
    rom = atoi(argv[a]);
    key = atoi(argv[a + 1]);
    if (argc > a + 2) {
        expect = atol(argv[a + 2]);
    }

    rc = rtk_fw_build(fw, fwLen, cfg, cfgLen, (rtk_u8)rom, (rtk_u8)key, NULL, 0, &outLen, &info);
    printf("%s: format v%d, project %d, fw version 0x%08x, rom %d key %d: ", argv[1], info.format,
           info.projectId, info.fwVersion, rom, key);
    if (rc != RTK_OK) {
        printf("error %d\n", rc);
        return 1;
    }
    out = g_out = malloc(outLen);
    if (!out) {
        return 2;
    }
    if (rtk_fw_build(fw, fwLen, cfg, cfgLen, (rtk_u8)rom, (rtk_u8)key, out, outLen - 1, &outLen2, &info) != RTK_E_SPACE) {
        printf("a buffer one byte short was accepted\n");
        return 1;
    }
    rc = rtk_fw_build(fw, fwLen, cfg, cfgLen, (rtk_u8)rom, (rtk_u8)key, out, outLen, &outLen2, &info);
    if (rc != RTK_OK || outLen2 != outLen) {
        printf("second pass: error %d, %u bytes (first pass %u)\n", rc, outLen2, outLen);
        return 1;
    }
    printf("patch %u + config %u = %u bytes (%u subsections), %u fragments\n", info.patchLen, info.cfgLen, outLen,
           info.subsecs, rtk_frag_count(outLen));
    if (CheckFrags(outLen)) {
        return 1;
    }
    if (expect >= 0 && (unsigned long)expect != outLen) {
        printf("expected %ld bytes\n", expect);
        return 1;
    }
    if (dump) {
        FILE *f = fopen(dump, "wb");
        if (!f || fwrite(out, 1, outLen, f) != outLen) {
            perror(dump);
            return 2;
        }
        fclose(f);
    }
    return 0;
}
