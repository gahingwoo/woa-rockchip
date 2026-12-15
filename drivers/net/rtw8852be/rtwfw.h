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
#define RTWFW_ERR_HDR           6   /* image header: bad section count or length */
#define RTWFW_ERR_SIZE          7   /* sections do not add up to the image size */
#define RTWFW_ERR_MSSC          8   /* a signed (MSS) security section: not supported */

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

/*
 * The download plan for one firmware image (rtw89_fw_hdr_parser_v0/v1 and
 * __rtw89_fw_download_tweak_hdr_v0/v1): the header bytes sent first with
 * H2C_FUNC_MAC_FWHDR_DL (the static header with the dynamic part cut off,
 * PART_SIZE patched), then each section in RTWFW_PART_SIZE pieces.
 */
#define RTWFW_PART_SIZE         2020    /* FWDL_SECTION_PER_PKT_LEN, AX chips */
#define RTWFW_SECTIONS_MAX      10      /* FWDL_SECTION_MAX_NUM */
#define RTWFW_HDR_MAX           (32 + RTWFW_SECTIONS_MAX * 16)
#define RTWFW_SECURITY_SECTION  9       /* FWDL_SECURITY_SECTION_TYPE */

typedef struct rtwfw_section {
    unsigned int offset;        /* into the image */
    unsigned int len;           /* bytes to send (with the 8-byte checksum if flagged) */
    unsigned int type;
    unsigned int dladdr;
} rtwfw_section;

typedef struct rtwfw_bin {
    int err;
    unsigned int hdr_ver;
    unsigned int hdr_len;       /* static + dynamic header in the image */
    unsigned int dyn_hdr_len;
    unsigned int send_hdr_len;  /* bytes of hdr[] to send */
    unsigned char hdr[RTWFW_HDR_MAX];
    unsigned int sections;
    rtwfw_section section[RTWFW_SECTIONS_MAX];
    int security_section;       /* an (unsigned, MSSC 0) security section is present */
    unsigned int idmem_share_mode;
} rtwfw_bin;

/* Image..Image+Length is the selected normal firmware (rtwfw_info.image_*). */
int rtwfw_sections(const unsigned char *Image, unsigned int Length, rtwfw_bin *Bin);
