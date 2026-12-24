/*
 * rtwdata.c - the data path's helpers (portable core): copies in and out
 * of DMA memory, taking one RX buffer out of it, the A-MPDU receive
 * reorder buffer, and the rate counters.
 *
 * Every ring and buffer is a common buffer, which Windows maps uncached
 * for this device (_CCA 0). Each load from there is a DRAM round trip of
 * its own whatever its size, so a byte loop over a 1500-byte frame costs
 * 1500 of them. Loads and stores are 8 bytes and aligned here, which
 * Device memory (Windows 10's uncached mapping) takes as well.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "rtwcore.h"

#if defined(_MSC_VER)
typedef u32 rtw_u32a;
typedef u64 rtw_u64a;
#define put_u64(p, v)   (*(__unaligned u64 *)(p) = (v))
#define get_u64(p)      (*(const __unaligned u64 *)(p))
#else
typedef u32 __attribute__((may_alias)) rtw_u32a;
typedef u64 __attribute__((may_alias)) rtw_u64a;
typedef u64 __attribute__((may_alias, aligned(1))) rtw_u64u;
#define put_u64(p, v)   (*(rtw_u64u *)(p) = (v))
#define get_u64(p)      (*(const rtw_u64u *)(p))
#endif

#define ALIGNED(p, n)   (((u64)(p) & ((n) - 1u)) == 0)

/* both sides in ordinary memory; also in place when Dst is below Src */
void
rtw_copy(u8 *dst, const u8 *src, u32 len)
{
    for (; len >= 8; len -= 8, dst += 8, src += 8) {
        put_u64(dst, get_u64(src));
    }
    for (; len != 0; len--) {
        *dst++ = *src++;
    }
}

/* Src in DMA memory: aligned loads only */
void
rtw_copy_in(u8 *dst, const u8 *src, u32 len)
{
    for (; len != 0 && !ALIGNED(src, 8); len--) {
        if (len >= 4 && ALIGNED(src, 4)) {
            rtw_put_le32(dst, *(const volatile rtw_u32a *)src);
            dst += 4;
            src += 4;
            len -= 3;       /* and one by the loop */
            continue;
        }
        *dst++ = *(const volatile u8 *)src++;
    }
    for (; len >= 8; len -= 8, dst += 8, src += 8) {
        put_u64(dst, *(const volatile rtw_u64a *)src);
    }
    for (; len != 0; len--) {
        *dst++ = *(const volatile u8 *)src++;
    }
}

/* Dst in DMA memory: aligned stores only */
void
rtw_copy_out(u8 *dst, const u8 *src, u32 len)
{
    for (; len != 0 && !ALIGNED(dst, 8); len--) {
        *(volatile u8 *)dst++ = *src++;
    }
    for (; len >= 8; len -= 8, dst += 8, src += 8) {
        *(volatile rtw_u64a *)dst = get_u64(src);
    }
    for (; len != 0; len--) {
        *(volatile u8 *)dst++ = *src++;
    }
}

/*
 * One RX buffer out of DMA memory into Dst (at least Size bytes), which
 * the parsers then read. With Mac set, a data frame to another station
 * (the filter lets them through while LinkRxFilter is 1) is cut after its
 * headers: nobody reads its body. Returns the bytes copied.
 */
u32
rtw_rx_fetch(u8 *dst, const u8 *buf, u32 size, const u8 *mac)
{
    u32 n = size < RTW_RX_PEEK ? size : RTW_RX_PEEK, total, i;
    rtw_rx_pkt p;

    rtw_copy_in(dst, buf, n);
    total = n < 4 ? 0u : rtw_get_le32(dst) & RTW_RX_WRITE_SIZE;
    if (total <= n || total > size) {
        return n;           /* all of it, or nothing rtw_rx_parse takes */
    }
    if (mac != 0 && rtw_rx_parse(dst, size, &p) == RTW_OK && p.pkt_type == RTW89_CORE_RX_TYPE_WIFI &&
        p.offset + 24u <= n && (p.data[0] & 0x0Cu) == 0x08u && (p.data[4] & 1u) == 0) {
        for (i = 0; i < 6 && p.data[4 + i] == mac[i]; i++) {
        }
        if (i < 6) {
            rtw_put_le32(dst, (rtw_get_le32(dst) & ~RTW_RX_WRITE_SIZE) | n);
            return n;
        }
    }
    rtw_copy_in(dst + n, buf + n, total - n);
    return total;
}

/* ------------------------------------------------ receive reordering */

/*
 * A block ack session delivers up to 64 frames out of order: what is
 * repeated comes after what followed it. mac80211 puts them in order again
 * (rx.c, ieee80211_sta_manage_reorder_buf); without it TCP takes each gap
 * for a loss and halves its rate. One buffer per TID; everything runs under
 * the interrupt lock. Sequence numbers are 12 bits.
 */
#define SN(x)           ((x) & 0xFFFu)
#define RO_SLOT(ro, s)  ((ro)->mem + ((s) & 63u) * RTW_FQ_SLOT)

static u32
ro_give(rtw_ro *ro, rtw_ro_fn fn, void *ctx)
{
    u32 s = ro->head & 63u;

    if ((ro->have & (1ull << s)) == 0) {
        ro->head = (u16)SN(ro->head + 1u);
        return 0;
    }
    ro->have &= ~(1ull << s);
    ro->count--;
    ro->head = (u16)SN(ro->head + 1u);
    fn(ctx, RO_SLOT(ro, s), ro->len[s], ro->tag[s]);
    return 1;
}

static void
ro_run(rtw_ro *ro, rtw_ro_fn fn, void *ctx)
{
    while (ro->count != 0 && (ro->have & (1ull << (ro->head & 63u))) != 0) {
        (void)ro_give(ro, fn, ctx);
    }
}

/* everything before Ssn up, gaps or not */
static void
ro_move(rtw_ro *ro, u16 ssn, rtw_ro_fn fn, void *ctx)
{
    while (ro->head != ssn && ro->count != 0) {
        ro->holes += ro_give(ro, fn, ctx) ? 0u : 1u;
    }
    if (ro->head != ssn) {
        ro->holes += SN(ssn - ro->head);
        ro->head = ssn;
    }
}

void
rtw_ro_stop(rtw_ro *ro, rtw_ro_fn fn, void *ctx)
{
    while (ro->on && ro->count != 0) {
        (void)ro_give(ro, fn, ctx);
    }
    ro->on = 0;
    ro->have = 0;
    ro->count = 0;
}

void
rtw_ro_start(rtw_ro *ro, u8 tid, u16 ssn, rtw_ro_fn fn, void *ctx)
{
    rtw_ro_stop(ro, fn, ctx);
    if (ro->mem == 0) {
        return;
    }
    ro->tid = tid;
    ro->head = (u16)SN(ssn);
    ro->old_run = 0;
    ro->on = 1;
}

/*
 * The TID whose block ack session a received frame belongs to, or -1: the
 * frame goes up as it came. As mac80211's ieee80211_rx_reorder_ampdu: QoS
 * data to one station only, and not a QoS Null (it may carry any sequence
 * number: one far ahead would move the window past the frames that
 * follow), not a frame without acknowledgement or with one of its own
 * kind, and not a fragment.
 */
int
rtw_ro_tid(const u8 *f, u32 len)
{
    u32 fc, ack;

    if (len < 26) {
        return -1;
    }
    fc = rtw_get_le16(f);
    if ((fc & 0x00CCu) != 0x0088u || (f[4] & 1u) != 0) {
        return -1;              /* not QoS data with a body, or to a group */
    }
    ack = (f[24] >> 5) & 3u;
    if (ack != 0 && ack != 3) {
        return -1;              /* neither normal nor block ack */
    }
    if ((fc & 0x0400u) != 0 || (rtw_get_le16(f + 22) & 15u) != 0) {
        return -1;              /* a fragment */
    }
    return (int)(f[24] & 15u);
}

/*
 * A block ack request to Me from Bssid: 1 with its TID and starting
 * sequence number. Only the compressed kind, which is what a sender of
 * A-MPDUs uses; in a Multi-TID one the same bytes mean something else.
 */
int
rtw_bar_parse(const u8 *f, u32 len, const u8 *me, const u8 *bssid, u8 *tid, u16 *ssn)
{
    u32 i;

    if (len < 20 || f[0] != 0x84 || (f[16] & 0x1Eu) != 0x04u) {
        return 0;
    }
    for (i = 0; i < 6; i++) {
        if (f[4 + i] != me[i] || f[10 + i] != bssid[i]) {
            return 0;
        }
    }
    *tid = (u8)(f[17] >> 4);
    *ssn = (u16)(rtw_get_le16(f + 18) >> 4);
    return 1;
}

/* a frame rtw_ro_tid names this buffer's TID for: it is given up now, kept, or dropped */
void
rtw_ro_rx(rtw_ro *ro, const u8 *f, u32 len, u32 tag, u32 now_ms, rtw_ro_fn fn, void *ctx)
{
    u32 seq, d, s, before;

    if (!ro->on || len < 26 || len > RTW_FQ_SLOT) {
        fn(ctx, f, len, tag);
        return;
    }
    seq = (u32)rtw_get_le16(f + 22) >> 4;
    d = SN(seq - ro->head);
    if (d >= 2048) {
        /*
         * Given up long ago. Many in a row: the sender numbers from
         * somewhere else. Only first transmissions count for that: when our
         * block ack is lost the sender repeats up to 64 frames that went up
         * already, with the retry bit, and starting over at one of them
         * would give the rest up a second time.
         */
        ro->old++;
        if ((f[1] & 0x08u) != 0 || ++ro->old_run < 32) {
            return;
        }
        ro_move(ro, (u16)SN(ro->head + ro->count + 64u), fn, ctx);
        ro->head = (u16)seq;
        ro->resync++;
        d = 0;
    }
    ro->old_run = 0;
    if (d >= 64) {
        ro_move(ro, (u16)SN(seq - 63u), fn, ctx);
        ro_run(ro, fn, ctx);
        d = SN(seq - ro->head);
        if (ro->count != 0) {
            ro->gap_ms = now_ms;
        }
    }
    if (d == 0) {
        before = ro->count;
        ro->head = (u16)SN(ro->head + 1u);
        fn(ctx, f, len, tag);
        ro_run(ro, fn, ctx);
        if (before != ro->count) {
            ro->gap_ms = now_ms;        /* another gap from here */
        }
        return;
    }
    s = seq & 63u;
    if ((ro->have & (1ull << s)) != 0) {
        ro->old++;
        return;
    }
    if (ro->count == 0) {
        ro->gap_ms = now_ms;
        ro->gaps++;
    }
    rtw_copy(RO_SLOT(ro, s), f, len);
    ro->len[s] = (u16)len;
    ro->tag[s] = (u8)tag;
    ro->have |= 1ull << s;
    ro->count++;
}

/* a block ack request: the sender has given up on what is before Ssn */
void
rtw_ro_bar(rtw_ro *ro, u16 ssn, u32 now_ms, rtw_ro_fn fn, void *ctx)
{
    if (!ro->on || SN(ssn - ro->head) >= 2048) {
        return;
    }
    ro_move(ro, (u16)SN(ssn), fn, ctx);
    ro_run(ro, fn, ctx);
    ro->gap_ms = now_ms;
}

/* a gap open for Limit ms is given up. 1: frames still wait */
int
rtw_ro_expire(rtw_ro *ro, u32 now_ms, u32 limit_ms, rtw_ro_fn fn, void *ctx)
{
    u32 open = now_ms - ro->gap_ms;

    /* the DPC may have opened the gap after the caller read the clock: then Open is huge */
    if (ro->count != 0 && open < 0x80000000u && open > limit_ms) {
        ro->timeouts++;
        while ((ro->have & (1ull << (ro->head & 63u))) == 0) {
            (void)ro_give(ro, fn, ctx);
            ro->holes++;
        }
        ro_run(ro, fn, ctx);
        ro->gap_ms = now_ms;
    }
    return ro->count != 0;
}

/* ------------------------------------------------------ rate counters */

/* an RX descriptor's rate, or an RA report's: kb/s; mode 0 legacy, 1 HT, 2 VHT, 3 HE (0: not computed) */
u32
rtw_rate_kbps(u8 mode, u8 mcs, u8 nss, u8 bw, int sgi)
{
    static const u16 legacy[12] = { 10, 20, 55, 110, 60, 90, 120, 180, 240, 360, 480, 540 };
    static const u8 x6[10] = { 3, 6, 9, 12, 18, 24, 27, 30, 36, 40 };       /* bits per subcarrier times 6 */
    static const u16 sc[3] = { 52, 108, 234 };
    u32 k;

    if (mode == 0) {
        return mcs < 12 ? legacy[mcs] * 100u : 0u;
    }
    if (mode > 2 || mcs > 9 || bw > 2 || nss == 0 || nss > 4) {
        return 0;
    }
    k = (u32)sc[bw] * x6[mcs] * nss * 250u / 6u;
    if (sgi) {
        k = k * 10u / 9u;
    }
    return k / 100u * 100u;
}

/* one data frame from the AP */
void
rtw_perf_rx(rtw_perf *q, const rtw_rx_pkt *p)
{
    u8 mode = (u8)((p->data_rate >> 7) & 3u), v = (u8)(p->data_rate & 0x7Fu), mcs = v, nss = 1;

    if (mode == 1) {
        mcs = v & 7u;
        nss = (u8)((v >> 3) + 1u);
    } else if (mode >= 2) {
        mcs = v & 15u;
        nss = (u8)((v >> 4) + 1u);
    }
    q->rx_frames++;
    q->rx_bytes += p->len;
    q->rx_retry += (rtw_get_le16(p->data) & 0x0800u) != 0;
    q->rx_mode = mode;
    q->rx_mcs = mcs;
    q->rx_nss = nss;
    q->rx_bw = (u8)p->bw;
    q->rx_sgi = (u8)(p->gi_ltf != 0);
    q->rx_kbps_sum += rtw_rate_kbps(mode, mcs, nss, (u8)p->bw, p->gi_ltf != 0);
    /* the frames of one PPDU carry the same 3-bit number, one after the other */
    if (q->rx_agg != 0 && p->ppdu_cnt == q->rx_ppdu) {
        q->rx_agg++;
    } else {
        q->rx_ppdus++;
        q->rx_agg = 1;
        q->rx_ppdu = p->ppdu_cnt;
    }
    if (q->rx_agg > q->rx_agg_max) {
        q->rx_agg_max = q->rx_agg;
    }
}
