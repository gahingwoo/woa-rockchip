/*
 * rtw89_bridge.h - between the driver's core (rtwrfk89.c) and the RF
 * calibrations of Linux rtw89 compiled as they are (rtw89rfk.c). Plain C
 * types only: the two sides share no other header.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#pragma once

/* which calibration (registry Rfk89, one bit each) */
#define RTW89B_RCK      0x01u
#define RTW89B_DACK     0x02u
#define RTW89B_RX_DCK   0x04u
#define RTW89B_IQK      0x08u
#define RTW89B_TSSI     0x10u
#define RTW89B_DPK      0x20u
#define RTW89B_DPK_TRK  0x40u   /* rtw8852b_dpk_track, every two seconds */
#define RTW89B_ALL      0x7Fu

#define RTW89B_WORDS    1536    /* the state: RTW89B_WORDS 8-byte words (rtw89b_size() says how much is used) */

typedef struct rtw89b_chan {
    unsigned char channel;      /* the centre of the whole width */
    unsigned char primary;      /* the primary 20 MHz channel */
    unsigned char band;         /* enum rtw89_band: 0 2.4 GHz, 1 5 GHz */
    unsigned char bw;           /* enum rtw89_bandwidth: 0 20, 1 40, 2 80 MHz */
    unsigned char subband;      /* enum rtw89_subband */
    unsigned char pri_ch_idx;   /* enum rtw89_sc_offset */
    unsigned int freq;          /* MHz, of the centre */
} rtw89b_chan;

/* what the chip's efuse says (rtw8852bx_efuse_parsing_tssi, rtw8852bx_phycap_parsing_tssi) */
typedef struct rtw89b_cfg {
    unsigned char cv;
    unsigned char thermal[2];       /* 0xFF: none */
    signed char tssi_cck[2][6];
    signed char tssi_mcs[2][19];    /* 5 groups of 2.4 GHz, then 14 of 5 GHz */
    signed char tssi_trim[2][8];
} rtw89b_cfg;

typedef struct rtw89b_result {
    unsigned int iqk_fail;          /* LOK, TX, RX of path A in bits 0..2, of path B in 4..6 */
    unsigned int dack_timeouts;     /* bit 0/1 ADDCK S0/S1, 2/3 MSBK, 4/5 DADCK */
    unsigned int dpk_fail;          /* bit 0 path A, bit 1 path B: the last DPK left the path without predistortion */
    unsigned int dpk_txagc[2], dpk_gs[2];
    unsigned int tssi_mode[2];      /* TSSI runs on the path */
    unsigned int rck[2];
} rtw89b_result;

/* rtw89rfk.c */
unsigned int rtw89b_size(void);
void rtw89b_init(void *state, void *dev, const rtw89b_cfg *cfg);
void rtw89b_run(void *state, unsigned int what, const rtw89b_chan *chan);
/* Thermal: two bytes out, the averaged thermal value of each path */
void rtw89b_track(void *state, const rtw89b_chan *chan, unsigned char *thermal);
/* rtw8852b_rfk_band_changed: a scan went to another band with TSSI running */
void rtw89b_band(void *state, const rtw89b_chan *chan);
/* rtw8852b_rfk_scan at the end of a scan, with TSSI running */
void rtw89b_scan_end(void *state, const rtw89b_chan *chan);
void rtw89b_result_get(void *state, rtw89b_result *r);

/* rtwrfk89.c: Dev is what rtw89b_init got */
unsigned int rtw89b_phy_rd(void *dev, unsigned int addr, unsigned int mask);
void rtw89b_phy_wr(void *dev, unsigned int addr, unsigned int mask, unsigned int data);
unsigned int rtw89b_rf_rd(void *dev, unsigned int path, unsigned int addr, unsigned int mask);
void rtw89b_rf_wr(void *dev, unsigned int path, unsigned int addr, unsigned int mask, unsigned int data);
void rtw89b_mac_wr32(void *dev, unsigned int addr, unsigned int data);
void rtw89b_delay(void *dev, unsigned int us);
/* rtw89_btc_ntfy_wl_rfk: a calibration starts or ends on these paths */
void rtw89b_coex(void *dev, unsigned int phy_map, unsigned int type, unsigned int state);
/* rtw89_chip_stop_sch_tx, rtw89_chip_resume_sch_tx */
void rtw89b_sch_tx(void *dev, int stop, unsigned int *tx_en);
