/*
 * rtkfw.c - Realtek Bluetooth patch file (epatch) parser, portable C
 *
 * Follows Linux drivers/bluetooth/btrtl.c (rtlbt_parse_firmware,
 * rtlbt_parse_firmware_v2, btrtl_setup_rtl8723b, rtl_download_firmware),
 * including its quirks: the v2 walk stops at the first section that does
 * not fit, subsections of equal priority go in front of the ones already
 * taken, and the last fragment is Len % 252 bytes even when that is 0.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "rtkfw.h"

#define V1_HDR      14  /* signature[8], fw_version u32, num_patches u16 */
#define V2_HDR      20  /* signature[8], fw_version[8], num_sections u32 */
#define EXT_SIG_LEN 4
#define MAX_SUBSECS 32

#define OP_SNIPPETS     1
#define OP_DUMMY        2
#define OP_SECURITY     3

static const rtk_u8 SigV1[8] = { 'R', 'e', 'a', 'l', 't', 'e', 'c', 'h' };
static const rtk_u8 SigV2[8] = { 'R', 'T', 'B', 'T', 'C', 'o', 'r', 'e' };
static const rtk_u8 ExtSig[EXT_SIG_LEN] = { 0x51, 0x04, 0xfd, 0x77 };

static int Same(const rtk_u8 *a, const rtk_u8 *b, rtk_u32 n)
{
    rtk_u32 i;

    for (i = 0; i < n; i++) {
        if (a[i] != b[i]) {
            return 0;
        }
    }
    return 1;
}

static void Copy(rtk_u8 *d, const rtk_u8 *s, rtk_u32 n)
{
    rtk_u32 i;

    for (i = 0; i < n; i++) {
        d[i] = s[i];
    }
}

static rtk_u16 Le16(const rtk_u8 *p)
{
    return (rtk_u16)(p[0] | (p[1] << 8));
}

static rtk_u32 Le32(const rtk_u8 *p)
{
    return (rtk_u32)p[0] | ((rtk_u32)p[1] << 8) | ((rtk_u32)p[2] << 16) | ((rtk_u32)p[3] << 24);
}

/* The project id instruction, walking the extension back from its signature. */
static int ProjectId(const rtk_u8 *Fw, rtk_u32 FwLen)
{
    rtk_u32 pos = FwLen - EXT_SIG_LEN;  /* index of the signature */
    rtk_u8 opcode, length, data;

    while (pos >= V1_HDR + 3) {
        opcode = Fw[--pos];
        length = Fw[--pos];
        data = Fw[--pos];
        if (opcode == 0xff) {
            break;
        }
        if (length == 0) {
            return -1;
        }
        if (opcode == 0 && length == 1) {
            return data;
        }
        if (pos < length) {
            return -1;
        }
        pos -= length;
    }
    return -1;
}

static int BuildV1(const rtk_u8 *Fw, rtk_u32 FwLen, rtk_u8 Rom, rtk_u8 *Out, rtk_u32 OutSize,
                   rtk_u32 *PatchLen, RTK_FW_INFO *Info)
{
    rtk_u16 num = Le16(Fw + 12);
    rtk_u32 i, min = V1_HDR + EXT_SIG_LEN + 3 + 8u * num;
    rtk_u32 off = 0, len = 0;

    if (FwLen < min) {
        return RTK_E_FORMAT;
    }
    Info->fwVersion = Le32(Fw + 8);
    for (i = 0; i < num; i++) {
        rtk_u16 chip = Le16(Fw + V1_HDR + 2 * i);
        if (chip == Rom + 1) {
            len = Le16(Fw + V1_HDR + 2u * num + 2 * i);
            off = Le32(Fw + V1_HDR + 4u * num + 4 * i);
            break;
        }
    }
    if (off == 0) {
        return RTK_E_NO_PATCH;
    }
    if (len < 4 || off > FwLen || len > FwLen - off) {
        return RTK_E_FORMAT;
    }
    *PatchLen = len;
    if (Out != 0) {
        if (OutSize < len) {
            return RTK_E_SPACE;
        }
        /* the patch, its last 4 bytes replaced by the file's fw_version */
        Copy(Out, Fw + off, len - 4);
        Copy(Out + len - 4, Fw + 8, 4);
    }
    return RTK_OK;
}

typedef struct _SUBSEC {
    const rtk_u8 *data;
    rtk_u32 len;
    rtk_u8 prio;
} SUBSEC;

static int BuildV2(const rtk_u8 *Fw, rtk_u32 FwLen, rtk_u8 Rom, rtk_u8 Key, rtk_u8 *Out,
                   rtk_u32 OutSize, rtk_u32 *PatchLen, RTK_FW_INFO *Info)
{
    SUBSEC list[MAX_SUBSECS];
    rtk_u32 n = 0, total = 0, i, s, numSections, end = FwLen - 7; /* btrtl cuts the tail */
    rtk_u32 pos = V2_HDR;

    if (FwLen < V2_HDR + 7) {
        return RTK_E_FORMAT;
    }
    Info->fwVersion = Le32(Fw + 8);
    numSections = Le32(Fw + 16);
    for (s = 0; s < numSections; s++) {
        rtk_u32 op, slen, spos, send, num, j;

        if (end - pos < 8) {
            break;
        }
        op = Le32(Fw + pos);
        slen = Le32(Fw + pos + 4);
        pos += 8;
        if (end - pos < slen) {
            break;
        }
        spos = pos;
        send = pos + slen;
        pos += slen;
        if (op != OP_SNIPPETS && op != OP_DUMMY && op != OP_SECURITY) {
            continue;
        }
        if (op == OP_SECURITY && Key == 0) {
            continue;
        }
        if (send - spos < 4) {
            return RTK_E_FORMAT;
        }
        num = Le16(Fw + spos);
        spos += 4;
        for (j = 0; j < num; j++) {
            rtk_u8 eco, prio, key;
            rtk_u32 l, k;

            if (send - spos < 8) {
                break;
            }
            eco = Fw[spos];
            prio = Fw[spos + 1];
            key = Fw[spos + 2];
            l = Le32(Fw + spos + 4);
            spos += 8;
            if (send - spos < l) {
                break;
            }
            spos += l;
            if (eco != Rom + 1) {
                continue;
            }
            if (op == OP_SECURITY && key != Key) {
                continue;
            }
            if (n == MAX_SUBSECS) {
                return RTK_E_FORMAT;
            }
            /* in front of the first one taken with a priority >= this one */
            for (k = 0; k < n && list[k].prio < prio; k++) {
            }
            for (i = n; i > k; i--) {
                list[i] = list[i - 1];
            }
            list[k].data = Fw + spos - l;
            list[k].len = l;
            list[k].prio = prio;
            n++;
            if (total + l < total) {
                return RTK_E_FORMAT;
            }
            total += l;
        }
    }
    if (total == 0) {
        return RTK_E_NO_PATCH;
    }
    Info->subsecs = n;
    *PatchLen = total;
    if (Out != 0) {
        rtk_u32 o = 0;

        if (OutSize < total) {
            return RTK_E_SPACE;
        }
        for (i = 0; i < n; i++) {
            Copy(Out + o, list[i].data, list[i].len);
            o += list[i].len;
        }
    }
    return RTK_OK;
}

int rtk_fw_build(const rtk_u8 *Fw, rtk_u32 FwLen, const rtk_u8 *Cfg, rtk_u32 CfgLen,
                 rtk_u8 Rom, rtk_u8 Key, rtk_u8 *Out, rtk_u32 OutSize,
                 rtk_u32 *OutLen, RTK_FW_INFO *Info)
{
    rtk_u32 patch = 0, cfg;
    int v, rc;

    Info->format = 0;
    Info->projectId = -1;
    Info->fwVersion = 0;
    Info->patchLen = 0;
    Info->cfgLen = 0;
    Info->subsecs = 0;
    *OutLen = 0;

    if (Fw == 0 || FwLen <= 8 || FwLen > RTK_FW_MAX_BYTES) {
        return RTK_E_FORMAT;
    }
    if (Same(Fw, SigV1, 8)) {
        v = 1;
        if (FwLen < V1_HDR + EXT_SIG_LEN + 3) {
            return RTK_E_FORMAT;
        }
    } else if (Same(Fw, SigV2, 8)) {
        v = 2;
        if (FwLen < V2_HDR + EXT_SIG_LEN + 3) {
            return RTK_E_FORMAT;
        }
    } else {
        return RTK_E_FORMAT;
    }
    Info->format = v;
    if (!Same(Fw + FwLen - EXT_SIG_LEN, ExtSig, EXT_SIG_LEN)) {
        return RTK_E_FORMAT;
    }
    Info->projectId = ProjectId(Fw, FwLen);
    if (Info->projectId < 0) {
        return RTK_E_FORMAT;
    }
    if (Info->projectId != RTK_PROJECT_8852B) {
        return RTK_E_PROJECT;
    }

    rc = (v == 1) ? BuildV1(Fw, FwLen, Rom, Out, OutSize, &patch, Info)
                  : BuildV2(Fw, FwLen, Rom, Key, Out, OutSize, &patch, Info);
    if (rc != RTK_OK) {
        return rc;
    }
    /* btrtl loads the config only when the controller has no key id */
    cfg = (Cfg != 0 && Key == 0) ? CfgLen : 0;
    if (cfg > RTK_FW_MAX_BYTES) {
        return RTK_E_FORMAT;
    }
    if (Out != 0 && cfg) {
        if (OutSize - patch < cfg) {
            return RTK_E_SPACE;
        }
        Copy(Out + patch, Cfg, cfg);
    }
    Info->patchLen = patch;
    Info->cfgLen = cfg;
    *OutLen = patch + cfg;
    return RTK_OK;
}

rtk_u32 rtk_frag_count(rtk_u32 Len)
{
    return Len / RTK_FRAG_LEN + 1;
}

void rtk_frag(rtk_u32 Len, rtk_u32 I, rtk_u8 *Index, rtk_u32 *Offset, rtk_u32 *FragLen)
{
    rtk_u32 count = rtk_frag_count(Len);

    /* 0, 1, .. 0x7f, then 1, 2, .. 0x7f again */
    *Index = (rtk_u8)((I < 0x80) ? I : ((I - 0x80) % 0x7f) + 1);
    *Offset = I * RTK_FRAG_LEN;
    *FragLen = RTK_FRAG_LEN;
    if (I == count - 1) {
        *Index |= 0x80;
        *FragLen = Len % RTK_FRAG_LEN;
    }
}
