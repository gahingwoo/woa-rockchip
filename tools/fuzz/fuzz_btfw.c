/*
 * fuzz_btfw.c - the Bluetooth firmware files: Broadcom .hcd records
 * (bcm4345bt) and Realtek patch files (rtkbtusb). First byte: which.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */
#include "fuzz.h"
#include "../../drivers/bluetooth/bcm4345bt/hcd.h"
#include "../../drivers/bluetooth/rtkbtusb/rtkfw.h"

int LLVMFuzzerTestOneInput(const uint8_t *in, size_t size)
{
    size_t n;

    if (size < 1)
        return 0;
    n = size - 1;
    if (in[0] & 1) {
        HCD_RECORD r;
        HCD_SUMMARY s;
        unsigned long at = 0;

        while (HcdNext(in + 1, n, &at, &r) == 1)
            FUZZ_CHECK(at <= n && r.Params + r.Length <= in + 1 + n);
        (void)HcdValidate(in + 1, n, &s);
    } else {
        static const rtk_u8 cfg[6] = { 0x55, 0xab, 0x23, 0x87, 0, 0 };
        RTK_FW_INFO info;
        rtk_u32 len = 0, len2 = 0;
        rtk_u8 *out;

        if (rtk_fw_build(in + 1, (rtk_u32)n, cfg, 6, in[0] >> 1 & 3, 0, NULL, 0, &len, &info) != RTK_OK)
            return 0;
        out = malloc(len ? len : 1);
        if (out == NULL)
            abort();
        FUZZ_CHECK(rtk_fw_build(in + 1, (rtk_u32)n, cfg, 6, in[0] >> 1 & 3, 0, out, len, &len2, &info) == RTK_OK);
        FUZZ_CHECK(len == len2);
        free(out);
    }
    return 0;
}

size_t FuzzSeed(unsigned i, uint8_t *o, size_t cap)
{
    static const uint8_t hcd[] = { 1, 0x4C, 0xFC, 6, 0, 0, 0x20, 0, 1, 2, 0x4C, 0xFC, 5, 0, 0, 0x20, 0, 9, 0x4E, 0xFC, 4,
                                   0xFF, 0xFF, 0xFF, 0xFF };
    static const uint8_t ext[] = { 20, 1, 0, 0x51, 0x04, 0xFD, 0x77 };   /* project 20, then the signature */

    (void)cap;
    memset(o, 0, 600);
    switch (i) {
    case 0:
        memcpy(o, hcd, sizeof(hcd));
        return sizeof(hcd);
    case 1: {                                   /* v1: "Realtech", one patch */
        uint8_t *p = o + 1;

        memcpy(p, "Realtech", 8);
        p[12] = 1;                              /* patches */
        p[14] = 1;                              /* chip id (ROM + 1) */
        p[16] = 64;                             /* length */
        p[18] = 32;                             /* offset */
        memset(p + 32, 0x5A, 64);
        memcpy(p + 96, ext, sizeof(ext));
        return 1 + 96 + sizeof(ext);
    }
    case 2: {                                   /* v2: "RTBTCore", one section */
        uint8_t *p = o + 1;

        memcpy(p, "RTBTCore", 8);
        p[16] = 1;                              /* sections */
        p[20] = 1; p[24] = 4 + 8 + 16;          /* opcode, length */
        p[28] = 1;                              /* subsections */
        p[32] = 1; p[36] = 16;                  /* eco, length */
        memcpy(p + 28 + 28, ext, sizeof(ext));
        return 1 + 56 + sizeof(ext);
    }
    default:
        return 0;
    }
}
