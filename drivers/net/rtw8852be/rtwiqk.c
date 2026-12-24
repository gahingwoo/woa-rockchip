/*
 * rtwiqk.c - the TX and RX IQ calibration and the TX LO leakage
 * calibration (LOK) of the RTL8852B, on the channel the radio is on.
 * Ported from Linux rtw89 rtw8852b_rfk.c (rtw8852b_iqk and what it calls,
 * the wideband branch, both paths, one channel context). Without it the
 * images and the carrier leak of the mixers stay, which costs the high MCS
 * rates first.
 *
 * rtw89 also tells its coex about each step and stops the TX scheduler:
 * the coex here is Wi-Fi only, and the caller (a join, before the
 * authentication frame) has nothing to send. Each one-shot is waited for
 * at most 8.2 ms; a failed one leaves its correction switched off.
 *
 * rtw89 is Copyright(c) 2019-2022 Realtek Corporation,
 * GPL-2.0 OR BSD-3-Clause.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "rtwcore.h"
#include "rtw89_reg_ax.h"
#include "rtw89_reg_phy.h"

#define IQK_VER         0x2a
#define GROUPS          4u
#define N(t)            ((u32)(sizeof(t) / sizeof((t)[0])))
#define P(reg)          ((reg) + (path << 8))   /* the KIP registers of a path */

/* enum rtw8852b_iqk_type, the ones used */
enum { ID_FLOK_COARSE, ID_FLOK_FINE, ID_FLOK_VBUFFER, ID_TXK, ID_RXK };

/* indexes: 2.4 GHz, 5 GHz; then the gain group */
static const u16 idxrxgain[2][GROUPS] = { { 0x212, 0x21c, 0x350, 0x360 }, { 0x190, 0x198, 0x350, 0x352 } };
static const u8 idxattc2[2][GROUPS] = { { 0x00, 0x00, 0x28, 0x5f }, { 0x0f, 0x0f, 0x3f, 0x7f } };
static const u8 idxattc1[2][GROUPS] = { { 0x3, 0x3, 0x2, 0x1 }, { 0x3, 0x1, 0x0, 0x0 } };
static const u8 track_range[2][GROUPS] = { { 0x4, 0x4, 0x6, 0x6 }, { 0x3, 0x3, 0x6, 0x6 } };
static const u8 gain_bb[2][GROUPS] = { { 0x08, 0x0e, 0x06, 0x0e }, { 0x08, 0x0e, 0x06, 0x0e } };
static const u8 itqt[2][GROUPS] = { { 0x09, 0x12, 0x1b, 0x24 }, { 0x12, 0x12, 0x12, 0x1b } };

static const u32 backup_bb_regs[] = { 0x2344, 0x5800, 0x7800 };
static const u32 backup_rf_regs[] = { 0xde, 0xdf, 0x8b, 0x90, 0x97, 0x85, 0x1e, 0x0, 0x2, 0x5, 0x10005 };

/* rtw8852b_set_nondbcc_path01, rtw8852b_restore_nondbcc_path01 */
static const u32 set_macbb[][3] = {
    { 0x20fc, 0xffff0000, 0x0303 }, { 0x5864, 0x18000000, 0x3 }, { 0x7864, 0x18000000, 0x3 },
    { 0x12b8, 0x40000000, 0x1 }, { 0x32b8, 0x40000000, 0x1 }, { 0x030c, 0xff000000, 0x13 },
    { 0x032c, 0xffff0000, 0x0041 }, { 0x12b8, 0x10000000, 0x1 }, { 0x58c8, 0x01000000, 0x1 },
    { 0x78c8, 0x01000000, 0x1 }, { 0x5864, 0xc0000000, 0x3 }, { 0x7864, 0xc0000000, 0x3 },
    { 0x2008, 0x01ffffff, 0x1ffffff }, { 0x0c1c, 0x00000004, 0x1 }, { 0x0700, 0x08000000, 0x1 },
    { 0x0c70, 0x000003ff, 0x3ff }, { 0x0c60, 0x00000003, 0x3 }, { 0x0c6c, 0x00000001, 0x1 },
    { 0x58ac, 0x08000000, 0x1 }, { 0x78ac, 0x08000000, 0x1 }, { 0x0c3c, 0x00000200, 0x1 },
    { 0x2344, 0x80000000, 0x1 }, { 0x4490, 0x80000000, 0x1 }, { 0x12a0, 0x00007000, 0x7 },
    { 0x12a0, 0x00008000, 0x1 }, { 0x12a0, 0x00070000, 0x3 }, { 0x12a0, 0x00080000, 0x1 },
    { 0x32a0, 0x00070000, 0x3 }, { 0x32a0, 0x00080000, 0x1 }, { 0x0700, 0x01000000, 0x1 },
    { 0x0700, 0x06000000, 0x2 }, { 0x20fc, 0xffff0000, 0x3333 },
};
static const u32 restore_macbb[][3] = {
    { 0x20fc, 0xffff0000, 0x0303 }, { 0x12b8, 0x40000000, 0x0 }, { 0x32b8, 0x40000000, 0x0 },
    { 0x5864, 0xc0000000, 0x0 }, { 0x7864, 0xc0000000, 0x0 }, { 0x2008, 0x01ffffff, 0x0000000 },
    { 0x0c1c, 0x00000004, 0x0 }, { 0x0700, 0x08000000, 0x0 }, { 0x0c70, 0x0000001f, 0x03 },
    { 0x0c70, 0x000003e0, 0x03 }, { 0x12a0, 0x000ff000, 0x00 }, { 0x32a0, 0x000ff000, 0x00 },
    { 0x0700, 0x07000000, 0x0 }, { 0x20fc, 0xffff0000, 0x0000 }, { 0x58c8, 0x01000000, 0x0 },
    { 0x78c8, 0x01000000, 0x0 }, { 0x0c3c, 0x00000200, 0x0 }, { 0x2344, 0x80000000, 0x0 },
};

static void
wm(rtw_dev *d, u32 a, u32 mask, u32 v)
{
    rtw_phy_wr32_mask(d, a, mask, v);
}

static void
wr3(rtw_dev *d, const u32 (*t)[3], u32 n)
{
    u32 i;

    for (i = 0; i < n; i++) {
        wm(d, t[i][0], t[i][1], t[i][2]);
    }
}

/* _iqk_check_cal: 1 when the engine did not answer or says it failed */
static int
check_cal(rtw_dev *d)
{
    u32 v;
    int ret, fail = 1;

    RTW_POLL(ret, d, v, rtw_phy_rd32_mask(d, 0xbff8, MASKBYTE0), v == 0x55, 1, 8200);
    rtw_delay(d, 200);
    if (ret == RTW_OK) {
        fail = rtw_phy_rd32_mask(d, R_NCTL_RPT, B_NCTL_RPT_FLG) != 0;
    } else {
        d->phy.iqk_timeouts++;
    }
    wm(d, R_NCTL_N1, MASKBYTE0, 0x0);
    return fail;
}

/* _iqk_one_shot */
static int
one_shot(rtw_dev *d, u32 path, int type)
{
    u32 cmd = 0x008u | (1u << (4 + path)), bw = d->phy.chan.bw;
    int fail;

    switch (type) {
    case ID_FLOK_COARSE: cmd |= 0x100u; break;
    case ID_FLOK_FINE: cmd |= 0x200u; break;
    case ID_FLOK_VBUFFER: cmd |= 0x300u; break;
    case ID_TXK: cmd |= ((0x8u + bw) & 0xfu) << 8; break;
    default: cmd |= ((0xbu + bw) & 0xfu) << 8; break;
    }
    wm(d, R_P0_RFCTM, B_P0_RFCTM_EN, type == ID_TXK ? 0x0 : 0x1);
    rtw_phy_wr32(d, R_NCTL_CFG, cmd + 1);
    rtw_delay(d, 1);
    fail = check_cal(d);
    wm(d, R_P0_RFCTM, B_P0_RFCTM_EN, 0x0);
    return fail;
}

/* _iqk_txclk_setting, _iqk_rxclk_setting */
static void
clk_setting(rtw_dev *d, int rx)
{
    u32 wide = d->phy.chan.bw == RTW_BW_80;

    wm(d, R_P0_NRBW, B_P0_NRBW_DBG, 0x1);
    wm(d, R_P1_DBGMOD, B_P1_DBGMOD_ON, 0x1);
    rtw_delay(d, 1);
    wm(d, R_ANAPAR_PW15, B_ANAPAR_PW15, rx ? 0x0f : 0x1f);
    rtw_delay(d, 1);
    wm(d, R_ANAPAR_PW15, B_ANAPAR_PW15, rx ? 0x03 : 0x13);
    wm(d, R_ANAPAR, B_ANAPAR_15, rx ? 0xa001 : 0x0001);
    rtw_delay(d, 1);
    wm(d, R_ANAPAR, B_ANAPAR_15, rx ? 0xa041 : 0x0041);
    if (rx) {
        wm(d, R_P0_RXCK, B_P0_RXCK_VAL, wide ? 0x2 : 0x1);
        wm(d, R_P0_RXCK, B_P0_RXCK_ON, 0x1);
        wm(d, R_P1_RXCK, B_P1_RXCK_VAL, wide ? 0x2 : 0x1);
        wm(d, R_P1_RXCK, B_P1_RXCK_ON, 0x1);
        wm(d, R_UPD_CLK_ADC, B_UPD_CLK_ADC_ON, 0x1);
        wm(d, R_UPD_CLK_ADC, B_UPD_CLK_ADC_VAL, wide ? 0x1 : 0x0);
    }
}

/* _lok_res_table */
static void
lok_res_table(rtw_dev *d, u32 path, int a, u32 ibias)
{
    rtw_write_rf(d, path, RR_LUTWE, RFREG_MASK, 0x2);
    rtw_write_rf(d, path, RR_LUTWA, RFREG_MASK, a ? 0x1 : 0x0);
    rtw_write_rf(d, path, RR_LUTWD0, RFREG_MASK, ibias);
    rtw_write_rf(d, path, RR_LUTWE, RFREG_MASK, 0x0);
    rtw_write_rf(d, path, RR_TXVBUF, RR_TXVBUF_DACEN, 0x1);
}

/* _iqk_txk_setting */
static void
txk_setting(rtw_dev *d, u32 path, int a)
{
    if (a) {
        rtw_write_rf(d, path, RR_XGLNA2, RR_XGLNA2_SW, 0x00);
        rtw_write_rf(d, path, RR_BIASA, RR_BIASA_A, 0x1);
    } else {
        rtw_write_rf(d, path, RR_XALNA2, RR_XALNA2_SW2, 0x00);
        rtw_write_rf(d, path, RR_TXG1, RR_TXG1_ATT2, 0x0);
        rtw_write_rf(d, path, RR_TXG1, RR_TXG1_ATT1, 0x0);
        rtw_write_rf(d, path, RR_TXG2, RR_TXG2_ATT0, 0x1);
    }
    rtw_write_rf(d, path, RR_TXGA, RR_TXGA_LOK_EXT, 0x0);
    rtw_write_rf(d, path, RR_LUTWE, RR_LUTWE_LOK, 0x1);
    rtw_write_rf(d, path, RR_LUTWA, RR_LUTWA_M1, a ? 0x80 : 0x00);
    rtw_write_rf(d, path, RR_MOD, RR_MOD_IQK, 0x403e);
    rtw_delay(d, 1);
}

/* _iqk_lok, _lok_finetune_check: 1 when an offset ended at the edge of its range */
static int
lok(rtw_dev *d, u32 path, int a)
{
    u32 v, ci, cq, vi, vq;

    wm(d, R_IQK_DIF4, B_IQK_DIF4_TXT, 0x021);
    rtw_write_rf(d, path, RR_TXIG, RR_TXIG_GR0, 0x0);
    rtw_write_rf(d, path, RR_TXIG, RR_TXIG_GR1, a ? 0x4 : 0x6);

    rtw_write_rf(d, path, RR_TXIG, RR_TXIG_TG, 0x0);
    rtw_phy_wr32(d, P(R_KIP_IQP), 0x9);
    (void)one_shot(d, path, ID_FLOK_COARSE);

    rtw_write_rf(d, path, RR_TXIG, RR_TXIG_TG, 0x12);
    rtw_phy_wr32(d, P(R_KIP_IQP), 0x24);
    (void)one_shot(d, path, ID_FLOK_VBUFFER);

    rtw_write_rf(d, path, RR_TXIG, RR_TXIG_TG, 0x0);
    rtw_phy_wr32(d, P(R_KIP_IQP), 0x9);
    wm(d, R_IQK_DIF4, B_IQK_DIF4_TXT, 0x021);
    (void)one_shot(d, path, ID_FLOK_FINE);

    rtw_write_rf(d, path, RR_TXIG, RR_TXIG_TG, 0x12);
    rtw_phy_wr32(d, P(R_KIP_IQP), 0x24);
    (void)one_shot(d, path, ID_FLOK_VBUFFER);

    v = rtw_read_rf(d, path, RR_TXMO, RFREG_MASK);
    ci = FIELD_GET32(RR_TXMO_COI, v);
    cq = FIELD_GET32(RR_TXMO_COQ, v);
    v = rtw_read_rf(d, path, RR_LOKVB, RFREG_MASK);
    vi = FIELD_GET32(RR_LOKVB_COI, v);
    vq = FIELD_GET32(RR_LOKVB_COQ, v);
    return ci < 0x2 || ci > 0x1d || cq < 0x2 || cq > 0x1d || vi < 0x2 || vi > 0x3d || vq < 0x2 || vq > 0x3d;
}

/* _txk_group_sel */
static int
txk(rtw_dev *d, u32 path, int a)
{
    u32 gp;
    int kfail = 0, fail;

    for (gp = 0; gp < GROUPS; gp++) {
        rtw_write_rf(d, path, RR_TXIG, RR_TXIG_GR0, 0x0);
        rtw_write_rf(d, path, RR_TXIG, RR_TXIG_GR1, track_range[a][gp]);
        rtw_write_rf(d, path, RR_TXIG, RR_TXIG_TG, gain_bb[a][gp]);
        rtw_phy_wr32(d, P(R_KIP_IQP), itqt[a][gp]);
        wm(d, P(R_CFIR_LUT), B_CFIR_LUT_SEL, 0x1);
        wm(d, P(R_CFIR_LUT), B_CFIR_LUT_SET, 0x1);
        wm(d, P(R_CFIR_LUT), B_CFIR_LUT_G2, 0x0);
        wm(d, P(R_CFIR_LUT), B_CFIR_LUT_GP, gp);
        wm(d, R_NCTL_N1, B_NCTL_N1_CIP, 0x00);
        fail = one_shot(d, path, ID_TXK);
        wm(d, R_IQKINF, BIT(8 + gp + path * 4), fail ? 1u : 0u);
        kfail |= fail;
    }
    wm(d, P(R_IQK_RES), B_IQK_RES_TXCFIR, kfail ? 0x0 : 0x5);
    return kfail;
}

/* _iqk_rxk_setting, _rxk_group_sel */
static int
rxk(rtw_dev *d, u32 path, int a)
{
    u32 gp;
    int kfail = 0, fail;

    rtw_write_rf(d, path, RR_MOD, RR_MOD_MASK, 0xc);
    rtw_write_rf(d, path, RR_RXK, a ? RR_RXK_SEL5G : RR_RXK_SEL2G, 0x1);
    rtw_write_rf(d, path, RR_RSV4, RFREG_MASK, rtw_read_rf(d, path, RR_CFGCH, RFREG_MASK) & RFREG_MASK);
    for (gp = 0; gp < GROUPS; gp++) {
        rtw_write_rf(d, path, RR_MOD, RR_MOD_RGM, idxrxgain[a][gp]);
        if (a) {
            rtw_write_rf(d, path, RR_RXA2, RR_RXA2_HATT, idxattc2[a][gp]);
            rtw_write_rf(d, path, RR_RXA2, RR_RXA2_CC2, idxattc1[a][gp]);
        } else {
            rtw_write_rf(d, path, RR_RXBB, RR_RXBB_C2G, idxattc2[a][gp]);
            rtw_write_rf(d, path, RR_RXBB, RR_RXBB_C1G, idxattc1[a][gp]);
        }
        wm(d, P(R_CFIR_LUT), B_CFIR_LUT_SEL, 0x1);
        wm(d, P(R_CFIR_LUT), B_CFIR_LUT_SET, 0x0);
        wm(d, P(R_CFIR_LUT), B_CFIR_LUT_GP_V1, gp);
        fail = one_shot(d, path, ID_RXK);
        wm(d, R_IQKINF, BIT(16 + gp + path * 4), fail ? 1u : 0u);
        kfail |= fail;
    }
    rtw_write_rf(d, path, RR_RXK, RR_RXK_SEL5G, 0x0);
    wm(d, P(R_IQK_RES), B_IQK_RES_RXCFIR, kfail ? 0x0 : 0x5);
    return kfail;
}

/* _iqk_restore: the results, or the bypass value, and the engine off */
static void
restore(rtw_dev *d, u32 path, int txfail, int rxfail)
{
    rtw_phy_wr32(d, P(R_TXIQC), txfail ? 0x40000002u : 0x40000000u);
    rtw_phy_wr32(d, P(R_RXIQC), rxfail ? 0x40000002u : 0x40000000u);
    rtw_phy_wr32(d, R_NCTL_CFG, 0x00000e19u + (path << 4));
    (void)check_cal(d);
    wm(d, R_NCTL_N1, B_NCTL_N1_CIP, 0x00);
    rtw_phy_wr32(d, R_NCTL_RPT, 0x00000000);
    rtw_phy_wr32(d, R_KIP_SYSCFG, 0x80000000u);
    wm(d, R_CFIR_SYS, B_IQK_RES_K, 0x0);
    wm(d, R_IQRSN, B_IQRSN_K1, 0x0);
    wm(d, R_IQRSN, B_IQRSN_K2, 0x0);
    rtw_write_rf(d, path, RR_LUTWE, RR_LUTWE_LOK, 0x0);
    rtw_write_rf(d, path, RR_LUTWE, RR_LUTWE_LOK, 0x0);
    rtw_write_rf(d, path, RR_MOD, RR_MOD_MASK, 0x3);
    rtw_write_rf(d, path, RR_RSV1, RR_RSV1_RST, 0x1);
    rtw_write_rf(d, path, RR_BBDC, RR_BBDC_SEL, 0x1);
}

/* _doiqk; what failed: bit 0 LOK, 1 TX, 2 RX */
static u32
iqk_path(rtw_dev *d, u32 path)
{
    u32 bb[N(backup_bb_regs)], rf[N(backup_rf_regs)], i;
    int a = d->phy.chan.band == RTW89_BAND_5G, lokfail = 1, txfail, rxfail;

    /* _iqk_get_ch_info */
    wm(d, R_IQKINF, B_IQKINF_VER, IQK_VER);
    wm(d, R_IQKCH, B_IQKCH_BAND << (path * 16), d->phy.chan.band);
    wm(d, R_IQKCH, B_IQKCH_BW << (path * 16), d->phy.chan.bw);
    wm(d, R_IQKCH, B_IQKCH_CH << (path * 16), d->phy.chan.center);

    for (i = 0; i < N(backup_bb_regs); i++) {
        bb[i] = rtw_phy_rd32(d, backup_bb_regs[i]);
    }
    for (i = 0; i < N(backup_rf_regs); i++) {
        rf[i] = rtw_read_rf(d, path, backup_rf_regs[i], RFREG_MASK);
        if (rf[i] == INV_RF_DATA) {
            return 0x7;             /* the RF does not answer: nothing touched yet */
        }
    }
    wr3(d, set_macbb, N(set_macbb));
    /* _iqk_preset, table 0 */
    wm(d, P(R_COEF_SEL), B_COEF_SEL_IQC, 0);
    wm(d, P(R_CFIR_LUT), B_CFIR_LUT_G3, 0);
    rtw_write_rf(d, path, RR_RSV1, RR_RSV1_RST, 0x0);
    rtw_write_rf(d, path, RR_BBDC, RR_BBDC_SEL, 0x0);
    rtw_phy_wr32(d, R_NCTL_RPT, 0x00000080);
    rtw_phy_wr32(d, R_KIP_SYSCFG, 0x81ff010au);

    /* _iqk_by_path */
    clk_setting(d, 0);
    for (i = 0; i < 3 && lokfail; i++) {
        lok_res_table(d, path, a, 1 + i);
        txk_setting(d, path, a);
        lokfail = lok(d, path, a);
    }
    txfail = txk(d, path, a);
    clk_setting(d, 1);
    rxfail = rxk(d, path, a);

    restore(d, path, txfail, rxfail);
    wr3(d, restore_macbb, N(restore_macbb));
    for (i = 0; i < N(backup_bb_regs); i++) {
        rtw_phy_wr32(d, backup_bb_regs[i], bb[i]);
    }
    for (i = 0; i < N(backup_rf_regs); i++) {
        rtw_write_rf(d, path, backup_rf_regs[i], RFREG_MASK, rf[i]);
    }
    return (lokfail ? 1u : 0u) | (txfail ? 2u : 0u) | (rxfail ? 4u : 0u);
}

/* rtw8852b_iqk: what failed, path A in bits 0..2, path B in bits 4..6 */
u32
rtw_rfk_iqk(rtw_dev *d)
{
    u32 path, fail = 0, mode;
    int ret;

    if (!d->powered || d->phy.chan.channel == 0) {
        return 0x77;
    }
    for (path = 0; path < RTW_RF_PATHS; path++) {       /* _wait_rx_mode */
        RTW_POLL(ret, d, mode, rtw_read_rf(d, path, RR_MOD, RR_MOD_MASK), mode != 2, 2, 5000);
        (void)ret;
    }
    rtw_phy_wr32(d, R_IQKINF, 0x0);
    for (path = 0; path < RTW_RF_PATHS; path++) {
        fail |= iqk_path(d, path) << (path * 4);
    }
    d->phy.iqk_runs++;
    d->phy.iqk_fail = fail;
    return fail;
}
