/*
 * rtwrfk.c - W3: the RF calibrations the RTL8852B needs for RX, ported
 * from Linux rtw89 rtw8852b_rfk.c and rtw8852b_rfk_table.c:
 *
 *   rtw_rfk_rck     rtw8852b_rck (RC calibration, both paths)
 *   rtw_rfk_dack    rtw8852b_dack: _dac_cal (AFE init, DRCK, ADDCK: the
 *                   ADC DC offset of the RX path, then the DAC calibration)
 *   rtw_rfk_rx_dck  rtw8852b_rx_dck (RX DC offset, both paths)
 *   rtw_rfk_iqk     rtw8852b_iqk (TX and RX I/Q imbalance and LO leakage,
 *                   both paths, 20 MHz, wideband group calibration)
 *
 * TSSI and DPK (the rest of rtw8852b_rfk_channel) shape TX power and are
 * not ported yet. rtw89 also notifies coex around each calibration and
 * stops the TX scheduler: with Wi-Fi-only coex and the caller keeping TX
 * idle, neither applies.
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

/* _rx_dck + _set_rx_dck (no path is in TSSI mode yet) */
void
rtw_rfk_rx_dck(rtw_dev *d)
{
    u32 path, rf_reg5, dck_tune;

    wait_rx_mode(d);
    for (path = 0; path < RTW_RF_PATHS; path++) {
        rf_reg5 = rtw_read_rf(d, path, RR_RSV1, RFREG_MASK);
        dck_tune = rtw_read_rf(d, path, RR_DCK, RR_DCK_FINE);
        rtw_write_rf(d, path, RR_RSV1, RR_RSV1_RST, 0x0);
        rtw_write_rf(d, path, RR_DCK, RR_DCK_FINE, 0x0);
        rtw_write_rf(d, path, RR_MOD, RR_MOD_MASK, RR_MOD_V_RX);
        rtw_write_rf(d, path, RR_DCK1, RR_DCK1_CLR, 0x0);
        rtw_write_rf(d, path, RR_DCK, RR_DCK_LV, 0x0);
        rtw_write_rf(d, path, RR_DCK, RR_DCK_LV, 0x1);
        rtw_delay(d, 1000);
        rtw_write_rf(d, path, RR_DCK, RR_DCK_FINE, dck_tune);
        rtw_write_rf(d, path, RR_RSV1, RFREG_MASK, rf_reg5);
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

/* ---------------------------------------------------------------- IQK */

#define RTW8852B_IQK_VER        0x2a
#define RTW8852B_RXK_GROUP_NR   4
#define IQK_LOK_TRY             3
/* enum rtw89_bandwidth: IQK runs on 20 MHz channels only here */
#define RTW89_CHANNEL_WIDTH_20  0
#define RTW89_CHANNEL_WIDTH_80  2
#define IQK_BW                  RTW89_CHANNEL_WIDTH_20
/* the NCTL report rtw89 polls by its raw address, and its done value */
#define IQK_NCTL_DONE_REG       0xbff8
#define IQK_NCTL_DONE           0x55

/* enum rtw8852b_iqk_type (the commands _iqk_one_shot knows) */
#define ID_FLOK_COARSE          0x1
#define ID_FLOK_FINE            0x2
#define ID_TXK                  0x3
#define ID_RXAGC                0x4
#define ID_RXK                  0x5
#define ID_NBTXK                0x6
#define ID_NBRXK                0x7
#define ID_FLOK_VBUFFER         0x8

static const u32 g_idxrxgain[RTW8852B_RXK_GROUP_NR] = { 0x212, 0x21c, 0x350, 0x360 };
static const u32 g_idxattc2[RTW8852B_RXK_GROUP_NR] = { 0x00, 0x00, 0x28, 0x5f };
static const u32 g_idxattc1[RTW8852B_RXK_GROUP_NR] = { 0x3, 0x3, 0x2, 0x1 };
static const u32 a_idxrxgain[RTW8852B_RXK_GROUP_NR] = { 0x190, 0x198, 0x350, 0x352 };
static const u32 a_idxattc2[RTW8852B_RXK_GROUP_NR] = { 0x0f, 0x0f, 0x3f, 0x7f };
static const u32 a_idxattc1[RTW8852B_RXK_GROUP_NR] = { 0x3, 0x1, 0x0, 0x0 };
static const u32 a_power_range[RTW8852B_RXK_GROUP_NR] = { 0x0, 0x0, 0x0, 0x0 };
static const u32 a_track_range[RTW8852B_RXK_GROUP_NR] = { 0x3, 0x3, 0x6, 0x6 };
static const u32 a_gain_bb[RTW8852B_RXK_GROUP_NR] = { 0x08, 0x0e, 0x06, 0x0e };
static const u32 a_itqt[RTW8852B_RXK_GROUP_NR] = { 0x12, 0x12, 0x12, 0x1b };
static const u32 g_power_range[RTW8852B_RXK_GROUP_NR] = { 0x0, 0x0, 0x0, 0x0 };
static const u32 g_track_range[RTW8852B_RXK_GROUP_NR] = { 0x4, 0x4, 0x6, 0x6 };
static const u32 g_gain_bb[RTW8852B_RXK_GROUP_NR] = { 0x08, 0x0e, 0x06, 0x0e };
static const u32 g_itqt[RTW8852B_RXK_GROUP_NR] = { 0x09, 0x12, 0x1b, 0x24 };

/* rtw8852b_backup_bb_regs, rtw8852b_backup_rf_regs */
static const u32 backup_bb_regs[] = { 0x2344, 0x5800, 0x7800 };
static const u32 backup_rf_regs[] = { 0xde, 0xdf, 0x8b, 0x90, 0x97, 0x85, 0x1e, 0x0, 0x2, 0x5, 0x10005 };
#define BACKUP_BB_REGS_NR       NDEFS(backup_bb_regs)
#define BACKUP_RF_REGS_NR       NDEFS(backup_rf_regs)

/* rtw8852b_set_nondbcc_path01 (rtw89_reg3_def: every entry a masked BB write) */
static const rtw_reg5_def iqk_set_nondbcc_path01[] = {
    WM(0x20fc, 0xffff0000, 0x0303), WM(0x5864, 0x18000000, 0x3), WM(0x7864, 0x18000000, 0x3),
    WM(0x12b8, 0x40000000, 0x1), WM(0x32b8, 0x40000000, 0x1), WM(0x030c, 0xff000000, 0x13),
    WM(0x032c, 0xffff0000, 0x0041), WM(0x12b8, 0x10000000, 0x1), WM(0x58c8, 0x01000000, 0x1),
    WM(0x78c8, 0x01000000, 0x1), WM(0x5864, 0xc0000000, 0x3), WM(0x7864, 0xc0000000, 0x3),
    WM(0x2008, 0x01ffffff, 0x1ffffff), WM(0x0c1c, 0x00000004, 0x1), WM(0x0700, 0x08000000, 0x1),
    WM(0x0c70, 0x000003ff, 0x3ff), WM(0x0c60, 0x00000003, 0x3), WM(0x0c6c, 0x00000001, 0x1),
    WM(0x58ac, 0x08000000, 0x1), WM(0x78ac, 0x08000000, 0x1), WM(0x0c3c, 0x00000200, 0x1),
    WM(0x2344, 0x80000000, 0x1), WM(0x4490, 0x80000000, 0x1), WM(0x12a0, 0x00007000, 0x7),
    WM(0x12a0, 0x00008000, 0x1), WM(0x12a0, 0x00070000, 0x3), WM(0x12a0, 0x00080000, 0x1),
    WM(0x32a0, 0x00070000, 0x3), WM(0x32a0, 0x00080000, 0x1), WM(0x0700, 0x01000000, 0x1),
    WM(0x0700, 0x06000000, 0x2), WM(0x20fc, 0xffff0000, 0x3333),
};

/* rtw8852b_restore_nondbcc_path01 */
static const rtw_reg5_def iqk_restore_nondbcc_path01[] = {
    WM(0x20fc, 0xffff0000, 0x0303), WM(0x12b8, 0x40000000, 0x0), WM(0x32b8, 0x40000000, 0x0),
    WM(0x5864, 0xc0000000, 0x0), WM(0x7864, 0xc0000000, 0x0), WM(0x2008, 0x01ffffff, 0x0000000),
    WM(0x0c1c, 0x00000004, 0x0), WM(0x0700, 0x08000000, 0x0), WM(0x0c70, 0x0000001f, 0x03),
    WM(0x0c70, 0x000003e0, 0x03), WM(0x12a0, 0x000ff000, 0x00), WM(0x32a0, 0x000ff000, 0x00),
    WM(0x0700, 0x07000000, 0x0), WM(0x20fc, 0xffff0000, 0x0000), WM(0x58c8, 0x01000000, 0x0),
    WM(0x78c8, 0x01000000, 0x0), WM(0x0c3c, 0x00000200, 0x0), WM(0x2344, 0x80000000, 0x0),
};

/* _iqk_check_cal: 1 when the one-shot failed or never finished */
static u32
iqk_check_cal(rtw_dev *d, u32 path)
{
    u32 fail = 1, v;
    int ret;

    (void)path;     /* rtw89 only logs it */
    RTW_POLL(ret, d, v, rtw_phy_rd32_mask(d, IQK_NCTL_DONE_REG, MASKBYTE0), v == IQK_NCTL_DONE, 1, 8200);
    if (ret) {
        d->phy.iqk_timeouts++;
    }
    rtw_delay(d, 200);
    if (!ret) {
        fail = rtw_phy_rd32_mask(d, R_NCTL_RPT, B_NCTL_RPT_FLG);
    }
    rtw_phy_wr32_mask(d, R_NCTL_N1, MASKBYTE0, 0x0);
    return fail;
}

/* _iqk_one_shot */
static u32
iqk_one_shot(rtw_dev *d, u32 path, u32 ktype)
{
    u32 iqk_cmd, fail;

    switch (ktype) {
    case ID_FLOK_COARSE:
        rtw_phy_wr32_mask(d, R_P0_RFCTM, B_P0_RFCTM_EN, 0x1);
        iqk_cmd = 0x108 | (1u << (4 + path));
        break;
    case ID_FLOK_FINE:
        rtw_phy_wr32_mask(d, R_P0_RFCTM, B_P0_RFCTM_EN, 0x1);
        iqk_cmd = 0x208 | (1u << (4 + path));
        break;
    case ID_FLOK_VBUFFER:
        rtw_phy_wr32_mask(d, R_P0_RFCTM, B_P0_RFCTM_EN, 0x1);
        iqk_cmd = 0x308 | (1u << (4 + path));
        break;
    case ID_TXK:
        rtw_phy_wr32_mask(d, R_P0_RFCTM, B_P0_RFCTM_EN, 0x0);
        iqk_cmd = 0x008 | (1u << (path + 4)) | (((0x8u + IQK_BW) & 0xf) << 8);
        break;
    case ID_RXAGC:
        iqk_cmd = 0x508 | (1u << (4 + path)) | (path << 1);
        break;
    case ID_RXK:
        rtw_phy_wr32_mask(d, R_P0_RFCTM, B_P0_RFCTM_EN, 0x1);
        iqk_cmd = 0x008 | (1u << (path + 4)) | (((0xbu + IQK_BW) & 0xf) << 8);
        break;
    case ID_NBTXK:
        rtw_phy_wr32_mask(d, R_P0_RFCTM, B_P0_RFCTM_EN, 0x0);
        rtw_phy_wr32_mask(d, R_IQK_DIF4, B_IQK_DIF4_TXT, 0x011);
        iqk_cmd = 0x408 | (1u << (4 + path));
        break;
    case ID_NBRXK:
        rtw_phy_wr32_mask(d, R_P0_RFCTM, B_P0_RFCTM_EN, 0x1);
        rtw_phy_wr32_mask(d, R_IQK_DIF4, B_IQK_DIF4_RXT, 0x011);
        iqk_cmd = 0x608 | (1u << (4 + path));
        break;
    default:
        return 0;
    }

    rtw_phy_wr32_mask(d, R_NCTL_CFG, MASKDWORD, iqk_cmd + 1);
    rtw_delay(d, 1);
    fail = iqk_check_cal(d, path);
    rtw_phy_wr32_mask(d, R_P0_RFCTM, B_P0_RFCTM_EN, 0x0);
    return fail;
}

/* _iqk_rxk_setting */
static void
iqk_rxk_setting(rtw_dev *d, u32 path)
{
    u32 tmp;

    rtw_write_rf(d, path, RR_MOD, RR_MOD_MASK, 0xc);
    if (d->phy.chan.band == RTW89_BAND_2G) {
        rtw_write_rf(d, path, RR_RXK, RR_RXK_SEL2G, 0x1);
    } else {
        rtw_write_rf(d, path, RR_RXK, RR_RXK_SEL5G, 0x1);
    }
    tmp = rtw_read_rf(d, path, RR_CFGCH, RFREG_MASK);
    rtw_write_rf(d, path, RR_RSV4, RFREG_MASK, tmp);
}

/* the RX gain of one RXK group (shared by _rxk_group_sel and _iqk_nbrxk) */
static void
iqk_rx_gain(rtw_dev *d, u32 path, u32 gp)
{
    if (d->phy.chan.band == RTW89_BAND_2G) {
        rtw_write_rf(d, path, RR_MOD, RR_MOD_RGM, g_idxrxgain[gp]);
        rtw_write_rf(d, path, RR_RXBB, RR_RXBB_C2G, g_idxattc2[gp]);
        rtw_write_rf(d, path, RR_RXBB, RR_RXBB_C1G, g_idxattc1[gp]);
    } else {
        rtw_write_rf(d, path, RR_MOD, RR_MOD_RGM, a_idxrxgain[gp]);
        rtw_write_rf(d, path, RR_RXA2, RR_RXA2_HATT, a_idxattc2[gp]);
        rtw_write_rf(d, path, RR_RXA2, RR_RXA2_CC2, a_idxattc1[gp]);
    }
}

/* the TX gain of one TXK group (shared by _txk_group_sel and _iqk_nbtxk) */
static void
iqk_tx_gain(rtw_dev *d, u32 path, u32 gp)
{
    if (d->phy.chan.band == RTW89_BAND_2G) {
        rtw_write_rf(d, path, RR_TXIG, RR_TXIG_GR0, g_power_range[gp]);
        rtw_write_rf(d, path, RR_TXIG, RR_TXIG_GR1, g_track_range[gp]);
        rtw_write_rf(d, path, RR_TXIG, RR_TXIG_TG, g_gain_bb[gp]);
        rtw_phy_wr32_mask(d, R_KIP_IQP + (path << 8), MASKDWORD, g_itqt[gp]);
    } else {
        rtw_write_rf(d, path, RR_TXIG, RR_TXIG_GR0, a_power_range[gp]);
        rtw_write_rf(d, path, RR_TXIG, RR_TXIG_GR1, a_track_range[gp]);
        rtw_write_rf(d, path, RR_TXIG, RR_TXIG_TG, a_gain_bb[gp]);
        rtw_phy_wr32_mask(d, R_KIP_IQP + (path << 8), MASKDWORD, a_itqt[gp]);
    }
}

/* _rxk_group_sel */
static u32
rxk_group_sel(rtw_dev *d, u32 path)
{
    u32 kfail = 0, fail, gp;

    for (gp = 0; gp < RTW8852B_RXK_GROUP_NR; gp++) {
        iqk_rx_gain(d, path, gp);
        rtw_phy_wr32_mask(d, R_CFIR_LUT + (path << 8), B_CFIR_LUT_SEL, 0x1);
        rtw_phy_wr32_mask(d, R_CFIR_LUT + (path << 8), B_CFIR_LUT_SET, 0x0);
        rtw_phy_wr32_mask(d, R_CFIR_LUT + (path << 8), B_CFIR_LUT_GP_V1, gp);
        fail = iqk_one_shot(d, path, ID_RXK);
        rtw_phy_wr32_mask(d, R_IQKINF, BIT(16 + gp + path * 4), fail);
        kfail |= fail;
    }
    rtw_write_rf(d, path, RR_RXK, RR_RXK_SEL5G, 0x0);

    if (kfail) {
        d->phy.iqk_rxcfir[path] = 0x40000002;
        rtw_phy_wr32_mask(d, R_IQK_RES + (path << 8), B_IQK_RES_RXCFIR, 0x0);
    } else {
        d->phy.iqk_rxcfir[path] = 0x40000000;
        rtw_phy_wr32_mask(d, R_IQK_RES + (path << 8), B_IQK_RES_RXCFIR, 0x5);
    }
    return kfail;
}

/* _iqk_nbrxk */
static u32
iqk_nbrxk(rtw_dev *d, u32 path)
{
    const u32 gp = 0x3;
    u32 kfail;

    iqk_rx_gain(d, path, gp);
    rtw_phy_wr32_mask(d, R_CFIR_LUT + (path << 8), B_CFIR_LUT_SEL, 0x1);
    rtw_phy_wr32_mask(d, R_CFIR_LUT + (path << 8), B_CFIR_LUT_SET, 0x0);
    rtw_phy_wr32_mask(d, R_CFIR_LUT + (path << 8), B_CFIR_LUT_GP_V1, gp);
    rtw_write_rf(d, path, RR_RXKPLL, RFREG_MASK, 0x80013);
    rtw_delay(d, 1);

    kfail = iqk_one_shot(d, path, ID_NBRXK);
    rtw_phy_wr32_mask(d, R_IQKINF, BIT(16 + gp + path * 4), kfail);
    rtw_write_rf(d, path, RR_RXK, RR_RXK_SEL5G, 0x0);

    if (!kfail) {
        d->phy.iqk_rxcfir[path] = rtw_phy_rd32(d, R_RXIQC + (path << 8)) | 0x2;
    } else {
        d->phy.iqk_rxcfir[path] = 0x40000002;
    }
    return kfail;
}

/* _iqk_rxclk_setting */
static void
iqk_rxclk_setting(rtw_dev *d)
{
    u32 bw80 = IQK_BW == RTW89_CHANNEL_WIDTH_80;

    rtw_phy_wr32_mask(d, R_P0_NRBW, B_P0_NRBW_DBG, 0x1);
    rtw_phy_wr32_mask(d, R_P1_DBGMOD, B_P1_DBGMOD_ON, 0x1);
    rtw_delay(d, 1);
    rtw_phy_wr32_mask(d, R_ANAPAR_PW15, B_ANAPAR_PW15, 0x0f);
    rtw_delay(d, 1);
    rtw_phy_wr32_mask(d, R_ANAPAR_PW15, B_ANAPAR_PW15, 0x03);
    rtw_phy_wr32_mask(d, R_ANAPAR, B_ANAPAR_15, 0xa001);
    rtw_delay(d, 1);
    rtw_phy_wr32_mask(d, R_ANAPAR, B_ANAPAR_15, 0xa041);
    rtw_phy_wr32_mask(d, R_P0_RXCK, B_P0_RXCK_VAL, bw80 ? 0x2 : 0x1);
    rtw_phy_wr32_mask(d, R_P0_RXCK, B_P0_RXCK_ON, 0x1);
    rtw_phy_wr32_mask(d, R_P1_RXCK, B_P1_RXCK_VAL, bw80 ? 0x2 : 0x1);
    rtw_phy_wr32_mask(d, R_P1_RXCK, B_P1_RXCK_ON, 0x1);
    rtw_phy_wr32_mask(d, R_UPD_CLK_ADC, B_UPD_CLK_ADC_ON, 0x1);
    rtw_phy_wr32_mask(d, R_UPD_CLK_ADC, B_UPD_CLK_ADC_VAL, bw80 ? 0x1 : 0x0);
}

/* _txk_group_sel */
static u32
txk_group_sel(rtw_dev *d, u32 path)
{
    u32 kfail = 0, fail, gp;

    for (gp = 0; gp < RTW8852B_RXK_GROUP_NR; gp++) {
        iqk_tx_gain(d, path, gp);
        rtw_phy_wr32_mask(d, R_CFIR_LUT + (path << 8), B_CFIR_LUT_SEL, 0x1);
        rtw_phy_wr32_mask(d, R_CFIR_LUT + (path << 8), B_CFIR_LUT_SET, 0x1);
        rtw_phy_wr32_mask(d, R_CFIR_LUT + (path << 8), B_CFIR_LUT_G2, 0x0);
        rtw_phy_wr32_mask(d, R_CFIR_LUT + (path << 8), B_CFIR_LUT_GP, gp);
        rtw_phy_wr32_mask(d, R_NCTL_N1, B_NCTL_N1_CIP, 0x00);
        fail = iqk_one_shot(d, path, ID_TXK);
        rtw_phy_wr32_mask(d, R_IQKINF, BIT(8 + gp + path * 4), fail);
        kfail |= fail;
    }

    if (kfail) {
        d->phy.iqk_txcfir[path] = 0x40000002;
        rtw_phy_wr32_mask(d, R_IQK_RES + (path << 8), B_IQK_RES_TXCFIR, 0x0);
    } else {
        d->phy.iqk_txcfir[path] = 0x40000000;
        rtw_phy_wr32_mask(d, R_IQK_RES + (path << 8), B_IQK_RES_TXCFIR, 0x5);
    }
    return kfail;
}

/* _iqk_nbtxk */
static u32
iqk_nbtxk(rtw_dev *d, u32 path)
{
    const u32 gp = 0x2;
    u32 kfail;

    iqk_tx_gain(d, path, gp);
    rtw_phy_wr32_mask(d, R_CFIR_LUT + (path << 8), B_CFIR_LUT_SEL, 0x1);
    rtw_phy_wr32_mask(d, R_CFIR_LUT + (path << 8), B_CFIR_LUT_SET, 0x1);
    rtw_phy_wr32_mask(d, R_CFIR_LUT + (path << 8), B_CFIR_LUT_G2, 0x0);
    rtw_phy_wr32_mask(d, R_CFIR_LUT + (path << 8), B_CFIR_LUT_GP, gp);
    rtw_phy_wr32_mask(d, R_NCTL_N1, B_NCTL_N1_CIP, 0x00);
    kfail = iqk_one_shot(d, path, ID_NBTXK);

    if (!kfail) {
        d->phy.iqk_txcfir[path] = rtw_phy_rd32(d, R_TXIQC + (path << 8)) | 0x2;
    } else {
        d->phy.iqk_txcfir[path] = 0x40000002;
    }
    return kfail;
}

/* _lok_res_table */
static void
lok_res_table(rtw_dev *d, u32 path, u32 ibias)
{
    rtw_write_rf(d, path, RR_LUTWE, RFREG_MASK, 0x2);
    rtw_write_rf(d, path, RR_LUTWA, RFREG_MASK, d->phy.chan.band == RTW89_BAND_2G ? 0x0 : 0x1);
    rtw_write_rf(d, path, RR_LUTWD0, RFREG_MASK, ibias);
    rtw_write_rf(d, path, RR_LUTWE, RFREG_MASK, 0x0);
    rtw_write_rf(d, path, RR_TXVBUF, RR_TXVBUF_DACEN, 0x1);
}

/* _lok_finetune_check: the LO leakage DAC codes must sit inside their range */
static u32
lok_finetune_check(rtw_dev *d, u32 path)
{
    u32 tmp, core_i, core_q, vbuff_i, vbuff_q, fail1, fail2;

    tmp = rtw_read_rf(d, path, RR_TXMO, RFREG_MASK);
    core_i = FIELD_GET32(RR_TXMO_COI, tmp);
    core_q = FIELD_GET32(RR_TXMO_COQ, tmp);
    fail1 = core_i < 0x2 || core_i > 0x1d || core_q < 0x2 || core_q > 0x1d;
    d->phy.iqk_lok_idac[path] = tmp;

    tmp = rtw_read_rf(d, path, RR_LOKVB, RFREG_MASK);
    vbuff_i = FIELD_GET32(RR_LOKVB_COI, tmp);
    vbuff_q = FIELD_GET32(RR_LOKVB_COQ, tmp);
    fail2 = vbuff_i < 0x2 || vbuff_i > 0x3d || vbuff_q < 0x2 || vbuff_q > 0x3d;
    d->phy.iqk_lok_vbuf[path] = tmp;

    return fail1 | fail2;
}

/* _iqk_lok: both bands use the same TG values, only GR1 differs */
static u32
iqk_lok(rtw_dev *d, u32 path)
{
    u32 fail;

    rtw_phy_wr32_mask(d, R_IQK_DIF4, B_IQK_DIF4_TXT, 0x021);
    rtw_write_rf(d, path, RR_TXIG, RR_TXIG_GR0, 0x0);
    rtw_write_rf(d, path, RR_TXIG, RR_TXIG_GR1, d->phy.chan.band == RTW89_BAND_2G ? 0x6 : 0x4);
    rtw_write_rf(d, path, RR_TXIG, RR_TXIG_TG, 0x0);

    rtw_phy_wr32_mask(d, R_KIP_IQP + (path << 8), MASKDWORD, 0x9);
    fail = iqk_one_shot(d, path, ID_FLOK_COARSE);
    d->phy.iqk_lok_cor_fail[path] = (u8)fail;

    rtw_write_rf(d, path, RR_TXIG, RR_TXIG_TG, 0x12);
    rtw_phy_wr32_mask(d, R_KIP_IQP + (path << 8), MASKDWORD, 0x24);
    (void)iqk_one_shot(d, path, ID_FLOK_VBUFFER);

    rtw_write_rf(d, path, RR_TXIG, RR_TXIG_TG, 0x0);
    rtw_phy_wr32_mask(d, R_KIP_IQP + (path << 8), MASKDWORD, 0x9);
    rtw_phy_wr32_mask(d, R_IQK_DIF4, B_IQK_DIF4_TXT, 0x021);
    fail = iqk_one_shot(d, path, ID_FLOK_FINE);
    d->phy.iqk_lok_fin_fail[path] = (u8)fail;

    rtw_write_rf(d, path, RR_TXIG, RR_TXIG_TG, 0x12);
    rtw_phy_wr32_mask(d, R_KIP_IQP + (path << 8), MASKDWORD, 0x24);
    (void)iqk_one_shot(d, path, ID_FLOK_VBUFFER);

    return lok_finetune_check(d, path);
}

/* _iqk_txk_setting */
static void
iqk_txk_setting(rtw_dev *d, u32 path)
{
    if (d->phy.chan.band == RTW89_BAND_2G) {
        rtw_write_rf(d, path, RR_XALNA2, RR_XALNA2_SW2, 0x00);
        rtw_write_rf(d, path, RR_TXG1, RR_TXG1_ATT2, 0x0);
        rtw_write_rf(d, path, RR_TXG1, RR_TXG1_ATT1, 0x0);
        rtw_write_rf(d, path, RR_TXG2, RR_TXG2_ATT0, 0x1);
        rtw_write_rf(d, path, RR_TXGA, RR_TXGA_LOK_EXT, 0x0);
        rtw_write_rf(d, path, RR_LUTWE, RR_LUTWE_LOK, 0x1);
        rtw_write_rf(d, path, RR_LUTWA, RR_LUTWA_M1, 0x00);
    } else {
        rtw_write_rf(d, path, RR_XGLNA2, RR_XGLNA2_SW, 0x00);
        rtw_write_rf(d, path, RR_BIASA, RR_BIASA_A, 0x1);
        rtw_write_rf(d, path, RR_TXGA, RR_TXGA_LOK_EXT, 0x0);
        rtw_write_rf(d, path, RR_LUTWE, RR_LUTWE_LOK, 0x1);
        rtw_write_rf(d, path, RR_LUTWA, RR_LUTWA_M1, 0x80);
    }
    rtw_write_rf(d, path, RR_MOD, RR_MOD_IQK, 0x403e);
    rtw_delay(d, 1);
}

/* _iqk_txclk_setting */
static void
iqk_txclk_setting(rtw_dev *d)
{
    rtw_phy_wr32_mask(d, R_P0_NRBW, B_P0_NRBW_DBG, 0x1);
    rtw_phy_wr32_mask(d, R_P1_DBGMOD, B_P1_DBGMOD_ON, 0x1);
    rtw_delay(d, 1);
    rtw_phy_wr32_mask(d, R_ANAPAR_PW15, B_ANAPAR_PW15, 0x1f);
    rtw_delay(d, 1);
    rtw_phy_wr32_mask(d, R_ANAPAR_PW15, B_ANAPAR_PW15, 0x13);
    rtw_phy_wr32_mask(d, R_ANAPAR, B_ANAPAR_15, 0x0001);
    rtw_delay(d, 1);
    rtw_phy_wr32_mask(d, R_ANAPAR, B_ANAPAR_15, 0x0041);
}

/* _iqk_info_iqk: the result flags and counters rtw89 leaves in R_IQKINF/R_IQKINF2 */
static void
iqk_info_iqk(rtw_dev *d, u32 path)
{
    rtw_phy_state *p = &d->phy;
    u32 sh = path * 4;

    rtw_phy_wr32_mask(d, R_IQKINF, B_IQKINF_FCOR << sh, p->iqk_lok_cor_fail[path]);
    rtw_phy_wr32_mask(d, R_IQKINF, B_IQKINF_FFIN << sh, p->iqk_lok_fin_fail[path]);
    rtw_phy_wr32_mask(d, R_IQKINF, B_IQKINF_FTX << sh, p->iqk_txk_fail[path]);
    rtw_phy_wr32_mask(d, R_IQKINF, B_IQKINF_F_RX << sh, p->iqk_rxk_fail[path]);

    p->iqk_res[path] = rtw_phy_rd32(d, R_IQK_RES + (path << 8));
    p->iqk_txiqc[path] = rtw_phy_rd32(d, R_TXIQC + (path << 8));
    p->iqk_rxiqc[path] = rtw_phy_rd32(d, R_RXIQC + (path << 8));

    rtw_phy_wr32_mask(d, R_IQKINF2, B_IQKINF2_KCNT, p->iqk_times);

    if (rtw_phy_rd32_mask(d, R_IQKINF, B_IQKINF_FAIL << sh) != 0) {
        p->iqk_fail_cnt++;
    }
    rtw_phy_wr32_mask(d, R_IQKINF2, B_IQKINF2_FCNT << sh, p->iqk_fail_cnt);
}

/* _iqk_by_path (rtw89 runs the wideband group calibration: is_nbiqk is false) */
static void
iqk_by_path(rtw_dev *d, u32 path)
{
    rtw_phy_state *p = &d->phy;
    u32 lok_fail = 0, ibias = 0x1, i;

    iqk_txclk_setting(d);

    /* LOK */
    for (i = 0; i < IQK_LOK_TRY; i++) {
        lok_res_table(d, path, ibias++);
        iqk_txk_setting(d, path);
        lok_fail = iqk_lok(d, path);
        if (!lok_fail) {
            break;
        }
    }
    p->iqk_lok_fail[path] = (u8)lok_fail;
    p->iqk_lok_tries[path] = (u8)(i < IQK_LOK_TRY ? i + 1 : IQK_LOK_TRY);

    /* TXK */
    p->iqk_txk_fail[path] = (u8)(p->iqk_nb ? iqk_nbtxk(d, path) : txk_group_sel(d, path));

    /* RXK */
    iqk_rxclk_setting(d);
    iqk_rxk_setting(d, path);
    p->iqk_rxk_fail[path] = (u8)(p->iqk_nb ? iqk_nbrxk(d, path) : rxk_group_sel(d, path));

    iqk_info_iqk(d, path);
}

/*
 * _iqk_get_ch_info: the band, width and channel IQK reports. rtw89 also
 * reads RF 0x18 and R_CIRST (syn1to2) for its log only; they are left out.
 */
static void
iqk_get_ch_info(rtw_dev *d, u32 path)
{
    u32 sh = path * 16;

    rtw_phy_wr32_mask(d, R_IQKINF, B_IQKINF_VER, RTW8852B_IQK_VER);
    rtw_phy_wr32_mask(d, R_IQKCH, B_IQKCH_BAND << sh, d->phy.chan.band);    /* 2/5/6 GHz = 0/1/2 */
    rtw_phy_wr32_mask(d, R_IQKCH, B_IQKCH_BW << sh, IQK_BW);                /* 20/40/80 = 0/1/2 */
    rtw_phy_wr32_mask(d, R_IQKCH, B_IQKCH_CH << sh, d->phy.chan.channel);
}

/* _iqk_restore: load the results, then hand the path back to the BB */
static void
iqk_restore(rtw_dev *d, u32 path)
{
    rtw_phy_wr32_mask(d, R_TXIQC + (path << 8), MASKDWORD, d->phy.iqk_txcfir[path]);
    rtw_phy_wr32_mask(d, R_RXIQC + (path << 8), MASKDWORD, d->phy.iqk_rxcfir[path]);
    rtw_phy_wr32_mask(d, R_NCTL_CFG, MASKDWORD, 0x00000e19 + (path << 4));
    (void)iqk_check_cal(d, path);       /* rtw89 only logs it */

    rtw_phy_wr32_mask(d, R_NCTL_N1, B_NCTL_N1_CIP, 0x00);
    rtw_phy_wr32_mask(d, R_NCTL_RPT, MASKDWORD, 0x00000000);
    rtw_phy_wr32_mask(d, R_KIP_SYSCFG, MASKDWORD, 0x80000000);
    rtw_phy_wr32_mask(d, R_CFIR_SYS, B_IQK_RES_K, 0x0);
    rtw_phy_wr32_mask(d, R_IQRSN, B_IQRSN_K1, 0x0);
    rtw_phy_wr32_mask(d, R_IQRSN, B_IQRSN_K2, 0x0);
    rtw_write_rf(d, path, RR_LUTWE, RR_LUTWE_LOK, 0x0);
    rtw_write_rf(d, path, RR_LUTWE, RR_LUTWE_LOK, 0x0);
    rtw_write_rf(d, path, RR_MOD, RR_MOD_MASK, 0x3);
    rtw_write_rf(d, path, RR_RSV1, RR_RSV1_RST, 0x1);
    rtw_write_rf(d, path, RR_BBDC, RR_BBDC_SEL, 0x1);
}

/*
 * _iqk_preset. rtw89's table_idx (rtw8852b_mcc_get_ch_info) is always 0
 * with one channel context: slot 0 is the first that no active channel
 * uses, so it is 0 here.
 */
static void
iqk_preset(rtw_dev *d, u32 path)
{
    const u32 idx = 0;

    rtw_phy_wr32_mask(d, R_COEF_SEL + (path << 8), B_COEF_SEL_IQC, idx);
    rtw_phy_wr32_mask(d, R_CFIR_LUT + (path << 8), B_CFIR_LUT_G3, idx);
    rtw_write_rf(d, path, RR_RSV1, RR_RSV1_RST, 0x0);
    rtw_write_rf(d, path, RR_BBDC, RR_BBDC_SEL, 0x0);
    rtw_phy_wr32_mask(d, R_NCTL_RPT, MASKDWORD, 0x00000080);
    rtw_phy_wr32_mask(d, R_KIP_SYSCFG, MASKDWORD, 0x81ff010a);
}

/* _iqk_init */
static void
iqk_init(rtw_dev *d)
{
    rtw_phy_state *p = &d->phy;
    u32 path;

    rtw_phy_wr32_mask(d, R_IQKINF, MASKDWORD, 0x0);
    if (p->iqk_init) {
        return;
    }
    p->iqk_init = 1;
    p->iqk_nb = 0;
    p->iqk_times = 0;
    for (path = 0; path < RTW_RF_PATHS; path++) {
        p->iqk_lok_cor_fail[path] = 0;
        p->iqk_lok_fin_fail[path] = 0;
        p->iqk_txk_fail[path] = 0;
        p->iqk_rxk_fail[path] = 0;
    }
}

/* _doiqk for one path (kpath RF_AB: the non-DBCC tables) */
static void
doiqk(rtw_dev *d, u32 path)
{
    u32 bb[NDEFS(backup_bb_regs)], rf[NDEFS(backup_rf_regs)], i;

    d->phy.iqk_times++;
    iqk_get_ch_info(d, path);

    /* _rfk_backup_bb_reg, _rfk_backup_rf_reg */
    for (i = 0; i < BACKUP_BB_REGS_NR; i++) {
        bb[i] = rtw_phy_rd32(d, backup_bb_regs[i]);
    }
    for (i = 0; i < BACKUP_RF_REGS_NR; i++) {
        rf[i] = rtw_read_rf(d, path, backup_rf_regs[i], RFREG_MASK);
    }
    /* _iqk_macbb_setting */
    rtw_rfk_parser(d, iqk_set_nondbcc_path01, NDEFS(iqk_set_nondbcc_path01));
    iqk_preset(d, path);
    iqk_by_path(d, path);       /* _iqk_start_iqk */
    iqk_restore(d, path);
    /* _iqk_afebb_restore */
    rtw_rfk_parser(d, iqk_restore_nondbcc_path01, NDEFS(iqk_restore_nondbcc_path01));
    /* _rfk_restore_bb_reg, _rfk_restore_rf_reg */
    for (i = 0; i < BACKUP_BB_REGS_NR; i++) {
        rtw_phy_wr32(d, backup_bb_regs[i], bb[i]);
    }
    for (i = 0; i < BACKUP_RF_REGS_NR; i++) {
        rtw_write_rf(d, path, backup_rf_regs[i], RFREG_MASK, rf[i]);
    }
}

/*
 * rtw8852b_iqk on the current channel, both paths. The caller keeps TX
 * idle (rtw89 stops the scheduler here) and has set a channel.
 */
void
rtw_rfk_iqk(rtw_dev *d)
{
    u32 path;

    wait_rx_mode(d);
    iqk_init(d);
    doiqk(d, RF_PATH_A);
    doiqk(d, RF_PATH_B);

    d->phy.iqk_fail_mask = 0;
    for (path = 0; path < RTW_RF_PATHS; path++) {
        if (d->phy.iqk_lok_fail[path]) {
            d->phy.iqk_fail_mask |= BIT(4 * path + 0);
        }
        if (d->phy.iqk_txk_fail[path]) {
            d->phy.iqk_fail_mask |= BIT(4 * path + 1);
        }
        if (d->phy.iqk_rxk_fail[path]) {
            d->phy.iqk_fail_mask |= BIT(4 * path + 2);
        }
    }
    d->phy.iqk_runs++;
}

/*
 * Board A/B (2026-12-16): with this IQK the firmware's rate adaptation
 * settled at MCS12 instead of MCS15 and board TX lost a quarter, while
 * RX was unchanged. Until the TX side (TSSI, DPK, the power tables it
 * assumes) is ported, the TX result can be set aside: TX CFIR off and
 * the neutral TX IQC, the RX result kept.
 */
void
rtw_rfk_iqk_tx_neutral(rtw_dev *d)
{
    u32 path;

    for (path = 0; path < RTW_RF_PATHS; path++) {
        rtw_phy_wr32_mask(d, R_IQK_RES + (path << 8), B_IQK_RES_TXCFIR, 0x0);
        rtw_phy_wr32_mask(d, R_TXIQC + (path << 8), MASKDWORD, 0x40000000);
    }
    d->phy.iqk_tx_neutral = 1;
}

void
rtw_rfk_iqk_applied(rtw_dev *d)
{
    u32 path;

    for (path = 0; path < RTW_RF_PATHS; path++) {
        d->phy.iqk_app_res[path] = rtw_phy_rd32(d, R_IQK_RES + (path << 8));
        d->phy.iqk_app_txiqc[path] = rtw_phy_rd32(d, R_TXIQC + (path << 8));
        d->phy.iqk_app_rxiqc[path] = rtw_phy_rd32(d, R_RXIQC + (path << 8));
    }
}
