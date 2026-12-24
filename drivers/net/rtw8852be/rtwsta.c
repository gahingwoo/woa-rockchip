/*
 * rtwsta.c - the station in the firmware and the frames it exchanges
 * (W4b), plain C in the portable core:
 *
 *   - the firmware's view of our one station port (MAC ID 0, port 0,
 *     band 0): role maintain, join info, the address CAM entry with its
 *     BSSID CAM part, the default CMAC table, the port registers, and the
 *     security CAM for CCMP keys, in the order rtw89's add_interface,
 *     bss_info_changed(BSSID), sta assoc/disassoc and set_key send them
 *     (rtw89 mac.c rtw89_mac_vif_init, core.c rtw89_core_sta_link_assoc,
 *     cam.c, fw.c)
 *   - the association request's elements, built from the AP's beacon or
 *     probe response
 *   - received data frames turned into what Windows takes (802.11 without
 *     QoS control, security header, MIC and FCS), and transmitted data
 *     frames given a CCMP header for the hardware to encrypt (the RTL8852B
 *     has no hardware IV generation: rtw89 sets IEEE80211_KEY_FLAG_GENERATE_IV)
 *   - a fixed-slot frame FIFO
 *
 * rtw89 is Copyright(c) 2019-2022 Realtek Corporation, GPL-2.0 OR
 * BSD-3-Clause.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "rtwcore.h"
#include "rtw89_reg_ax.h"

/* fw.h: classes and functions */
#define H2C_CL_MAC_FR_EXCHG             0x5
#define H2C_FUNC_MAC_CCTLINFO_UD        0x2
#define H2C_CL_MAC_ADDR_CAM_UPDATE      0x6
#define H2C_FUNC_MAC_ADDR_CAM_UPD       0x0
#define H2C_CL_MAC_MEDIA_RPT            0x8
#define H2C_FUNC_MAC_JOININFO           0x0
#define H2C_FUNC_MAC_FWROLE_MAINTAIN    0x4
#define H2C_CL_MAC_SEC_CAM              0xa
#define H2C_FUNC_USR_EDCA               0xf     /* in H2C_CL_MAC_FW_OFLD */
#define H2C_FUNC_MAC_SEC_UPD            0x1

/* enum rtw89_upd_mode, rtw89_net_type, rtw89_wifi_role, rtw89_self_role */
#define RTW89_ROLE_CREATE               0
#define RTW89_ROLE_INFO_CHANGE          3
#define RTW89_ROLE_CON_DISCONN          4
#define RTW89_NET_TYPE_NO_LINK          0
#define RTW89_NET_TYPE_INFRA            2
#define RTW89_WIFI_ROLE_STATION         1
#define RTW89_SELF_ROLE_CLIENT          0
#define RTW89_ADDR_CAM_SEC_NORMAL       2
#define RTW89_SEC_KEY_TYPE_CCMP128      6

#define ADDR_CAM_ENT_SIZE               0x40
#define BSSID_CAM_ENT_SIZE              0x08
#define RTW89_SEC_CAM_LEN               20
#define RTW89_BSSID_MATCH_ALL           GENMASK(5, 0)

/* role maintain, join info (fw.h) */
#define ROLE_W0_MACID       GENMASK(7, 0)
#define ROLE_W0_SELF_ROLE   GENMASK(9, 8)
#define ROLE_W0_UPD_MODE    GENMASK(12, 10)
#define ROLE_W0_WIFI_ROLE   GENMASK(16, 13)
#define ROLE_W0_BAND        GENMASK(18, 17)
#define ROLE_W0_PORT        GENMASK(21, 19)
#define JOIN_W0_MACID       GENMASK(7, 0)
#define JOIN_W0_OP          BIT(8)
#define JOIN_W0_BAND        BIT(9)
#define JOIN_W0_WMM         GENMASK(11, 10)
#define JOIN_W0_PORT_ID     GENMASK(23, 21)
#define JOIN_W0_NET_TYPE    GENMASK(25, 24)
#define JOIN_W0_WIFI_ROLE   GENMASK(29, 26)
#define JOIN_W0_SELF_ROLE   GENMASK(31, 30)

/* struct rtw89_h2c_addr_cam_v0 (cam.h) */
#define ADDR_CAM_W1_IDX             GENMASK(7, 0)
#define ADDR_CAM_W1_OFFSET          GENMASK(15, 8)
#define ADDR_CAM_W1_LEN             GENMASK(23, 16)
#define ADDR_CAM_W2_VALID           BIT(0)
#define ADDR_CAM_W2_NET_TYPE        GENMASK(2, 1)
#define ADDR_CAM_W2_SMA_HASH        GENMASK(23, 16)
#define ADDR_CAM_W2_TMA_HASH        GENMASK(31, 24)
#define ADDR_CAM_W8_MACID           GENMASK(7, 0)
#define ADDR_CAM_W9_AID12           GENMASK(11, 0)
#define ADDR_CAM_W9_SEC_ENT_MODE    GENMASK(17, 16)
#define ADDR_CAM_W10_SEC_ENT_VALID  GENMASK(7, 0)
#define ADDR_CAM_W12_BSSID_IDX      GENMASK(7, 0)
#define ADDR_CAM_W12_BSSID_OFFSET   GENMASK(15, 8)
#define ADDR_CAM_W12_BSSID_LEN      GENMASK(23, 16)
#define ADDR_CAM_W13_BSSID_VALID    BIT(0)
#define ADDR_CAM_W13_BSSID_MASK     GENMASK(7, 2)

/* ------------------------------------------------------- H2C payloads */

u32
rtw_h2c_role_maintain(u8 *p, u8 upd_mode)
{
    rtw_put_le32(p, FIELD_PREP32(ROLE_W0_MACID, 0) | FIELD_PREP32(ROLE_W0_SELF_ROLE, RTW89_SELF_ROLE_CLIENT) |
                    FIELD_PREP32(ROLE_W0_UPD_MODE, upd_mode) |
                    FIELD_PREP32(ROLE_W0_WIFI_ROLE, RTW89_WIFI_ROLE_STATION) | FIELD_PREP32(ROLE_W0_BAND, 0) |
                    FIELD_PREP32(ROLE_W0_PORT, 0));
    return 4;
}

/* rtw89_h2c_join (AX): OP 1 is a disconnect */
u32
rtw_h2c_join_info(u8 *p, int connected)
{
    rtw_put_le32(p, FIELD_PREP32(JOIN_W0_MACID, 0) | FIELD_PREP32(JOIN_W0_OP, connected ? 0u : 1u) |
                    FIELD_PREP32(JOIN_W0_BAND, 0) | FIELD_PREP32(JOIN_W0_WMM, 0) |
                    FIELD_PREP32(JOIN_W0_PORT_ID, 0) |
                    FIELD_PREP32(JOIN_W0_NET_TYPE, connected ? RTW89_NET_TYPE_INFRA : RTW89_NET_TYPE_NO_LINK) |
                    FIELD_PREP32(JOIN_W0_WIFI_ROLE, RTW89_WIFI_ROLE_STATION) |
                    FIELD_PREP32(JOIN_W0_SELF_ROLE, RTW89_SELF_ROLE_CLIENT));
    return 4;
}

static u8
addr_hash(const u8 *a)
{
    return (u8)(a[0] ^ a[1] ^ a[2] ^ a[3] ^ a[4] ^ a[5]);
}

/*
 * rtw89_cam_fill_addr_cam_info + rtw89_cam_fill_bssid_cam_info for our
 * entry (address CAM 0, BSSID CAM 0): SMA our address, TMA the BSSID.
 * 15 dwords; the sec_ent fields carry the installed keys.
 */
u32
rtw_h2c_addr_cam(u8 *p, const rtw_sta *s)
{
    u32 i, w9, w10, w11;
    const u8 *sma = s->mac, *tma = s->bssid;

    for (i = 0; i < RTW_H2C_ADDR_CAM_LEN; i++) {
        p[i] = 0;
    }
    rtw_put_le32(p + 4, FIELD_PREP32(ADDR_CAM_W1_IDX, 0) | FIELD_PREP32(ADDR_CAM_W1_OFFSET, 0) |
                        FIELD_PREP32(ADDR_CAM_W1_LEN, ADDR_CAM_ENT_SIZE));
    rtw_put_le32(p + 8, FIELD_PREP32(ADDR_CAM_W2_VALID, 1) |
                        FIELD_PREP32(ADDR_CAM_W2_NET_TYPE, s->assoc ? RTW89_NET_TYPE_INFRA : RTW89_NET_TYPE_NO_LINK) |
                        FIELD_PREP32(ADDR_CAM_W2_SMA_HASH, addr_hash(sma)) |
                        FIELD_PREP32(ADDR_CAM_W2_TMA_HASH, addr_hash(tma)));
    /* w3: BSSID CAM index 0 */
    rtw_put_le32(p + 16, (u32)sma[0] | (u32)sma[1] << 8 | (u32)sma[2] << 16 | (u32)sma[3] << 24);
    rtw_put_le32(p + 20, (u32)sma[4] | (u32)sma[5] << 8 | (u32)tma[0] << 16 | (u32)tma[1] << 24);
    rtw_put_le32(p + 24, (u32)tma[2] | (u32)tma[3] << 8 | (u32)tma[4] << 16 | (u32)tma[5] << 24);
    rtw_put_le32(p + 32, FIELD_PREP32(ADDR_CAM_W8_MACID, 0));   /* port 0, TSF sync port 0 */
    w9 = FIELD_PREP32(ADDR_CAM_W9_AID12, s->assoc ? (s->aid & 0xFFFu) : 0u) |
         FIELD_PREP32(ADDR_CAM_W9_SEC_ENT_MODE, RTW89_ADDR_CAM_SEC_NORMAL);
    for (i = 0; i < 7; i++) {
        w9 |= ((u32)(s->sec_ent_keyid[i] & 3u)) << (18 + 2 * i);
    }
    w10 = FIELD_PREP32(ADDR_CAM_W10_SEC_ENT_VALID, s->sec_valid) | (u32)s->sec_ent[0] << 8 |
          (u32)s->sec_ent[1] << 16 | (u32)s->sec_ent[2] << 24;
    w11 = (u32)s->sec_ent[3] | (u32)s->sec_ent[4] << 8 | (u32)s->sec_ent[5] << 16 | (u32)s->sec_ent[6] << 24;
    rtw_put_le32(p + 36, w9);
    rtw_put_le32(p + 40, w10);
    rtw_put_le32(p + 44, w11);
    rtw_put_le32(p + 48, FIELD_PREP32(ADDR_CAM_W12_BSSID_IDX, 0) | FIELD_PREP32(ADDR_CAM_W12_BSSID_OFFSET, 0) |
                         FIELD_PREP32(ADDR_CAM_W12_BSSID_LEN, BSSID_CAM_ENT_SIZE));
    rtw_put_le32(p + 52, FIELD_PREP32(ADDR_CAM_W13_BSSID_VALID, 1) |
                         FIELD_PREP32(ADDR_CAM_W13_BSSID_MASK, RTW89_BSSID_MATCH_ALL) |
                         (u32)tma[0] << 16 | (u32)tma[1] << 24);
    rtw_put_le32(p + 56, (u32)tma[2] | (u32)tma[3] << 8 | (u32)tma[4] << 16 | (u32)tma[5] << 24);
    return RTW_H2C_ADDR_CAM_LEN;
}

/* one CMAC table field: the value in dword Dw (1..8), its mask in Dw + 8 */
static void
cmc_set(u8 *t, u32 dw, u32 mask, u32 v)
{
    rtw_put_le32(t + dw * 4, rtw_replace32(rtw_get_le32(t + dw * 4), v, mask));
    rtw_put_le32(t + (dw + 8) * 4, rtw_get_le32(t + (dw + 8) * 4) | mask);
}

/* rtw89_fw_h2c_default_cmac_tbl (H2C_FUNC_MAC_CCTLINFO_UD), two TX paths */
u32
rtw_h2c_default_cmac(u8 *t)
{
    u32 i;

    for (i = 0; i < RTW_H2C_CMC_LEN; i++) {
        t[i] = 0;
    }
    rtw_put_le32(t, FIELD_PREP32(GENMASK(6, 0), 0) | BIT(7));  /* MAC ID 0, operation */
    cmc_set(t, 5, GENMASK(11, 9), 0);       /* TXPWR_MODE */
    cmc_set(t, 6, GENMASK(19, 16), 3);      /* NTX_PATH_EN: RF_AB */
    cmc_set(t, 6, GENMASK(21, 20), 0);      /* PATH_MAP_A */
    cmc_set(t, 6, GENMASK(23, 22), 1);      /* PATH_MAP_B */
    cmc_set(t, 6, GENMASK(25, 24), 0);      /* PATH_MAP_C */
    cmc_set(t, 6, GENMASK(27, 26), 0);      /* PATH_MAP_D */
    cmc_set(t, 6, BIT(28), 0);              /* ANTSEL_A..D */
    cmc_set(t, 6, BIT(29), 0);
    cmc_set(t, 6, BIT(30), 0);
    cmc_set(t, 6, BIT(31), 0);
    cmc_set(t, 1, BIT(21), 0);              /* MGQ_RPT_EN */
    cmc_set(t, 7, GENMASK(19, 18), 0);      /* DOPPLER_CTRL */
    cmc_set(t, 7, GENMASK(27, 24), 0);      /* TXPWR_TOLERENCE */
    return RTW_H2C_CMC_LEN;
}

/*
 * rtw89_fw_h2c_assoc_cmac_tbl for an AP without HE: no rate fallback in the
 * hardware (the firmware's rate adaptation decides after a retry), the
 * lowest rate an RTS may be repeated at, the firmware's own retry limits.
 */
u32
rtw_h2c_assoc_cmac(u8 *t, int band_5g)
{
    u32 i;

    for (i = 0; i < RTW_H2C_CMC_LEN; i++) {
        t[i] = 0;
    }
    rtw_put_le32(t, FIELD_PREP32(GENMASK(6, 0), 0) | BIT(7));
    cmc_set(t, 1, BIT(25), 1);              /* DISRTSFB */
    cmc_set(t, 1, BIT(26), 1);              /* DISDATAFB */
    cmc_set(t, 2, GENMASK(31, 28), band_5g ? RTW89_HW_RATE_OFDM6 : RTW89_HW_RATE_CCK1);    /* RTS_RTY_LOWEST_RATE */
    cmc_set(t, 2, BIT(11), 0);              /* RTS_TXCNT_LMT_SEL */
    cmc_set(t, 3, BIT(6), 0);               /* DATA_TXCNT_LMT_SEL */
    cmc_set(t, 7, BIT(17), 1);              /* ULDL: a station */
    cmc_set(t, 5, GENMASK(2, 0), 0);        /* MULTI_PORT_ID */
    cmc_set(t, 7, GENMASK(21, 20), 0);      /* NOMINAL_PKT_PADDING, 40, 80 */
    cmc_set(t, 7, GENMASK(23, 22), 0);
    cmc_set(t, 7, GENMASK(31, 30), 0);
    cmc_set(t, 6, BIT(13), 0);              /* BSR_QUEUE_SIZE_FORMAT */
    return RTW_H2C_CMC_LEN;
}

/*
 * ____rtw89_conf_tx_edca for each access category (0 BE, 1 BK, 2 VI, 3 VO,
 * 802.11's ACI and the firmware's number alike): the AP's WMM parameter
 * element, or 802.11's defaults for a station without one.
 */
void
rtw_edca_from_body(const u8 *body, u32 len, int band_5g, u32 val[4])
{
    /* AIFSN, ECWmin | ECWmax << 4, TXOP limit in 32 us (802.11 table 9-155) */
    static const u16 def[4][3] = { { 3, 0xA4, 0 }, { 7, 0xA4, 0 }, { 2, 0x43, 94 }, { 2, 0x32, 47 } };
    u32 slot = band_5g || (len >= 12 && (rtw_get_le16(body + 10) & 0x0400u) != 0) ? 9u : 20u;
    u32 sifs = band_5g ? 16u : 10u, i = 12, k;
    const u8 *w = 0;

    for (; w == 0 && i + 2 <= len && i + 2u + body[i + 1] <= len; i += 2u + body[i + 1]) {
        if (body[i] == 221 && body[i + 1] >= 24 && body[i + 2] == 0x00 && body[i + 3] == 0x50 &&
            body[i + 4] == 0xF2 && body[i + 5] == 0x02 && body[i + 6] == 0x01) {
            w = body + i + 10;      /* the four AC records */
        }
    }
    for (k = 0; k < 4; k++) {
        u32 aifsn = def[k][0], cw = def[k][1], txop = def[k][2], ac = k;

        if (w != 0) {
            ac = (w[4 * k] >> 5) & 3u;
            aifsn = w[4 * k] & 15u;
            cw = w[4 * k + 1];
            txop = rtw_get_le16(w + 4 * k + 2);
        }
        if (aifsn < 2) {
            aifsn = 2;              /* less is an AP's alone */
        }
        val[ac] = FIELD_PREP32(GENMASK(26, 16), txop & 0x7FFu) | FIELD_PREP32(GENMASK(15, 12), cw >> 4) |
                  FIELD_PREP32(GENMASK(11, 8), cw & 15u) | FIELD_PREP32(GENMASK(7, 0), aifsn * slot + sifs);
    }
}

/* rtw89_cam_get_sec_key_cmd for a 128-bit key */
u32
rtw_h2c_sec_cam(u8 *p, u8 idx, const u8 *key)
{
    u32 i;

    for (i = 0; i < RTW_H2C_SEC_CAM_LEN; i++) {
        p[i] = 0;
    }
    rtw_put_le32(p, (u32)idx | (0u << 8) | ((u32)RTW89_SEC_CAM_LEN << 16));
    rtw_put_le32(p + 4, RTW89_SEC_KEY_TYPE_CCMP128);   /* not extended, no SPP */
    for (i = 0; i < 16; i++) {
        p[8 + i] = key[i];
    }
    return RTW_H2C_SEC_CAM_LEN;
}

/* ------------------------------------------------------ the station */

/* rtw89_mac_port_update, the parts a station on port 0 needs */
static void
port_update(rtw_dev *d, int infra, u16 beacon_int)
{
    u32 v = rtw_rd32(d, R_AX_PORT_CFG_P0);

    v = rtw_replace32(v, infra ? RTW89_NET_TYPE_INFRA : RTW89_NET_TYPE_NO_LINK, B_AX_NET_TYPE_MASK);
    v &= ~B_AX_BCNTX_EN;                                    /* tx_sw_by_nettype: no beacons */
    if (infra) {
        v |= B_AX_TBTT_PROHIB_EN | B_AX_BRK_SETUP | B_AX_RX_BSSID_FIT_EN | B_AX_TSF_UDT_EN;
    } else {
        v &= ~(B_AX_TBTT_PROHIB_EN | B_AX_BRK_SETUP | B_AX_RX_BSSID_FIT_EN | B_AX_TSF_UDT_EN);
    }
    v |= B_AX_PORT_FUNC_EN;
    rtw_wr32(d, R_AX_PORT_CFG_P0, v);
    if (beacon_int != 0) {
        rtw_mask32(d, R_AX_BCN_SPACE_CFG_P0, B_AX_BCN_SPACE_MASK, beacon_int);
    }
}

static int
h2c(rtw_dev *d, rtw_sta *s, u8 cls, u8 func, const u8 *p, u32 len, int dack)
{
    int ret = rtw_fw_h2c(d, RTW_H2C_CAT_MAC, cls, func, 0, dack, p, len);

    s->h2c_sent++;
    if (ret != RTW_OK) {
        s->h2c_errors++;
        rtw_err(d, "station H2C class %u func %u: %d", cls, func, ret);
    }
    return ret;
}

static int
send_cam(rtw_dev *d, rtw_sta *s)
{
    u8 p[RTW_H2C_ADDR_CAM_LEN];

    (void)rtw_h2c_addr_cam(p, s);
    return h2c(d, s, H2C_CL_MAC_ADDR_CAM_UPDATE, H2C_FUNC_MAC_ADDR_CAM_UPD, p, sizeof(p), 1);
}

/* rtw89_mac_vif_init for the station port: not linked yet */
int
rtw_sta_create(rtw_dev *d, rtw_sta *s, const u8 *mac)
{
    u8 p[RTW_H2C_CMC_LEN];
    u32 i;
    int ret;

    for (i = 0; i < sizeof(*s); i++) {
        ((u8 *)s)[i] = 0;
    }
    for (i = 0; i < 6; i++) {
        s->mac[i] = mac[i];
    }
    port_update(d, 0, 0);
    ret = h2c(d, s, H2C_CL_MAC_MEDIA_RPT, H2C_FUNC_MAC_FWROLE_MAINTAIN, p, rtw_h2c_role_maintain(p, RTW89_ROLE_CREATE), 1);
    if (ret == RTW_OK) {
        ret = h2c(d, s, H2C_CL_MAC_MEDIA_RPT, H2C_FUNC_MAC_JOININFO, p, rtw_h2c_join_info(p, 0), 1);
    }
    if (ret == RTW_OK) {
        ret = send_cam(d, s);
    }
    if (ret == RTW_OK) {
        ret = h2c(d, s, H2C_CL_MAC_FR_EXCHG, H2C_FUNC_MAC_CCTLINFO_UD, p, rtw_h2c_default_cmac(p), 1);
    }
    s->created = ret == RTW_OK;
    return ret;
}

/* bss_info_changed(BSSID): the BSSID CAM, so the AP's frames are ours */
int
rtw_sta_set_bssid(rtw_dev *d, rtw_sta *s, const u8 *bssid)
{
    u32 i;

    for (i = 0; i < 6; i++) {
        s->bssid[i] = bssid[i];
    }
    return send_cam(d, s);
}

/* rtw89_core_sta_link_assoc for a station: linked */
int
rtw_sta_assoc(rtw_dev *d, rtw_sta *s, u16 aid, u16 beacon_int)
{
    u8 p[4];
    int ret;

    s->aid = aid;
    s->assoc = 1;
    /* Only here, not in rtw_sta_set_key: a packet number may be used once
     * per key, and frames already queued, or sent before the firmware has
     * taken the new key, are numbered from the same counter. A new key does
     * not need to start at 1. */
    s->tx_pn = 1;
    port_update(d, 1, beacon_int);
    ret = h2c(d, s, H2C_CL_MAC_MEDIA_RPT, H2C_FUNC_MAC_JOININFO, p, rtw_h2c_join_info(p, 1), 1);
    if (ret == RTW_OK) {
        ret = send_cam(d, s);
    }
    return ret;
}

/* what rtw89 sends besides at an association: the CMAC table entry and the EDCA parameters */
int
rtw_sta_link_params(rtw_dev *d, rtw_sta *s, const u8 *body, u32 len, int band_5g, int cmac, int edca)
{
    u8 p[RTW_H2C_CMC_LEN];
    u32 val[4], ac;
    int ret = RTW_OK;

    if (cmac) {
        (void)rtw_h2c_assoc_cmac(p, band_5g);
        ret = h2c(d, s, H2C_CL_MAC_FR_EXCHG, H2C_FUNC_MAC_CCTLINFO_UD, p, RTW_H2C_CMC_LEN, 1);
    }
    if (edca) {
        for (ac = 0; ac < 4; ac++) {
            val[ac] = 0;
        }
        rtw_edca_from_body(body, len, band_5g, val);
        for (ac = 0; ac < 4 && ret == RTW_OK; ac++) {
            if (val[ac] == 0) {
                continue;           /* the AP named this category twice and another never */
            }
            rtw_put_le32(p, ac << 5);       /* EDCA, band 0, WMM 0 */
            rtw_put_le32(p + 4, val[ac]);
            rtw_put_le32(p + 8, 0);
            ret = h2c(d, s, RTW_H2C_CL_MAC_FW_OFLD, H2C_FUNC_USR_EDCA, p, 12, 1);
        }
        s->edca_be = val[0];
    }
    return ret;
}

/* disassoc: unlinked, keys gone */
int
rtw_sta_disconnect(rtw_dev *d, rtw_sta *s)
{
    u8 p[4];
    u32 i;
    int ret;

    s->assoc = 0;
    s->aid = 0;
    s->sec_valid = 0;
    s->ptk_valid = 0;
    for (i = 0; i < 7; i++) {
        s->sec_ent[i] = 0;
        s->sec_ent_keyid[i] = 0;
    }
    port_update(d, 0, 0);
    ret = h2c(d, s, H2C_CL_MAC_MEDIA_RPT, H2C_FUNC_MAC_JOININFO, p, rtw_h2c_join_info(p, 0), 1);
    if (ret == RTW_OK) {
        ret = send_cam(d, s);
    }
    return ret;
}

/*
 * A CCMP key: the security CAM entry, then the address CAM entry that
 * points at it (RTW89_ADDR_CAM_SEC_NORMAL: entry 0 the pairwise key,
 * 2..4 the group keys by key ID). Security CAM indexes: 0 pairwise,
 * 1..3 group key ID 1..3 (rtw89 hands them out first free).
 */
int
rtw_sta_set_key(rtw_dev *d, rtw_sta *s, int pairwise, u8 keyid, const u8 *key)
{
    u8 p[RTW_H2C_SEC_CAM_LEN];
    u8 cam = (u8)(pairwise ? 0u : (keyid & 3u));
    u8 ent = (u8)(pairwise ? 0u : 1u + (keyid & 3u));
    int ret;

    if (!pairwise && (keyid == 0 || keyid > 3)) {
        return RTW_EINVAL;
    }
    (void)rtw_h2c_sec_cam(p, cam, key);
    ret = h2c(d, s, H2C_CL_MAC_SEC_CAM, H2C_FUNC_MAC_SEC_UPD, p, sizeof(p), 0);
    if (ret != RTW_OK) {
        return ret;
    }
    s->sec_ent[ent] = cam;
    s->sec_ent_keyid[ent] = (u8)(keyid & 3u);
    s->sec_valid = (u8)(s->sec_valid | (1u << ent));
    if (pairwise) {
        s->ptk_valid = 1;
        s->ptk_keyid = (u8)(keyid & 3u);
    }
    return send_cam(d, s);
}

/* --------------------------------------------- association elements */

/* the element Id in Body (from the fixed fields on), or NULL */
const u8 *
rtw_ie_find(const u8 *body, u32 len, u32 fixed, u8 id)
{
    u32 i = fixed;

    while (i + 2 <= len && i + 2u + body[i + 1] <= len) {
        if (body[i] == id) {
            return body + i;
        }
        i += 2u + body[i + 1];
    }
    return 0;
}

int
rtw_body_has_wmm(const u8 *body, u32 len)
{
    u32 i = 12;

    while (i + 2 <= len && i + 2u + body[i + 1] <= len) {
        if (body[i] == 221 && body[i + 1] >= 5 && body[i + 2] == 0x00 && body[i + 3] == 0x50 &&
            body[i + 4] == 0xF2 && body[i + 5] == 0x02) {
            return 1;
        }
        i += 2u + body[i + 1];
    }
    return 0;
}

/*
 * The association request's elements for the BSS whose beacon or probe
 * response body (from the Timestamp on) is Body: its SSID (or Ssid_in
 * when not NULL: a hidden network's name), its rates,
 * an RSN element (pairwise CCMP, the AP's group cipher, AKM 1 802.1X or 2
 * PSK, no PMF) when Akm is not 0, HT capabilities (20 MHz, short GI, two
 * streams) when the AP has HT, and the WMM information element when the
 * AP has WMM. RTW_OK with *Out_len, RTW_ENOTSUP when the AP's group cipher
 * is not CCMP, RTW_EINVAL when something does not fit.
 */
int
rtw_build_assoc_ies(const u8 *body, u32 len, u32 akm, const u8 *ssid_in, u32 ssid_in_len, u8 *out, u32 cap,
                    u32 *out_len)
{
    static const u8 ht_cap[26] = {
        0x2C, 0x01,             /* SM power save off, short GI 20 MHz, RX STBC 1 */
        0x17,                   /* A-MPDU 64 KB, density 8 us */
        0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,   /* RX MCS 0..15 */
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00
    };
    static const u8 wmm[7] = { 0x00, 0x50, 0xF2, 0x02, 0x00, 0x01, 0x00 };
    const u8 *ssid = rtw_ie_find(body, len, 12, 0), *rates = rtw_ie_find(body, len, 12, 1);
    const u8 *ext = rtw_ie_find(body, len, 12, 50), *rsn = rtw_ie_find(body, len, 12, 48);
    u8 r[20];
    u32 pos = 1;    /* rtw_ie_put treats 0 as failure: build from offset 1 */
    u32 i;

    if (cap < 2) {
        return RTW_EINVAL;
    }
    if (ssid_in != 0) {
        /* a hidden network: the name from Windows, not the beacon's blank one */
        pos = rtw_ie_put(out, pos, cap, 0, ssid_in, ssid_in_len);
    } else {
        pos = rtw_ie_put(out, pos, cap, 0, ssid ? ssid + 2 : r, ssid ? ssid[1] : 0u);
    }
    if (rates != 0) {
        pos = rtw_ie_put(out, pos, cap, 1, rates + 2, rates[1]);
    }
    if (ext != 0) {
        pos = rtw_ie_put(out, pos, cap, 50, ext + 2, ext[1]);
    }
    if (akm != 0) {
        /* the AP's group cipher must be CCMP (00-0F-AC:4) */
        if (rsn == 0 || rsn[1] < 6 || rsn[4] != 0x00 || rsn[5] != 0x0F || rsn[6] != 0xAC || rsn[7] != 4) {
            return RTW_ENOTSUP;
        }
        r[0] = 1;  r[1] = 0;                                    /* version 1 */
        r[2] = 0x00; r[3] = 0x0F; r[4] = 0xAC; r[5] = 4;        /* group CCMP */
        r[6] = 1;  r[7] = 0;                                    /* one pairwise */
        r[8] = 0x00; r[9] = 0x0F; r[10] = 0xAC; r[11] = 4;      /* CCMP */
        r[12] = 1; r[13] = 0;                                   /* one AKM */
        r[14] = 0x00; r[15] = 0x0F; r[16] = 0xAC; r[17] = (u8)akm;
        r[18] = 0; r[19] = 0;                                   /* capabilities: no PMF */
        pos = rtw_ie_put(out, pos, cap, 48, r, 20);
    }
    if (rtw_ie_find(body, len, 12, 45) != 0) {
        pos = rtw_ie_put(out, pos, cap, 45, ht_cap, sizeof(ht_cap));
    }
    if (rtw_body_has_wmm(body, len)) {
        pos = rtw_ie_put(out, pos, cap, 221, wmm, sizeof(wmm));
    }
    if (pos == 0) {
        return RTW_EINVAL;
    }
    for (i = 1; i < pos; i++) {
        out[i - 1] = out[i];
    }
    *out_len = pos - 1;
    return RTW_OK;
}

/* ------------------------------------------------------- data frames */

/*
 * A received data frame for Windows (in place: Out may be Frame): the FCS
 * cut, the QoS control removed (QoS data becomes data), and when the
 * hardware decrypted it the 8-byte CCMP header and the 8-byte MIC removed
 * and the Protected bit cleared. Returns the new length, 0 to drop (not
 * data, null data, four addresses, protected and not decrypted, runt, a
 * fragment, an A-MSDU: neither is put together or taken apart here, and
 * passed on they would be read as one whole frame).
 */
u32
rtw_rx_data_native(const u8 *f, u32 len, int hw_dec, u8 *out, u32 cap)
{
    u32 fc, hdr = 24, sec = 0, mic = 0, body, i;

    if (len < 24 + RTW_FCS_LEN) {
        return 0;
    }
    len -= RTW_FCS_LEN;
    fc = rtw_get_le16(f);
    if ((fc & 0x0C) != 0x08 || (fc & 0x40) != 0 || (fc & 0x0300) == 0x0300) {
        return 0;       /* not data, null/no-data subtypes, WDS */
    }
    if ((fc & 0x0400) != 0 || (f[22] & 0x0F) != 0) {
        return 0;       /* more fragments, or not the first */
    }
    if (fc & 0x80) {
        hdr = 26;       /* QoS control */
        if (len < hdr || (f[24] & 0x80) != 0) {
            return 0;   /* A-MSDU */
        }
    }
    if (fc & 0x4000) {
        if (!hw_dec) {
            return 0;
        }
        sec = 8;
        mic = 8;
    }
    if (len < hdr + sec + mic) {
        return 0;
    }
    body = len - hdr - sec - mic;
    if (24 + body > cap) {
        return 0;
    }
    /* header without QoS control; body after the security header */
    if (out != f) {
        for (i = 0; i < 24; i++) {
            out[i] = f[i];
        }
    }
    rtw_copy(out + 24, f + hdr + sec, body);
    out[0] = (u8)(out[0] & ~0x80u);     /* QoS data -> data */
    out[1] = (u8)(out[1] & ~0x40u);     /* not protected any more */
    return 24 + body;
}

/*
 * May a received data frame that came without encryption go up? On an open
 * network, yes. On a secured one only EAPOL (the 4-way handshake, and a
 * rekey may start in the clear), also before the keys are in: IEEE 802.11
 * 12.6.1.1.2 has the rest discarded. f: the frame as received, native: what
 * rtw_rx_data_native made of it.
 */
int
rtw_rx_clear_ok(const u8 *f, const u8 *native, u32 native_len, int secured)
{
    return !secured || (rtw_get_le16(f) & 0x4000) != 0 || rtw_is_eapol(native, native_len);
}

/*
 * A data frame from Windows (802.11, with or without QoS control) for the
 * hardware: our sequence number; as QoS data with Qos_tid in its QoS
 * control when Qos_tid >= 0 (block ack sessions are per TID), else as
 * plain data; and with a pairwise key the Protected bit and a CCMP header
 * with the next PN (the hardware adds the MIC and encrypts). Returns the
 * length, 0 if it does not fit or is not data.
 */
u32
rtw_tx_data_prepare(rtw_sta *s, const u8 *f, u32 len, u8 *out, u32 cap, u16 *seq_out, int qos_tid)
{
    u32 fc, hdr = 24, ohdr = qos_tid >= 0 ? 26u : 24u, body, pos, i;
    u16 seq;

    if (len < 24) {
        return 0;
    }
    fc = rtw_get_le16(f);
    if ((fc & 0x0C) != 0x08) {
        return 0;
    }
    if (fc & 0x80) {
        hdr = 26;
    }
    if (len < hdr) {
        return 0;
    }
    body = len - hdr;
    if (ohdr + 8 + body > cap) {
        return 0;
    }
    for (i = 0; i < 24; i++) {
        out[i] = f[i];
    }
    if (qos_tid >= 0) {
        out[0] = (u8)(out[0] | 0x80u);                  /* QoS data */
        out[24] = (u8)(qos_tid & 7);                    /* TID, normal ack policy */
        out[25] = 0;
    } else {
        out[0] = (u8)(out[0] & ~0x80u);
    }
    seq = (u16)(s->tx_seq & 0xFFFu);
    s->tx_seq = (u16)((s->tx_seq + 1u) & 0xFFFu);
    rtw_put_le16(out + 22, (u16)(seq << 4));
    pos = ohdr;
    if (s->ptk_valid) {
        u64 pn = s->tx_pn++;

        out[1] = (u8)(out[1] | 0x40u);
        out[pos + 0] = (u8)pn;
        out[pos + 1] = (u8)(pn >> 8);
        out[pos + 2] = 0;
        out[pos + 3] = (u8)(0x20u | ((u32)s->ptk_keyid << 6));     /* Ext IV */
        out[pos + 4] = (u8)(pn >> 16);
        out[pos + 5] = (u8)(pn >> 24);
        out[pos + 6] = (u8)(pn >> 32);
        out[pos + 7] = (u8)(pn >> 40);
        pos += 8;
    }
    rtw_copy(out + pos, f + hdr, body);
    *seq_out = seq;
    return pos + body;
}

/* an EAPOL frame (LLC/SNAP 88 8E) in an 802.11 data frame without QoS control */
int
rtw_is_eapol(const u8 *f, u32 len)
{
    u32 hdr = (rtw_get_le16(f) & 0x80) ? 26u : 24u;

    return len >= hdr + 8 && f[hdr] == 0xAA && f[hdr + 1] == 0xAA && f[hdr + 2] == 0x03 && f[hdr + 6] == 0x88 &&
           f[hdr + 7] == 0x8E;
}

int
rtw_is_eapol_key(const u8 *f, u32 len)
{
    u32 hdr = (rtw_get_le16(f) & 0x80) ? 26u : 24u;

    return rtw_is_eapol(f, len) && len >= hdr + 10 && f[hdr + 9] == 3;     /* version, type */
}

int
rtw_link_lost(u32 heard, u32 now, u32 limit)
{
    u32 silent = now - heard;

    return silent < 0x80000000u && silent > limit;
}

/* ------------------------------------------------------------ FIFO */

void
rtw_fq_init(rtw_fq *q, u8 *mem, u32 slots)
{
    q->mem = mem;
    q->slots = slots;
    q->head = q->tail = 0;
    q->drops = 0;
}

u32
rtw_fq_count(const rtw_fq *q)
{
    return q->tail - q->head;
}

int
rtw_fq_push(rtw_fq *q, const u8 *data, u32 len, u32 tag)
{
    u8 *slot;

    if (q->slots == 0 || len > RTW_FQ_SLOT - 8 || q->tail - q->head >= q->slots) {
        q->drops++;
        return 0;
    }
    slot = q->mem + (q->tail % q->slots) * RTW_FQ_SLOT;
    rtw_put_le32(slot, len);
    rtw_put_le32(slot + 4, tag);
    rtw_copy(slot + 8, data, len);
    q->tail++;
    return 1;
}

const u8 *
rtw_fq_peek(const rtw_fq *q, u32 *len, u32 *tag)
{
    const u8 *slot;

    if (q->tail == q->head) {
        return 0;
    }
    slot = q->mem + (q->head % q->slots) * RTW_FQ_SLOT;
    *len = rtw_get_le32(slot);
    if (tag != 0) {
        *tag = rtw_get_le32(slot + 4);
    }
    return slot + 8;
}

void
rtw_fq_pop(rtw_fq *q)
{
    if (q->tail != q->head) {
        q->head++;
    }
}

/* ------------------------------------------------------- TX power */

#define R_AX_PWR_RATE_CTRL          0xD200
#define B_AX_PWR_REF                GENMASK(27, 10)
#define R_AX_PWR_RATE_OFST_CTRL     0xD204
#define R_AX_PWR_BY_RATE_TABLE0     0xD2C0      /* 44 bytes: CCK 4, OFDM 8, MCS 12, DCM 4, then MCS 12, DCM 4 of 2 SS */
#define R_AX_PWR_LMT_TABLE0         0xD2EC      /* 40 bytes per TX path */
#define R_AX_PWR_RU_LMT_TABLE0      0xD33C      /* 24 bytes per TX path */
#define B_DPD_TSSI_CW               GENMASK(26, 18)
#define B_DPD_PWR_CW                GENMASK(17, 9)
#define B_DPD_REF                   GENMASK(8, 0)

/* rtw8852bx_bb_cal_txpwr_ref with no offset decrease */
u32
rtw_txpwr_ref_cw(int ref)
{
    int pwr = ref * 2 + (0x27 << 3);
    u32 bb = (u32)pwr & 7u;
    int rf = (pwr >> 3) & 0x3F;
    u32 tssi;

    if (rf < 15) {
        rf = 15;
    } else if (rf > 63) {
        rf = 63;
    }
    tssi = (u32)(0x12C + ref * 2 - (16 << 3));
    return FIELD_PREP32(B_DPD_TSSI_CW, tssi) | FIELD_PREP32(B_DPD_PWR_CW, ((u32)rf << 3) | bb) |
           FIELD_PREP32(B_DPD_REF, (u32)ref);
}

/*
 * One TX power for every rate (Half_dbm in 0.5 dBm, txpwr_factor_mac 1):
 * the by-rate table, the limit and RU limit tables of both paths all at
 * that value, no rate offsets, and rtw8852bx_set_txpwr_ref's reference.
 * A stand-in for rtw89's tables from the firmware elements (by rate,
 * limits per regulatory domain and channel), which are not ported yet.
 */
void
rtw_txpwr_default(rtw_dev *d, s8 half_dbm)
{
    u32 v = (u32)(u8)half_dbm, w = v | v << 8 | v << 16 | v << 24, a, cw;

    for (a = R_AX_PWR_BY_RATE_TABLE0; a < R_AX_PWR_BY_RATE_TABLE0 + 44; a += 4) {
        rtw_wr32(d, a, w);
    }
    rtw_mask32(d, R_AX_PWR_RATE_OFST_CTRL, GENMASK(19, 0), 0);
    for (a = R_AX_PWR_LMT_TABLE0; a < R_AX_PWR_LMT_TABLE0 + 2 * 40; a += 4) {
        rtw_wr32(d, a, w);
    }
    for (a = R_AX_PWR_RU_LMT_TABLE0; a < R_AX_PWR_RU_LMT_TABLE0 + 2 * 24; a += 4) {
        rtw_wr32(d, a, w);
    }
    rtw_mask32(d, R_AX_PWR_RATE_CTRL, B_AX_PWR_REF, 0);
    cw = rtw_txpwr_ref_cw(0);
    rtw_phy_wr32_mask(d, 0x5800 + 4, B_DPD_TSSI_CW | B_DPD_PWR_CW | B_DPD_REF, cw);   /* OFDM, path A */
    rtw_phy_wr32_mask(d, 0x7800 + 4, B_DPD_TSSI_CW | B_DPD_PWR_CW | B_DPD_REF, cw);   /* path B */
    rtw_phy_wr32_mask(d, 0x5800 + 8, B_DPD_TSSI_CW | B_DPD_PWR_CW | B_DPD_REF, cw);   /* CCK */
    rtw_phy_wr32_mask(d, 0x7800 + 8, B_DPD_TSSI_CW | B_DPD_PWR_CW | B_DPD_REF, cw);
}

/* ------------------------------------------- rate adaptation (W4c) */

#define H2C_CAT_OUTSRC                  0x2
#define H2C_CL_OUTSRC_RA                0x1
#define H2C_FUNC_OUTSRC_RA_MACIDCFG     0x0
#define RA_W0_MODE                      GENMASK(5, 1)
#define RA_W0_BW_CAP                    GENMASK(7, 6)
#define RA_W0_MACID                     GENMASK(15, 8)
#define RA_W0_INIT_RATE_LV              GENMASK(19, 18)
#define RA_W0_UPD_ALL                   BIT(20)
#define RA_W0_SGI                       BIT(21)
#define RA_W0_LDPC                      BIT(22)
#define RA_W0_STBC                      BIT(23)
#define RA_W0_SS_NUM                    GENMASK(26, 24)

/* the legacy rate (500 kb/s units) to its bit in rtw89's RA mask */
static int
legacy_bit(u8 rate)
{
    static const u8 r[12] = { 2, 4, 11, 22, 12, 18, 24, 36, 48, 72, 96, 108 };
    int i;

    for (i = 0; i < 12; i++) {
        if (r[i] == (rate & 0x7F)) {
            return i;
        }
    }
    return -1;
}

/*
 * rtw89_phy_ra_sta_update for an HT (or legacy) AP from its beacon or
 * probe response body: the rates both sides have, HT MCS 0..15 as the AP
 * receives them (our association offers HT20 2SS with short GI), CCK only
 * on 2.4 GHz, and rtw89's high-rate mask (HT rates plus OFDM 6M and CCK
 * 1M/5.5M only, the firmware brings the rest back as needed).
 */
void
rtw_ra_from_body(const u8 *body, u32 len, int band_5g, int rssi_dbm, rtw_ra *ra)
{
    const u8 *ht = rtw_ie_find(body, len, 12, 45);
    u8 ids[2] = { 1, 50 };
    u64 legacy = 0, mask = 0;
    u32 i, k;

    for (i = 0; i < 2; i++) {
        const u8 *ie = rtw_ie_find(body, len, 12, ids[i]);

        for (k = 0; ie != 0 && k < ie[1]; k++) {
            int b = legacy_bit(ie[2 + k]);

            if (b >= 0 && !(band_5g && b < 4)) {
                legacy |= 1ull << b;
            }
        }
    }
    ra->mode = 0;
    if (legacy & 0xFull) {
        ra->mode = (u8)(ra->mode | RTW_RA_MODE_CCK);
    }
    if (legacy & 0xFF0ull) {
        ra->mode = (u8)(ra->mode | RTW_RA_MODE_OFDM);
    }
    ra->ss_num = 0;
    ra->sgi = 0;
    ra->stbc = 0;
    ra->ldpc = 0;
    ra->bw = RTW_BW_20;
    if (ht != 0 && ht[1] >= 26) {
        u16 cap = (u16)(ht[2] | ht[3] << 8);

        mask = (u64)ht[5] << 12 | (u64)ht[6] << 24;     /* rx_mask[0], [1]: MCS 0..15 */
        ra->mode = (u8)(ra->mode | RTW_RA_MODE_HT);
        ra->ss_num = (u8)(ht[6] != 0 ? 1u : 0u);
        ra->sgi = (cap & 0x0020u) != 0;
        ra->stbc = (cap & 0x0300u) != 0;
        ra->ldpc = (cap & 0x0001u) != 0;
        /* high_rate_masks for two streams, the sub rates */
        mask &= 0xFF0FF000ull;
        mask |= legacy & 0x10ull;           /* RA_MASK_SUBOFDM_RATES */
        mask |= legacy & 0x05ull;           /* RA_MASK_SUBCCK_RATES */
    } else {
        mask = legacy & (0xFF0ull | 0x05ull);
    }
    ra->mask = mask;
    /* rtw89_phy_ra_assoc: the starting level from the RSSI (0..110 scale) */
    i = rssi_dbm + 110 > 0 ? (u32)(rssi_dbm + 110) : 0u;
    ra->init_lv = (u8)(i > 40 ? 1 : i > 20 ? 2 : i > 1 ? 3 : 0);
}

u8
rtw_width_from_body(const u8 *body, u32 len, u8 channel, u8 max)
{
    const u8 *ht = rtw_ie_find(body, len, 12, 45), *op = rtw_ie_find(body, len, 12, 61);
    const u8 *vht = rtw_ie_find(body, len, 12, 191), *vop = rtw_ie_find(body, len, 12, 192);
    rtw_chan c;

    if (max == RTW_BW_20 || ht == 0 || ht[1] < 26 || op == 0 || op[1] < 22 || op[2] != channel ||
        (op[3] & 0x04u) == 0 || rtw_chan_make_bw(channel, RTW_BW_40, &c) != RTW_OK ||
        (op[3] & 3u) != (c.pri_idx == 2 ? 1u : 3u)) {
        return RTW_BW_20;       /* 20 MHz, or a second channel on the side it cannot be on */
    }
    /* channel width 1: 80 MHz, or 160 with the 80 MHz our primary is in as the first segment */
    if (max >= RTW_BW_80 && vht != 0 && vht[1] >= 12 && vop != 0 && vop[1] >= 3 && vop[2] == 1 &&
        (rtw_get_le16(vht + 6) & 3u) != 3u && rtw_chan_make_bw(channel, RTW_BW_80, &c) == RTW_OK && vop[3] == c.center) {
        return RTW_BW_80;
    }
    return (ht[2] & 0x02u) != 0 ? RTW_BW_40 : RTW_BW_20;
}

/*
 * What the link's mode still lacks (rtw89 names; nothing of it is here yet):
 *
 * HE. Not a longer rate table only: what rtw89_init_he_cap offers has to be
 * there before the element may say so.
 *   request   HE capabilities (extension element 35): MAC 6 bytes, PHY 11,
 *             MCS map for 80 MHz 0xFFFA both ways (two streams, MCS 0..11),
 *             behind the VHT element. Of rtw89's bits only what works here:
 *             no HTC-HE, no BSR, no SU beamformee (rtw89_mac_bf_assoc), no
 *             A-MSDU in an A-MPDU (rtw_rx_data_native drops an A-MSDU).
 *   from AP   HE operation (extension element 36: BSS colour, RTS
 *             threshold), MU EDCA (38).
 *   chip      rtw89_phy_set_bss_color, rtw89_mac_set_he_tb,
 *             rtw89_mac_set_he_obss_narrow_bw_ru, the UL trigger power
 *             offset (cfg_txpwr_ul_tb_offset), ____rtw89_conf_tx_mu_edca;
 *             the BSS colour in the BSSID CAM.
 *   firmware  RA mode BIT(4) (RTW89_RA_MODE_HE) with get_he_ra_mask
 *             (rx_mcs_80: MCS 0..7, 0..9, 0..11 a stream at bits 12 and 24),
 *             LDPC and STBC from PHY capabilities 1 and 2, dcm_cap; CMAC
 *             table: BSR_QUEUE_SIZE_FORMAT 1, nominal padding from the PPE
 *             thresholds (__get_sta_he_pkt_padding).
 *   receive   rates 0x180 + streams and MCS are decoded (rtw_perf_rx);
 *             rtw_rate_kbps has no HE table (234, 468, 980 subcarriers;
 *             the guard interval from gi_ltf as rtw89_rxdesc_to_nl_he_eht_gi).
 *   A reply to a trigger frame goes out at the power the TSSI calibration
 *   gives, so HE comes after that calibration.
 *
 * VHT narrower than the AP (ChannelWidth 20 or 40 on an 80 MHz AP): an
 * Operating Mode Notification element (199: width, streams) in the request,
 * for an AP whose extended capabilities have bit 62.
 *
 * 40 MHz on 2.4 GHz: rtw_chan_make_bw is 5 GHz only, and a station there
 * owes the AP the overlapping BSS scan (element 74).
 */

/*
 * VHT for this link or not. At 80 MHz always (there is no HT at that width).
 * Below that only with Phy_mode 1 (registry PhyMode), on 5 GHz, and only
 * when the AP itself runs at this width (VHT operation says 20 or 40 MHz,
 * and HT operation says which): a station that sends VHT capabilities is
 * taken to receive 80 MHz, whatever its HT capabilities say, so on a wider
 * AP a narrower link stays HT. (mac80211 sends an Operating Mode
 * Notification element there; this driver has none.)
 */
int
rtw_link_vht(const u8 *body, u32 len, u8 channel, u8 bw, u32 phy_mode)
{
    const u8 *vht = rtw_ie_find(body, len, 12, 191), *vop = rtw_ie_find(body, len, 12, 192);

    if (bw == RTW_BW_80) {
        return 1;
    }
    return phy_mode >= 1 && channel > 14 && rtw_ie_find(body, len, 12, 45) != 0 && vht != 0 && vht[1] >= 12 &&
           vop != 0 && vop[1] >= 3 && vop[2] == 0 && (rtw_get_le16(vht + 6) & 3u) != 3u &&
           rtw_width_from_body(body, len, channel, RTW_BW_40) == bw;
}

/*
 * rtw89_phy_ra_sta_update's VHT branch, and HT at 40 MHz; Ra comes from
 * rtw_ra_from_body. Vht: rtw_link_vht's answer. The VHT rates are what
 * get_mcs_ra_mask gives: up to MCS 9 at 40 and 80 MHz, and at 20 MHz one
 * less than the AP's map says (MCS 9 does not exist there for one or two
 * streams; rtw89 takes one off each of the three steps).
 */
void
rtw_ra_mode(rtw_ra *ra, const u8 *body, u32 len, u8 bw, int vht_link)
{
    const u8 *ht = rtw_ie_find(body, len, 12, 45), *vht = rtw_ie_find(body, len, 12, 191);
    u32 cap, map, i, top = bw == RTW_BW_20 ? 0x80u : 0x100u;
    u64 mask = 0;
    int is_vht = 0;

    if (vht_link && bw <= RTW_BW_80 && vht != 0 && vht[1] >= 12) {
        is_vht = 1;
        cap = rtw_get_le32(vht + 2);
        map = rtw_get_le16(vht + 6);        /* what the AP receives, 2 bits a stream */
        ra->mode = (u8)((ra->mode & ~RTW_RA_MODE_HT) | RTW_RA_MODE_VHT);
        ra->ss_num = 0;
        for (i = 0; i < 2; i++, map >>= 2) {
            if ((map & 3u) != 3u) {         /* 0: MCS 0..7, 1: 0..8, 2: 0..9 */
                mask |= (u64)((top << (map & 3u)) - 1u) << (12 + 12 * i);
                ra->ss_num = (u8)i;
            }
        }
        ra->mask = (ra->mask & 0x10ull) | mask;     /* RA_MASK_SUBOFDM_RATES, 5 GHz only */
        ra->ldpc = (cap & BIT(4)) != 0;
        ra->stbc = (cap & GENMASK(10, 8)) != 0;
        /* short GI is the width's: HT's at 20 and 40 MHz, VHT's at 80 */
        if (bw == RTW_BW_80) {
            ra->sgi = (cap & BIT(5)) != 0;
        }
    }
    if (bw == RTW_BW_40 && ht != 0 && ht[1] >= 26) {
        ra->bw = bw;
        ra->sgi = (ht[2] & 0x40u) != 0;
    } else if (bw == RTW_BW_80 && is_vht) {
        ra->bw = bw;
    }
}

void
rtw_ra_wide(rtw_ra *ra, const u8 *body, u32 len, u8 bw)
{
    rtw_ra_mode(ra, body, len, bw, bw == RTW_BW_80);
}

int
rtw_assoc_ies_mode(u8 *ies, u32 cap, u32 *len, u8 bw, int ldpc, int vht_link)
{
    /* RX LDPC, short GI at 80 MHz, RX STBC 1, A-MPDU up to 1 MB, MPDUs up to
     * 3895 bytes; two streams, MCS 0..9 both ways */
    static const u8 vht[14] = { 191, 12, 0x30, 0x01, 0x80, 0x03, 0xFA, 0xFF, 0x00, 0x00, 0xFA, 0xFF, 0x00, 0x00 };
    u32 at = 0, i;
    int ht = 0;

    /* before the vendor elements, after everything else */
    while (at + 2 <= *len && at + 2u + ies[at + 1] <= *len && ies[at] != 221) {
        if (ies[at] == 45 && ies[at + 1] >= 26) {
            ht = 1;
            ies[at + 2] = (u8)(ies[at + 2] | (ldpc ? 0x01u : 0u) | (bw != RTW_BW_20 ? 0x42u : 0u));
        }
        at += 2u + ies[at + 1];
    }
    if (!vht_link || !ht) {
        return RTW_OK;
    }
    if (*len + sizeof(vht) > cap) {
        return RTW_EINVAL;
    }
    for (i = *len; i > at; i--) {
        ies[i - 1 + sizeof(vht)] = ies[i - 1];
    }
    for (i = 0; i < sizeof(vht); i++) {
        ies[at + i] = vht[i];
    }
    *len += (u32)sizeof(vht);
    return RTW_OK;
}

int
rtw_assoc_ies_add(u8 *ies, u32 cap, u32 *len, u8 bw, int ldpc)
{
    return rtw_assoc_ies_mode(ies, cap, len, bw, ldpc, bw == RTW_BW_80);
}

u32
rtw_h2c_ra(u8 *p, const rtw_ra *ra)
{
    u32 i;

    for (i = 0; i < 16; i++) {
        p[i] = 0;
    }
    rtw_put_le32(p, FIELD_PREP32(RA_W0_MODE, ra->mode) | FIELD_PREP32(RA_W0_BW_CAP, ra->bw) |
                    FIELD_PREP32(RA_W0_MACID, 0) | FIELD_PREP32(RA_W0_INIT_RATE_LV, ra->init_lv) |
                    FIELD_PREP32(RA_W0_UPD_ALL, 1) | FIELD_PREP32(RA_W0_SGI, ra->sgi ? 1u : 0u) |
                    FIELD_PREP32(RA_W0_LDPC, ra->ldpc ? 1u : 0u) | FIELD_PREP32(RA_W0_STBC, ra->stbc ? 1u : 0u) |
                    FIELD_PREP32(RA_W0_SS_NUM, ra->ss_num));
    rtw_put_le32(p + 4, (u32)ra->mask);
    rtw_put_le32(p + 8, (u32)(ra->mask >> 32) & 0x7FFFFFFFu);
    return 16;
}

int
rtw_sta_set_ra(rtw_dev *d, rtw_sta *s, const rtw_ra *ra)
{
    u8 p[16];
    int ret;

    (void)rtw_h2c_ra(p, ra);
    ret = rtw_fw_h2c(d, H2C_CAT_OUTSRC, H2C_CL_OUTSRC_RA, H2C_FUNC_OUTSRC_RA_MACIDCFG, 0, 0, p, sizeof(p));
    s->h2c_sent++;
    if (ret != RTW_OK) {
        s->h2c_errors++;
    }
    return ret;
}

/* ------------------------------------------------- block ack (W4c) */

#define H2C_CL_BA_CAM                   0xc
#define H2C_FUNC_MAC_BA_CAM             0x0

/* rtw89_fw_h2c_ba_cam (RTW89_BACAM_V0) for MAC ID 0 */
u32
rtw_h2c_ba_cam(u8 *p, int valid, u8 entry, u8 tid, u16 ssn, u16 buf_size)
{
    u32 w0 = FIELD_PREP32(GENMASK(15, 8), 0) | FIELD_PREP32(GENMASK(3, 2), entry);

    if (valid) {
        w0 |= BIT(0) | FIELD_PREP32(GENMASK(7, 4), tid) | FIELD_PREP32(GENMASK(19, 16), buf_size > 64 ? 4u : 0u) |
              BIT(1) | FIELD_PREP32(GENMASK(31, 20), ssn);
    }
    rtw_put_le32(p, w0);
    rtw_put_le32(p + 4, 0);
    return 8;
}

int
rtw_sta_ba_cam(rtw_dev *d, rtw_sta *s, int valid, u8 entry, u8 tid, u16 ssn, u16 buf_size)
{
    u8 p[8];
    int ret;

    (void)rtw_h2c_ba_cam(p, valid, entry, tid, ssn, buf_size);
    ret = rtw_fw_h2c(d, RTW_H2C_CAT_MAC, H2C_CL_BA_CAM, H2C_FUNC_MAC_BA_CAM, 0, 1, p, sizeof(p));
    s->h2c_sent++;
    if (ret != RTW_OK) {
        s->h2c_errors++;
    }
    return ret;
}

/*
 * An ADDBA request (action frame, category 3 action 0) from the AP:
 * RTW_OK with its fields, else RTW_EINVAL.
 */
int
rtw_parse_addba_req(const u8 *f, u32 len, rtw_addba *a)
{
    u16 param;

    if (len < 24 + 9 || ((rtw_get_le16(f) >> 4) & 15u) != 13 || f[24] != 3 || f[25] != 0) {
        return RTW_EINVAL;
    }
    a->token = f[26];
    param = rtw_get_le16(f + 27);
    a->amsdu = (u8)(param & 1u);
    a->tid = (u8)((param >> 2) & 15u);
    a->buf_size = (u16)(param >> 6);
    a->timeout = rtw_get_le16(f + 29);
    a->ssn = (u16)(rtw_get_le16(f + 31) >> 4);
    return RTW_OK;
}

/* our ADDBA response: accepted, immediate block ack, no A-MSDU, at most 64 */
u32
rtw_build_addba_resp(u8 *f, u32 cap, const u8 *sa, const u8 *bssid, const rtw_addba *a)
{
    u16 size = a->buf_size == 0 || a->buf_size > 64 ? 64 : a->buf_size;

    if (cap < 24 + 9) {
        return 0;
    }
    {
        u32 i;

        rtw_put_le16(f, 0x00D0);        /* action */
        rtw_put_le16(f + 2, 0);
        for (i = 0; i < 6; i++) {
            f[4 + i] = bssid[i];
            f[10 + i] = sa[i];
            f[16 + i] = bssid[i];
        }
        rtw_put_le16(f + 22, 0);
    }
    f[24] = 3;                  /* block ack */
    f[25] = 1;                  /* ADDBA response */
    f[26] = a->token;
    rtw_put_le16(f + 27, 0);    /* success */
    rtw_put_le16(f + 29, (u16)((1u << 1) | ((u32)(a->tid & 15u) << 2) | ((u32)size << 6)));
    rtw_put_le16(f + 31, a->timeout);
    return 24 + 9;
}

/*
 * Receive duplicate detection (802.11 9.3.2.11): a retried frame with the
 * sequence number last seen for its TID is a copy. Returns 1 to drop.
 */
int
rtw_rx_dup(rtw_rxdup *r, const u8 *f, u32 len)
{
    u32 fc, tid = 16;
    u16 sc;

    if (len < 24) {
        return 0;
    }
    fc = rtw_get_le16(f);
    if ((fc & 0x0C) != 0x08 || (f[4] & 1u) != 0) {
        return 0;               /* data to us only; group frames have no retries */
    }
    if ((fc & 0x80) && len >= 26) {
        tid = f[24] & 15u;
    }
    sc = rtw_get_le16(f + 22);
    if (fc & 0x0800) {
        r->retries++;
        if (r->valid & (1u << tid) && r->sc[tid] == sc) {
            r->dups++;
            return 1;
        }
    }
    r->sc[tid] = sc;
    r->valid |= 1u << tid;
    return 0;
}

/* ------------------------------------------ CCMP replay detection */

/*
 * The hardware checks a frame's MIC but not its packet number, and Windows
 * never sees the CCMP header, so the numbers are checked here (IEEE 802.11
 * 12.5.3.4.4), per TID for the pairwise key and per key ID for the group
 * keys. A block ack session delivers up to 64 frames out of order; with
 * RxReorderMs the check runs after they are in order again (w4.c PushRx),
 * without it on arrival, so not "greater than the last" but a window: a
 * number is taken once, and not at all when it is 64 or more below the
 * highest.
 *
 * A new key starts again at a low number, but frames of the old one can
 * still come until the firmware has taken the new one. So the window goes
 * on after rtw_rx_pn_key, and starts over with the first number that is far
 * below it, or with the first frame after RTW_PN_REKEY_MS; the numbers
 * below that frame's are then all taken as used.
 */
void
rtw_rx_pn_key(rtw_rxpn *r, int pairwise, u8 keyid, const u8 *key, u32 now_ms)
{
    u32 slot = pairwise ? 4u : (keyid & 3u), i, diff = 0;

    for (i = 0; i < 16; i++) {
        diff |= (u32)(r->key[slot][i] ^ key[i]);
        r->key[slot][i] = key[i];
    }
    if ((r->have & (1u << slot)) == 0) {
        r->have = (u8)(r->have | (1u << slot));
        return;                 /* the first key: the windows are new */
    }
    if (diff == 0) {
        return;                 /* the same key again must not start over */
    }
    if (pairwise) {
        for (i = 0; i < 17; i++) {
            r->ptk[i].rekey = 1;
            r->ptk[i].rekey_ms = now_ms;
        }
    } else {
        r->gtk[slot].rekey = 1;
        r->gtk[slot].rekey_ms = now_ms;
    }
}

/* f: a data frame as received, with its CCMP header. 0: drop it. */
int
rtw_rx_pn_ok(rtw_rxpn *r, const u8 *f, u32 len, u32 now_ms)
{
    u32 fc, hdr = 24, tid = 16;
    const u8 *c;
    rtw_pn_win *w;
    u64 pn, d;

    if (len < 24) {
        return 0;
    }
    fc = rtw_get_le16(f);
    if ((fc & 0x4000) == 0) {
        return 1;               /* not encrypted: rtw_rx_clear_ok decides */
    }
    if (fc & 0x80) {
        hdr = 26;
    }
    if (len < hdr + 8) {
        return 0;
    }
    if (hdr == 26) {
        tid = f[24] & 15u;
    }
    c = f + hdr;
    pn = (u64)c[0] | (u64)c[1] << 8 | (u64)c[4] << 16 | (u64)c[5] << 24 | (u64)c[6] << 32 | (u64)c[7] << 40;
    w = (f[4] & 1u) ? &r->gtk[c[3] >> 6] : &r->ptk[tid];

    if (w->rekey && (pn + 64 <= w->top || now_ms - w->rekey_ms > RTW_PN_REKEY_MS)) {
        w->rekey = 0;
        if (pn == 0) {
            r->replays++;
            return 0;
        }
        w->top = pn;
        w->seen = ~(u64)0;
        return 1;
    }
    if (pn > w->top) {
        d = pn - w->top;
        w->seen = d < 64 ? (w->seen << d) | 1u : 1u;
        w->top = pn;
        return 1;
    }
    d = w->top - pn;
    if (pn == 0 || d >= 64 || ((w->seen >> d) & 1u) != 0) {
        r->replays++;
        return 0;
    }
    w->seen |= (u64)1 << d;
    return 1;
}

/* -------------------------------------------- TX block ack (W4c) */

/* our ADDBA request: immediate block ack, no A-MSDU, timeout 0 */
u32
rtw_build_addba_req(u8 *f, u32 cap, const u8 *sa, const u8 *bssid, u8 token, u8 tid, u16 buf_size, u16 ssn)
{
    u32 i;

    if (cap < 24 + 9) {
        return 0;
    }
    rtw_put_le16(f, 0x00D0);
    rtw_put_le16(f + 2, 0);
    for (i = 0; i < 6; i++) {
        f[4 + i] = bssid[i];
        f[10 + i] = sa[i];
        f[16 + i] = bssid[i];
    }
    rtw_put_le16(f + 22, 0);
    f[24] = 3;
    f[25] = 0;
    f[26] = token;
    rtw_put_le16(f + 27, (u16)((1u << 1) | ((u32)(tid & 15u) << 2) | ((u32)buf_size << 6)));
    rtw_put_le16(f + 29, 0);
    rtw_put_le16(f + 31, (u16)((ssn & 0xFFFu) << 4));
    return 24 + 9;
}

/* the AP's ADDBA response (category 3 action 1): RTW_OK with token, status, TID, buffer size */
int
rtw_parse_addba_resp(const u8 *f, u32 len, rtw_addba *a, u16 *status)
{
    u16 param;

    if (len < 24 + 9 || ((rtw_get_le16(f) >> 4) & 15u) != 13 || f[24] != 3 || f[25] != 1) {
        return RTW_EINVAL;
    }
    a->token = f[26];
    *status = rtw_get_le16(f + 27);
    param = rtw_get_le16(f + 29);
    a->amsdu = (u8)(param & 1u);
    a->tid = (u8)((param >> 2) & 15u);
    a->buf_size = (u16)(param >> 6);
    a->timeout = rtw_get_le16(f + 31);
    a->ssn = 0;
    return RTW_OK;
}

/* the AP's A-MPDU minimum start spacing (HT capabilities, A-MPDU parameters bits 2..4) */
u8
rtw_body_ampdu_density(const u8 *body, u32 len)
{
    const u8 *ht = rtw_ie_find(body, len, 12, 45);

    return (u8)(ht != 0 && ht[1] >= 3 ? (ht[4] >> 2) & 7u : 0u);
}

/* HT MCS 0..7 data rates at 20 MHz, kb/s: long GI, short GI */
static const u32 ht20_kbps[2][8] = {
    { 6500, 13000, 19500, 26000, 39000, 52000, 58500, 65000 },
    { 7200, 14400, 21700, 28900, 43300, 57800, 65000, 72200 },
};
static const u32 legacy_kbps[12] = { 1000, 2000, 5500, 11000, 6000, 9000, 12000, 18000, 24000, 36000, 48000, 54000 };

/*
 * The firmware's RA report (C2H OUTSRC/RA/STS_RPT, struct rtw89_c2h_ra_rpt,
 * the frame after its 8-byte header): RTW_OK with what it reports. Mode
 * 0 legacy (rate 0..11), 1 HT (rate = MCS 0..15), 2 VHT, 3 HE.
 */
int
rtw_parse_ra_rpt(const u8 *c2h, u32 len, rtw_ra_rpt *r)
{
    u32 w2, w3;

    if (len < 16) {
        return RTW_EINVAL;
    }
    w2 = rtw_get_le32(c2h + 8);
    w3 = rtw_get_le32(c2h + 12);
    r->macid = (u16)(w2 & 0xFFFFu);
    r->retry = (u8)((w2 >> 16) & 0xFFu);
    r->rate = (u8)(w3 & 0x7Fu);
    r->mode = (u8)((w3 >> 8) & 3u);
    r->giltf = (u8)((w3 >> 10) & 7u);
    r->bw = (u8)((w3 >> 13) & 3u);
    r->kbps = 0;
    if (r->mode == 0 && r->rate < 12) {
        r->kbps = legacy_kbps[r->rate];
    } else if (r->mode == 1) {
        u32 mcs = r->rate & 0x1Fu;

        if (mcs < 32) {
            r->kbps = ht20_kbps[r->giltf ? 1 : 0][mcs & 7u] * ((mcs >> 3) + 1u);
        }
        if (r->bw != 0) {
            r->kbps = rtw_rate_kbps(1, (u8)(mcs & 7u), (u8)((mcs >> 3) + 1u), r->bw, r->giltf != 0);
        }
    } else if (r->mode == 2) {
        r->kbps = rtw_rate_kbps(2, r->rate & 15u, (u8)(((r->rate >> 4) & 7u) + 1u), r->bw, r->giltf != 0);
    }
    return RTW_OK;
}
