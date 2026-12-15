/*
 * rtwfw.h - parse an rtw89 firmware file (rtw8852b_fw*.bin) without loading
 * it: the multi-firmware container, the entry rtw89 would pick for a chip
 * cut, its version header and the trailing firmware elements (BB, RF and TX
 * power tables in format 2 files).
 *
 * Plain C with no Windows types: the same file builds into the driver and
 * into tools/rtwfwtest (gcc), which CI runs over the linux-firmware files.
 *
 * The layouts follow Linux rtw89 (drivers/net/wireless/realtek/rtw89/fw.h,
 * fw.c: struct rtw89_mfw_hdr, rtw89_mfw_info, rtw89_fw_hdr,
 * rtw89_fw_element_hdr, rtw89_mfw_recognize). rtw89 is
 * Copyright(c) 2019-2022 Realtek Corporation, GPL-2.0 OR BSD-3-Clause.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#pragma once

#define RTWFW_MFW_SIG           0xFF
#define RTWFW_MAX_ENTRIES       16

/* enum rtw89_fw_type */
#define RTWFW_TYPE_NORMAL       1
#define RTWFW_TYPE_WOWLAN       3
#define RTWFW_TYPE_NORMAL_CE    5
#define RTWFW_TYPE_LOGFMT       255

/* enum rtw89_fw_element_id, the ones RTL8852B needs (needed_fw_elms):
 * BB_REG 2, RADIO_A 4, RADIO_B 5, RF_NCTL 8, TXPWR_BYRATE 9,
 * TXPWR_LMT_2GHZ 10, TXPWR_LMT_5GHZ 11, TXPWR_LMT_RU_2GHZ 13,
 * TXPWR_LMT_RU_5GHZ 14, TX_SHAPE_LMT 16, TX_SHAPE_LMT_RU 17, TXPWR_TRK 18. */
#define RTWFW_8852B_NEEDED_ELEMENTS 0x00076F34u

/* Errors (rtwfw_info.err) */
#define RTWFW_OK                0
#define RTWFW_ERR_SHORT         1   /* shorter than a header */
#define RTWFW_ERR_NO_ENTRY      2   /* container with no entries */
#define RTWFW_ERR_ENTRY_RANGE   3   /* an entry runs past the end */
#define RTWFW_ERR_NO_MATCH      4   /* no normal firmware for this cut */
#define RTWFW_ERR_ELEMENT_RANGE 5   /* an element runs past the end */

typedef struct rtwfw_entry {
    unsigned char cv;
    unsigned char type;
    unsigned char mp;
    unsigned int shift;
    unsigned int size;
} rtwfw_entry;

typedef struct rtwfw_info {
    int err;
    int is_mfw;                 /* 1: container, 0: one legacy image */
    unsigned int entries;
    unsigned char mfw_ver[4];
    rtwfw_entry entry[RTWFW_MAX_ENTRIES];

    int selected;               /* index into entry[], -1 for legacy or none */
    unsigned int image_offset;  /* the selected normal firmware image */
    unsigned int image_size;
    unsigned int ver_major, ver_minor, ver_sub, ver_idx;
    unsigned int commit;
    unsigned int hdr_ver;
    unsigned int sections;
    unsigned int year, month, day, hour, minute;

    unsigned int elements;      /* count of firmware elements after the container */
    unsigned int element_bytes;
    unsigned int element_bitmap; /* bit n set: element id n present (ids < 32) */
} rtwfw_info;

/*
 * Parse Data[0..Length). ChipCv is R_AX_SYS_CFG1[15:12] of the chip (CBV 1,
 * CCV 2, ...). Picks NORMAL_CE first, then NORMAL, as rtw89 does for
 * RTL8852B (try_ce_fw): the highest cv <= ChipCv that is not an MP image.
 * Returns Info->err.
 */
int rtwfw_parse(const unsigned char *Data, unsigned int Length, unsigned int ChipCv,
                rtwfw_info *Info);
