/*
 * rtkfw.h - Realtek Bluetooth patch file (epatch) parser, portable C
 *
 * The same selection Linux's btrtl.c makes for an RTL8852B on USB: find the
 * patch for the controller's ROM version in rtl8852bu_fw.bin (epatch v1,
 * "Realtech", or v2, "RTBTCore"), append rtl8852bu_config.bin when the
 * controller has no key id, and cut the result into 0xFC20 download
 * fragments. No allocation and no OS calls: the driver and the Linux test
 * tool (tools/rtkfwtest) both use it.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#ifndef RTKFW_H
#define RTKFW_H

#ifdef _KERNEL_MODE
#include <ntdef.h>
typedef UCHAR  rtk_u8;
typedef USHORT rtk_u16;
typedef ULONG  rtk_u32;
#else
typedef unsigned char  rtk_u8;
typedef unsigned short rtk_u16;
typedef unsigned int   rtk_u32;
#endif

#define RTK_ROM_LMP_8852A   0x8852  /* LMP subversion of the 8852A/B/C ROMs */
#define RTK_PROJECT_8852B   20
#define RTK_FRAG_LEN        252     /* data bytes in one 0xFC20 command */
#define RTK_FW_MAX_BYTES    (1024u * 1024u)

/* rtk_fw_build results */
#define RTK_OK              0
#define RTK_E_FORMAT        (-1)    /* not an epatch file, or truncated */
#define RTK_E_PROJECT       (-2)    /* the file is for another chip */
#define RTK_E_NO_PATCH      (-3)    /* nothing in the file for this ROM version */
#define RTK_E_SPACE         (-4)    /* out is too small */

typedef struct _RTK_FW_INFO {
    int     format;         /* 1 or 2 */
    int     projectId;
    rtk_u32 fwVersion;      /* v1: header fw_version; v2: low word of fw_version[8] */
    rtk_u32 patchLen;       /* patch bytes, without the config */
    rtk_u32 cfgLen;         /* config bytes appended (0 when key id != 0) */
    rtk_u32 subsecs;        /* v2: subsections taken */
} RTK_FW_INFO;

/*
 * Builds the download image for ROM version Rom (0xFC6D) and key id Key
 * (0xFC61 RTL_SEC_PROJ). Call with Out == NULL to learn the length in
 * *OutLen, then again with a buffer that large. Cfg may be NULL.
 */
int rtk_fw_build(const rtk_u8 *Fw, rtk_u32 FwLen, const rtk_u8 *Cfg, rtk_u32 CfgLen,
                 rtk_u8 Rom, rtk_u8 Key, rtk_u8 *Out, rtk_u32 OutSize,
                 rtk_u32 *OutLen, RTK_FW_INFO *Info);

/* Number of 0xFC20 fragments for an image of Len bytes (btrtl: Len / 252 + 1). */
rtk_u32 rtk_frag_count(rtk_u32 Len);

/*
 * Fragment I of an image of Len bytes: its index byte (bit 7 on the last
 * one), its offset and its length (the last one may be 0 bytes long).
 */
void rtk_frag(rtk_u32 Len, rtk_u32 I, rtk_u8 *Index, rtk_u32 *Offset, rtk_u32 *FragLen);

#endif
