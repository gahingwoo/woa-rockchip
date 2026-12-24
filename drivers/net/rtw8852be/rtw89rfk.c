/*
 * rtw89rfk.c - the RF calibrations of Linux rtw89 for the RTL8852B, as
 * Linux has them: this file compiles rtw89/rtw8852b_rfk.c and its tables
 * (generated from the kernel source by tools/rtwregs/rtw89rfk.py, Realtek's
 * copyright, GPL-2.0 OR BSD-3-Clause) and adds what they call in the rest
 * of rtw89, for one link on one channel:
 *
 *   rtw89_rfk_parser        phy.c
 *   rtw89_rfk_chan_lookup   phy.c, with one channel in use
 *   rtw89_entity_get_conf   chan.c
 *   __rtw8852bx_get_thermal rtw8852b_common.c (for the DPK tracking)
 *   rtw8852b_rfk_init, rtw8852b_rfk_channel, rtw8852b_rfk_track of
 *   rtw8852b.c: the order the calibrations run in (rtw89b_init, rtw89b_run,
 *   rtw89b_track)
 *
 * Not here: the TSSI alignment (_tssi_alimentk), which sends packets with
 * the baseband's test transmitter of rtw8852b_common.c; rtw8852b_tssi runs
 * with hwtx_en false, as rtw89 itself does it during a scan.
 *
 * The driver reaches this through rtw89_bridge.h only (rtwrfk89.c).
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/* the kernel's code is not written for /W4 or -Wconversion; unused functions are reported at the file's end */
#if defined(_MSC_VER)
#pragma warning(disable : 4505 4514 4710 4711 4820)
#pragma warning(push, 0)
#pragma warning(disable : 4090 4242 4244 4245 4267 4100 4127 4189 4310 4389 4456 4457 4701 4702 4703 4706 6001 6011 6385 6386 28182)
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wconversion"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"
#pragma GCC diagnostic ignored "-Wunused-variable"
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Woverflow"
#pragma GCC diagnostic ignored "-Wpedantic"
#endif
#define RTW89_RFK_TABLES
#include "rtw89/rtw89_compat.h"
#include "rtw89/rtw8852b_rfk_table.c"
#include "rtw89/rtw8852b_rfk.c"
#if defined(_MSC_VER)
#pragma warning(pop)
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

/* the state fits what the driver keeps for it */
typedef char rtw89b_state_fits[sizeof(struct rtw89_dev) <= RTW89B_WORDS * 8u ? 1 : -1];

/* phy.c */
void
rtw89_rfk_parser(struct rtw89_dev *rtwdev, const struct rtw89_rfk_tbl *tbl)
{
    const struct rtw89_reg5_def *p = tbl->defs;
    const struct rtw89_reg5_def *end = tbl->defs + tbl->size;

    for (; p < end; p++) {
        switch (p->flag) {
        case RTW89_RFK_F_WRF:
            rtw89_write_rf(rtwdev, (enum rtw89_rf_path)p->path, p->addr, p->mask, p->data);
            break;
        case RTW89_RFK_F_WM:
            rtw89_phy_write32_mask(rtwdev, p->addr, p->mask, p->data);
            break;
        case RTW89_RFK_F_WS:
            rtw89_phy_write32_set(rtwdev, p->addr, p->mask);
            break;
        case RTW89_RFK_F_WC:
            rtw89_phy_write32_clr(rtwdev, p->addr, p->mask);
            break;
        case RTW89_RFK_F_DELAY:
            rtw89_udelay(rtwdev, p->data);
            break;
        default:
            break;
        }
    }
}

/* chan.c: one link */
void
rtw89_entity_get_conf(struct rtw89_dev *rtwdev, struct rtw89_entity_conf *conf)
{
    conf->chans[0] = &rtwdev->chan;
}

/*
 * phy.c: the table entry of this channel, or one no channel in use has.
 * The only channel in use is the target, so an entry that is not the
 * target's is free: the first.
 */
u8
rtw89_rfk_chan_lookup(struct rtw89_dev *rtwdev, const struct rtw89_rfk_chan_desc *desc, u8 desc_nr,
                      const struct rtw89_chan *target_chan)
{
    u8 i;

    (void)rtwdev;
    for (i = 0; i < desc_nr; i++) {
        if (desc[i].ch == target_chan->channel && (!desc[i].has_band || desc[i].band == target_chan->band_type) &&
            (!desc[i].has_bw || desc[i].bw == target_chan->band_width)) {
            return i;
        }
    }
    return 0;
}

void
rtw89_btc_ntfy_wl_rfk(struct rtw89_dev *rtwdev, u8 phy_map, enum btc_wl_rfk_type type, enum btc_wl_rfk_state state)
{
    rtw89b_coex(rtwdev->bridge, phy_map, (u32)type, (u32)state);
}

void
rtw89_chip_stop_sch_tx(struct rtw89_dev *rtwdev, u8 mac_idx, u32 *tx_en, enum rtw89_sch_tx_sel sel)
{
    (void)mac_idx;
    (void)sel;
    *tx_en = 0;
    rtw89b_sch_tx(rtwdev->bridge, 1, tx_en);
}

void
rtw89_chip_resume_sch_tx(struct rtw89_dev *rtwdev, u8 mac_idx, u32 tx_en)
{
    (void)mac_idx;
    rtw89b_sch_tx(rtwdev->bridge, 0, &tx_en);
}

/* rtw8852b_common.c, __rtw8852bx_get_thermal */
static u8
rtw89b_get_thermal(struct rtw89_dev *rtwdev, enum rtw89_rf_path rf_path)
{
    if (rtwdev->is_tssi_mode[rf_path]) {
        u32 addr = 0x1c10 + ((u32)rf_path << 13);

        return (u8)rtw89_phy_read32_mask(rtwdev, addr, 0x3F000000);
    }

    rtw89_write_rf(rtwdev, rf_path, RR_TM, RR_TM_TRI, 0x1);
    rtw89_write_rf(rtwdev, rf_path, RR_TM, RR_TM_TRI, 0x0);
    rtw89_write_rf(rtwdev, rf_path, RR_TM, RR_TM_TRI, 0x1);

    rtw89_fsleep(rtwdev, 200);

    return (u8)rtw89_read_rf(rtwdev, rf_path, RR_TM, RR_TM_VAL);
}

/* ------------------------------------------------------------ the bridge */

unsigned int
rtw89b_size(void)
{
    return (unsigned int)sizeof(struct rtw89_dev);
}

static void
set_chan(struct rtw89_dev *rtwdev, const rtw89b_chan *c)
{
    struct rtw89_chan *chan = &rtwdev->chan;

    memset(chan, 0, sizeof(*chan));
    chan->channel = c->channel;
    chan->primary_channel = c->primary;
    chan->band_type = (enum rtw89_band)c->band;
    chan->band_width = (enum rtw89_bandwidth)c->bw;
    chan->freq = c->freq;
    chan->subband_type = (enum rtw89_subband)c->subband;
    chan->pri_ch_idx = (enum rtw89_sc_offset)c->pri_ch_idx;
}

/* rtw8852b_rfk_init without the calibrations, and what rtw8852bx_read_efuse and read_phycap leave for them */
void
rtw89b_init(void *state, void *dev, const rtw89b_cfg *cfg)
{
    struct rtw89_dev *rtwdev = (struct rtw89_dev *)state;
    u8 i;

    memset(rtwdev, 0, sizeof(*rtwdev));
    rtwdev->bridge = dev;
    rtwdev->hal.cv = cfg->cv;
    rtwdev->fw.elm_info.txpwr_trk = &rtw89_8852b_trk_cfg;
    for (i = 0; i < RF_PATH_NUM_8852B; i++) {
        rtwdev->tssi.thermal[i] = cfg->thermal[i];
        memcpy(rtwdev->tssi.tssi_cck[i], cfg->tssi_cck[i], sizeof(cfg->tssi_cck[i]));
        memcpy(rtwdev->tssi.tssi_mcs[i], cfg->tssi_mcs[i], sizeof(cfg->tssi_mcs[i]));
        memcpy(rtwdev->tssi.tssi_trim[i], cfg->tssi_trim[i], sizeof(cfg->tssi_trim[i]));
    }
    rtw8852b_dpk_init(rtwdev);
}

/* rtw8852b_rfk_init (RCK, DACK), then rtw8852b_rfk_channel, each only when asked for */
void
rtw89b_run(void *state, unsigned int what, const rtw89b_chan *chan)
{
    struct rtw89_dev *rtwdev = (struct rtw89_dev *)state;

    set_chan(rtwdev, chan);
    if (what & RTW89B_RCK) {
        rtw8852b_rck(rtwdev);
    }
    if (what & RTW89B_DACK) {
        rtw8852b_dack(rtwdev, RTW89_CHANCTX_0);
    }
    if (what & (RTW89B_RX_DCK | RTW89B_IQK | RTW89B_TSSI | RTW89B_DPK)) {
        rtw8852b_mcc_get_ch_info(rtwdev, RTW89_PHY_0);
    }
    if (what & RTW89B_RX_DCK) {
        rtw8852b_rx_dck(rtwdev, RTW89_PHY_0, RTW89_CHANCTX_0);
    }
    if (what & RTW89B_IQK) {
        rtw8852b_iqk(rtwdev, RTW89_PHY_0, RTW89_CHANCTX_0);
    }
    if (what & RTW89B_TSSI) {
        rtw8852b_tssi(rtwdev, RTW89_PHY_0, false, RTW89_CHANCTX_0);
    }
    if (what & RTW89B_DPK) {
        rtw8852b_dpk(rtwdev, RTW89_PHY_0, RTW89_CHANCTX_0);
    }
}

/* rtw89_phy_stat_thermal_update and rtw8852b_rfk_track, every two seconds */
void
rtw89b_track(void *state, const rtw89b_chan *chan, unsigned char *thermal)
{
    struct rtw89_dev *rtwdev = (struct rtw89_dev *)state;
    u8 i, th;

    set_chan(rtwdev, chan);
    for (i = 0; i < RF_PATH_NUM_8852B; i++) {
        th = rtw89b_get_thermal(rtwdev, (enum rtw89_rf_path)i);
        ewma_thermal_add(&rtwdev->phystat.avg_thermal[i], th);
        thermal[i] = (u8)ewma_thermal_read(&rtwdev->phystat.avg_thermal[i]);
    }
    rtw8852b_dpk_track(rtwdev);
}

/* rtw8852b_rfk_band_changed. Without TSSI running there is nothing to move to the band */
void
rtw89b_band(void *state, const rtw89b_chan *chan)
{
    struct rtw89_dev *rtwdev = (struct rtw89_dev *)state;

    if (!rtwdev->is_tssi_mode[RF_PATH_A] && !rtwdev->is_tssi_mode[RF_PATH_B]) {
        return;
    }
    set_chan(rtwdev, chan);
    rtw8852b_tssi_scan(rtwdev, RTW89_PHY_0, &rtwdev->chan);
}

/*
 * rtw8852b_rfk_scan, the end of a scan. Its start (rtw8852b_wifi_scan_notify
 * with scan_start) only turns TSSI on when it is off, with the alignment
 * that is not here, so there is nothing to do for it.
 */
void
rtw89b_scan_end(void *state, const rtw89b_chan *chan)
{
    struct rtw89_dev *rtwdev = (struct rtw89_dev *)state;

    if (!rtwdev->is_tssi_mode[RF_PATH_A] && !rtwdev->is_tssi_mode[RF_PATH_B]) {
        return;
    }
    set_chan(rtwdev, chan);
    rtw8852b_wifi_scan_notify(rtwdev, false, RTW89_PHY_0, RTW89_CHANCTX_0);
}

void
rtw89b_result_get(void *state, rtw89b_result *r)
{
    struct rtw89_dev *rtwdev = (struct rtw89_dev *)state;
    const struct rtw89_iqk_info *iqk = &rtwdev->iqk;
    const struct rtw89_dack_info *dack = &rtwdev->dack;
    const struct rtw89_dpk_info *dpk = &rtwdev->dpk;
    u8 i, k;

    memset(r, 0, sizeof(*r));
    for (i = 0; i < RF_PATH_NUM_8852B; i++) {
        k = dpk->cur_idx[i];
        r->iqk_fail |= ((iqk->lok_fail[i] ? 1u : 0u) |
                        (iqk->iqk_tx_fail[0][i] ? 2u : 0u) | (iqk->iqk_rx_fail[0][i] ? 4u : 0u)) << (4 * i);
        r->dack_timeouts |= (dack->addck_timeout[i] ? 1u : 0u) << i;
        r->dack_timeouts |= (dack->msbk_timeout[i] ? 4u : 0u) << i;
        r->dack_timeouts |= (dack->dadck_timeout[i] ? 0x10u : 0u) << i;
        r->dpk_fail |= (dpk->bp[i][k].path_ok ? 0u : 1u) << i;
        r->dpk_txagc[i] = dpk->bp[i][k].txagc_dpk;
        r->dpk_gs[i] = dpk->bp[i][k].gs;
        r->tssi_mode[i] = rtwdev->is_tssi_mode[i] ? 1u : 0u;
    }
}
