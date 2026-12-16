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
    port_update(d, 1, beacon_int);
    ret = h2c(d, s, H2C_CL_MAC_MEDIA_RPT, H2C_FUNC_MAC_JOININFO, p, rtw_h2c_join_info(p, 1), 1);
    if (ret == RTW_OK) {
        ret = send_cam(d, s);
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
        s->tx_pn = 1;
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
 * data, null data, four addresses, protected and not decrypted, runt).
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
    if (fc & 0x80) {
        hdr = 26;       /* QoS control */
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
    for (i = 0; i < body; i++) {
        out[24 + i] = f[hdr + sec + i];
    }
    out[0] = (u8)(out[0] & ~0x80u);     /* QoS data -> data */
    out[1] = (u8)(out[1] & ~0x40u);     /* not protected any more */
    return 24 + body;
}

/*
 * A data frame from Windows (802.11, no QoS control expected; a QoS
 * control is removed) for the hardware: our sequence number, and with a
 * pairwise key the Protected bit and a CCMP header with the next PN (the
 * hardware adds the MIC and encrypts). Returns the length, 0 if it does
 * not fit or is not data.
 */
u32
rtw_tx_data_prepare(rtw_sta *s, const u8 *f, u32 len, u8 *out, u32 cap, u16 *seq_out)
{
    u32 fc, hdr = 24, body, pos, i;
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
    if (24 + 8 + body > cap) {
        return 0;
    }
    for (i = 0; i < 24; i++) {
        out[i] = f[i];
    }
    out[0] = (u8)(out[0] & ~0x80u);
    seq = (u16)(s->tx_seq & 0xFFFu);
    s->tx_seq = (u16)((s->tx_seq + 1u) & 0xFFFu);
    rtw_put_le16(out + 22, (u16)(seq << 4));
    pos = 24;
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
    for (i = 0; i < body; i++) {
        out[pos + i] = f[hdr + i];
    }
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
    u32 i;

    if (q->slots == 0 || len > RTW_FQ_SLOT - 8 || q->tail - q->head >= q->slots) {
        q->drops++;
        return 0;
    }
    slot = q->mem + (q->tail % q->slots) * RTW_FQ_SLOT;
    rtw_put_le32(slot, len);
    rtw_put_le32(slot + 4, tag);
    for (i = 0; i < len; i++) {
        slot[8 + i] = data[i];
    }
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
