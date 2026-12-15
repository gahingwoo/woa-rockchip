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
    p->bw = FIELD_GET32(AX_RXD_BW_MASK, d1);
    p->crc32_err = (d3 & AX_RXD_CRC32_ERR) != 0;
    p->icv_err = (d3 & AX_RXD_ICV_ERR) != 0;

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

void
rtw_bss_list_add(rtw_bss_list *l, const rtw_bss *b, int rssi)
{
    u32 i;

    l->seen++;
    for (i = 0; i < l->count; i++) {
        if (mac_eq(l->bss[i].bssid, b->bssid)) {
            l->bss[i].beacons++;
            l->bss[i].channel = b->channel;
            if (rssi > l->bss[i].rssi) {
                l->bss[i].rssi = rssi;
            }
            return;
        }
    }
    if (l->count >= RTW_BSS_MAX) {
        l->dropped++;
        return;
    }
    l->bss[l->count] = *b;
    l->bss[l->count].beacons = 1;
    l->bss[l->count].rssi = rssi;
    l->count++;
}
