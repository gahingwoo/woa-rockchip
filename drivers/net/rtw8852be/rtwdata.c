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
