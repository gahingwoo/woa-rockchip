/*
 * rtwrx.c - what the chip writes into an RX buffer, parsed without
 * trusting it: the rxbd_info word, the AX RX descriptor
 * (rtw89_core_query_rxdesc), C2H headers and done ACKs, and 802.11
 * beacons and probe responses into a bounded BSS list.
 *
 * Layouts from Linux rtw89 (pci.h, txrx.h, core.c, fw.h), Copyright(c)
 * 2019-2022 Realtek Corporation, GPL-2.0 OR BSD-3-Clause.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "rtwcore.h"

/* struct rtw89_pci_rxbd_info */
#define RTW89_PCI_RXBD_FS           BIT(15)
#define RTW89_PCI_RXBD_LS           BIT(14)
#define RTW89_PCI_RXBD_WRITE_SIZE   GENMASK(13, 0)
#define RTW89_PCI_RXBD_TAG          GENMASK(28, 16)

/* struct rtw89_rxdesc_short / _long, AX */
#define AX_RXD_RPKT_LEN_MASK        GENMASK(13, 0)
#define AX_RXD_MAC_INFO_VLD         BIT(23)
#define AX_RXD_RPKT_TYPE_MASK       GENMASK(27, 24)
#define AX_RXD_DRV_INFO_SIZE_MASK   GENMASK(30, 28)
#define AX_RXD_LONG_RXD             BIT(31)
#define AX_RXD_PPDU_TYPE_MASK       GENMASK(3, 0)
#define AX_RXD_PPDU_CNT_MASK        GENMASK(6, 4)
#define AX_RXD_RX_DATARATE_MASK     GENMASK(24, 16)
#define AX_RXD_RX_GI_LTF_MASK       GENMASK(27, 25)
#define AX_RXD_BW_MASK              GENMASK(31, 30)
#define AX_RXD_CRC32_ERR            BIT(9)
#define AX_RXD_ICV_ERR              BIT(10)
#define AX_RXD_TYPE_MASK            GENMASK(1, 0)

/* struct rtw89_c2h_hdr, rtw89_c2h_done_ack */
#define RTW89_C2H_HDR_W0_CATEGORY   GENMASK(1, 0)
#define RTW89_C2H_HDR_W0_CLASS      GENMASK(7, 2)
#define RTW89_C2H_HDR_W0_FUNC       GENMASK(15, 8)
#define RTW89_C2H_HDR_W1_LEN        GENMASK(13, 0)

int
rtw_rx_parse(const u8 *buf, u32 buf_size, rtw_rx_pkt *p)
{
    u32 info, d0, d1, d3, rxd_len, write_size, avail;

    p->ok = 0;
    if (buf_size < 4 + 16) {
        return RTW_EINVAL;
    }
    info = rtw_get_le32(buf);
    p->fs = (info & RTW89_PCI_RXBD_FS) != 0;
    p->ls = (info & RTW89_PCI_RXBD_LS) != 0;
    p->tag = FIELD_GET32(RTW89_PCI_RXBD_TAG, info);
    write_size = FIELD_GET32(RTW89_PCI_RXBD_WRITE_SIZE, info);
    if (!p->fs || !p->ls) {
        return RTW_ENOTSUP;     /* a frame across BDs: not expected with 11.5 KB buffers */
    }

    d0 = rtw_get_le32(buf + 4);
    d1 = rtw_get_le32(buf + 8);
    d3 = rtw_get_le32(buf + 16);
    p->pkt_size = FIELD_GET32(AX_RXD_RPKT_LEN_MASK, d0);
    p->drv_info_size = FIELD_GET32(AX_RXD_DRV_INFO_SIZE_MASK, d0);
    p->long_rxdesc = (d0 & AX_RXD_LONG_RXD) != 0;
    p->pkt_type = FIELD_GET32(AX_RXD_RPKT_TYPE_MASK, d0);
    p->mac_info_valid = (d0 & AX_RXD_MAC_INFO_VLD) != 0;
    p->ppdu_type = FIELD_GET32(AX_RXD_PPDU_TYPE_MASK, d1);
    p->ppdu_cnt = FIELD_GET32(AX_RXD_PPDU_CNT_MASK, d1);
    p->data_rate = FIELD_GET32(AX_RXD_RX_DATARATE_MASK, d1);
    p->gi_ltf = FIELD_GET32(AX_RXD_RX_GI_LTF_MASK, d1);
    p->bw = FIELD_GET32(AX_RXD_BW_MASK, d1);
    p->crc32_err = (d3 & AX_RXD_CRC32_ERR) != 0;
    p->a1_match = (d3 & BIT(0)) != 0;       /* AX_RXD_A1_MATCH */
    p->icv_err = (d3 & AX_RXD_ICV_ERR) != 0;
    /* AX_RXD_HW_DEC. The MAC passes frames whose MIC is wrong up as well
     * (B_AX_A_ICV_ERR): those do not count as decrypted, as in rtw89 */
    p->hw_dec = (d3 & BIT(2)) != 0 && !p->icv_err;

    /* rtw89: offset = rxbd_info + drv_info (8-byte units); AX does not apply SHIFT */
    rxd_len = p->long_rxdesc ? 32u : 16u;
    p->offset = 4u + (p->drv_info_size << 3) + rxd_len;
    if (p->long_rxdesc) {
        if (buf_size < 4 + 32) {
            return RTW_EINVAL;
        }
        p->frame_type = FIELD_GET32(AX_RXD_TYPE_MASK, rtw_get_le32(buf + 20));
    } else {
        p->frame_type = 0;
    }

    /* rtw89_skb_put_rx_data: copy write_size - offset, at most pkt_size */
    if (write_size > buf_size || write_size < p->offset) {
        return RTW_EINVAL;
    }
    p->write_size = write_size;
    avail = write_size - p->offset;
    p->len = avail < p->pkt_size ? avail : p->pkt_size;
    p->data = buf + p->offset;
    p->ok = 1;
    return RTW_OK;
}

int
rtw_c2h_parse(const u8 *data, u32 len, rtw_c2h *c)
{
    u32 w0, w1, w2;

    if (len < 8) {
        return RTW_EINVAL;
    }
    w0 = rtw_get_le32(data);
    w1 = rtw_get_le32(data + 4);
    c->cat = (u8)FIELD_GET32(RTW89_C2H_HDR_W0_CATEGORY, w0);
    c->cls = (u8)FIELD_GET32(RTW89_C2H_HDR_W0_CLASS, w0);
    c->func = (u8)FIELD_GET32(RTW89_C2H_HDR_W0_FUNC, w0);
    c->len = (u16)FIELD_GET32(RTW89_C2H_HDR_W1_LEN, w1);
    c->is_done_ack = 0;
    c->is_rec_ack = 0;
    if (c->len > len) {
        return RTW_EINVAL;
    }
    /* RTW89_C2H_CAT_MAC, RTW89_MAC_C2H_CLASS_INFO, FUNC_REC_ACK 0 / DONE_ACK 1 */
    if (c->cat == 1 && c->cls == 0 && c->func <= 1 && c->len >= 12 && len >= 12) {
        w2 = rtw_get_le32(data + 8);
        c->h2c_cat = (u8)(w2 & 0x3);
        c->h2c_cls = (u8)((w2 >> 2) & 0x3F);
        c->h2c_func = (u8)((w2 >> 8) & 0xFF);
        if (c->func == 1) {
            c->is_done_ack = 1;
            c->h2c_return = (u8)((w2 >> 16) & 0xFF);
            c->h2c_seq = (u8)(w2 >> 24);
        } else {
            c->is_rec_ack = 1;
            c->h2c_return = 0;
            c->h2c_seq = (u8)((w2 >> 16) & 0xFF);
        }
    }
    return RTW_OK;
}

/* ---------------------------------------------------------------- BSS */

static int
mac_eq(const u8 *a, const u8 *b)
{
    u32 i;

    for (i = 0; i < 6; i++) {
        if (a[i] != b[i]) {
            return 0;
        }
    }
    return 1;
}

/*
 * A beacon (subtype 8) or probe response (5): BSSID (addr3), SSID IE (0),
 * DS parameter set (3), or the HT operation primary channel (61).
 * Ch is the channel the radio was on, the fallback without either IE.
 */
int
rtw_beacon_parse(const u8 *f, u32 len, u8 ch, rtw_bss *b)
{
    u32 fc, pos, i;
    int have_ds = 0;

    if (len < 36) {
        return RTW_EINVAL;
    }
    fc = rtw_get_le16(f);
    if ((fc & 0x0C) != 0 || (((fc >> 4) & 0xF) != 8 && ((fc >> 4) & 0xF) != 5)) {
        return RTW_ENOENT;      /* not management, or not a beacon/probe response */
    }
    for (i = 0; i < 6; i++) {
        b->bssid[i] = f[16 + i];
    }
    b->interval = rtw_get_le16(f + 32);
    b->capab = rtw_get_le16(f + 34);
    b->ssid_len = 0;
    b->ssid[0] = '\0';
    b->channel = ch;

    for (pos = 36; pos + 2 <= len;) {
        u8 id = f[pos], l = f[pos + 1];

        if (pos + 2 + l > len) {
            break;  /* truncated IE: keep what was parsed */
        }
        if (id == 0 && l <= 32) {
            for (i = 0; i < l; i++) {
                b->ssid[i] = f[pos + 2 + i];
            }
            b->ssid[l] = '\0';
            b->ssid_len = l;
        } else if (id == 3 && l == 1) {
            b->channel = f[pos + 2];
            have_ds = 1;
        } else if (id == 61 && l >= 1 && !have_ds) {
            b->channel = f[pos + 2];
        }
        pos += 2u + l;
    }
    return RTW_OK;
}

int
rtw_bss_list_add(rtw_bss_list *l, const rtw_bss *b, int rssi)
{
    u32 i, j;

    l->seen++;
    for (i = 0; i < l->count; i++) {
        rtw_bss *e = &l->bss[i];

        if (!mac_eq(e->bssid, b->bssid)) {
            continue;
        }
        e->beacons++;
        e->channel = b->channel;
        if (e->ssid_len == 0 && b->ssid_len > 0) {
            /* a probe response names a BSS whose beacon hides its SSID */
            for (j = 0; j < sizeof(e->ssid); j++) {
                e->ssid[j] = b->ssid[j];
            }
            e->ssid_len = b->ssid_len;
        }
        if (rssi > e->rssi) {
            e->rssi = rssi;
        }
        return (int)i;
    }
    if (l->count >= RTW_BSS_MAX) {
        l->dropped++;
        return -1;
    }
    l->bss[l->count] = *b;
    l->bss[l->count].beacons = 1;
    l->bss[l->count].rssi = rssi;
    l->count++;
    return (int)(l->count - 1);
}

/* the strongest report for this BSS; -128 means unknown */
void
rtw_bss_set_rssi(rtw_bss_list *l, int idx, int rssi)
{
    if (idx < 0 || (u32)idx >= l->count) {
        return;
    }
    if (rssi > l->bss[idx].rssi) {
        l->bss[idx].rssi = rssi;
    }
}

void
rtw_bss_sort(rtw_bss_list *l)
{
    u32 i, j;

    /* insertion sort: at most RTW_BSS_MAX entries */
    for (i = 1; i < l->count; i++) {
        rtw_bss t = l->bss[i];

        for (j = i; j > 0 && l->bss[j - 1].rssi < t.rssi; j--) {
            l->bss[j] = l->bss[j - 1];
        }
        l->bss[j] = t;
    }
}

u32
rtw_ssid_utf16(const rtw_bss *b, u16 *out, u32 chars)
{
    const u8 *s = (const u8 *)b->ssid;
    u32 i = 0, n = 0, len = b->ssid_len > 32 ? 32 : b->ssid_len;

    if (chars == 0) {
        return 0;
    }
    while (i < len && n + 1 < chars) {
        u32 c = s[i], extra = 0, k;

        if (c < 0x80) {
            extra = 0;
        } else if (c >= 0xC2 && c < 0xE0) {
            c &= 0x1F;
            extra = 1;
        } else if (c >= 0xE0 && c < 0xF0) {
            c &= 0x0F;
            extra = 2;
        } else if (c >= 0xF0 && c < 0xF5) {
            c &= 0x07;
            extra = 3;
        } else {
            c = '?';
        }
        if (i + extra >= len && extra != 0) {
            c = '?';    /* truncated sequence: one '?' for its lead byte */
            extra = 0;
        }
        for (k = 1; k <= extra; k++) {
            if ((s[i + k] & 0xC0) != 0x80) {
                c = '?';
                extra = k - 1;
                break;
            }
            c = (c << 6) | (s[i + k] & 0x3Fu);
        }
        /* overlong or surrogate code points */
        if ((extra == 2 && (c < 0x800 || (c >= 0xD800 && c <= 0xDFFF))) || (extra == 3 && (c < 0x10000 || c > 0x10FFFF))) {
            c = '?';
        }
        i += 1 + extra;
        if (c < 0x20 || c == 0x7F) {
            c = '?';
        }
        if (c >= 0x10000) {
            if (n + 2 >= chars) {
                break;
            }
            c -= 0x10000;
            out[n++] = (u16)(0xD800 + (c >> 10));
            out[n++] = (u16)(0xDC00 + (c & 0x3FF));
        } else {
            out[n++] = (u16)c;
        }
    }
    out[n] = 0;
    return n;
}

/* ------------------------------------------------------ the scan store */

void
rtw_scan_store_reset(rtw_scan_store *s)
{
    s->count = 0;
    s->body_used = 0;
    s->dropped = 0;
    s->too_long = 0;
}

int
rtw_scan_store_add(rtw_scan_store *s, const rtw_bss *b, const u8 *frame, u32 len)
{
    rtw_scan_entry *e = 0;
    u32 i, k, body_len;
    u8 probe;

    if (len < RTW_80211_HDR + 12 + RTW_FCS_LEN) {
        return -1;
    }
    body_len = len - RTW_80211_HDR - RTW_FCS_LEN;
    if (body_len > RTW_SCAN_BODY_MAX) {
        s->too_long++;
        return -1;
    }
    probe = (u8)(((rtw_get_le16(frame) >> 4) & 0xFu) == 5u);
    for (i = 0; i < s->count; i++) {
        if (mac_eq(s->e[i].bssid, b->bssid)) {
            e = &s->e[i];
            break;
        }
    }
    /* a probe response names a hidden SSID: a beacon does not replace it */
    if (e != 0 && e->probe_resp && !probe) {
        e->heard++;
        return (int)i;
    }
    if (e == 0 || e->len < body_len) {
        if (s->body_used + body_len > RTW_SCAN_BODY) {
            s->dropped++;
            return e != 0 ? (int)i : -1;    /* the old body stays */
        }
        if (e == 0) {
            if (s->count >= RTW_SCAN_MAX) {
                s->dropped++;
                return -1;
            }
            i = s->count++;
            e = &s->e[i];
            for (k = 0; k < 6; k++) {
                e->bssid[k] = b->bssid[k];
            }
            e->rssi = -128;
            e->heard = 0;
        }
        e->off = s->body_used;
        s->body_used += body_len;
    }
    for (k = 0; k < body_len; k++) {
        s->body[e->off + k] = frame[RTW_80211_HDR + k];
    }
    e->len = body_len;
    e->probe_resp = probe;
    e->channel = b->channel;
    e->heard++;
    return (int)i;
}

void
rtw_scan_store_set_rssi(rtw_scan_store *s, int idx, int rssi)
{
    if (idx < 0 || (u32)idx >= s->count) {
        return;
    }
    /* the latest report: the body is the latest frame's too */
    s->e[idx].rssi = rssi;
}

/* ---------------------------------------------------- the RXQ handler */

void
rtw_rx_link(rtw_rx_stats *s, const u8 *bssid)
{
    u32 i;

    s->link_on = (u8)(bssid != 0);
    s->link_rssis = 0;
    s->link_rssi16 = 0;
    for (i = 0; i < 8; i++) {
        s->ppdu_link[i] = 0;
    }
    for (i = 0; i < 6 && bssid != 0; i++) {
        s->link_bssid[i] = bssid[i];
    }
}

/* one report, averaged over about eight: beacons alone make that a second */
static void
link_rssi_add(rtw_rx_stats *s, int rssi)
{
    if (s->link_rssis++ == 0) {
        s->link_rssi16 = rssi * 16;
    } else {
        s->link_rssi16 += (rssi * 16 - s->link_rssi16) / 8;
    }
}

void
rtw_rx_handle(rtw_rx_stats *s, const u8 *buf, u32 size)
{
    rtw_rx_pkt p;
    rtw_c2h h;
    rtw_bss b;
    int idx, rssi;

    if (rtw_rx_parse(buf, size, &p) != RTW_OK) {
        s->bad++;
        return;
    }
    switch (p.pkt_type) {
    case RTW89_CORE_RX_TYPE_C2H:
        if (rtw_c2h_parse(p.data, p.len, &h) == RTW_OK) {
            s->c2h++;
            s->last_c2h = h;
            if (h.is_done_ack) {
                s->c2h_done_ack++;
            }
            /* RTW89_C2H_CAT_OUTSRC, RTW89_PHY_C2H_CLASS_RA, RTW89_PHY_C2H_FUNC_STS_RPT */
            if (h.cat == 2 && h.cls == 1 && h.func == 0 && p.len >= 16) {
                u32 i;

                s->ra_rpts++;
                for (i = 0; i < 16; i++) {
                    s->ra_rpt[i] = p.data[i];
                }
            }
        }
        break;
    case RTW89_CORE_RX_TYPE_WIFI:
        s->wifi++;
        if (p.crc32_err) {
            s->crc++;
            break;
        }
        /* data or management with the AP as transmitter (address 2) */
        s->ppdu_link[p.ppdu_cnt & 7u] = (u8)(s->link_on && p.len >= RTW_80211_HDR && (p.data[0] & 0x04u) == 0 &&
                                             mac_eq(p.data + 10, s->link_bssid));
        if (rtw_beacon_parse(p.data, p.len, s->channel, &b) == RTW_OK) {
            s->beacons++;
            if (s->chan_idx < RTW_RX_CHANNELS_MAX) {
                s->chan_rx[s->chan_idx]++;
            }
            idx = rtw_bss_list_add(&s->bss, &b, -128);
            s->ppdu_bss[p.ppdu_cnt & 7u] = idx + 1;
            if (s->scan != 0) {
                s->ppdu_scan[p.ppdu_cnt & 7u] = rtw_scan_store_add(s->scan, &b, p.data, p.len) + 1;
            }
        }
        if (s->frame_fn != 0) {
            s->frame_fn(s->frame_ctx, &p);
        }
        break;
    case RTW89_CORE_RX_TYPE_PPDU_STAT:
        s->ppdu++;
        if (s->scan != 0 && s->ppdu_scan[p.ppdu_cnt & 7u] > 0 &&
            rtw_ppdu_rssi(p.data, p.len, p.mac_info_valid, &rssi) == RTW_OK) {
            rtw_scan_store_set_rssi(s->scan, s->ppdu_scan[p.ppdu_cnt & 7u] - 1, rssi);
        }
        s->ppdu_scan[p.ppdu_cnt & 7u] = 0;
        if (s->ppdu_link[p.ppdu_cnt & 7u] &&
            rtw_ppdu_rssi(p.data, p.len, p.mac_info_valid, &rssi) == RTW_OK) {
            link_rssi_add(s, rssi);
        }
        s->ppdu_link[p.ppdu_cnt & 7u] = 0;
        idx = s->ppdu_bss[p.ppdu_cnt & 7u] - 1;
        if (idx < 0) {
            s->ppdu_unmatched++;
        } else if (rtw_ppdu_rssi(p.data, p.len, p.mac_info_valid, &rssi) == RTW_OK) {
            rtw_bss_set_rssi(&s->bss, idx, rssi);
            s->ppdu_rssi++;
        } else {
            s->ppdu_bad++;
        }
        s->ppdu_bss[p.ppdu_cnt & 7u] = 0;
        break;
    default:
        s->other++;
        break;
    }
}

/* -------------------------------------------------------- PPDU status */

/* struct rtw89_rxinfo (AX) and struct rtw89_phy_sts_hdr */
#define RTW89_RXINFO_W0_USR_NUM         GENMASK(3, 0)
#define RTW89_RXINFO_W0_RX_CNT_VLD      BIT(29)
#define RTW89_RXINFO_W1_PLCP_LEN        GENMASK(23, 16)
#define RTW89_PPDU_MAC_INFO_USR_SIZE    4u
#define RTW89_PPDU_MAC_INFO_SIZE        8u
#define RTW89_PPDU_MAC_RX_CNT_SIZE      96u
#define RTW8852B_PPDU_MAX_USR           4u
#define RTW89_PHY_STS_HDR_W0_VALID      BIT(7)
#define RTW89_PHY_STS_HDR_W0_LEN        GENMASK(15, 8)
#define RTW89_PHY_STS_HDR_W0_RSSI_AVG   GENMASK(31, 24)

int
rtw_ppdu_rssi(const u8 *data, u32 len, int mac_info_valid, int *rssi_dbm)
{
    u32 off = 0, w0, usr, rssi;

    if (mac_info_valid) {
        if (len < RTW89_PPDU_MAC_INFO_SIZE) {
            return RTW_EINVAL;
        }
        w0 = rtw_get_le32(data);
        usr = FIELD_GET32(RTW89_RXINFO_W0_USR_NUM, w0);
        if (usr > RTW8852B_PPDU_MAX_USR) {
            return RTW_EINVAL;
        }
        off = RTW89_PPDU_MAC_INFO_SIZE + usr * RTW89_PPDU_MAC_INFO_USR_SIZE;
        if (usr & 1u) {
            off += RTW89_PPDU_MAC_INFO_USR_SIZE;    /* 8-byte alignment */
        }
        if (w0 & RTW89_RXINFO_W0_RX_CNT_VLD) {
            off += RTW89_PPDU_MAC_RX_CNT_SIZE;
        }
        off += FIELD_GET32(RTW89_RXINFO_W1_PLCP_LEN, rtw_get_le32(data + 4)) << 3;
    }
    if (off > len || len - off < 8) {
        return RTW_EINVAL;
    }
    w0 = rtw_get_le32(data + off);
    if (!(w0 & RTW89_PHY_STS_HDR_W0_VALID) || (FIELD_GET32(RTW89_PHY_STS_HDR_W0_LEN, w0) << 3) != len - off) {
        return RTW_EINVAL;
    }
    rssi = FIELD_GET32(RTW89_PHY_STS_HDR_W0_RSSI_AVG, w0);
    if (rssi == 0) {
        return RTW_ENOENT;
    }
    /* RTW89_RSSI_RAW_TO_DBM: half-dB steps above -110 dBm */
    *rssi_dbm = (int)(rssi >> 1) - 110;
    return RTW_OK;
}
