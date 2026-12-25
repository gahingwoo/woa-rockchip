/*
 * rtwtx.c - the transmit side of the portable core (W4b groundwork, not
 * used by the driver yet): the TX WD descriptor rtw89_core_fill_txdesc
 * writes for the RTL8852B, the WD page rtw89_pci_txwd_submit builds
 * (descriptor, wp_info with the page's sequence, one addr_info), the
 * per-channel WD pool with a bounce area per page, submitting a frame on
 * ACH0..3 or CH8, the RPQ release reports that free the pages
 * (rtw89_pci_release_rpp), and the 802.11 management frames a station
 * sends (probe request, authentication, association request,
 * deauthentication and disassociation).
 *
 * Layouts from Linux rtw89 (txrx.h, core.c, pci.c, pci.h), Copyright(c)
 * 2019-2022 Realtek Corporation, GPL-2.0 OR BSD-3-Clause.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "rtwcore.h"

/* struct rtw89_txwd_body / rtw89_txwd_info (txrx.h) */
#define TXWD_BODY0_WP_OFFSET        GENMASK(31, 24)
#define TXWD_BODY0_WD_INFO_EN       BIT(22)
#define TXWD_BODY0_CHANNEL_DMA      GENMASK(19, 16)
#define TXWD_BODY0_HDR_LLC_LEN      GENMASK(15, 11)
#define TXWD_BODY0_WD_PAGE          BIT(7)
#define TXWD_BODY0_HW_SSN_SEL       GENMASK(3, 2)
#define TXWD_BODY0_HW_SSN_MODE      GENMASK(1, 0)
#define TXWD_BODY2_MACID            GENMASK(30, 24)
#define TXWD_BODY2_TID_INDICATE     BIT(23)
#define TXWD_BODY2_QSEL             GENMASK(22, 17)
#define TXWD_BODY2_TXPKT_SIZE       GENMASK(13, 0)
#define TXWD_BODY3_BK               BIT(13)
#define TXWD_BODY3_AGG_EN           BIT(12)
#define TXWD_BODY3_SW_SEQ           GENMASK(11, 0)
#define TXWD_INFO0_USE_RATE         BIT(30)
#define TXWD_INFO0_DATA_BW          GENMASK(29, 28)
#define TXWD_INFO0_GI_LTF           GENMASK(27, 25)
#define TXWD_INFO0_DATA_RATE        GENMASK(24, 16)
#define TXWD_INFO0_DATA_STBC        BIT(12)
#define TXWD_INFO0_DATA_LDPC        BIT(11)
#define TXWD_INFO0_DISDATAFB        BIT(10)
#define TXWD_INFO0_MULTIPORT_ID     GENMASK(6, 4)
#define TXWD_INFO1_DATA_TXCNT_LMT_SEL BIT(31)
#define TXWD_INFO1_DATA_TXCNT_LMT   GENMASK(30, 25)
#define TXWD_INFO1_DATA_RTY_LOWEST_RATE GENMASK(24, 16)
#define TXWD_INFO1_MAX_AGGNUM       GENMASK(7, 0)
#define TXWD_INFO2_AMPDU_DENSITY    GENMASK(20, 18)
#define TXWD_INFO2_SEC_TYPE         GENMASK(12, 9)
#define TXWD_INFO2_SEC_HW_ENC       BIT(8)
#define TXWD_INFO2_SEC_CAM_IDX      GENMASK(7, 0)
#define TXWD_INFO3_SPE_RPT          BIT(10)
#define TXWD_INFO4_HW_RTS_EN        BIT(31)
#define TXWD_INFO4_RTS_EN           BIT(27)
#define TXWD_INFO4_SW_DEFINE        GENMASK(3, 0)

/* pci.h */
#define PCI_TXWP_VALID              BIT(15)
#define PCI_ADDR_MSDU_LS            BIT(15)
#define PCI_ADDR_HIGH_MASK          GENMASK(13, 6)
#define PCI_ADDR_NUM(x)             ((x) & GENMASK(5, 0))
#define PCI_RPP_SEQ                 GENMASK(30, 16)
#define PCI_RPP_TX_STATUS           GENMASK(15, 13)
#define PCI_RPP_QSEL                GENMASK(12, 8)
#define PCI_RPP_MACID               GENMASK(7, 0)

/* rtw89_core_get_ch_dma (AX) */
u8
rtw_qsel_to_ch(u8 qsel)
{
    switch (qsel) {
    case RTW89_TX_QSEL_BK_0: case RTW89_TX_QSEL_BK_1: case RTW89_TX_QSEL_BK_2: case RTW89_TX_QSEL_BK_3:
        return RTW89_TXCH_ACH1;
    case RTW89_TX_QSEL_VI_0: case RTW89_TX_QSEL_VI_1: case RTW89_TX_QSEL_VI_2: case RTW89_TX_QSEL_VI_3:
        return RTW89_TXCH_ACH2;
    case RTW89_TX_QSEL_VO_0: case RTW89_TX_QSEL_VO_1: case RTW89_TX_QSEL_VO_2: case RTW89_TX_QSEL_VO_3:
        return RTW89_TXCH_ACH3;
    case RTW89_TX_QSEL_B0_MGMT:
        return RTW89_TXCH_CH8;
    case RTW89_TX_QSEL_B0_HI:
        return RTW89_TXCH_CH9;
    default:
        return RTW89_TXCH_ACH0;     /* BE, and rtw89's fallback */
    }
}

/* rtw89_core_get_qsel: the 802.1D priority (TID) to a queue */
u8
rtw_tid_to_qsel(u8 tid)
{
    switch (tid & 7u) {
    case 1: case 2: return RTW89_TX_QSEL_BK_0;
    case 4: case 5: return RTW89_TX_QSEL_VI_0;
    case 6: case 7: return RTW89_TX_QSEL_VO_0;
    default: return RTW89_TX_QSEL_BE_0;
    }
}

u32
rtw_txwd_fill(const rtw_tx_desc *t, u8 *wd)
{
    u32 i;

    for (i = 0; i < RTW_TXWD_BODY_SIZE + RTW_TXWD_INFO_SIZE; i++) {
        wd[i] = 0;
    }
    rtw_put_le32(wd + 0, FIELD_PREP32(TXWD_BODY0_WP_OFFSET, t->wp_offset) |
                         FIELD_PREP32(TXWD_BODY0_WD_INFO_EN, t->en_wd_info ? 1u : 0u) |
                         FIELD_PREP32(TXWD_BODY0_CHANNEL_DMA, t->ch_dma) |
                         FIELD_PREP32(TXWD_BODY0_HDR_LLC_LEN, t->hdr_llc_len) |
                         FIELD_PREP32(TXWD_BODY0_WD_PAGE, t->wd_page ? 1u : 0u) |
                         FIELD_PREP32(TXWD_BODY0_HW_SSN_SEL, t->hw_ssn_sel) |
                         FIELD_PREP32(TXWD_BODY0_HW_SSN_MODE, t->hw_seq_mode));
    rtw_put_le32(wd + 8, FIELD_PREP32(TXWD_BODY2_TID_INDICATE, t->tid_indicate ? 1u : 0u) |
                         FIELD_PREP32(TXWD_BODY2_QSEL, t->qsel) |
                         FIELD_PREP32(TXWD_BODY2_TXPKT_SIZE, t->pkt_size) |
                         FIELD_PREP32(TXWD_BODY2_MACID, t->mac_id));
    rtw_put_le32(wd + 12, FIELD_PREP32(TXWD_BODY3_SW_SEQ, t->seq) |
                          FIELD_PREP32(TXWD_BODY3_AGG_EN, t->agg_en ? 1u : 0u) |
                          FIELD_PREP32(TXWD_BODY3_BK, t->bk ? 1u : 0u));
    if (!t->en_wd_info) {
        return RTW_TXWD_BODY_SIZE;
    }
    wd += RTW_TXWD_BODY_SIZE;
    rtw_put_le32(wd + 0, FIELD_PREP32(TXWD_INFO0_USE_RATE, t->use_rate ? 1u : 0u) |
                         FIELD_PREP32(TXWD_INFO0_DATA_BW, t->data_bw) |
                         FIELD_PREP32(TXWD_INFO0_GI_LTF, t->gi_ltf) |
                         FIELD_PREP32(TXWD_INFO0_DATA_RATE, t->data_rate) |
                         FIELD_PREP32(TXWD_INFO0_DATA_STBC, t->stbc ? 1u : 0u) |
                         FIELD_PREP32(TXWD_INFO0_DATA_LDPC, t->ldpc ? 1u : 0u) |
                         FIELD_PREP32(TXWD_INFO0_DISDATAFB, t->dis_data_fb ? 1u : 0u) |
                         FIELD_PREP32(TXWD_INFO0_MULTIPORT_ID, t->port));
    rtw_put_le32(wd + 4, FIELD_PREP32(TXWD_INFO1_MAX_AGGNUM, t->ampdu_num) |
                         FIELD_PREP32(TXWD_INFO1_DATA_RTY_LOWEST_RATE, t->data_retry_lowest_rate) |
                         FIELD_PREP32(TXWD_INFO1_DATA_TXCNT_LMT_SEL, t->tx_cnt_lmt_en ? 1u : 0u) |
                         FIELD_PREP32(TXWD_INFO1_DATA_TXCNT_LMT, t->tx_cnt_lmt));
    rtw_put_le32(wd + 8, FIELD_PREP32(TXWD_INFO2_AMPDU_DENSITY, t->ampdu_density) |
                         FIELD_PREP32(TXWD_INFO2_SEC_TYPE, t->sec_type) |
                         FIELD_PREP32(TXWD_INFO2_SEC_HW_ENC, t->sec_en ? 1u : 0u) |
                         FIELD_PREP32(TXWD_INFO2_SEC_CAM_IDX, t->sec_cam_idx));
    rtw_put_le32(wd + 12, FIELD_PREP32(TXWD_INFO3_SPE_RPT, t->report ? 1u : 0u));
    /* rtw89_build_txwd_info4: RTS for unicast, hardware RTS always */
    rtw_put_le32(wd + 16, FIELD_PREP32(TXWD_INFO4_RTS_EN, t->is_bmc ? 0u : 1u) |
                          FIELD_PREP32(TXWD_INFO4_HW_RTS_EN, 1u) |
                          FIELD_PREP32(TXWD_INFO4_SW_DEFINE, t->sn));
    return RTW_TXWD_BODY_SIZE + RTW_TXWD_INFO_SIZE;
}

u32
rtw_txwd_page(const rtw_tx_desc *t, u8 *page, u16 wd_seq, u64 frame_dma, u16 frame_len)
{
    u32 n = rtw_txwd_fill(t, page), i;

    /* rtw89_pci_tx_wp_info: seq0 carries the page's sequence for the release report */
    rtw_put_le16(page + n, (u16)(wd_seq | PCI_TXWP_VALID));
    for (i = 2; i < RTW_TXWP_INFO_SIZE; i++) {
        page[n + i] = 0;
    }
    n += RTW_TXWP_INFO_SIZE;
    /* rtw89_pci_fill_txaddr_info: one buffer, the whole frame */
    rtw_put_le16(page + n, frame_len);
    rtw_put_le16(page + n + 2, (u16)(PCI_ADDR_MSDU_LS | PCI_ADDR_NUM(1) |
                                     FIELD_PREP32(PCI_ADDR_HIGH_MASK, (u32)(frame_dma >> 32))));
    rtw_put_le32(page + n + 4, (u32)frame_dma);
    return n + RTW_TXADDR_INFO_SIZE;
}

/* rtw89_core_tx_update_desc_info + _mgmt_info, band 0, the station's MAC ID */
void
rtw_tx_desc_mgmt(rtw_tx_desc *t, u16 len, int is_bmc, u8 band, u8 mac_id)
{
    u32 i;

    for (i = 0; i < sizeof(*t); i++) {
        ((u8 *)t)[i] = 0;
    }
    t->pkt_size = len;
    t->is_bmc = (u8)(is_bmc != 0);
    t->wd_page = 1;
    t->qsel = RTW89_TX_QSEL_B0_MGMT;
    t->ch_dma = rtw_qsel_to_ch(t->qsel);
    t->mac_id = mac_id;
    t->hw_ssn_sel = 1;      /* RTW89_MGMT_HW_SSN_SEL: the hardware numbers it */
    t->hw_seq_mode = 1;     /* RTW89_MGMT_HW_SEQ_MODE */
    t->en_wd_info = 1;      /* a fixed rate */
    t->use_rate = 1;
    t->dis_data_fb = 1;
    t->data_rate = band == RTW89_BAND_2G ? RTW89_HW_RATE_CCK1 : RTW89_HW_RATE_OFDM6;
}

/* rtw89_core_tx_update_data_info without keys or aggregation: firmware rate adaptation */
void
rtw_tx_desc_data(rtw_tx_desc *t, u16 len, int is_bmc, u8 tid, u8 band, u8 mac_id, u16 seq)
{
    u32 i;
    u8 x = (u8)(tid & 7u);

    for (i = 0; i < sizeof(*t); i++) {
        ((u8 *)t)[i] = 0;
    }
    t->pkt_size = len;
    t->is_bmc = (u8)(is_bmc != 0);
    t->wd_page = 1;
    t->seq = (u16)(seq & 0xFFFu);
    t->qsel = rtw_tid_to_qsel(x);
    t->ch_dma = rtw_qsel_to_ch(t->qsel);
    t->tid_indicate = (u8)(x == 2 || x == 3 || x == 5 || x == 7);   /* rtw89_core_get_tid_indicate */
    t->mac_id = mac_id;
    t->en_wd_info = 1;
    t->data_retry_lowest_rate = band == RTW89_BAND_2G ? RTW89_HW_RATE_CCK1 : RTW89_HW_RATE_OFDM6;
}

/* ------------------------------------------------------------ the pool */

int
rtw_tx_pool_init(rtw_dev *d, u32 ch, u8 *va, u64 dma, u16 slots)
{
    rtw_wd_pool *p;

    if (ch >= RTW89_TXCH_NUM || ch == RTW89_TXCH_CH12 || slots < 2 || slots > RTW_TX_POOL_MAX) {
        return RTW_EINVAL;
    }
    p = &d->wd[ch];
    p->va = va;
    p->dma = dma;
    p->slots = slots;
    p->next = 0;
    p->busy = 0;
    p->sent = p->released = p->bad_release = p->full = 0;
    return RTW_OK;
}

/* TX BDs the hardware has not consumed yet on this ring */
static u32
ring_used(rtw_dev *d, u32 ch)
{
    rtw_ring *r = &d->tx[ch];
    u32 hw = rtw_pci_txbd_hw_idx(d, ch) % r->len;

    return (u32)((r->wp + r->len - hw) % r->len);
}

int
rtw_tx_submit(rtw_dev *d, const rtw_tx_desc *t, const u8 *frame, u16 len)
{
    rtw_wd_pool *p;
    rtw_ring *r;
    rtw_tx_desc td = *t;
    u32 slot, n;
    u8 *page, *bd, wd[RTW_TXWD_PAGE_SIZE];
    u64 page_dma;

    if (t->ch_dma >= RTW89_TXCH_NUM || t->ch_dma == RTW89_TXCH_CH12 || !d->powered) {
        return RTW_EINVAL;
    }
    p = &d->wd[t->ch_dma];
    r = &d->tx[t->ch_dma];
    if (p->slots == 0 || r->len == 0 || len == 0 || len > RTW_TX_SLOT_SIZE - RTW_TXWD_PAGE_SIZE) {
        return RTW_EINVAL;
    }
    /* a page comes back with its release report; the BD with the hardware index */
    if (p->busy >= (u32)p->slots - 1u || ring_used(d, t->ch_dma) >= (u32)r->len - 1u) {
        p->full++;
        return RTW_ENOSPC;
    }
    slot = p->next;
    page = p->va + slot * RTW_TX_SLOT_SIZE;
    page_dma = p->dma + (u64)slot * RTW_TX_SLOT_SIZE;
    rtw_copy_out(page + RTW_TXWD_PAGE_SIZE, frame, len);
    td.pkt_size = len;
    n = rtw_txwd_page(&td, wd, (u16)slot, page_dma + RTW_TXWD_PAGE_SIZE, len);
    rtw_copy_out(page, wd, n);

    bd = r->va + (u32)r->wp * RTW_BD_SIZE;
    rtw_put_le16(bd + 0, (u16)n);
    rtw_put_le16(bd + 2, (u16)(RTW89_PCI_TXBD_OPT_LS | FIELD_PREP32(RTW89_PCI_TXBD_OPT_DMA_HI,
                                                                      (u32)(page_dma >> 32))));
    rtw_put_le32(bd + 4, (u32)page_dma);
    p->next = (u16)((slot + 1u) % p->slots);
    p->busy++;
    p->sent++;
    r->wp = (u16)((r->wp + 1u) % r->len);
    rtw_wmb(d);
    rtw_wr16(d, r->reg_idx, r->wp);     /* rtw89_pci_tx_kick_off */
    return RTW_OK;
}

/*
 * An RPQ buffer: the release reports after the RX descriptor
 * (rtw89_pci_release_tx_skbs). Each frees one page of the channel its
 * queue maps to; Fn (optional) sees each report.
 */
u32
rtw_tx_release(rtw_dev *d, const u8 *buf, u32 size, rtw_rpp_fn fn, void *ctx)
{
    rtw_rx_pkt pk;
    u32 off, n = 0;

    if (rtw_rx_parse(buf, size, &pk) != RTW_OK) {
        return 0;
    }
    for (off = pk.offset; off + 4 <= pk.write_size; off += 4) {
        u32 w = rtw_get_le32(buf + off);
        rtw_rpp r;
        rtw_wd_pool *p;

        r.seq = (u16)FIELD_GET32(PCI_RPP_SEQ, w);
        r.qsel = (u8)FIELD_GET32(PCI_RPP_QSEL, w);
        r.tx_status = (u8)FIELD_GET32(PCI_RPP_TX_STATUS, w);
        r.mac_id = (u8)FIELD_GET32(PCI_RPP_MACID, w);
        r.txch = rtw_qsel_to_ch(r.qsel);
        p = &d->wd[r.txch];
        if (p->slots == 0 || r.seq >= p->slots || p->busy == 0) {
            p->bad_release++;
            continue;
        }
        p->busy--;
        p->released++;
        if (r.tx_status != RTW_TX_DONE) {
            p->failed++;
        }
        if (fn != 0) {
            fn(ctx, &r);
        }
        n++;
    }
    return n;
}

/* --------------------------------------------------- 802.11 frames */

static u32
hdr(u8 *f, u16 fc, const u8 *a1, const u8 *a2, const u8 *a3)
{
    u32 i;

    rtw_put_le16(f, fc);
    rtw_put_le16(f + 2, 0);         /* duration: the hardware fills it */
    for (i = 0; i < 6; i++) {
        f[4 + i] = a1[i];
        f[10 + i] = a2[i];
        f[16 + i] = a3[i];
    }
    rtw_put_le16(f + 22, 0);        /* sequence: the hardware numbers management frames */
    return RTW_80211_HDR;
}

u32
rtw_ie_put(u8 *f, u32 pos, u32 cap, u8 id, const u8 *data, u32 len)
{
    u32 i;

    if (pos == 0 || len > 255 || pos + 2 + len > cap) {
        return 0;
    }
    f[pos] = id;
    f[pos + 1] = (u8)len;
    for (i = 0; i < len; i++) {
        f[pos + 2 + i] = data[i];
    }
    return pos + 2 + len;
}

static const u8 bcast[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };

u32
rtw_build_probe_req(u8 *f, u32 cap, const u8 *sa, const u8 *ssid, u32 ssid_len, u8 band)
{
    static const u8 rates24[8] = { 0x82, 0x84, 0x8B, 0x96, 0x0C, 0x12, 0x18, 0x24 };
    static const u8 ext24[4] = { 0x30, 0x48, 0x60, 0x6C };
    static const u8 rates5[8] = { 0x8C, 0x12, 0x98, 0x24, 0xB0, 0x48, 0x60, 0x6C };
    u32 pos;

    if (cap < RTW_80211_HDR || ssid_len > 32) {
        return 0;
    }
    pos = hdr(f, 0x0040, bcast, sa, bcast);
    pos = rtw_ie_put(f, pos, cap, 0, ssid, ssid_len);
    if (band == RTW89_BAND_2G) {
        pos = rtw_ie_put(f, pos, cap, 1, rates24, sizeof(rates24));
        pos = rtw_ie_put(f, pos, cap, 50, ext24, sizeof(ext24));
    } else {
        pos = rtw_ie_put(f, pos, cap, 1, rates5, sizeof(rates5));
    }
    return pos;
}

u32
rtw_build_auth(u8 *f, u32 cap, const u8 *sa, const u8 *bssid, u16 alg, u16 seq, u16 status, const u8 *extra,
               u32 extra_len)
{
    u32 pos, i;

    if (cap < RTW_80211_HDR + 6 + extra_len) {
        return 0;
    }
    pos = hdr(f, 0x00B0, bssid, sa, bssid);
    rtw_put_le16(f + pos, alg);
    rtw_put_le16(f + pos + 2, seq);
    rtw_put_le16(f + pos + 4, status);
    pos += 6;
    for (i = 0; i < extra_len; i++) {
        f[pos + i] = extra[i];      /* SAE commit/confirm, from Windows */
    }
    return pos + extra_len;
}

u32
rtw_build_deauth(u8 *f, u32 cap, const u8 *sa, const u8 *bssid, u16 reason, int disassoc)
{
    if (cap < RTW_80211_HDR + 2) {
        return 0;
    }
    (void)hdr(f, disassoc ? 0x00A0 : 0x00C0, bssid, sa, bssid);
    rtw_put_le16(f + RTW_80211_HDR, reason);
    return RTW_80211_HDR + 2;
}

u32
rtw_build_assoc_req(u8 *f, u32 cap, const u8 *sa, const u8 *bssid, u16 capab, u16 listen, const u8 *ies,
                    u32 ies_len)
{
    u32 pos, i;

    if (cap < RTW_80211_HDR + 4 + ies_len) {
        return 0;
    }
    pos = hdr(f, 0x0000, bssid, sa, bssid);
    rtw_put_le16(f + pos, capab);
    rtw_put_le16(f + pos + 2, listen);
    pos += 4;
    for (i = 0; i < ies_len; i++) {
        f[pos + i] = ies[i];        /* SSID, rates, RSN, HT capabilities: the caller's */
    }
    return pos + ies_len;
}
