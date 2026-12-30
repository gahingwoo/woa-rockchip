/*
 * fwlayout.h - what lies in the first 16 MiB of a disk of an RK3588 board,
 * and which partitions the installer may make there. Plain C without system
 * headers: woadisk.c uses it on Windows, fwlayout_test.c on Linux.
 *
 * An edk2-rk3588 image is, on an eMMC, an SD card or in the SPI flash:
 *   sector 34..63    free, after the GPT
 *   0x008000         idblock: the DDR blob and the SPL, magic "RKNS". The
 *                    boot ROM reads it here, and copies every 512 KiB after
 *   0x100000         FIT (a flattened device tree, D00DFEED) with TF-A,
 *                    OP-TEE and the UEFI firmware volume
 *   0x7C0000         the UEFI variables: three blocks of 64 KiB, to 0x7F0000
 * So all of it is below 8 MiB. FW_END is that; Windows starts at FW_KEEP or
 * later, whether there is firmware or not.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */
#ifndef FWLAYOUT_H
#define FWLAYOUT_H

#include <stdint.h>
#include <string.h>

#define MIB             (1024ull * 1024ull)
#define FW_END          (8 * MIB)
#define FW_KEEP         (16 * MIB)
#define FW_KEEP_MAX     (128 * MIB)     /* a firmware partition is not bigger */
#define FW_IDBLOCK      0x8000u
#define FW_IDBLOCK_STEP 0x80000u
#define FW_FIT          0x100000u
#define FW_VARS         0x7C0000u

#define ESP_BYTES       (260 * MIB)
#define MSR_BYTES       (16 * MIB)
#define TAIL_BYTES      (1 * MIB)       /* for the second GPT, and alignment */

#define GPT_ENTRIES     128u
#define GPT_ENTRY_SIZE  128u
#define KEPT_MAX        8u

typedef enum {
    FwNone,         /* no loader of any kind */
    FwUefi,         /* a whole edk2-rk3588 image: keep it */
    FwLoader,       /* another boot loader (Linux, Android); not this UEFI */
    FwUnclear       /* parts of a firmware: hands off */
} FW_KIND;

typedef struct {
    uint8_t  Type[16];
    uint8_t  Id[16];
    uint64_t First, Last, Attr;
    uint16_t Name[36];
} GPT_ENTRY;

typedef struct {
    FW_KIND  Fw;
    int      HasGpt;
    unsigned Kept;              /* entries that lie on the firmware */
    GPT_ENTRY Keep[KEPT_MAX];
    uint64_t EspOffset, EspBytes, MsrOffset, WinOffset, WinBytes;
} FW_PLAN;

static __inline uint32_t FwLe32(const uint8_t *p)
{
    return p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static __inline uint64_t FwLe64(const uint8_t *p)
{
    return FwLe32(p) | ((uint64_t)FwLe32(p + 4) << 32);
}

static __inline uint32_t FwCrc32(const uint8_t *p, size_t n)
{
    uint32_t c = 0xFFFFFFFFu;
    while (n--) {
        int k;
        c ^= *p++;
        for (k = 0; k < 8; k++) {
            c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
        }
    }
    return ~c;
}

/* head: the first FW_KEEP bytes of the disk. */
static __inline FW_KIND FwClassify(const uint8_t *head)
{
    int first = memcmp(head + FW_IDBLOCK, "RKNS", 4) == 0;
    int any = first;
    int fit = head[FW_FIT] == 0xD0 && head[FW_FIT + 1] == 0x0D &&
              head[FW_FIT + 2] == 0xFE && head[FW_FIT + 3] == 0xED;
    int vars = memcmp(head + FW_VARS + 40, "_FVH", 4) == 0;
    int fv = 0;
    uint32_t o;

    for (o = FW_IDBLOCK; o < FW_FIT; o += FW_IDBLOCK_STEP) {
        any |= memcmp(head + o, "RKNS", 4) == 0;
    }
    /* The UEFI firmware volume lies uncompressed in the FIT, on a sector. */
    for (o = FW_FIT; o < FW_VARS; o += 512) {
        fv |= memcmp(head + o + 40, "_FVH", 4) == 0;
    }
    if (first && fit && fv) {
        return FwUefi;
    }
    if (fit || fv || vars) {
        return FwUnclear;
    }
    return any ? FwLoader : FwNone;
}

/*
 * One GPT header at hdr, its entries at ents (GPT_ENTRIES of them): the used
 * entries go to out. Returns how many, or -1 when it is no valid GPT.
 */
static __inline int FwReadGpt(const uint8_t *hdr, const uint8_t *ents, uint64_t lba,
                              GPT_ENTRY *out, unsigned max)
{
    uint8_t h[512];
    uint32_t size, i;
    unsigned n = 0, k;
    static const uint8_t zero[16] = { 0 };

    if (memcmp(hdr, "EFI PART", 8) != 0) {
        return -1;
    }
    size = FwLe32(hdr + 12);
    if (size < 92 || size > 512 || FwLe64(hdr + 24) != lba ||
        FwLe32(hdr + 80) != GPT_ENTRIES || FwLe32(hdr + 84) != GPT_ENTRY_SIZE) {
        return -1;
    }
    memcpy(h, hdr, sizeof(h));
    memset(h + 16, 0, 4);
    if (FwCrc32(h, size) != FwLe32(hdr + 16) ||
        FwCrc32(ents, GPT_ENTRIES * GPT_ENTRY_SIZE) != FwLe32(hdr + 88)) {
        return -1;
    }
    for (i = 0; i < GPT_ENTRIES; i++) {
        const uint8_t *e = ents + i * GPT_ENTRY_SIZE;
        if (memcmp(e, zero, 16) == 0) {
            continue;
        }
        if (n < max) {
            memcpy(out[n].Type, e, 16);
            memcpy(out[n].Id, e + 16, 16);
            out[n].First = FwLe64(e + 32);
            out[n].Last = FwLe64(e + 40);
            out[n].Attr = FwLe64(e + 48);
            for (k = 0; k < 36; k++) {
                out[n].Name[k] = (uint16_t)(e[56 + 2 * k] | (e[57 + 2 * k] << 8));
            }
        }
        n++;
    }
    return (int)n;
}

/*
 * What to do with a disk of `bytes` bytes: which partitions stay, where the
 * new ones go. ents and count come from FwReadGpt (count -1: no GPT).
 * Returns NULL, or why the disk must not be touched.
 */
static __inline const char *FwPlan(const uint8_t *head, uint64_t bytes, uint32_t sector,
                                   uint64_t minBytes, const GPT_ENTRY *ents, int count, FW_PLAN *p)
{
    uint64_t start = FW_KEEP;
    int i;

    memset(p, 0, sizeof(*p));
    p->Fw = FwClassify(head);
    p->HasGpt = count >= 0;
    if (p->Fw == FwUnclear) {
        return "parts of a firmware are on it, but not a whole one that this installer knows";
    }
    if (bytes < minBytes) {
        return "too small for Windows";
    }
    if (p->Fw == FwUefi) {
        if (sector != 512) {
            return "firmware on a disk without 512 byte sectors";
        }
        for (i = 0; i < count; i++) {
            uint64_t end;
            if (ents[i].First * 512 >= FW_END) {
                continue;
            }
            if (ents[i].Last < ents[i].First || ents[i].Last >= bytes / 512) {
                return "its partition table is damaged where the firmware lies";
            }
            end = (ents[i].Last + 1) * 512;
            if (end > FW_KEEP_MAX) {
                return "a large partition lies on top of the firmware";
            }
            if (p->Kept == KEPT_MAX) {
                return "too many partitions lie on the firmware";
            }
            p->Keep[p->Kept++] = ents[i];
            if (end > start) {
                start = end;
            }
        }
    }
    start = (start + MIB - 1) / MIB * MIB;
    p->EspOffset = start;
    p->EspBytes = ESP_BYTES;
    p->MsrOffset = start + ESP_BYTES;
    p->WinOffset = p->MsrOffset + MSR_BYTES;
    p->WinBytes = (bytes / MIB) * MIB - TAIL_BYTES - p->WinOffset;
    return NULL;
}

#endif /* FWLAYOUT_H */
