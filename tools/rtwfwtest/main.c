/*
 * rtwfwtest - run the rtw8852be firmware parser (drivers/net/rtw8852be/rtwfw.c)
 * over a firmware file on the host and print what the driver would record.
 *
 *   rtwfwtest <file> <chip cv> [expect-version] [expect-elements]
 *
 * With expect-version (e.g. 0.29.29.19) and expect-elements (1: every
 * element RTL8852B needs present, 0: none), exits 1 when they do not match.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../drivers/net/rtw8852be/rtwfw.h"

int
main(int argc, char **argv)
{
    FILE *f;
    long n;
    unsigned char *buf;
    rtwfw_info info;
    unsigned int i, missing;
    char ver[32];

    if (argc < 3) {
        fprintf(stderr, "usage: %s <file> <chip cv> [expect-version] [expect-elements]\n", argv[0]);
        return 2;
    }
    f = fopen(argv[1], "rb");
    if (!f || fseek(f, 0, SEEK_END) || (n = ftell(f)) <= 0 || fseek(f, 0, SEEK_SET)) {
        perror(argv[1]);
        return 2;
    }
    buf = malloc((size_t)n);
    if (!buf || fread(buf, 1, (size_t)n, f) != (size_t)n) {
        perror("read");
        return 2;
    }
    fclose(f);

    rtwfw_parse(buf, (unsigned int)n, (unsigned int)strtoul(argv[2], NULL, 0), &info);
    snprintf(ver, sizeof(ver), "%u.%u.%u.%u", info.ver_major, info.ver_minor, info.ver_sub, info.ver_idx);
    missing = RTWFW_8852B_NEEDED_ELEMENTS & ~info.element_bitmap;

    printf("%s: %ld bytes, err %d, container %d, entries %u, container version %u.%u.%u.%u\n",
           argv[1], n, info.err, info.is_mfw, info.entries,
           info.mfw_ver[0], info.mfw_ver[1], info.mfw_ver[2], info.mfw_ver[3]);
    for (i = 0; i < info.entries && i < RTWFW_MAX_ENTRIES; i++) {
        printf("  entry %u: cv %u type %u mp %u at 0x%x, %u bytes%s\n", i, info.entry[i].cv,
               info.entry[i].type, info.entry[i].mp, info.entry[i].shift, info.entry[i].size,
               (int)i == info.selected ? "  <- selected" : "");
    }
    printf("  firmware %s, commit %08x, header v%u, %u sections, built %04u-%02u-%02u %02u:%02u\n",
           ver, info.commit, info.hdr_ver, info.sections, info.year, info.month, info.day,
           info.hour, info.minute);
    printf("  elements %u (%u bytes), bitmap 0x%08x, needed but missing 0x%08x\n",
           info.elements, info.element_bytes, info.element_bitmap, missing);

    if (argc >= 4 && strcmp(argv[3], ver) != 0) {
        printf("FAIL: expected firmware %s\n", argv[3]);
        return 1;
    }
    if (argc >= 5) {
        int want = atoi(argv[4]);
        if ((want && missing) || (!want && info.element_bitmap)) {
            printf("FAIL: elements\n");
            return 1;
        }
    }
    if (info.err) {
        printf("FAIL: err %d\n", info.err);
        return 1;
    }
    free(buf);
    return 0;
}
