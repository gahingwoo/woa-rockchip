/*
 * rtwphy.c - W3: BB and RF init from the firmware elements, Wi-Fi-only
 * coex, channel setting (20, 40 and 80 MHz) and the scan RX filter for the RTL8852B.
 *
 * Ported from Linux rtw89 (drivers/net/wireless/realtek/rtw89):
 *   phy.c             rtw89_phy_sel_headline, rtw89_phy_init_reg,
 *                     rtw89_phy_config_bb_reg, rtw89_phy_config_rf_reg_v1,
 *                     rtw89_phy_config_bb_gain_ax, rtw89_phy_config_rf_reg_fw,
 *                     rtw89_phy_read_rf_v1, rtw89_phy_write_rf_v1,
 *                     rtw89_phy_preinit_rf_nctl_ax, rtw89_phy_init_rf_nctl,
 *                     rtw89_encode_chan_idx
 *   chan.c            rtw89_get_subband_type
 *   rtw8852b.c        rtw8852b_bb_reset, rtw8852b_bb_reset_en,
 *                     rtw8852b_set_channel_help, rtw8852b_adc_en,
 *                     rtw8852b_tssi_cont_en
 *   rtw8852b_common.c __rtw8852bx_set_channel_mac, __rtw8852bx_set_channel_bb
 *                     (ctrl_sco_cck, ctrl_ch, set_gain_error,
 *                     set_rxsc_rpl_comp, ctrl_bw, ctrl_cck_en, 5m_mask,
 *                     bb_reset_all), __rtw8852bx_bb_sethw,
 *                     __rtw8852bx_bb_cfg_txrx_path, __rtw8852bx_btc_init_cfg
 *   rtw8852b_rfk.c    rtw8852b_set_channel_rf (_ctrl_ch, _ctrl_bw,
 *                     _rxbb_bw, _set_s0_arfc18, _lck_check)
 *   mac.c             rtw89_mac_coex_init, rtw89_mac_cfg_gnt,
 *                     rtw89_mac_cfg_ctrl_path, rtw89_mac_write_lte,
 *                     rtw89_mac_read_lte, rtw89_mac_cfg_ppdu_status_ax,
 *                     rtw89_mac_set_rx_fltr
 *   mac80211.c        rtw89_ops_configure_filter (the scan filter)
 * rtw89 is Copyright(c) 2019-2022 Realtek Corporation,
 * GPL-2.0 OR BSD-3-Clause.
 *
 * Left out on purpose (TX only, or later): TX power (units, by-rate,
 * limits, TSSI), DPK (IQK is in rtwiqk.c), efuse gain offsets (they only move the RSSI
 * by a few dB), the per-MACID power table, DIG and the other tracking.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "rtwcore.h"
#include "rtw89_reg_ax.h"
#include "rtw89_reg_phy.h"

/* firmware element ids (enum rtw89_fw_element_id) */
#define ELM_BB_REG          2
#define ELM_BB_GAIN         3
#define ELM_RADIO_A         4
#define ELM_RADIO_B         5
#define ELM_RF_NCTL         8

/* phy.h: table headlines and conditions */
#define PHY_HEADLINE_VALID  0xFu
#define PHY_COND_BRANCH_IF  0x8u
#define PHY_COND_BRANCH_ELIF 0x9u
#define PHY_COND_BRANCH_ELSE 0xAu
#define PHY_COND_BRANCH_END 0xBu
#define PHY_COND_CHECK      0x4u
#define PHY_COND_DONT_CARE  0xFFu

#define get_phy_headline(a) ((a) >> 28)
#define get_phy_cond(a)     ((a) >> 28)
#define get_phy_target(a)   ((a) & 0x0FFFFFFFu)
#define get_phy_cond_rfe(a) (((a) >> 16) & 0xFFu)
#define get_phy_cond_cv(a)  ((a) & 0xFFu)
#define get_phy_compare(rfe, cv) ((((u32)(rfe)) << 16) | (u32)(cv))

/* rtw8852b_chip_info.rf_base_addr */
static const u32 rtw_rf_base[RTW_RF_PATHS] = { 0xE000, 0xF000 };

/* H2C_CAT_OUTSRC, H2C_CL_OUTSRC_RF_REG_A/B, RTW89_H2C_RF_PAGE_SIZE */
#define H2C_CAT_OUTSRC          0x2
#define H2C_CL_OUTSRC_RF_REG_A  0x8
#define H2C_CL_OUTSRC_RF_REG_B  0x9
#define RTW_RF_H2C_PAGE         500u

const u8 rtw_scan_channels[] = {
    1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13,
    36, 40, 44, 48, 52, 56, 60, 64,
    100, 104, 108, 112, 116, 120, 124, 128, 132, 136, 140, 144,
    149, 153, 157, 161, 165,
};
const u32 rtw_scan_channel_count = (u32)(sizeof(rtw_scan_channels) / sizeof(rtw_scan_channels[0]));

/* --------------------------------------------------------- channel math */

int
rtw_chan_make(u8 channel, rtw_chan *c)
{
    c->channel = channel;
    c->center = channel;
    c->bw = RTW_BW_20;
    c->pri_idx = 0;
    if (channel >= 1 && channel <= 13) {
        c->band = RTW89_BAND_2G;
        c->subband = RTW89_CH_2G;
        c->freq = (u16)(2407 + 5 * channel);
    } else if (channel == 14) {
        c->band = RTW89_BAND_2G;
        c->subband = RTW89_CH_2G;
        c->freq = 2484;
    } else if ((channel >= 36 && channel <= 144 && channel % 4 == 0) || (channel >= 149 && channel <= 177 && channel % 4 == 1)) {
        c->band = RTW89_BAND_5G;
        c->freq = (u16)(5000 + 5 * channel);
        /* rtw89_get_subband_type: 36..64, 100..144, 149..177 (anything else: band 1) */
        if (channel >= 100 && channel <= 144) {
            c->subband = RTW89_CH_5G_BAND_3;
        } else if (channel >= 149) {
            c->subband = RTW89_CH_5G_BAND_4;
        } else {
            c->subband = RTW89_CH_5G_BAND_1;
        }
    } else {
        c->band = 0;
        c->subband = 0;
        c->gain_band = 0;
        c->freq = 0;
        return RTW_EINVAL;
    }
    /* rtw89_subband_to_bb_gain_band: 2G 0, 5G L/M/H 1/2/3 */
    switch (c->subband) {
    case RTW89_CH_5G_BAND_1: c->gain_band = 1; break;
    case RTW89_CH_5G_BAND_3: c->gain_band = 2; break;
    case RTW89_CH_5G_BAND_4: c->gain_band = 3; break;
    default: c->gain_band = 0; break;
    }
    return RTW_OK;
}

/*
 * rtw89_chan_create for 40 and 80 MHz: the blocks of 802.11 (36..64,
 * 100..144, 149..161 in groups of 2 and 4 channels) and
 * rtw89_get_primary_chan_idx.
 */
int
rtw_chan_make_bw(u8 channel, u8 bw, rtw_chan *c)
{
    u32 base, k;

    if (rtw_chan_make(channel, c) != RTW_OK) {
        return RTW_EINVAL;
    }
    if (bw == RTW_BW_20) {
        return RTW_OK;
    }
    if (c->band != RTW89_BAND_5G || bw > RTW_BW_80 || channel > 161 || (channel > 64 && channel < 100)) {
        return RTW_EINVAL;
    }
    base = channel >= 149 ? 149u : channel >= 100 ? 100u : 36u;
    k = (channel - base) / 4u;
    c->bw = bw;
    if (bw == RTW_BW_40) {
        c->center = (u8)((k & 1u) ? channel - 2u : channel + 2u);
        c->pri_idx = (k & 1u) ? 1 : 2;      /* RTW89_SC_20_UPPER, _LOWER */
    } else {
        static const u8 idx[4] = { 4, 2, 1, 3 };    /* LOWEST, LOWER, UPPER, UPMOST */

        c->center = (u8)(channel + 6u - 4u * (k & 3u));
        c->pri_idx = idx[k & 3u];
    }
    return RTW_OK;
}

/* rtw89_ch_base_table and rtw89_encode_chan_idx */
u8
rtw_encode_chan_idx(u8 central_ch, u8 band)
{
    static const u8 base[6] = { 1, 0xFF, 36, 100, 132, 149 };
    int idx;

    if (band == RTW89_BAND_2G) {
        return (u8)((0u << 4) | (central_ch & 0xFu));
    }
    for (idx = 5; idx >= 2; idx--) {
        if (central_ch >= base[idx]) {
            break;
        }
    }
    if (idx < 2) {
        return 0;
    }
    return (u8)(((u32)idx << 4) | ((u32)((central_ch - base[idx]) >> 1) & 0xFu));
}

/* rtw8852bx_sco_mapping */
u8
rtw_sco_mapping(u8 c)
{
    if (c == 1) return 109;
    if (c >= 2 && c <= 6) return 108;
    if (c >= 7 && c <= 10) return 107;
    if (c >= 11 && c <= 14) return 106;
    if (c == 36 || c == 38) return 51;
    if (c >= 40 && c <= 58) return 50;
    if (c >= 60 && c <= 64) return 49;
    if (c == 100 || c == 102) return 48;
    if (c >= 104 && c <= 126) return 47;
    if (c >= 128 && c <= 151) return 46;
    if (c >= 153 && c <= 177) return 45;
    return 0;
}

/* ------------------------------------------------------ element tables */

#define ELM_ALIGN       16u
#define ELM_HDR_SIZE    32u     /* rtw89_fw_element_hdr up to and with the 8 private bytes */

/*
 * The first element Id with aid 0 (rtw89_build_phy_tbl_from_elm ignores
 * an aid that does not match and keeps the first one it accepts).
 */
static int
find_element(rtw_dev *d, u32 id, rtw_phy_tbl *t)
{
    const u8 *f = d->fw_file;
    u32 len = d->fw_file_len, n, i, end, off;

    t->regs = 0;
    t->n = 0;
    if (f == 0 || len < 16 || f[0] != 0xFF) {
        return RTW_ENOENT;
    }
    n = f[1];
    end = 16u + n * 16u;
    if (end > len) {
        return RTW_EINVAL;
    }
    for (i = 0; i < n; i++) {
        u32 shift = rtw_get_le32(f + 16 + i * 16 + 4), size = rtw_get_le32(f + 16 + i * 16 + 8);

        if (shift > len || size > len - shift) {
            return RTW_EINVAL;
        }
        if (shift + size > end) {
            end = shift + size;
        }
    }
    off = (end + ELM_ALIGN - 1) & ~(ELM_ALIGN - 1);
    while (off < len && len - off >= ELM_HDR_SIZE) {
        u32 eid = rtw_get_le32(f + off), size = rtw_get_le32(f + off + 4);
        u32 aid = rtw_get_le16(f + off + 12);

        if (size > len - off - ELM_HDR_SIZE) {
            return RTW_EINVAL;
        }
        if (eid == id && aid == 0) {
            t->regs = f + off + ELM_HDR_SIZE;
            t->n = size / 8u;
            return t->n ? RTW_OK : RTW_ENOENT;
        }
        off += ELM_HDR_SIZE + size;
        off = (off + ELM_ALIGN - 1) & ~(ELM_ALIGN - 1);
        if (off < ELM_HDR_SIZE) {
            break;
        }
    }
    return RTW_ENOENT;
}

int
rtw_phy_find_tables(rtw_dev *d)
{
    rtw_phy_state *p = &d->phy;
    int ret;

    p->tables_ok = 0;
    ret = find_element(d, ELM_BB_REG, &p->bb);
    if (!ret) {
        ret = find_element(d, ELM_RADIO_A, &p->radio[RF_PATH_A]);
    }
    if (!ret) {
        ret = find_element(d, ELM_RADIO_B, &p->radio[RF_PATH_B]);
    }
    if (!ret) {
        ret = find_element(d, ELM_RF_NCTL, &p->nctl);
    }
    if (ret) {
        rtw_err(d, "firmware file lacks a BB/RF/NCTL table element (%d)", ret);
        return ret;
    }
    /* the gain table is optional in rtw89 (chip->bb_gain_table is the fallback) */
    (void)find_element(d, ELM_BB_GAIN, &p->bb_gain);
    p->tables_ok = 1;
    return RTW_OK;
}

RTW_INLINE u32 tbl_addr(const rtw_phy_tbl *t, u32 i) { return rtw_get_le32(t->regs + i * 8u); }
RTW_INLINE u32 tbl_data(const rtw_phy_tbl *t, u32 i) { return rtw_get_le32(t->regs + i * 8u + 4u); }

/* rtw89_phy_sel_headline */
static int
sel_headline(const rtw_phy_tbl *t, u32 *size, u32 *idx, u8 rfe, u8 cv)
{
    u32 i, compare, cv_max = 0;
    int matched = 0;

    for (i = 0; i < t->n; i++) {
        if (get_phy_headline(tbl_addr(t, i)) != PHY_HEADLINE_VALID) {
            break;
        }
    }
    *size = i;
    *idx = 0;
    if (*size == 0) {
        return RTW_OK;
    }
    compare = get_phy_compare(rfe, cv);
    for (i = 0; i < *size; i++) {
        if (get_phy_target(tbl_addr(t, i)) == compare) {
            *idx = i;
            return RTW_OK;
        }
    }
    compare = get_phy_compare(rfe, PHY_COND_DONT_CARE);
    for (i = 0; i < *size; i++) {
        if (get_phy_target(tbl_addr(t, i)) == compare) {
            *idx = i;
            return RTW_OK;
        }
    }
    for (i = 0; i < *size; i++) {
        u32 a = tbl_addr(t, i);

        if (get_phy_cond_rfe(a) == rfe && get_phy_cond_cv(a) >= cv_max) {
            cv_max = get_phy_cond_cv(a);
            *idx = i;
            matched = 1;
        }
    }
    if (matched) {
        return RTW_OK;
    }
    for (i = 0; i < *size; i++) {
        u32 a = tbl_addr(t, i);

        if (get_phy_cond_rfe(a) == PHY_COND_DONT_CARE && get_phy_cond_cv(a) >= cv_max) {
            cv_max = get_phy_cond_cv(a);
            *idx = i;
            matched = 1;
        }
    }
    return matched ? RTW_OK : RTW_EINVAL;
}

int
rtw_phy_walk(rtw_dev *d, const rtw_phy_tbl *t, u8 rfe, u8 cv, rtw_phy_reg_fn fn, void *ctx)
{
    u32 i, hsize = 0, hidx = 0, target = 0, cfg_target;
    int matched = 1, found = 0, ret;

    if (t->regs == 0 || t->n == 0) {
        return RTW_ENOENT;
    }
    ret = sel_headline(t, &hsize, &hidx, rfe, cv);
    if (ret) {
        rtw_err(d, "invalid PHY package: rfe %u cv %u", rfe, cv);
        return ret;
    }
    cfg_target = get_phy_target(tbl_addr(t, hidx));
    for (i = hsize; i < t->n; i++) {
        u32 a = tbl_addr(t, i);

        switch (get_phy_cond(a)) {
        case PHY_COND_BRANCH_IF:
        case PHY_COND_BRANCH_ELIF:
            target = get_phy_target(a);
            break;
        case PHY_COND_BRANCH_ELSE:
            matched = 0;
            if (!found) {
                rtw_err(d, "failed to load CR %x/%x", a, tbl_data(t, i));
                return RTW_EFAULT;
            }
            break;
        case PHY_COND_BRANCH_END:
            matched = 1;
            found = 0;
            break;
        case PHY_COND_CHECK:
            if (found) {
                matched = 0;
                break;
            }
            if (target == cfg_target) {
                matched = 1;
                found = 1;
            } else {
                matched = 0;
                found = 0;
            }
            break;
        default:
            if (matched) {
                fn(d, a, tbl_data(t, i), ctx);
            }
            break;
        }
    }
    return RTW_OK;
}

/* ------------------------------------------------------------- RF access */

static int
swsi_idle(rtw_dev *d)
{
    u32 v;
    int ret;

    RTW_POLL(ret, d, v, rtw_phy_rd32(d, R_SWSI_V1) & (B_SWSI_W_BUSY_V1 | B_SWSI_R_BUSY_V1), v == 0, 1, 30);
    if (ret) {
        d->phy.swsi_timeouts++;
    }
    return ret;
}

/* rtw89_phy_read_rf_v1: direct (ADSEL) or through the serial interface */
u32
rtw_read_rf(rtw_dev *d, u32 path, u32 addr, u32 mask)
{
    u32 v;
    int ret;

    if (path >= RTW_RF_PATHS) {
        return INV_RF_DATA;
    }
    mask &= RFREG_MASK;
    if (addr & RTW89_RF_ADDR_ADSEL_MASK) {
        return rtw_phy_rd32_mask(d, rtw_rf_base[path] + ((addr & 0xFFu) << 2), mask);
    }
    if (swsi_idle(d)) {
        return INV_RF_DATA;
    }
    rtw_phy_wr32_mask(d, R_SWSI_READ_ADDR_V1, B_SWSI_READ_ADDR_V1,
                      FIELD_PREP32(B_SWSI_READ_ADDR_PATH_V1, path) | FIELD_PREP32(B_SWSI_READ_ADDR_ADDR_V1, addr));
    rtw_delay(d, 2);
    RTW_POLL(ret, d, v, rtw_phy_rd32_mask(d, R_SWSI_V1, B_SWSI_R_DATA_DONE_V1), v != 0, 1, 30);
    if (ret) {
        d->phy.swsi_timeouts++;
        return INV_RF_DATA;
    }
    return rtw_phy_rd32_mask(d, R_SWSI_V1, mask);
}

/* rtw89_phy_write_rf_v1 */
void
rtw_write_rf(rtw_dev *d, u32 path, u32 addr, u32 mask, u32 data)
{
    u32 en = 0;

    if (path >= RTW_RF_PATHS) {
        return;
    }
    mask &= RFREG_MASK;
    if (addr & RTW89_RF_ADDR_ADSEL_MASK) {
        rtw_phy_wr32_mask(d, rtw_rf_base[path] + ((addr & 0xFFu) << 2), mask, data);
        rtw_delay(d, 1);
        return;
    }
    if (swsi_idle(d)) {
        return;
    }
    data &= RFREG_MASK;
    if (mask != RFREG_MASK) {
        en = 1;
        rtw_phy_wr32_mask(d, R_SWSI_BIT_MASK_V1, RFREG_MASK, mask);
        data = (data << rtw_ffs(mask)) & RFREG_MASK;
    }
    rtw_phy_wr32(d, R_SWSI_DATA_V1, FIELD_PREP32(B_SWSI_DATA_BIT_MASK_EN_V1, en) |
                                    FIELD_PREP32(B_SWSI_DATA_PATH_V1, path) |
                                    FIELD_PREP32(B_SWSI_DATA_ADDR_V1, addr) |
                                    FIELD_PREP32(B_SWSI_DATA_VAL_V1, data));
}

/* --------------------------------------------------------- table config */

/* flow-control entries: 0xfe 50 ms, 0xfd 5 ms, 0xfc 1 ms, 0xfb 50 us, 0xfa 5 us, 0xf9 1 us */
static int
flow_delay(rtw_dev *d, u32 addr)
{
    switch (addr) {
    case 0xFE: rtw_delay(d, 50000); return 1;
    case 0xFD: rtw_delay(d, 5000); return 1;
    case 0xFC: rtw_delay(d, 1000); return 1;
    case 0xFB: rtw_delay(d, 50); return 1;
    case 0xFA: rtw_delay(d, 5); return 1;
    case 0xF9: rtw_delay(d, 1); return 1;
    default: return 0;
    }
}

/* rtw89_phy_config_bb_reg (PHY 0 only: no DBCC) */
static void
cfg_bb_reg(rtw_dev *d, u32 addr, u32 data, void *ctx)
{
    u32 *count = (u32 *)ctx;

    if (flow_delay(d, addr) || data == BYPASS_CR_DATA) {
        return;
    }
    rtw_phy_wr32(d, addr, data);
    (*count)++;
}

/* rtw89_phy_config_bb_gain_ax: addr = {type or rxsc:4/bw:4, path, gain band, cfg type} */
static void
cfg_bb_gain(rtw_dev *d, u32 addr, u32 data, void *ctx)
{
    rtw_phy_state *p = &d->phy;
    u32 type = addr & 0xFFu, rxsc = addr & 0xFu, bw = (addr >> 4) & 0xFu;
    u32 path = (addr >> 8) & 0xFFu, gband = (addr >> 16) & 0xFFu, cfg = addr >> 24, i;

    (void)ctx;
    if (gband >= RTW_GAIN_BANDS || path >= RTW_RF_PATHS || (addr >= 0xF9 && addr <= 0xFE)) {
        return;     /* 6 GHz bands, or flow control rtw89 warns about */
    }
    p->bb_gain_entries++;
    switch (cfg) {
    case 0:     /* rtw89_phy_cfg_bb_gain_error */
        if (type == 0) {
            for (i = 0; i < 4; i++, data >>= 8) p->lna_gain[gband][path][i] = (s8)(data & 0xFF);
        } else if (type == 1) {
            for (i = 4; i < 7; i++, data >>= 8) p->lna_gain[gband][path][i] = (s8)(data & 0xFF);
        } else if (type == 2) {
            for (i = 0; i < 2; i++, data >>= 8) p->tia_gain[gband][path][i] = (s8)(data & 0xFF);
        }
        break;
    case 1:     /* rtw89_phy_cfg_bb_rpl_ofst, RTW89_CHANNEL_WIDTH_20/40/80 = 0/1/2 */
        if (bw == 0) {
            p->rpl_ofst_20[gband][path] = (s8)(data & 0xFF);
        } else if (bw == 1) {
            if (rxsc == 0) {
                p->rpl_ofst_40[gband][path][0] = (s8)(data & 0xFF);
            } else if (rxsc == 1) {
                for (i = 0; i < 2; i++, data >>= 8) p->rpl_ofst_40[gband][path][1 + i] = (s8)(data & 0xFF);
            }
        } else if (bw == 2) {
            if (rxsc == 0) {
                p->rpl_ofst_80[gband][path][0] = (s8)(data & 0xFF);
            } else if (rxsc == 1) {
                for (i = 0; i < 4; i++, data >>= 8) p->rpl_ofst_80[gband][path][1 + i] = (s8)(data & 0xFF);
            } else if (rxsc == 9) {
                for (i = 0; i < 2; i++, data >>= 8) p->rpl_ofst_80[gband][path][9 + i] = (s8)(data & 0xFF);
            }
        }
        break;
    default:    /* 2 bypass and 3 op1db gains: used by DIG and the BT paths, not ported */
        break;
    }
}

typedef struct rf_cfg_ctx {
    u32 path;
    u32 writes;
} rf_cfg_ctx;

/* rtw89_phy_config_rf_reg_v1 + rtw89_phy_cofig_rf_reg_store */
static void
cfg_rf_reg(rtw_dev *d, u32 addr, u32 data, void *c)
{
    rf_cfg_ctx *ctx = (rf_cfg_ctx *)c;
    rtw_phy_state *p = &d->phy;

    if (addr == 0xFE) {
        rtw_delay(d, 50000);
        return;
    }
    rtw_write_rf(d, ctx->path, addr, RFREG_MASK, data);
    ctx->writes++;
    if (addr < 0x100) {
        return;
    }
    if (p->rf_h2c_n >= RTW_RF_H2C_MAX) {
        p->rf_h2c_dropped++;
        return;
    }
    rtw_put_le32(p->rf_h2c_buf + p->rf_h2c_n * 4u, (addr << 20) | data);
    p->rf_h2c_n++;
}

/* rtw89_phy_config_rf_reg_fw: pages of 500 words, func = page */
static int
send_rf_h2c(rtw_dev *d, u32 path)
{
    rtw_phy_state *p = &d->phy;
    u32 page, remain = p->rf_h2c_n, len;
    int ret = RTW_OK;

    for (page = 0; page < 3 && remain; page++, remain -= len) {
        len = remain > RTW_RF_H2C_PAGE ? RTW_RF_H2C_PAGE : remain;
        ret = rtw_fw_h2c(d, H2C_CAT_OUTSRC, path == RF_PATH_A ? H2C_CL_OUTSRC_RF_REG_A : H2C_CL_OUTSRC_RF_REG_B,
                         (u8)page, 0, 0, p->rf_h2c_buf + page * RTW_RF_H2C_PAGE * 4u, len * 4u);
        if (ret) {
            break;
        }
        p->rf_h2c[path] += len;
    }
    p->rf_h2c_n = 0;
    return ret;
}

/* rtw8852b_bb_reset: __rtw8852bx_bb_reset_all with the TSSI parts held */
static void
bb_reset_all(rtw_dev *d)
{
    rtw_phy_wr32_mask(d, R_S0_HW_SI_DIS, B_S0_HW_SI_DIS_W_R_TRIG, 0x7);
    rtw_phy_wr32_mask(d, R_S1_HW_SI_DIS, B_S1_HW_SI_DIS_W_R_TRIG, 0x7);
    rtw_delay(d, 1);
    rtw_phy_wr32_mask(d, R_RSTB_ASYNC, B_RSTB_ASYNC_ALL, 1);
    rtw_phy_wr32_mask(d, R_RSTB_ASYNC, B_RSTB_ASYNC_ALL, 0);
    rtw_phy_wr32_mask(d, R_S0_HW_SI_DIS, B_S0_HW_SI_DIS_W_R_TRIG, 0x0);
    rtw_phy_wr32_mask(d, R_S1_HW_SI_DIS, B_S1_HW_SI_DIS_W_R_TRIG, 0x0);
    rtw_phy_wr32_mask(d, R_RSTB_ASYNC, B_RSTB_ASYNC_ALL, 1);
}

static void
bb_reset(rtw_dev *d)
{
    rtw_phy_set32(d, R_P0_TXPW_RSTB, B_P0_TXPW_RSTB_MANON);
    rtw_phy_set32(d, R_P0_TSSI_TRK, B_P0_TSSI_TRK_EN);
    rtw_phy_set32(d, R_P1_TXPW_RSTB, B_P1_TXPW_RSTB_MANON);
    rtw_phy_set32(d, R_P1_TSSI_TRK, B_P1_TSSI_TRK_EN);
    bb_reset_all(d);
    rtw_phy_clr32(d, R_P0_TXPW_RSTB, B_P0_TXPW_RSTB_MANON);
    rtw_phy_clr32(d, R_P0_TSSI_TRK, B_P0_TSSI_TRK_EN);
    rtw_phy_clr32(d, R_P1_TXPW_RSTB, B_P1_TXPW_RSTB_MANON);
    rtw_phy_clr32(d, R_P1_TSSI_TRK, B_P1_TSSI_TRK_EN);
}

/* rtw89_phy_nctl_poll */
static u32
nctl_poll(rtw_dev *d)
{
    rtw_phy_wr32(d, 0x8080, 0x4);
    rtw_delay(d, 1);
    return rtw_phy_rd32(d, 0x8080);
}

/* rtw89_phy_preinit_rf_nctl_ax + rtw89_phy_init_rf_nctl */
static int
init_rf_nctl(rtw_dev *d)
{
    u32 v;
    int ret;

    rtw_phy_set32(d, R_IOQ_IQK_DPK, 0x3);
    rtw_phy_set32(d, R_GNT_BT_WGT_EN, 0x1);
    rtw_phy_set32(d, R_P0_PATH_RST, 0x8000000);
    rtw_phy_set32(d, R_P1_PATH_RST, 0x8000000);
    rtw_phy_set32(d, R_IOQ_IQK_DPK, 0x2);
    rtw_phy_wr32(d, R_NCTL_CFG, 0x8);
    RTW_POLL(ret, d, v, nctl_poll(d), v == 0x4, 10, 1000);
    d->phy.nctl_ok = ret == RTW_OK;
    if (ret) {
        rtw_err(d, "failed to poll nctl block");
    }
    return rtw_phy_walk(d, &d->phy.nctl, d->rfe_type, d->cv, cfg_bb_reg, &d->phy.nctl_writes);
}

/* -------------------------------------------------------------- coex */

/* rtw89_mac_write_lte / rtw89_mac_read_lte */
static int
lte_ready(rtw_dev *d)
{
    u8 v;
    int ret;

    RTW_POLL(ret, d, v, rtw_rd8(d, R_AX_LTE_CTRL + 3), (v & BIT(5)) != 0, 50, 50000);
    if (ret) {
        rtw_err(d, "lte not ready");
    }
    return ret;
}

static int
write_lte(rtw_dev *d, u32 off, u32 val)
{
    int ret = lte_ready(d);

    rtw_wr32(d, R_AX_LTE_WDATA, val);
    rtw_wr32(d, R_AX_LTE_CTRL, 0xC00F0000u | off);
    return ret;
}

static int
read_lte(rtw_dev *d, u32 off, u32 *val)
{
    int ret = lte_ready(d);

    rtw_wr32(d, R_AX_LTE_CTRL, 0x800F0000u | off);
    *val = rtw_rd32(d, R_AX_LTE_RDATA);
    return ret;
}

/* rtw8852bx_set_trx_mask */
static void
set_trx_mask(rtw_dev *d, u32 path, u32 group, u32 val)
{
    rtw_write_rf(d, path, RR_LUTWE, RFREG_MASK, 0x20000);
    rtw_write_rf(d, path, RR_LUTWA, RFREG_MASK, group);
    rtw_write_rf(d, path, RR_LUTWD0, RFREG_MASK, val);
    rtw_write_rf(d, path, RR_LUTWE, RFREG_MASK, 0x0);
}

/*
 * __rtw8852bx_btc_init_cfg (rtw89_mac_coex_init in RTK mode, inner
 * direction; WL TX response and beacon at high priority; the shared
 * antenna TRX masks RFE type 1 gets), then the Wi-Fi-only antenna: GNT_WL
 * forced high and GNT_BT low on both paths (coex BTC_ANT_WONLY), control
 * path to WL (rtw89_mac_cfg_ctrl_path).
 */
static int
coex_wl_only(rtw_dev *d)
{
    u32 v32;
    u16 v16;
    u8 v;
    int ret;

    rtw_set8(d, R_AX_GPIO_MUXCFG, B_AX_ENBT);
    rtw_set8(d, R_AX_BTC_FUNC_EN, B_AX_PTA_WL_TX_EN);
    rtw_set8(d, R_AX_BT_COEX_CFG_2 + 1, (u8)(B_AX_GNT_BT_POLARITY >> 8));
    rtw_set8(d, R_AX_CSR_MODE, (u8)(B_AX_STATIS_BT_EN | B_AX_WL_ACT_MSK));
    rtw_set8(d, R_AX_CSR_MODE + 2, (u8)(B_AX_BT_CNT_RST >> 16));
    rtw_clr8(d, R_AX_TRXPTCL_RESP_0 + 3, (u8)(B_AX_RSP_CHK_BTCCA >> 24));
    v16 = rtw_rd16(d, R_AX_CCA_CFG_0);
    v16 = (u16)((v16 | B_AX_BTCCA_EN) & ~B_AX_BTCCA_BRK_TXOP_EN);
    rtw_wr16(d, R_AX_CCA_CFG_0, v16);
    ret = read_lte(d, R_AX_LTE_SW_CFG_2, &v32);
    if (!ret) {
        ret = write_lte(d, R_AX_LTE_SW_CFG_2, v32 & B_AX_WL_RX_CTRL);
    }
    if (ret) {
        return ret;
    }
    /* RTW89_MAC_AX_COEX_RTK_MODE */
    v = rtw_rd8(d, R_AX_GPIO_MUXCFG);
    v = (u8)rtw_replace32(v, MAC_AX_BT_MODE_0_3, B_AX_BTMODE_MASK);
    rtw_wr8(d, R_AX_GPIO_MUXCFG, v);
    rtw_set8(d, R_AX_TDMA_MODE, B_AX_RTK_BT_ENABLE);
    v = rtw_rd8(d, R_AX_BT_COEX_CFG_5);
    v = (u8)rtw_replace32(v, MAC_AX_RTK_RATE, B_AX_BT_RPT_SAMPLE_RATE_MASK);
    rtw_wr8(d, R_AX_BT_COEX_CFG_5, v);
    /* RTW89_MAC_AX_COEX_INNER */
    v = rtw_rd8(d, R_AX_GPIO_MUXCFG + 1);
    rtw_wr8(d, R_AX_GPIO_MUXCFG + 1, (u8)((v & ~BIT(2)) | BIT(1)));

    /* __rtw8852bx_btc_set_wl_pri: TX response, beacon */
    rtw_set32(d, R_BTC_BT_COEX_MSK_TABLE, B_BTC_PRI_MASK_TX_RESP_V1);
    rtw_set32(d, R_AX_WL_PRI_MSK, B_AX_PTA_WL_PRI_MASK_BCNQ);
    /* rf gnt debug off */
    rtw_write_rf(d, RF_PATH_A, RR_WLSEL, RFREG_MASK, 0x0);
    rtw_write_rf(d, RF_PATH_B, RR_WLSEL, RFREG_MASK, 0x0);
    /* RFE type 1: two antennas, shared with BT (rtw8852b_btc_set_rfe) */
    set_trx_mask(d, RF_PATH_A, 0x0, 0x5FF);     /* BTC_BT_SS_GROUP */
    set_trx_mask(d, RF_PATH_B, 0x0, 0x5FF);
    set_trx_mask(d, RF_PATH_A, 0x2, 0x5FF);     /* BTC_BT_TX_GROUP */
    set_trx_mask(d, RF_PATH_B, 0x2, 0x55F);
    rtw_wr32(d, R_BTC_BREAK_TABLE, BTC_BREAK_PARAM);
    rtw_set32(d, R_AX_CSR_MODE, B_AX_BT_CNT_RST | B_AX_STATIS_BT_EN);

    /* rtw89_mac_cfg_gnt: both paths, GNT_WL software high, GNT_BT software low */
    ret = write_lte(d, R_AX_LTE_SW_CFG_1,
                    B_AX_GNT_WL_RFC_S0_SW_VAL | B_AX_GNT_WL_BB_S0_SW_VAL | B_AX_GNT_WL_RFC_S0_SW_CTRL |
                    B_AX_GNT_WL_BB_S0_SW_CTRL | B_AX_GNT_BT_RFC_S0_SW_CTRL | B_AX_GNT_BT_BB_S0_SW_CTRL |
                    B_AX_GNT_WL_RFC_S1_SW_VAL | B_AX_GNT_WL_BB_S1_SW_VAL | B_AX_GNT_WL_RFC_S1_SW_CTRL |
                    B_AX_GNT_WL_BB_S1_SW_CTRL | B_AX_GNT_BT_RFC_S1_SW_CTRL | B_AX_GNT_BT_BB_S1_SW_CTRL);
    /* rtw89_mac_cfg_ctrl_path(wl) */
    rtw_set8(d, R_AX_SYS_SDIO_CTRL + 3, BIT(2));
    return ret;
}

/* --------------------------------------------------------- BB settings */

/* __rtw8852bx_ctrl_btg_bt_rx */
static void
ctrl_btg_bt_rx(rtw_dev *d, int en)
{
    rtw_phy_wr32_mask(d, R_PATH0_BT_SHARE_V1, B_PATH0_BT_SHARE_V1, en ? 1 : 0);
    rtw_phy_wr32_mask(d, R_PATH0_BTG_PATH_V1, B_PATH0_BTG_PATH_V1, 0);
    rtw_phy_wr32_mask(d, R_PATH1_G_LNA6_OP1DB_V1, B_PATH1_G_LNA6_OP1DB_V1, en ? 0x20 : 0x1A);
    rtw_phy_wr32_mask(d, R_PATH1_G_TIA0_LNA6_OP1DB_V1, B_PATH1_G_TIA0_LNA6_OP1DB_V1, en ? 0x30 : 0x2A);
    rtw_phy_wr32_mask(d, R_PATH1_BT_SHARE_V1, B_PATH1_BT_SHARE_V1, en ? 1 : 0);
    rtw_phy_wr32_mask(d, R_PATH1_BTG_PATH_V1, B_PATH1_BTG_PATH_V1, en ? 1 : 0);
    rtw_phy_wr32_mask(d, R_PMAC_GNT, B_PMAC_GNT_P1, en ? 0x0 : 0xC);
    rtw_phy_wr32_mask(d, R_CHBW_MOD_V1, B_BT_SHARE, en ? 1 : 0);
    rtw_phy_wr32_mask(d, R_FC0_BW_V1, B_ANT_RX_BT_SEG0, en ? 0x2 : 0x0);
    rtw_phy_wr32_mask(d, R_BT_DYN_DC_EST_EN_V1, B_BT_DYN_DC_EST_EN_MSK, 0x1);
    rtw_phy_wr32_mask(d, R_GNT_BT_WGT_EN, B_GNT_BT_WGT_EN, en ? 1 : 0);
}

/* __rtw8852bx_bb_cfg_txrx_path with RF_AB and two spatial streams */
static void
cfg_txrx_path(rtw_dev *d)
{
    rtw_phy_wr32_mask(d, R_CHBW_MOD_V1, B_ANT_RX_SEG0, 3);
    rtw_phy_wr32_mask(d, R_FC0_BW_V1, B_ANT_RX_1RCCA_SEG0, 3);
    rtw_phy_wr32_mask(d, R_FC0_BW_V1, B_ANT_RX_1RCCA_SEG1, 3);
    rtw_phy_wr32_mask(d, R_RXHT_MCS_LIMIT, B_RXHT_MCS_LIMIT, 1);
    rtw_phy_wr32_mask(d, R_RXVHT_MCS_LIMIT, B_RXVHT_MCS_LIMIT, 1);
    rtw_phy_wr32_mask(d, R_RXHE, B_RXHE_USER_MAX, 4);
    rtw_phy_wr32_mask(d, R_RXHE, B_RXHE_MAX_NSS, 1);
    rtw_phy_wr32_mask(d, R_RXHE, B_RXHETB_MAX_NSS, 1);
    /* rtw8852bx_set_gain_offset: no efuse gain offsets parsed, nothing to write */
    ctrl_btg_bt_rx(d, d->phy.chan.band == RTW89_BAND_2G);
    rtw_phy_wr32_mask(d, R_P1_TXPW_RSTB, B_P1_TXPW_RSTB_MANON | B_P1_TXPW_RSTB_TSSI, 1);
    rtw_phy_wr32_mask(d, R_P1_TXPW_RSTB, B_P1_TXPW_RSTB_MANON | B_P1_TXPW_RSTB_TSSI, 3);
    /* rtw8852bx_bb_ctrl_rf_mode_rx_path(RF_AB) */
    rtw_phy_wr32_mask(d, R_P0_RFMODE, B_P0_RFMODE_ORI_TXRX_FTM_TX, 0x1233312);
    rtw_phy_wr32_mask(d, R_P0_RFMODE_FTM_RX, B_P0_RFMODE_FTM_RX, 0x333);
    rtw_phy_wr32_mask(d, R_P1_RFMODE, B_P1_RFMODE_ORI_TXRX_FTM_TX, 0x1233312);
    rtw_phy_wr32_mask(d, R_P1_RFMODE_FTM_RX, B_P1_RFMODE_FTM_RX, 0x333);
    rtw_phy_wr32_mask(d, R_RXHT_MCS_LIMIT, B_RXHT_MCS_LIMIT, 1);
    rtw_phy_wr32_mask(d, R_RXVHT_MCS_LIMIT, B_RXVHT_MCS_LIMIT, 1);
    rtw_phy_wr32_mask(d, R_RXHE, B_RXHE_MAX_NSS, 1);
    rtw_phy_wr32_mask(d, R_RXHE, B_RXHETB_MAX_NSS, 1);
    rtw_phy_wr32_mask(d, R_MAC_SEL, B_MAC_SEL_MOD, 0x0);
}

/* rtw89_mac_cfg_ppdu_status_ax */
void
rtw_mac_cfg_ppdu_status(rtw_dev *d, int enable)
{
    if (rtw_mac_check_mac_en(d, 1)) {
        return;
    }
    if (!enable) {
        rtw_clr32(d, R_AX_PPDU_STAT, B_AX_PPDU_STAT_RPT_EN);
        return;
    }
    rtw_wr32(d, R_AX_PPDU_STAT, B_AX_PPDU_STAT_RPT_EN | B_AX_APP_MAC_INFO_RPT | B_AX_APP_PLCP_HDR_RPT |
                                B_AX_PPDU_STAT_RPT_CRC32);
    rtw_mask32(d, R_AX_HW_RPT_FWD, B_AX_FWD_PPDU_STAT_MASK, RTW89_PRPT_DEST_HOST);
}

/* rtw89_mac_set_rx_fltr with the scan bits of rtw89_ops_configure_filter */
void
rtw_scan_rx_filter(rtw_dev *d, int on, u32 override_fltr)
{
    u32 f = d->rx_fltr, v;

    if (on) {
        f &= ~(B_AX_A_BCN_CHK_EN | B_AX_A_BC | B_AX_A_A1_MATCH);
        /* FIF_PROBE_REQ: no BSSID CAM entry exists yet, so do not require one */
        f &= ~(B_AX_A_BC_CAM_MATCH | B_AX_A_UC_CAM_MATCH);
        if (override_fltr) {
            f = override_fltr;
        }
    }
    v = rtw_rd32(d, R_AX_RX_FLTR_OPT);
    rtw_wr32(d, R_AX_RX_FLTR_OPT, (v & ~B_AX_RX_FLTR_CFG_MASK) | (f & B_AX_RX_FLTR_CFG_MASK));
}

/* ----------------------------------------------------------- PHY init */

/*
 * rtw89_core_start after MAC init, the radio part: rtw89_chip_reset_bb_rf,
 * rtw89_phy_init_bb_reg, rtw89_phy_init_rf_reg, rtw89_btc_ntfy_init
 * (Wi-Fi only), rtw89_phy_dm_init (bb_sethw, NCTL, rfk_init: RCK, DACK,
 * RX DCK; cfg_txrx_path) and rtw89_mac_cfg_ppdu_status_bands.
 */
int
rtw_phy_init(rtw_dev *d, const rtw_w3_cfg *cfg)
{
    rtw_phy_state *p = &d->phy;
    rf_cfg_ctx rf;
    u32 path;
    int ret;

    if (!d->powered || !d->fw_ready) {
        d->step = "phy init";
        rtw_err(d, "MAC not running");
        return RTW_EINVAL;
    }
    p->bb_writes = p->bb_gain_entries = p->nctl_writes = 0;
    p->rf_writes[0] = p->rf_writes[1] = p->rf_h2c[0] = p->rf_h2c[1] = 0;
    p->rf_h2c_dropped = p->rf_h2c_n = 0;
    p->rx_dck_runs = p->lck_retries = p->lck_timeouts = p->swsi_timeouts = 0;
    p->dack_done = 0;
    p->dack_timeouts = 0;
    p->rfk89_ready = 0;     /* the chip was off: rtw89's calibrations start over (rtwrfk89.c) */
    p->chan.channel = 0;
    p->chan.band = RTW89_BAND_2G;

    d->step = "phy tables";
    ret = rtw_phy_find_tables(d);
    if (ret) {
        return ret;
    }

    d->step = "reset bb rf";
    ret = rtw8852b_mac_disable_bb_rf(d);
    if (!ret) {
        ret = rtw8852b_mac_enable_bb_rf(d);
    }
    if (ret) {
        return ret;
    }

    d->step = "bb table";
    ret = rtw_phy_walk(d, &p->bb, d->rfe_type, d->cv, cfg_bb_reg, &p->bb_writes);
    if (ret) {
        return ret;
    }
    if (p->bb_gain.n) {
        d->step = "bb gain table";
        ret = rtw_phy_walk(d, &p->bb_gain, d->rfe_type, d->cv, cfg_bb_gain, 0);
        if (ret) {
            return ret;
        }
    }
    bb_reset(d);

    for (path = 0; path < RTW_RF_PATHS; path++) {
        d->step = path == RF_PATH_A ? "rf table a" : "rf table b";
        rf.path = path;
        rf.writes = 0;
        p->rf_h2c_n = 0;
        ret = rtw_phy_walk(d, &p->radio[path], d->rfe_type, d->cv, cfg_rf_reg, &rf);
        p->rf_writes[path] = rf.writes;
        if (ret) {
            return ret;
        }
        if (cfg->rf_h2c) {
            /* rtw89 only warns when this fails */
            if (send_rf_h2c(d, path) != RTW_OK) {
                rtw_info(d, "rf path %u reg h2c config failed", path);
            }
        }
        p->rf_h2c_n = 0;
    }
    if (p->swsi_timeouts) {
        rtw_err(d, "RF serial interface busy %u times", p->swsi_timeouts);
        return RTW_ETIMEOUT;
    }

    d->step = "coex";
    ret = coex_wl_only(d);
    if (ret) {
        return ret;
    }

    /* __rtw8852bx_bb_sethw */
    d->step = "dm init";
    rtw_phy_clr32(d, R_P0_EN_SOUND_WO_NDP, B_P0_EN_SOUND_WO_NDP);
    rtw_phy_clr32(d, R_P1_EN_SOUND_WO_NDP, B_P1_EN_SOUND_WO_NDP);
    p->offset_base = rtw_phy_rd32_mask(d, R_P0_RPL1, B_P0_RPL1_BIAS_MASK);
    p->rssi_base = rtw_phy_rd32_mask(d, R_P1_RPL1, B_P0_RPL1_BIAS_MASK);

    d->step = "nctl";
    ret = init_rf_nctl(d);
    if (ret) {
        return ret;
    }

    /* rtw8852b_rfk_init without DPK (TX): RCK, DACK, RX DCK */
    d->step = "rck";
    rtw_rfk_rck(d);
    if (cfg->dack) {
        d->step = "dack";
        rtw_rfk_dack(d);
    }
    if (cfg->rx_dck) {
        d->step = "rx dck";
        rtw_rfk_rx_dck(d);
    }
    cfg_txrx_path(d);
    rtw_mac_cfg_ppdu_status(d, 1);
    d->step = "phy init done";
    return RTW_OK;
}

/* ------------------------------------------------------- set channel */

/* rtw8852b_tssi_cont_en, both paths */
static void
tssi_cont_en(rtw_dev *d, int en)
{
    u32 v = en ? 0 : 1;

    rtw_phy_wr32_mask(d, R_P0_TXPW_RSTB, B_P0_TXPW_RSTB_MANON, v);
    rtw_phy_wr32_mask(d, R_P0_TSSI_TRK, B_P0_TSSI_TRK_EN, v);
    rtw_phy_wr32_mask(d, R_P1_TXPW_RSTB, B_P0_TXPW_RSTB_MANON, v);
    rtw_phy_wr32_mask(d, R_P1_TSSI_TRK, B_P0_TSSI_TRK_EN, v);
}

/* rtw8852b_bb_reset_en */
static void
bb_reset_en(rtw_dev *d, u8 band, int en)
{
    if (en) {
        rtw_phy_wr32_mask(d, R_S0_HW_SI_DIS, B_S0_HW_SI_DIS_W_R_TRIG, 0x0);
        rtw_phy_wr32_mask(d, R_S1_HW_SI_DIS, B_S1_HW_SI_DIS_W_R_TRIG, 0x0);
        rtw_phy_wr32_mask(d, R_RSTB_ASYNC, B_RSTB_ASYNC_ALL, 1);
        if (band == RTW89_BAND_2G) {
            rtw_phy_wr32_mask(d, R_RXCCA, B_RXCCA_DIS, 0x0);
        }
        rtw_phy_wr32_mask(d, R_PD_CTRL, B_PD_HIT_DIS, 0x0);
    } else {
        rtw_phy_wr32_mask(d, R_RXCCA, B_RXCCA_DIS, 0x1);
        rtw_phy_wr32_mask(d, R_PD_CTRL, B_PD_HIT_DIS, 0x1);
        rtw_phy_wr32_mask(d, R_S0_HW_SI_DIS, B_S0_HW_SI_DIS_W_R_TRIG, 0x7);
        rtw_phy_wr32_mask(d, R_S1_HW_SI_DIS, B_S1_HW_SI_DIS_W_R_TRIG, 0x7);
        rtw_delay(d, 1);
        rtw_phy_wr32_mask(d, R_RSTB_ASYNC, B_RSTB_ASYNC_ALL, 0);
    }
}

/* rtw8852b_set_channel_help (TX is not running: no scheduler stop needed) */
static void
channel_help(rtw_dev *d, int enter, u8 band)
{
    if (enter) {
        rtw_mac_cfg_ppdu_status(d, 0);
        tssi_cont_en(d, 0);
        rtw_phy_wr32_mask(d, R_ADC_FIFO, B_ADC_FIFO_RST, 0xF);     /* rtw8852b_adc_en(false) */
        rtw_delay(d, 40);
        bb_reset_en(d, band, 0);
    } else {
        rtw_mac_cfg_ppdu_status(d, 1);
        rtw_phy_wr32_mask(d, R_ADC_FIFO, B_ADC_FIFO_RST, 0x0);
        tssi_cont_en(d, 1);
        bb_reset_en(d, band, 1);
    }
}

/* __rtw8852bx_set_channel_mac; rtw89_phy_get_txsc for 20 MHz is the primary's index, for 40 in 80 MHz 9 or 10 */
static void
set_channel_mac(rtw_dev *d, const rtw_chan *c)
{
    rtw_wr8(d, R_AX_WMAC_RFMOD, (u8)rtw_replace32(rtw_rd8(d, R_AX_WMAC_RFMOD), c->bw, B_AX_WMAC_RFMOD_MASK));
    rtw_wr32(d, R_AX_TX_SUB_CARRIER_VALUE,
             c->pri_idx | (c->bw == RTW_BW_80 ? (c->channel > c->center ? 9u : 10u) << 4 : 0u));
    if (c->channel > 14) {
        rtw_clr8(d, R_AX_TXRATE_CHK, B_AX_BAND_MODE);
        rtw_set8(d, R_AX_TXRATE_CHK, B_AX_CHECK_CCK_EN | B_AX_RTS_LIMIT_IN_OFDM6);
    } else {
        rtw_set8(d, R_AX_TXRATE_CHK, B_AX_BAND_MODE);
        rtw_clr8(d, R_AX_TXRATE_CHK, B_AX_CHECK_CCK_EN | B_AX_RTS_LIMIT_IN_OFDM6);
    }
}

static const u32 sco_barker_th[14] = {
    0x1cfea, 0x1d0e1, 0x1d1d7, 0x1d2cd, 0x1d3c3, 0x1d4b9, 0x1d5b0, 0x1d6a6,
    0x1d79c, 0x1d892, 0x1d988, 0x1da7f, 0x1db75, 0x1ddc4,
};

static const u32 sco_cck_th[14] = {
    0x27de3, 0x27f35, 0x28088, 0x281da, 0x2832d, 0x2847f, 0x285d2, 0x28724,
    0x28877, 0x289c9, 0x28b1c, 0x28c6e, 0x28dc1, 0x290ed,
};

/* bb_gain_lna / bb_gain_tia: register and byte of each gain, per path */
static const u32 gain_lna_g[RTW_LNA_GAIN_NUM][2] = {
    { 0x4678, 0x475C }, { 0x4678, 0x475C }, { 0x467C, 0x4760 }, { 0x467C, 0x4760 },
    { 0x467C, 0x4760 }, { 0x467C, 0x4760 }, { 0x4680, 0x4764 },
};
static const u32 gain_lna_a[RTW_LNA_GAIN_NUM][2] = {
    { 0x45DC, 0x4740 }, { 0x45DC, 0x4740 }, { 0x4660, 0x4744 }, { 0x4660, 0x4744 },
    { 0x4660, 0x4744 }, { 0x4660, 0x4744 }, { 0x4664, 0x4748 },
};
static const u32 gain_lna_mask[RTW_LNA_GAIN_NUM] = {
    0x00ff0000, 0xff000000, 0x000000ff, 0x0000ff00, 0x00ff0000, 0xff000000, 0x000000ff,
};
static const u32 gain_tia_g[RTW_TIA_GAIN_NUM][2] = { { 0x4680, 0x4764 }, { 0x4680, 0x4764 } };
static const u32 gain_tia_a[RTW_TIA_GAIN_NUM][2] = { { 0x4664, 0x4748 }, { 0x4664, 0x4748 } };
static const u32 gain_tia_mask[RTW_TIA_GAIN_NUM] = { 0x00ff0000, 0xff000000 };

/* rtw8852bx_set_gain_error */
static void
set_gain_error(rtw_dev *d, const rtw_chan *c, u32 path)
{
    const rtw_phy_state *p = &d->phy;
    int g = c->subband == RTW89_CH_2G;
    u32 i;

    for (i = 0; i < RTW_LNA_GAIN_NUM; i++) {
        rtw_phy_wr32_mask(d, g ? gain_lna_g[i][path] : gain_lna_a[i][path], gain_lna_mask[i],
                          (u32)(u8)p->lna_gain[c->gain_band][path][i]);
    }
    for (i = 0; i < RTW_TIA_GAIN_NUM; i++) {
        rtw_phy_wr32_mask(d, g ? gain_tia_g[i][path] : gain_tia_a[i][path], gain_tia_mask[i],
                          (u32)(u8)p->tia_gain[c->gain_band][path][i]);
    }
}

/* average of the two paths, as an 8-bit field */
RTW_INLINE u32 avg8(s8 a, s8 b) { return (u32)(((s32)a + (s32)b) >> 1) & 0xFFu; }

/* rtw8852bx_set_rxsc_rpl_comp */
static void
set_rxsc_rpl_comp(rtw_dev *d, const rtw_chan *c)
{
    const rtw_phy_state *p = &d->phy;
    u32 b = c->gain_band, v;

    v = FIELD_PREP32(B_P0_RPL1_20_MASK, avg8(p->rpl_ofst_20[b][0], p->rpl_ofst_20[b][1])) |
        FIELD_PREP32(B_P0_RPL1_40_MASK, avg8(p->rpl_ofst_40[b][0][0], p->rpl_ofst_40[b][1][0])) |
        FIELD_PREP32(B_P0_RPL1_41_MASK, avg8(p->rpl_ofst_40[b][0][1], p->rpl_ofst_40[b][1][1]));
    v >>= B_P0_RPL1_SHIFT;
    rtw_phy_wr32_mask(d, R_P0_RPL1, B_P0_RPL1_MASK, v);
    rtw_phy_wr32_mask(d, R_P1_RPL1, B_P0_RPL1_MASK, v);

    v = FIELD_PREP32(B_P0_RTL2_42_MASK, avg8(p->rpl_ofst_40[b][0][2], p->rpl_ofst_40[b][1][2])) |
        FIELD_PREP32(B_P0_RTL2_80_MASK, avg8(p->rpl_ofst_80[b][0][0], p->rpl_ofst_80[b][1][0])) |
        FIELD_PREP32(B_P0_RTL2_81_MASK, avg8(p->rpl_ofst_80[b][0][1], p->rpl_ofst_80[b][1][1])) |
        FIELD_PREP32(B_P0_RTL2_8A_MASK, avg8(p->rpl_ofst_80[b][0][10], p->rpl_ofst_80[b][1][10]));
    rtw_phy_wr32(d, R_P0_RPL2, v);
    rtw_phy_wr32(d, R_P1_RPL2, v);

    v = FIELD_PREP32(B_P0_RTL3_82_MASK, avg8(p->rpl_ofst_80[b][0][2], p->rpl_ofst_80[b][1][2])) |
        FIELD_PREP32(B_P0_RTL3_83_MASK, avg8(p->rpl_ofst_80[b][0][3], p->rpl_ofst_80[b][1][3])) |
        FIELD_PREP32(B_P0_RTL3_84_MASK, avg8(p->rpl_ofst_80[b][0][4], p->rpl_ofst_80[b][1][4])) |
        FIELD_PREP32(B_P0_RTL3_89_MASK, avg8(p->rpl_ofst_80[b][0][9], p->rpl_ofst_80[b][1][9]));
    rtw_phy_wr32(d, R_P0_RPL3, v);
    rtw_phy_wr32(d, R_P1_RPL3, v);
}

/* rtw8852bx_ctrl_ch */
static void
ctrl_ch(rtw_dev *d, const rtw_chan *c)
{
    int is_2g = c->channel <= 14;

    rtw_phy_wr32_mask(d, R_PATH0_BAND_SEL_V1, B_PATH0_BAND_SEL_MSK_V1, is_2g ? 1 : 0);
    rtw_phy_wr32_mask(d, R_PATH1_BAND_SEL_V1, B_PATH1_BAND_SEL_MSK_V1, is_2g ? 1 : 0);
    rtw_phy_wr32_mask(d, R_FC0_BW_V1, B_FC0_BW_INV, rtw_sco_mapping(c->center));
    if (c->channel == 14) {
        rtw_phy_wr32_mask(d, R_TXFIR0, B_TXFIR_C01, 0x3b13ff);
        rtw_phy_wr32_mask(d, R_TXFIR2, B_TXFIR_C23, 0x1c42de);
        rtw_phy_wr32_mask(d, R_TXFIR4, B_TXFIR_C45, 0xfdb0ad);
        rtw_phy_wr32_mask(d, R_TXFIR6, B_TXFIR_C67, 0xf60f6e);
        rtw_phy_wr32_mask(d, R_TXFIR8, B_TXFIR_C89, 0xfd8f92);
        rtw_phy_wr32_mask(d, R_TXFIRA, B_TXFIR_CAB, 0x2d011);
        rtw_phy_wr32_mask(d, R_TXFIRC, B_TXFIR_CCD, 0x1c02c);
        rtw_phy_wr32_mask(d, R_TXFIRE, B_TXFIR_CEF, 0xfff00a);
    } else {
        rtw_phy_wr32_mask(d, R_TXFIR0, B_TXFIR_C01, 0x3d23ff);
        rtw_phy_wr32_mask(d, R_TXFIR2, B_TXFIR_C23, 0x29b354);
        rtw_phy_wr32_mask(d, R_TXFIR4, B_TXFIR_C45, 0xfc1c8);
        rtw_phy_wr32_mask(d, R_TXFIR6, B_TXFIR_C67, 0xfdb053);
        rtw_phy_wr32_mask(d, R_TXFIR8, B_TXFIR_C89, 0xf86f9a);
        rtw_phy_wr32_mask(d, R_TXFIRA, B_TXFIR_CAB, 0xfaef92);
        rtw_phy_wr32_mask(d, R_TXFIRC, B_TXFIR_CCD, 0xfe5fcc);
        rtw_phy_wr32_mask(d, R_TXFIRE, B_TXFIR_CEF, 0xffdff5);
    }
    set_gain_error(d, c, RF_PATH_A);
    set_gain_error(d, c, RF_PATH_B);
    /* rtw8852bx_set_gain_offset: no efuse gain offsets, nothing to write */
    set_rxsc_rpl_comp(d, c);
}

/* rtw8852bx_ctrl_bw, rtw8852b_bw_setting (the same for 20, 40 and 80 MHz) */
static void
ctrl_bw(rtw_dev *d, const rtw_chan *c)
{
    u32 rx_path_0 = rtw_phy_rd32_mask(d, R_CHBW_MOD_V1, B_ANT_RX_SEG0);

    rtw_phy_wr32_mask(d, R_FC0_BW_V1, B_FC0_BW_SET, c->bw);
    rtw_phy_wr32_mask(d, R_CHBW_MOD_V1, B_CHBW_MOD_SBW, 0x0);
    rtw_phy_wr32_mask(d, R_CHBW_MOD_V1, B_CHBW_MOD_PRICH, c->pri_idx);
    if (c->bw == RTW_BW_40) {
        rtw_phy_wr32_mask(d, R_RXSC, B_RXSC_EN, c->pri_idx == 1 ? 1 : 0);
    }
    rtw_phy_wr32_mask(d, R_P0_RFMODE_ORI_RX, B_P0_RFMODE_ORI_RX_ALL, 0x333);
    rtw_phy_wr32_mask(d, R_P1_RFMODE_ORI_RX, B_P1_RFMODE_ORI_RX_ALL, 0x333);
    rtw_phy_wr32_mask(d, 0xC0EC, 0x6000, 0x0);
    rtw_phy_wr32_mask(d, 0xC0E4, 0x30, 0x2);
    rtw_phy_wr32_mask(d, 0xC1EC, 0x6000, 0x0);
    rtw_phy_wr32_mask(d, 0xC1E4, 0x30, 0x2);
    if (rx_path_0 == 0x1) {
        rtw_phy_wr32_mask(d, R_P1_RFMODE_ORI_RX, B_P1_RFMODE_ORI_RX_ALL, 0x111);
    } else if (rx_path_0 == 0x2) {
        rtw_phy_wr32_mask(d, R_P0_RFMODE_ORI_RX, B_P0_RFMODE_ORI_RX_ALL, 0x111);
    }
}

/* rtw8852bx_5m_mask: 5 MHz at the edge the primary channel is not at */
static void
mask_5m(rtw_dev *d, const rtw_chan *c)
{
    int en = c->bw == RTW_BW_40 || (c->bw == RTW_BW_80 && c->pri_idx >= 3);
    int low = c->pri_idx == 2 || c->pri_idx == 4;

    if (en) {
        rtw_phy_wr32_mask(d, R_PATH0_5MDET_V1, B_PATH0_5MDET_TH, 0x4);
        rtw_phy_wr32_mask(d, R_PATH0_5MDET_V1, B_PATH0_5MDET_EN, 0x1);
        rtw_phy_wr32_mask(d, R_PATH0_5MDET_V1, B_PATH0_5MDET_SB2, low ? 0x0 : 0x1);
        rtw_phy_wr32_mask(d, R_PATH0_5MDET_V1, B_PATH0_5MDET_SB0, low ? 0x1 : 0x0);
        rtw_phy_wr32_mask(d, R_PATH1_5MDET_V1, B_PATH1_5MDET_TH, 0x4);
        rtw_phy_wr32_mask(d, R_PATH1_5MDET_V1, B_PATH1_5MDET_EN, 0x1);
        rtw_phy_wr32_mask(d, R_PATH1_5MDET_V1, B_PATH1_5MDET_SB2, low ? 0x0 : 0x1);
        rtw_phy_wr32_mask(d, R_PATH1_5MDET_V1, B_PATH1_5MDET_SB0, low ? 0x1 : 0x0);
    } else {
        rtw_phy_wr32_mask(d, R_PATH0_5MDET_V1, B_PATH0_5MDET_EN, 0x0);
        rtw_phy_wr32_mask(d, R_PATH1_5MDET_V1, B_PATH1_5MDET_EN, 0x0);
    }
    rtw_phy_wr32_mask(d, R_ASSIGN_SBD_OPT_V1, B_ASSIGN_SBD_OPT_EN_V1, en ? 0x1 : 0x0);
}

/* __rtw8852bx_set_channel_bb */
static void
set_channel_bb(rtw_dev *d, const rtw_chan *c)
{
    int cck = c->channel <= 14;

    if (cck) {
        rtw_phy_wr32_mask(d, R_RXSCOBC, B_RXSCOBC_TH, sco_barker_th[c->channel - 1]);
        rtw_phy_wr32_mask(d, R_RXSCOCCK, B_RXSCOCCK_TH, sco_cck_th[c->channel - 1]);
    }
    ctrl_ch(d, c);
    ctrl_bw(d, c);
    /* rtw8852bx_ctrl_cck_en */
    rtw_phy_wr32_mask(d, R_UPD_CLK_ADC, B_ENABLE_CCK, cck ? 1 : 0);
    rtw_phy_wr32_mask(d, R_RXCCA, B_RXCCA_DIS, cck ? 0 : 1);
    if (c->band == RTW89_BAND_5G) {
        rtw_phy_wr32_mask(d, R_PATH0_BT_SHARE_V1, B_PATH0_BT_SHARE_V1, 0x0);
        rtw_phy_wr32_mask(d, R_PATH0_BTG_PATH_V1, B_PATH0_BTG_PATH_V1, 0x0);
        rtw_phy_wr32_mask(d, R_PATH1_BT_SHARE_V1, B_PATH1_BT_SHARE_V1, 0x0);
        rtw_phy_wr32_mask(d, R_PATH1_BTG_PATH_V1, B_PATH1_BTG_PATH_V1, 0x0);
        rtw_phy_wr32_mask(d, R_CHBW_MOD_V1, B_BT_SHARE, 0x0);
        rtw_phy_wr32_mask(d, R_FC0_BW_V1, B_ANT_RX_BT_SEG0, 0x0);
        rtw_phy_wr32_mask(d, R_BT_DYN_DC_EST_EN_V1, B_BT_DYN_DC_EST_EN_MSK, 0x0);
        rtw_phy_wr32_mask(d, R_GNT_BT_WGT_EN, B_GNT_BT_WGT_EN, 0x0);
    }
    rtw_phy_wr32_mask(d, R_MAC_PIN_SEL, B_CH_IDX_SEG0, rtw_encode_chan_idx(c->channel, c->band));
    mask_5m(d, c);
    bb_reset_all(d);
}

/* _set_s0_arfc18: 1 on an LCK timeout */
static int
set_s0_arfc18(rtw_dev *d, u32 val)
{
    u32 bak, tmp;
    int ret;

    bak = rtw_read_rf(d, RF_PATH_A, RR_LDO, RFREG_MASK);
    rtw_write_rf(d, RF_PATH_A, RR_LDO, RR_LDO_SEL, 0x1);
    rtw_write_rf(d, RF_PATH_A, RR_CFGCH, RFREG_MASK, val);
    RTW_POLL(ret, d, tmp, rtw_read_rf(d, RF_PATH_A, RR_LPF, RR_LPF_BUSY), tmp == 0, 1, 1000);
    if (ret) {
        d->phy.lck_timeouts++;
    }
    rtw_write_rf(d, RF_PATH_A, RR_LDO, RFREG_MASK, bak);
    return ret != RTW_OK;
}

/* _lck_check */
static void
lck_check(rtw_dev *d)
{
    u32 tmp;

    if (rtw_read_rf(d, RF_PATH_A, RR_SYNFB, RR_SYNFB_LK) == 0) {
        d->phy.lck_retries++;
        rtw_write_rf(d, RF_PATH_A, RR_MMD, RR_MMD_RST_EN, 0x1);
        rtw_write_rf(d, RF_PATH_A, RR_MMD, RR_MMD_RST_SYN, 0x0);
        rtw_write_rf(d, RF_PATH_A, RR_MMD, RR_MMD_RST_SYN, 0x1);
        rtw_write_rf(d, RF_PATH_A, RR_MMD, RR_MMD_RST_EN, 0x0);
    }
    rtw_delay(d, 10);
    if (rtw_read_rf(d, RF_PATH_A, RR_SYNFB, RR_SYNFB_LK) == 0) {
        d->phy.lck_retries++;
        rtw_write_rf(d, RF_PATH_A, RR_LCK_TRG, RR_LCK_TRGSEL, 0x1);
        tmp = rtw_read_rf(d, RF_PATH_A, RR_CFGCH, RFREG_MASK);
        (void)set_s0_arfc18(d, tmp);
        rtw_write_rf(d, RF_PATH_A, RR_LCK_TRG, RR_LCK_TRGSEL, 0x0);
    }
    if (rtw_read_rf(d, RF_PATH_A, RR_SYNFB, RR_SYNFB_LK) == 0) {
        d->phy.lck_retries++;
        tmp = rtw_read_rf(d, RF_PATH_A, RR_POW, RFREG_MASK);
        rtw_write_rf(d, RF_PATH_A, RR_POW, RFREG_MASK, tmp);
        tmp = rtw_read_rf(d, RF_PATH_A, RR_SX, RFREG_MASK);
        rtw_write_rf(d, RF_PATH_A, RR_SX, RFREG_MASK, tmp);
        rtw_write_rf(d, RF_PATH_A, RR_SYNLUT, RR_SYNLUT_MOD, 0x1);
        rtw_write_rf(d, RF_PATH_A, RR_POW, RR_POW_SYN, 0x0);
        rtw_write_rf(d, RF_PATH_A, RR_POW, RR_POW_SYN, 0x3);
        rtw_write_rf(d, RF_PATH_A, RR_SYNLUT, RR_SYNLUT_MOD, 0x0);
        rtw_write_rf(d, RF_PATH_A, RR_LCK_TRG, RR_LCK_TRGSEL, 0x1);
        tmp = rtw_read_rf(d, RF_PATH_A, RR_CFGCH, RFREG_MASK);
        (void)set_s0_arfc18(d, tmp);
        rtw_write_rf(d, RF_PATH_A, RR_LCK_TRG, RR_LCK_TRGSEL, 0x0);
    }
}

/* _ch_setting: RF 0x18 (dav) and 0x10018 for one path */
static void
rf_ch_setting(rtw_dev *d, u32 path, u8 ch, int dav)
{
    u32 reg = dav ? RR_CFGCH : RR_CFGCH_V1, v;

    v = rtw_read_rf(d, path, reg, RFREG_MASK);
    v &= ~(RR_CFGCH_BAND1 | RR_CFGCH_POW_LCK | RR_CFGCH_TRX_AH | RR_CFGCH_BCN | RR_CFGCH_BAND0 | RR_CFGCH_CH);
    v |= FIELD_PREP32(RR_CFGCH_CH, ch);
    if (ch > 14) {
        v |= FIELD_PREP32(RR_CFGCH_BAND1, CFGCH_BAND1_5G) | FIELD_PREP32(RR_CFGCH_BAND0, CFGCH_BAND0_5G);
    }
    v &= ~(RR_CFGCH_POW_LCK | RR_CFGCH_TRX_AH | RR_CFGCH_BCN | RR_CFGCH_BW2) & RFREG_MASK;
    v |= RR_CFGCH_BW2;
    if (path == RF_PATH_A && dav) {
        if (!set_s0_arfc18(d, v)) {
            lck_check(d);
        }
    } else {
        rtw_write_rf(d, path, reg, RFREG_MASK, v);
    }
    rtw_write_rf(d, path, RR_LCKST, RR_LCKST_BIN, 0);
    rtw_write_rf(d, path, RR_LCKST, RR_LCKST_BIN, 1);
}

/* _bw_setting */
static void
rf_bw(rtw_dev *d, u32 path, u8 bw, int dav)
{
    u32 reg = dav ? RR_CFGCH : RR_CFGCH_V1, v;

    v = rtw_read_rf(d, path, reg, RFREG_MASK);
    if (v == INV_RF_DATA) {
        return;
    }
    v &= ~RR_CFGCH_BW;
    v |= FIELD_PREP32(RR_CFGCH_BW, bw == RTW_BW_80 ? CFGCH_BW_80M : bw == RTW_BW_40 ? CFGCH_BW_40M : CFGCH_BW_20M);
    v &= ~(RR_CFGCH_POW_LCK | RR_CFGCH_TRX_AH | RR_CFGCH_BCN | RR_CFGCH_BW2) & RFREG_MASK;
    v |= RR_CFGCH_BW2;
    rtw_write_rf(d, path, reg, RFREG_MASK, v);
}

/* rtw8852b_set_channel_rf: _ctrl_ch, _ctrl_bw, _rxbb_bw */
static void
set_channel_rf(rtw_dev *d, const rtw_chan *c)
{
    u32 path;

    rf_ch_setting(d, RF_PATH_A, c->center, 1);
    rf_ch_setting(d, RF_PATH_B, c->center, 1);
    rf_ch_setting(d, RF_PATH_A, c->center, 0);
    rf_ch_setting(d, RF_PATH_B, c->center, 0);
    rf_bw(d, RF_PATH_A, c->bw, 1);
    rf_bw(d, RF_PATH_B, c->bw, 1);
    rf_bw(d, RF_PATH_A, c->bw, 0);
    rf_bw(d, RF_PATH_B, c->bw, 0);
    for (path = 0; path < RTW_RF_PATHS; path++) {
        rtw_write_rf(d, path, RR_LUTWE2, RR_LUTWE2_RTXBW, 0x1);
        rtw_write_rf(d, path, RR_LUTWA, RR_LUTWA_M2, 0x12);
        rtw_write_rf(d, path, RR_LUTWD0, RR_LUTWD0_LB,
                     c->bw == RTW_BW_80 ? 0x0B : c->bw == RTW_BW_40 ? 0x13 : 0x1B);
        rtw_write_rf(d, path, RR_LUTWE2, RR_LUTWE2_RTXBW, 0x0);
    }
}

/*
 * rtw89_set_channel: channel help (enter), MAC, BB
 * and RF channel, channel help (exit); RX DCK as Cfg says.
 */
int
rtw_set_channel_bw(rtw_dev *d, u8 channel, u8 bw, const rtw_w3_cfg *cfg)
{
    rtw_chan c;
    int band_changed;

    if (rtw_chan_make_bw(channel, bw, &c) != RTW_OK) {
        return RTW_EINVAL;
    }
    if (!d->powered) {
        return RTW_EINVAL;
    }
    band_changed = d->phy.chan.channel == 0 || d->phy.chan.band != c.band;
    channel_help(d, 1, c.band);
    set_channel_mac(d, &c);
    set_channel_bb(d, &c);
    set_channel_rf(d, &c);
    channel_help(d, 0, c.band);
    d->phy.chan = c;
    if (cfg->rx_dck == 2 || (cfg->rx_dck == 1 && band_changed)) {
        rtw_rfk_rx_dck(d);
    }
    return RTW_OK;
}

int
rtw_set_channel(rtw_dev *d, u8 channel, const rtw_w3_cfg *cfg)
{
    return rtw_set_channel_bw(d, channel, RTW_BW_20, cfg);
}
