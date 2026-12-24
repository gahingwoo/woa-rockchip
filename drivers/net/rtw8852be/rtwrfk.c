/*
 * rtwrfk.c - W3: the RF calibrations the RTL8852B needs for RX, ported
 * from Linux rtw89 rtw8852b_rfk.c and rtw8852b_rfk_table.c:
 *
 *   rtw_rfk_rck     rtw8852b_rck (RC calibration, both paths)
 *   rtw_rfk_dack    rtw8852b_dack: _dac_cal (AFE init, DRCK, ADDCK: the
 *                   ADC DC offset of the RX path, then the DAC calibration)
 *   rtw_rfk_rx_dck  rtw8852b_rx_dck (RX DC offset, both paths)
 *
 * IQK, TSSI and DPK (rtw8852b_rfk_channel) shape TX or fine-tune RX image
 * rejection; they are not needed to hear beacons and are not ported yet.
 * rtw89 also notifies coex around each calibration and stops the TX
 * scheduler: with Wi-Fi-only coex and no TX running, neither applies.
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

#define WM(a, m, v)     { RTW89_RFK_F_WM, 0, (a), (m), (v) }
#define WRF(p, a, m, v) { RTW89_RFK_F_WRF, (p), (a), (m), (v) }
#define DLY(us)         { RTW89_RFK_F_DELAY, 0, 0, 0, (us) }
#define NDEFS(t)        ((u32)(sizeof(t) / sizeof((t)[0])))

/* rtw89_rfk_parser */
void
rtw_rfk_parser(rtw_dev *d, const rtw_reg5_def *p, u32 n)
{
    u32 i;

    for (i = 0; i < n; i++, p++) {
        switch (p->flag) {
        case RTW89_RFK_F_WRF:
            rtw_write_rf(d, p->path, p->addr, p->mask, p->data);
            break;
        case RTW89_RFK_F_WM:
            rtw_phy_wr32_mask(d, p->addr, p->mask, p->data);
            break;
        case RTW89_RFK_F_WS:
            rtw_phy_set32(d, p->addr, p->mask);
            break;
        case RTW89_RFK_F_WC:
            rtw_phy_clr32(d, p->addr, p->mask);
            break;
        case RTW89_RFK_F_DELAY:
            rtw_delay(d, p->data);
            break;
        default:
            break;
        }
    }
}

/* ------------------------------------------------- rtw8852b_rfk_table.c */

static const rtw_reg5_def afe_init_defs[] = {
    WM(0xC0D4, 0xffffffff, 0x4486888c), WM(0xC0D8, 0xffffffff, 0xc6ba10e0),
    WM(0xc0dc, 0xffffffff, 0x30c52868), WM(0xc0e0, 0xffffffff, 0x05008128),
    WM(0xc0e4, 0xffffffff, 0x0000272b), WM(0xC1D4, 0xffffffff, 0x4486888c),
    WM(0xC1D8, 0xffffffff, 0xc6ba10e0), WM(0xc1dc, 0xffffffff, 0x30c52868),
    WM(0xc1e0, 0xffffffff, 0x05008128), WM(0xc1e4, 0xffffffff, 0x0000272b),
};

static const rtw_reg5_def check_addc_defs_a[] = {
    WM(0x20f4, BIT(24), 0x0), WM(0x20f8, 0x80000000, 0x1), WM(0x20f0, 0xff0000, 0x1),
    WM(0x20f0, 0xf00, 0x2), WM(0x20f0, 0xf, 0x0), WM(0x20f0, 0xc0, 0x2),
};

static const rtw_reg5_def check_addc_defs_b[] = {
    WM(0x20f4, BIT(24), 0x0), WM(0x20f8, 0x80000000, 0x1), WM(0x20f0, 0xff0000, 0x1),
    WM(0x20f0, 0xf00, 0x2), WM(0x20f0, 0xf, 0x0), WM(0x20f0, 0xc0, 0x3),
};

static const rtw_reg5_def check_dadc_en_defs_b[] = {
    WM(0x032C, BIT(30), 0x0), WM(0x030C, 0x0f000000, 0xf), WM(0x030C, 0x0f000000, 0x3),
    WM(0x032C, BIT(16), 0x0), WM(0x32dc, BIT(0), 0x1), WM(0x32e8, BIT(2), 0x1),
    WRF(RF_PATH_B, 0x8f, BIT(13), 0x1),
};

static const rtw_reg5_def check_dadc_dis_defs_b[] = {
    WM(0x32dc, BIT(0), 0x0), WM(0x32e8, BIT(2), 0x0), WRF(RF_PATH_B, 0x8f, BIT(13), 0x0),
    WM(0x032C, BIT(16), 0x1),
};

static const rtw_reg5_def dack_s0_1_defs[] = {
    WM(0x12A0, BIT(15), 0x1), WM(0x12A0, 0x00007000, 0x3), WM(0x12B8, BIT(30), 0x1),
    WM(0x030C, BIT(28), 0x1), WM(0x032C, 0x80000000, 0x0), WM(0xC0D8, BIT(16), 0x1),
    WM(0xc0dc, 0x0c000000, 0x3), WM(0xC004, BIT(30), 0x0), WM(0xc024, BIT(30), 0x0),
    WM(0xC004, 0x3ff00000, 0x30), WM(0xC004, 0xc0000000, 0x0), WM(0xC004, BIT(17), 0x1),
    WM(0xc024, BIT(17), 0x1), WM(0xc00c, BIT(2), 0x0), WM(0xc02c, BIT(2), 0x0),
    WM(0xC004, BIT(0), 0x1), WM(0xc024, BIT(0), 0x1), DLY(1),
};

static const rtw_reg5_def dack_s0_2_defs[] = {
    WM(0xc0dc, 0x0c000000, 0x0), WM(0xc00c, BIT(2), 0x1), WM(0xc02c, BIT(2), 0x1),
};

static const rtw_reg5_def dack_s0_3_defs[] = {
    WM(0xC004, BIT(0), 0x0), WM(0xc024, BIT(0), 0x0), WM(0xC0D8, BIT(16), 0x0),
    WM(0x12A0, BIT(15), 0x0), WM(0x12A0, 0x00007000, 0x7),
};

static const rtw_reg5_def dack_s1_1_defs[] = {
    WM(0x32a0, BIT(15), 0x1), WM(0x32a0, 0x7000, 0x3), WM(0x32B8, BIT(30), 0x1),
    WM(0x030C, BIT(28), 0x1), WM(0x032C, 0x80000000, 0x0), WM(0xC1D8, BIT(16), 0x1),
    WM(0xc1dc, 0x0c000000, 0x3), WM(0xc104, BIT(30), 0x0), WM(0xc124, BIT(30), 0x0),
    WM(0xc104, 0x3ff00000, 0x30), WM(0xc104, 0xc0000000, 0x0), WM(0xc104, BIT(17), 0x1),
    WM(0xc124, BIT(17), 0x1), WM(0xc10c, BIT(2), 0x0), WM(0xc12c, BIT(2), 0x0),
    WM(0xc104, BIT(0), 0x1), WM(0xc124, BIT(0), 0x1), DLY(1),
};

static const rtw_reg5_def dack_s1_2_defs[] = {
    WM(0xc1dc, 0x0c000000, 0x0), WM(0xc10c, BIT(2), 0x1), WM(0xc12c, BIT(2), 0x1), DLY(1),
};

static const rtw_reg5_def dack_s1_3_defs[] = {
    WM(0xc104, BIT(0), 0x0), WM(0xc124, BIT(0), 0x0), WM(0xC1D8, BIT(16), 0x0),
    WM(0x32a0, BIT(15), 0x0), WM(0x32a0, 0x7000, 0x7),
};

/* --------------------------------------------------------------- RCK */

/* _rck */
static void
rck(rtw_dev *d, u32 path)
{
    u32 rf_reg5, v;
    int ret;

    rf_reg5 = rtw_read_rf(d, path, RR_RSV1, RFREG_MASK);
    rtw_write_rf(d, path, RR_RSV1, RR_RSV1_RST, 0x0);
    rtw_write_rf(d, path, RR_MOD, RR_MOD_MASK, RR_MOD_V_RX);
    rtw_write_rf(d, path, RR_RCKC, RFREG_MASK, 0x00240);       /* RCK trigger */
    RTW_POLL(ret, d, v, rtw_read_rf(d, path, RR_RCKS, BIT(3)), v != 0, 2, 30);
    (void)ret;      /* rtw89 only logs it */
    v = rtw_read_rf(d, path, RR_RCKC, RR_RCKC_CA);
    d->phy.rck[path] = v;
    rtw_write_rf(d, path, RR_RCKC, RFREG_MASK, v);
    rtw_write_rf(d, path, RR_RSV1, RFREG_MASK, rf_reg5);
}

void
rtw_rfk_rck(rtw_dev *d)
{
    rck(d, RF_PATH_A);
    rck(d, RF_PATH_B);
}

/* ------------------------------------------------------------ RX DCK */

/* _wait_rx_mode: the path is not in TX mode (2) */
static void
wait_rx_mode(rtw_dev *d)
{
    u32 path, v;
    int ret;

    for (path = 0; path < RTW_RF_PATHS; path++) {
        RTW_POLL(ret, d, v, rtw_read_rf(d, path, RR_MOD, RR_MOD_MASK), v != 2, 2, 5000);
        (void)ret;
    }
}

/*
 * _rx_dck + _set_rx_dck. A path is in TSSI mode only after rtw89's own TSSI
 * ran (Rfk89, rtwrfk89.c): its tracking waits while the offset is measured.
 */
void
rtw_rfk_rx_dck(rtw_dev *d)
{
    u32 path, rf_reg5, dck_tune;
    int tssi;

    wait_rx_mode(d);
    for (path = 0; path < RTW_RF_PATHS; path++) {
        tssi = d->phy.rfk89_ready && d->phy.rfk89_res.tssi_mode[path] != 0;
        rf_reg5 = rtw_read_rf(d, path, RR_RSV1, RFREG_MASK);
        dck_tune = rtw_read_rf(d, path, RR_DCK, RR_DCK_FINE);
        if (tssi) {
            rtw_phy_wr32_mask(d, R_P0_TSSI_TRK + (path << 13), B_P0_TSSI_TRK_EN, 0x1);
        }
        rtw_write_rf(d, path, RR_RSV1, RR_RSV1_RST, 0x0);
        rtw_write_rf(d, path, RR_DCK, RR_DCK_FINE, 0x0);
        rtw_write_rf(d, path, RR_MOD, RR_MOD_MASK, RR_MOD_V_RX);
        rtw_write_rf(d, path, RR_DCK1, RR_DCK1_CLR, 0x0);
        rtw_write_rf(d, path, RR_DCK, RR_DCK_LV, 0x0);
        rtw_write_rf(d, path, RR_DCK, RR_DCK_LV, 0x1);
        rtw_delay(d, 1000);
        rtw_write_rf(d, path, RR_DCK, RR_DCK_FINE, dck_tune);
        rtw_write_rf(d, path, RR_RSV1, RFREG_MASK, rf_reg5);
        if (tssi) {
            rtw_phy_wr32_mask(d, R_P0_TSSI_TRK + (path << 13), B_P0_TSSI_TRK_EN, 0x0);
        }
    }
    d->phy.rx_dck_runs++;
}

/* --------------------------------------------------------------- DACK */

/* _drck */
static void
drck(rtw_dev *d)
{
    u32 v;
    int ret;

    rtw_phy_wr32_mask(d, R_DRCK_V1, B_DRCK_V1_KICK, 0x1);
    RTW_POLL(ret, d, v, rtw_phy_rd32_mask(d, R_DRCK_RS, B_DRCK_RS_DONE), v != 0, 1, 10000);
    (void)ret;
    rtw_phy_wr32_mask(d, R_DRCK_V1, B_DRCK_V1_KICK, 0x0);
    rtw_phy_wr32_mask(d, R_DRCK_FH, B_DRCK_LAT, 0x1);
    rtw_delay(d, 1);
    rtw_phy_wr32_mask(d, R_DRCK_FH, B_DRCK_LAT, 0x0);
    v = rtw_phy_rd32_mask(d, R_DRCK_RS, B_DRCK_RS_LPS);
    rtw_phy_wr32_mask(d, R_DRCK_V1, B_DRCK_V1_SEL, 0x0);
    rtw_phy_wr32_mask(d, R_DRCK_V1, B_DRCK_V1_CV, v);
}

/* _check_addc: rtw89 averages the DC for its debug log only */
static void
check_addc(rtw_dev *d, u32 path)
{
    u32 i;

    if (path == RF_PATH_A) {
        rtw_rfk_parser(d, check_addc_defs_a, NDEFS(check_addc_defs_a));
    } else {
        rtw_rfk_parser(d, check_addc_defs_b, NDEFS(check_addc_defs_b));
    }
    for (i = 0; i < 100; i++) {     /* ADDC_T_AVG reads, as rtw89 */
        (void)rtw_phy_rd32(d, R_DBG32_D);
    }
}

/* one path of _addck */
static void
addck_path(rtw_dev *d, u32 path)
{
    u32 dly = path == RF_PATH_A ? R_PATH0_SAMPL_DLY_T_V1 : R_PATH1_SAMPL_DLY_T_V1;
    u32 v;
    int ret;

    if (path == RF_PATH_A) {
        rtw_phy_wr32_mask(d, R_ADDCK0, B_ADDCK0_MAN, 0x0);
        rtw_phy_wr32_mask(d, R_PATH1_SAMPL_DLY_T_V1, 0x30, 0x0);
        rtw_phy_wr32_mask(d, R_P0_NRBW, B_P0_NRBW_DBG, 0x1);
    } else {
        rtw_phy_wr32_mask(d, R_P1_DBGMOD, B_P1_DBGMOD_ON, 0x1);
    }
    rtw_phy_wr32_mask(d, R_ANAPAR, B_ANAPAR_ADCCLK, 0x0);
    rtw_phy_wr32_mask(d, R_ANAPAR, B_ANAPAR_FLTRST, 0x0);
    rtw_phy_wr32_mask(d, R_ANAPAR, B_ANAPAR_FLTRST, 0x1);
    rtw_phy_wr32_mask(d, R_ANAPAR_PW15, B_ANAPAR_PW15_H, 0xf);
    rtw_phy_wr32_mask(d, R_ANAPAR, B_ANAPAR_EN, 0x0);
    rtw_phy_wr32_mask(d, dly, BIT(1), 0x1);
    rtw_phy_wr32_mask(d, R_ANAPAR_PW15, B_ANAPAR_PW15_H, 0x3);
    check_addc(d, path);

    if (path == RF_PATH_A) {
        rtw_phy_wr32_mask(d, R_ADDCK0, B_ADDCK0_TRG, 0x1);
        rtw_phy_wr32_mask(d, R_ADDCK0, B_ADDCK0_TRG, 0x0);
        rtw_delay(d, 1);
        rtw_phy_wr32_mask(d, R_ADDCK0, B_ADDCK0, 0x1);
        RTW_POLL(ret, d, v, rtw_phy_rd32_mask(d, R_ADDCKR0, BIT(0)), v != 0, 1, 10000);
    } else {
        rtw_phy_wr32_mask(d, R_ADDCK1, B_ADDCK1_TRG, 0x1);
        rtw_phy_wr32_mask(d, R_ADDCK1, B_ADDCK1_TRG, 0x0);
        rtw_delay(d, 1);
        rtw_phy_wr32_mask(d, R_ADDCK1, B_ADDCK1, 0x1);
        RTW_POLL(ret, d, v, rtw_phy_rd32_mask(d, R_ADDCKR1, BIT(0)), v != 0, 1, 10000);
    }
    if (ret) {
        d->phy.dack_timeouts |= BIT(path);
    }
    check_addc(d, path);

    rtw_phy_wr32_mask(d, dly, BIT(1), 0x0);
    rtw_phy_wr32_mask(d, R_ANAPAR, B_ANAPAR_EN, 0x1);
    rtw_phy_wr32_mask(d, R_ANAPAR_PW15, B_ANAPAR_PW15_H, 0xc);
    rtw_phy_wr32_mask(d, R_ANAPAR, B_ANAPAR_ADCCLK, 0x1);
    if (path == RF_PATH_A) {
        rtw_phy_wr32_mask(d, R_P0_NRBW, B_P0_NRBW_DBG, 0x0);
    } else {
        rtw_phy_wr32_mask(d, R_P1_DBGMOD, B_P1_DBGMOD_ON, 0x0);
    }
}

/* _addck_backup + _addck_reload */
static void
addck_backup_reload(rtw_dev *d)
{
    u32 (*a)[2] = d->phy.addck;

    rtw_phy_wr32_mask(d, R_ADDCK0, B_ADDCK0, 0x0);
    a[0][0] = rtw_phy_rd32_mask(d, R_ADDCKR0, B_ADDCKR0_A0);
    a[0][1] = rtw_phy_rd32_mask(d, R_ADDCKR0, B_ADDCKR0_A1);
    rtw_phy_wr32_mask(d, R_ADDCK1, B_ADDCK1, 0x0);
    a[1][0] = rtw_phy_rd32_mask(d, R_ADDCKR1, B_ADDCKR1_A0);
    a[1][1] = rtw_phy_rd32_mask(d, R_ADDCKR1, B_ADDCKR1_A1);

    rtw_phy_wr32_mask(d, R_ADDCK0D, B_ADDCK0D_VAL, a[0][0]);
    rtw_phy_wr32_mask(d, R_ADDCK0, B_ADDCK0_VAL, a[0][1] >> 6);
    rtw_phy_wr32_mask(d, R_ADDCK0D, B_ADDCK0D_VAL2, a[0][1] & 0x3f);
    rtw_phy_wr32_mask(d, R_ADDCK0, B_ADDCK0_MAN, 0x3);
    rtw_phy_wr32_mask(d, R_ADDCK1D, B_ADDCK1D_VAL, a[1][0]);
    rtw_phy_wr32_mask(d, R_ADDCK1, B_ADDCK0_VAL, a[1][1] >> 6);
    rtw_phy_wr32_mask(d, R_ADDCK1D, B_ADDCK1D_VAL2, a[1][1] & 0x3f);
    rtw_phy_wr32_mask(d, R_ADDCK1, B_ADDCK1_MAN, 0x3);
}

static int
dack_s0_done(rtw_dev *d, int part1)
{
    if (part1) {
        return rtw_phy_rd32_mask(d, R_DACK_S0P0, B_DACK_S0P0_OK) != 0 &&
               rtw_phy_rd32_mask(d, R_DACK_S0P1, B_DACK_S0P1_OK) != 0;
    }
    return rtw_phy_rd32_mask(d, R_DACK_S0P2, B_DACK_S0P2_OK) != 0 &&
           rtw_phy_rd32_mask(d, R_DACK_S0P3, B_DACK_S0P3_OK) != 0;
}

/* rtw89's S1 check passes when either half is done */
static int
dack_s1_done(rtw_dev *d, int part1)
{
    if (part1) {
        return rtw_phy_rd32_mask(d, R_DACK_S1P0, B_DACK_S1P0_OK) != 0 ||
               rtw_phy_rd32_mask(d, R_DACK_S1P1, B_DACK_S1P1_OK) != 0;
    }
    return rtw_phy_rd32_mask(d, R_DACK10S, B_DACK_S1P2_OK) != 0 ||
           rtw_phy_rd32_mask(d, R_DACK11S, B_DACK_S1P3_OK) != 0;
}

/* _dack_s0 / _dack_s1 */
static void
dack_path(rtw_dev *d, u32 path)
{
    u32 i;
    int ret, done;

    if (path == RF_PATH_A) {
        rtw_rfk_parser(d, dack_s0_1_defs, NDEFS(dack_s0_1_defs));
        RTW_POLL(ret, d, done, dack_s0_done(d, 1), done, 1, 10000);
    } else {
        rtw_rfk_parser(d, dack_s1_1_defs, NDEFS(dack_s1_1_defs));
        RTW_POLL(ret, d, done, dack_s1_done(d, 1), done, 1, 10000);
    }
    if (ret) {
        d->phy.dack_timeouts |= BIT(2 + path);
    }
    if (path == RF_PATH_A) {
        rtw_rfk_parser(d, dack_s0_2_defs, NDEFS(dack_s0_2_defs));
        RTW_POLL(ret, d, done, dack_s0_done(d, 0), done, 1, 10000);
    } else {
        rtw_rfk_parser(d, dack_s1_2_defs, NDEFS(dack_s1_2_defs));
        RTW_POLL(ret, d, done, dack_s1_done(d, 0), done, 1, 10000);
    }
    if (ret) {
        d->phy.dack_timeouts |= BIT(4 + path);
    }
    if (path == RF_PATH_A) {
        rtw_rfk_parser(d, dack_s0_3_defs, NDEFS(dack_s0_3_defs));
        /* _dack_backup_s0: the values only feed rtw89's log, the index writes are kept */
        rtw_phy_wr32_mask(d, R_P0_NRBW, B_P0_NRBW_DBG, 0x1);
        for (i = 0; i < 16; i++) {      /* RTW89_DACK_MSBK_NR */
            rtw_phy_wr32_mask(d, R_DCOF0, B_DCOF0_V, i);
            (void)rtw_phy_rd32(d, R_DACK_S0P2);
            rtw_phy_wr32_mask(d, R_DCOF8, B_DCOF8_V, i);
            (void)rtw_phy_rd32(d, R_DACK_S0P3);
        }
        rtw_phy_wr32_mask(d, R_P0_NRBW, B_P0_NRBW_DBG, 0x0);
    } else {
        rtw_rfk_parser(d, dack_s1_3_defs, NDEFS(dack_s1_3_defs));
        /* _check_dadc(RF_PATH_B) */
        rtw_rfk_parser(d, check_dadc_en_defs_b, NDEFS(check_dadc_en_defs_b));
        check_addc(d, RF_PATH_B);
        rtw_rfk_parser(d, check_dadc_dis_defs_b, NDEFS(check_dadc_dis_defs_b));
        /* _dack_backup_s1 */
        rtw_phy_wr32_mask(d, R_P1_DBGMOD, B_P1_DBGMOD_ON, 0x1);
        for (i = 0; i < 16; i++) {
            rtw_phy_wr32_mask(d, R_DACK10, B_DACK10, i);
            (void)rtw_phy_rd32(d, R_DACK10S);
            rtw_phy_wr32_mask(d, R_DACK11, B_DACK11, i);
            (void)rtw_phy_rd32(d, R_DACK11S);
        }
        rtw_phy_wr32_mask(d, R_P1_DBGMOD, B_P1_DBGMOD_ON, 0x0);
    }
}

/* _dac_cal */
void
rtw_rfk_dack(rtw_dev *d)
{
    u32 rf0_0, rf1_0;

    d->phy.dack_done = 0;
    rf0_0 = rtw_read_rf(d, RF_PATH_A, RR_MOD, RFREG_MASK);
    rf1_0 = rtw_read_rf(d, RF_PATH_B, RR_MOD, RFREG_MASK);
    /* _afe_init */
    rtw_wr32(d, R_AX_PHYREG_SET, 0xf);
    rtw_rfk_parser(d, afe_init_defs, NDEFS(afe_init_defs));
    drck(d);

    rtw_write_rf(d, RF_PATH_A, RR_RSV1, RR_RSV1_RST, 0x0);
    rtw_write_rf(d, RF_PATH_B, RR_RSV1, RR_RSV1_RST, 0x0);
    rtw_write_rf(d, RF_PATH_A, RR_MOD, RFREG_MASK, 0x337e1);
    rtw_write_rf(d, RF_PATH_B, RR_MOD, RFREG_MASK, 0x337e1);
    addck_path(d, RF_PATH_A);
    addck_path(d, RF_PATH_B);
    addck_backup_reload(d);

    rtw_write_rf(d, RF_PATH_A, RR_MODOPT, RFREG_MASK, 0x0);
    rtw_write_rf(d, RF_PATH_B, RR_MODOPT, RFREG_MASK, 0x0);
    dack_path(d, RF_PATH_A);
    dack_path(d, RF_PATH_B);
    d->phy.dack_done = 1;

    rtw_write_rf(d, RF_PATH_A, RR_MOD, RFREG_MASK, rf0_0);
    rtw_write_rf(d, RF_PATH_B, RR_MOD, RFREG_MASK, rf1_0);
    rtw_write_rf(d, RF_PATH_A, RR_RSV1, RR_RSV1_RST, 0x1);
    rtw_write_rf(d, RF_PATH_B, RR_RSV1, RR_RSV1_RST, 0x1);
}
