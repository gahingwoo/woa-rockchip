/*
 * rtwfw.c - rtw89 firmware file parser (see rtwfw.h).
 *
 * Layouts from Linux rtw89 fw.h / fw.c, Copyright(c) 2019-2022 Realtek
 * Corporation, GPL-2.0 OR BSD-3-Clause.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "rtwfw.h"

#define MFW_HDR_SIZE    16u     /* sig, fw_nr, rsvd0[2], ver[4], rsvd1[8] */
#define MFW_INFO_SIZE   16u     /* cv, type, mp, rsvd, shift, size, rsvd2[4] */
#define FW_HDR_SIZE     32u     /* w0..w7 */
#define ELM_HDR_SIZE    32u     /* id, size, ver[4], aid, rsvd0, rsvd1, rsvd2, priv[8] */
#define ELM_ALIGN       16u

static unsigned int
le32(const unsigned char *p)
{
    return (unsigned int)p[0] | ((unsigned int)p[1] << 8) | ((unsigned int)p[2] << 16) |
           ((unsigned int)p[3] << 24);
}

static void
zero(rtwfw_info *Info)
{
    unsigned char *p = (unsigned char *)Info;
    unsigned int i;

    for (i = 0; i < sizeof(*Info); i++) {
        p[i] = 0;
    }
    Info->selected = -1;
}

/* struct rtw89_fw_hdr / rtw89_fw_hdr_v1: the fields this probe reports. */
static void
parse_image(const unsigned char *Img, rtwfw_info *Info)
{
    unsigned int w1 = le32(Img + 4), w3 = le32(Img + 12), w4 = le32(Img + 16);
    unsigned int w5 = le32(Img + 20), w6 = le32(Img + 24);

    Info->ver_major = w1 & 0xFF;
    Info->ver_minor = (w1 >> 8) & 0xFF;
    Info->ver_sub = (w1 >> 16) & 0xFF;
    Info->ver_idx = w1 >> 24;
    Info->commit = le32(Img + 8);
    Info->hdr_ver = w3 >> 24;
    Info->sections = (w6 >> 8) & 0xFF;
    Info->month = w4 & 0xFF;
    Info->day = (w4 >> 8) & 0xFF;
    Info->hour = (w4 >> 16) & 0xFF;
    Info->minute = w4 >> 24;
    /* FW_HDR_W5_YEAR is 32 bits in v0, FW_HDR_V1_W5_YEAR 16 bits in v1. */
    Info->year = Info->hdr_ver == 0 ? w5 : (w5 & 0xFFFF);
}

static int
pick(const rtwfw_info *Info, unsigned int Type, unsigned int ChipCv)
{
    int best = -1;
    unsigned int i;

    for (i = 0; i < Info->entries && i < RTWFW_MAX_ENTRIES; i++) {
        const rtwfw_entry *e = &Info->entry[i];
        if (e->type != Type || e->mp || e->cv > ChipCv) {
            continue;
        }
        if (best < 0 || Info->entry[best].cv < e->cv) {
            best = (int)i;
        }
    }
    return best;
}

int
rtwfw_parse(const unsigned char *Data, unsigned int Length, unsigned int ChipCv, rtwfw_info *Info)
{
    unsigned int i, end, off;
    int sel;

    zero(Info);

    if (Length < MFW_HDR_SIZE || Length < FW_HDR_SIZE) {
        Info->err = RTWFW_ERR_SHORT;
        return Info->err;
    }

    if (Data[0] != RTWFW_MFW_SIG) {
        /* Legacy file: one normal image, no elements. */
        Info->image_offset = 0;
        Info->image_size = Length;
        parse_image(Data, Info);
        return Info->err;
    }

    Info->is_mfw = 1;
    Info->entries = Data[1];
    for (i = 0; i < 4; i++) {
        Info->mfw_ver[i] = Data[4 + i];
    }
    if (Info->entries == 0) {
        Info->err = RTWFW_ERR_NO_ENTRY;
        return Info->err;
    }
    if (MFW_HDR_SIZE + Info->entries * MFW_INFO_SIZE > Length) {
        Info->err = RTWFW_ERR_ENTRY_RANGE;
        return Info->err;
    }

    end = MFW_HDR_SIZE + Info->entries * MFW_INFO_SIZE;
    for (i = 0; i < Info->entries; i++) {
        const unsigned char *p = Data + MFW_HDR_SIZE + i * MFW_INFO_SIZE;
        unsigned int shift = le32(p + 4), size = le32(p + 8);

        if (shift > Length || size > Length - shift) {
            Info->err = RTWFW_ERR_ENTRY_RANGE;
            return Info->err;
        }
        if (shift + size > end) {
            end = shift + size;
        }
        if (i < RTWFW_MAX_ENTRIES) {
            Info->entry[i].cv = p[0];
            Info->entry[i].type = p[1];
            Info->entry[i].mp = p[2];
            Info->entry[i].shift = shift;
            Info->entry[i].size = size;
        }
    }

    sel = pick(Info, RTWFW_TYPE_NORMAL_CE, ChipCv);
    if (sel < 0) {
        sel = pick(Info, RTWFW_TYPE_NORMAL, ChipCv);
    }
    if (sel < 0 || Info->entry[sel].size < FW_HDR_SIZE) {
        Info->err = RTWFW_ERR_NO_MATCH;
    } else {
        Info->selected = sel;
        Info->image_offset = Info->entry[sel].shift;
        Info->image_size = Info->entry[sel].size;
        parse_image(Data + Info->image_offset, Info);
    }

    /* Firmware elements follow the container, each 16-byte aligned. */
    off = (end + ELM_ALIGN - 1) & ~(ELM_ALIGN - 1);
    while (off < Length && Length - off >= ELM_HDR_SIZE) {
        unsigned int id = le32(Data + off), size = le32(Data + off + 4);

        if (size > Length - off - ELM_HDR_SIZE) {
            if (Info->err == RTWFW_OK) {
                Info->err = RTWFW_ERR_ELEMENT_RANGE;
            }
            break;
        }
        Info->elements++;
        Info->element_bytes += ELM_HDR_SIZE + size;
        if (id < 32) {
            Info->element_bitmap |= 1u << id;
        }
        off += ELM_HDR_SIZE + size;
        off = (off + ELM_ALIGN - 1) & ~(ELM_ALIGN - 1);
        if (off < ELM_HDR_SIZE) {
            break; /* wrapped */
        }
    }
    return Info->err;
}
