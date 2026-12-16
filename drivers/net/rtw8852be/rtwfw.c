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

/* ------------------------------------------------------- download plan */

static void
put_le32(unsigned char *p, unsigned int v)
{
    p[0] = (unsigned char)v;
    p[1] = (unsigned char)(v >> 8);
    p[2] = (unsigned char)(v >> 16);
    p[3] = (unsigned char)(v >> 24);
}

int
rtwfw_sections(const unsigned char *Image, unsigned int Length, rtwfw_bin *Bin)
{
    unsigned char *z = (unsigned char *)Bin;
    unsigned int i, w3, w5, w6, w7, base, pos;

    for (i = 0; i < sizeof(*Bin); i++) {
        z[i] = 0;
    }
    if (Length < FW_HDR_SIZE) {
        Bin->err = RTWFW_ERR_SHORT;
        return Bin->err;
    }
    w3 = le32(Image + 12);
    w5 = le32(Image + 20);
    w6 = le32(Image + 24);
    w7 = le32(Image + 28);
    Bin->hdr_ver = w3 >> 24;                    /* FW_HDR_W3_HDR_VER */
    if (Bin->hdr_ver > 1) {
        Bin->err = RTWFW_ERR_HDR;
        return Bin->err;
    }
    /* FW_HDR_W6_SEC_NUM and FW_HDR_V1_W6_SEC_NUM are both bits 15:8 */
    Bin->sections = (w6 >> 8) & 0xFF;
    if (Bin->sections == 0 || Bin->sections > RTWFW_SECTIONS_MAX) {
        Bin->err = RTWFW_ERR_HDR;
        return Bin->err;
    }
    base = FW_HDR_SIZE + Bin->sections * 16;    /* both section header versions are 16 bytes */
    if (base > Length) {
        Bin->err = RTWFW_ERR_SHORT;
        return Bin->err;
    }
    /* FW_HDR_W7_IDMEM_SHARE_MODE / FW_HDR_V1_W7_IDMEM_SHARE_MODE: bits 21:18 */
    Bin->idmem_share_mode = (w7 >> 18) & 0xF;
    if (w7 & (1u << 16)) {                      /* FW_HDR_W7_DYN_HDR / FW_HDR_V1_W7_DYN_HDR */
        /* v0: FW_HDR_W3_LEN bits 23:16; v1: FW_HDR_V1_W5_HDR_SIZE bits 31:16 */
        Bin->hdr_len = Bin->hdr_ver == 0 ? ((w3 >> 16) & 0xFF) : (w5 >> 16);
        if (Bin->hdr_len < base + 8 || Bin->hdr_len > Length ||
            le32(Image + base) != Bin->hdr_len - base) {    /* rtw89_fw_dynhdr_hdr.hdr_len */
            Bin->err = RTWFW_ERR_HDR;
            return Bin->err;
        }
        Bin->dyn_hdr_len = Bin->hdr_len - base;
    } else {
        Bin->hdr_len = base;
    }

    pos = Bin->hdr_len;
    for (i = 0; i < Bin->sections; i++) {
        const unsigned char *s = Image + FW_HDR_SIZE + i * 16;
        unsigned int w0 = le32(s), w1 = le32(s + 4), w2 = le32(s + 8), len, mssc_len = 0;

        len = w1 & 0xFFFFFF;                    /* SEC_SIZE 23:0 */
        if (w1 & (1u << 28)) {                  /* CHECKSUM */
            len += 8;                           /* FWDL_SECTION_CHKSUM_LEN */
        }
        Bin->section[i].type = (w1 >> 24) & 0xF;
        Bin->section[i].dladdr = Bin->hdr_ver == 0 ? (w0 & 0x1FFFFFFF) : w0;
        Bin->section[i].offset = pos;
        Bin->section[i].len = len;
        if (Bin->section[i].type == RTWFW_SECURITY_SECTION) {
            if ((w2 & 0xFF) == 0xFF || w2 != 0) {
                /*
                 * A formatted MSS pool or signatures (MSSC > 0): only chips
                 * with secure boot use them, and that path (key selection
                 * from the efuse) is not ported.
                 */
                Bin->err = RTWFW_ERR_MSSC;
                return Bin->err;
            }
            Bin->security_section = 1;
        }
        if (len > Length - pos || mssc_len > Length - pos - len) {
            Bin->err = RTWFW_ERR_SIZE;
            return Bin->err;
        }
        pos += len + mssc_len;
    }
    if (pos != Length) {
        Bin->err = RTWFW_ERR_SIZE;
        return Bin->err;
    }

    /* What rtw89 sends as the header: the static part, PART_SIZE patched. */
    Bin->send_hdr_len = Bin->hdr_len - Bin->dyn_hdr_len;
    for (i = 0; i < Bin->send_hdr_len; i++) {
        Bin->hdr[i] = Image[i];
    }
    put_le32(Bin->hdr + 28, (w7 & ~0xFFFFu) | RTWFW_PART_SIZE);   /* W7_PART_SIZE 15:0 */
    return RTWFW_OK;
}
