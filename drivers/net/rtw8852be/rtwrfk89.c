/*
 * rtwrfk89.c - the driver's side of the RF calibrations taken from Linux
 * rtw89 as they are (rtw89rfk.c): register access for them, what the efuse
 * says about TSSI, the channel, and the three entries the driver calls.
 *
 *   rtw_rfk89_run    after a channel is set: the calibrations of What
 *                    (RTW89B_*, registry Rfk89), in rtw89's order
 *   rtw_rfk89_track  every two seconds while linked (RTW89B_DPK_TRK)
 *
 * rtwrfk.c and rtwiqk.c (RCK, DACK, RX DCK and IQK written again for this
 * driver) stay what runs by default; a bit of Rfk89 runs rtw89's own
 * function instead or in addition.
 *
 * Not done, and counted so that it shows: rtw89 tells its Bluetooth
 * coexistence when a calibration starts and ends (rfk89_coex), and stops
 * the TX scheduler around TSSI and DPK (rfk89_sch_tx). The driver calibrates
 * before it authenticates, when nothing is sent; with Bluetooth active a
 * calibration can be disturbed.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "rtwcore.h"

/* rtw8852b_common.h, struct rtw8852bx_efuse: the logical map */
#define EF_TSSI_A       0x210   /* struct rtw8852bx_tssi_offset: cck 6, bw40 5, reserved 7, 5 GHz 14 */
#define EF_TSSI_B       0x23A
#define EF_THERM_A      0x2D0
#define EF_THERM_B      0x2D1
#define EF_TSSI_5G_OFF  18
/* rtw8852bx_phycap_parsing_tssi: the physical map, eight bytes downwards from here */
#define PHYCAP_TSSI_TRIM_A  0x5D6
#define PHYCAP_TSSI_TRIM_B  0x5AB

unsigned int
rtw89b_phy_rd(void *dev, unsigned int addr, unsigned int mask)
{
    return rtw_phy_rd32_mask((rtw_dev *)dev, addr, mask);
}

void
rtw89b_phy_wr(void *dev, unsigned int addr, unsigned int mask, unsigned int data)
{
    rtw_phy_wr32_mask((rtw_dev *)dev, addr, mask, data);
}

unsigned int
rtw89b_rf_rd(void *dev, unsigned int path, unsigned int addr, unsigned int mask)
{
    return rtw_read_rf((rtw_dev *)dev, path, addr, mask);
}

void
rtw89b_rf_wr(void *dev, unsigned int path, unsigned int addr, unsigned int mask, unsigned int data)
{
    rtw_write_rf((rtw_dev *)dev, path, addr, mask, data);
}

void
rtw89b_mac_wr32(void *dev, unsigned int addr, unsigned int data)
{
    rtw_wr32((rtw_dev *)dev, addr, data);
}

void
rtw89b_delay(void *dev, unsigned int us)
{
    rtw_delay((rtw_dev *)dev, us);
}

void
rtw89b_coex(void *dev, unsigned int phy_map, unsigned int type, unsigned int state)
{
    (void)phy_map;
    (void)type;
    (void)state;
    ((rtw_dev *)dev)->phy.rfk89_coex++;
}

void
rtw89b_sch_tx(void *dev, int stop, unsigned int *tx_en)
{
    (void)tx_en;
    ((rtw_dev *)dev)->phy.rfk89_sch_tx += stop ? 1u : 0u;
}

static void
rfk89_chan(const rtw_dev *d, rtw89b_chan *c)
{
    const rtw_chan *ch = &d->phy.chan;

    c->channel = ch->center;
    c->primary = ch->channel;
    c->band = ch->band;
    c->bw = ch->bw;
    c->subband = ch->subband;
    c->pri_ch_idx = ch->pri_idx;
    c->freq = ch->band == RTW89_BAND_2G ? (ch->center == 14 ? 2484u : 2407u + 5u * ch->center) : 5000u + 5u * ch->center;
}

/* rtw8852bx_efuse_parsing_tssi and rtw8852bx_phycap_parsing_tssi */
void
rtw_rfk89_cfg(const rtw_dev *d, rtw89b_cfg *cfg)
{
    static const u32 ef[2] = { EF_TSSI_A, EF_TSSI_B }, trim[2] = { PHYCAP_TSSI_TRIM_A, PHYCAP_TSSI_TRIM_B };
    u32 i, j;
    int pg = 0;

    for (i = 0; i < sizeof(*cfg); i++) {
        ((u8 *)cfg)[i] = 0;
    }
    cfg->cv = d->cv;
    cfg->thermal[0] = cfg->thermal[1] = 0xFF;
    if (d->efuse_log != 0) {
        cfg->thermal[0] = d->efuse_log[EF_THERM_A];
        cfg->thermal[1] = d->efuse_log[EF_THERM_B];
        for (i = 0; i < 2; i++) {
            for (j = 0; j < 6; j++) {
                cfg->tssi_cck[i][j] = (signed char)d->efuse_log[ef[i] + j];
            }
            for (j = 0; j < 5; j++) {
                cfg->tssi_mcs[i][j] = (signed char)d->efuse_log[ef[i] + 6 + j];
            }
            for (j = 0; j < 14; j++) {
                cfg->tssi_mcs[i][5 + j] = (signed char)d->efuse_log[ef[i] + EF_TSSI_5G_OFF + j];
            }
        }
    }
    if (d->efuse_phy != 0) {
        for (i = 0; i < 2; i++) {
            for (j = 0; j < 8; j++) {
                cfg->tssi_trim[i][j] = (signed char)d->efuse_phy[trim[i] - j];
                pg |= d->efuse_phy[trim[i] - j] != 0xFF;
            }
        }
    }
    if (!pg) {
        for (i = 0; i < 2; i++) {
            for (j = 0; j < 8; j++) {
                cfg->tssi_trim[i][j] = 0;
            }
        }
    }
}

/* rtw8852b_rfk_init without RCK and DACK: the state, and the predistortion's back-off */
void
rtw_rfk89_setup(rtw_dev *d)
{
    rtw89b_cfg cfg;

    if (!d->phy.rfk89_ready) {
        rtw_rfk89_cfg(d, &cfg);
        rtw89b_init(d->phy.rfk89, d, &cfg);
        d->phy.rfk89_ready = 1;
    }
}

/* a device that was powered off starts over (the DPK results are in the chip) */
void
rtw_rfk89_reset(rtw_dev *d)
{
    d->phy.rfk89_ready = 0;
}

void
rtw_rfk89_run(rtw_dev *d, u32 what)
{
    rtw89b_chan c;

    what &= RTW89B_ALL & ~RTW89B_DPK_TRK;
    if (what == 0 || d->phy.chan.channel == 0) {
        return;
    }
    rtw_rfk89_setup(d);
    rfk89_chan(d, &c);
    rtw89b_run(d->phy.rfk89, what, &c);
    rtw89b_result_get(d->phy.rfk89, &d->phy.rfk89_res);
    d->phy.rfk89_runs++;
    d->phy.rfk89_last = what;
}

/* the radio is on another band than before (a scan): TSSI, if it runs, for that band */
void
rtw_rfk89_band(rtw_dev *d)
{
    rtw89b_chan c;

    if (!d->phy.rfk89_ready || d->phy.chan.channel == 0 ||
        (d->phy.rfk89_res.tssi_mode[0] == 0 && d->phy.rfk89_res.tssi_mode[1] == 0)) {
        return;
    }
    rfk89_chan(d, &c);
    rtw89b_band(d->phy.rfk89, &c);
    d->phy.rfk89_bands++;
}

/* a scan ended: TSSI, if it runs, takes up its tracking again */
void
rtw_rfk89_scan_end(rtw_dev *d)
{
    rtw89b_chan c;

    if (!d->phy.rfk89_ready || d->phy.chan.channel == 0 ||
        (d->phy.rfk89_res.tssi_mode[0] == 0 && d->phy.rfk89_res.tssi_mode[1] == 0)) {
        return;
    }
    rfk89_chan(d, &c);
    rtw89b_scan_end(d->phy.rfk89, &c);
}

void
rtw_rfk89_track(rtw_dev *d)
{
    rtw89b_chan c;

    if (!d->phy.rfk89_ready || d->phy.chan.channel == 0) {
        return;     /* nothing was calibrated, so there is nothing to follow */
    }
    rfk89_chan(d, &c);
    rtw89b_track(d->phy.rfk89, &c, d->phy.rfk89_thermal);
    rtw89b_result_get(d->phy.rfk89, &d->phy.rfk89_res);
    d->phy.rfk89_tracks++;
}
