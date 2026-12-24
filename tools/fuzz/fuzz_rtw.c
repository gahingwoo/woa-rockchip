/*
 * fuzz_rtw.c - what rtw8852be parses out of a receive buffer and out of
 * the frames in it. First byte: which.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */
#include "fuzz.h"
#include "../../drivers/net/rtw8852be/rtwcore.h"
#include "../../drivers/net/rtw8852be/rtwhal.h"

static u8 sum;

static void on_frame(void *ctx, const rtw_rx_pkt *p)
{
    static rtw_rxdup dup;
    u32 i;

    (void)ctx;
    for (i = 0; i < p->len; i++)
        sum = (u8)(sum + p->data[i]);
    (void)rtw_rx_dup(&dup, p->data, p->len);
}

int LLVMFuzzerTestOneInput(const uint8_t *in, size_t size)
{
    static rtw_rx_stats st;
    static rtw_scan_store store;
    static rtw_rxpn pn;
    u8 out[2400];
    const u8 *f = in + 1;
    u32 n, len = 0;
    rtw_addba a;
    u16 status, w[64];
    u32 edca[4];
    rtw_ra ra;
    rtw_bss b;
    static u8 fetched[4096];

    if (size < 1)
        return 0;
    n = (u32)size - 1;
    switch (in[0] % 7) {
    case 0:
        if (st.bss.count >= RTW_BSS_MAX) {
            memset(&st, 0, sizeof(st));
            rtw_scan_store_reset(&store);
        }
        /* as the DPC does: out of DMA memory first */
        if (n >= 4 && n <= sizeof(fetched)) {
            u8 *dma = malloc(n);        /* exactly n bytes, for ASan */

            if (dma != NULL) {
                memcpy(dma, f, n);
                FUZZ_CHECK(rtw_rx_fetch(fetched, dma, n, (in[0] & 0x80) ? f : NULL) <= n);
                free(dma);
                f = fetched;
            }
        }
        st.scan = &store;
        st.frame_fn = on_frame;
        rtw_rx_handle(&st, f, n);
        FUZZ_CHECK(st.bss.count <= RTW_BSS_MAX && store.body_used <= RTW_SCAN_BODY && store.count <= RTW_SCAN_MAX);
        break;
    case 1:
        len = rtw_rx_data_native(f, n, in[0] & 0x80, out, sizeof(out));
        FUZZ_CHECK(len <= sizeof(out) && len <= n);
        if (len) {
            (void)rtw_rx_clear_ok(f, out, len, 1);
            len = rtw_rx_data_native(f, n, in[0] & 0x80, out, 60);
            FUZZ_CHECK(len <= 60);
        }
        /* what was taken once is not taken again */
        if (n >= 2 && (f[1] & 0x40) && rtw_rx_pn_ok(&pn, f, n, 0))
            FUZZ_CHECK(!rtw_rx_pn_ok(&pn, f, n, 0));
        break;
    case 2:
        if (rtw_build_assoc_ies(f, n, in[0] / 7 % 3, (const u8 *)"test", 4, out, 200, &len) == RTW_OK) {
            FUZZ_CHECK(len <= 200);
            if (rtw_assoc_ies_add(out, 200, &len, RTW_BW_80, 1) == RTW_OK)
                FUZZ_CHECK(len <= 200);
        }
        (void)rtw_body_has_wmm(f, n);
        (void)rtw_body_ampdu_density(f, n);
        rtw_edca_from_body(f, n, in[0] >> 7, edca);
        rtw_ra_wide(&ra, f, n, rtw_width_from_body(f, n, 48, RTW_BW_80));
        rtw_ra_from_body(f, n, in[0] >> 7, -50, &ra);
        break;
    case 3:
        if (rtw_parse_addba_req(f, n, &a) == RTW_OK)
            FUZZ_CHECK(a.tid < 16);
        (void)rtw_parse_addba_resp(f, n, &a, &status);
        break;
    case 4: {
        rtw_c2h c;
        rtw_ra_rpt r;

        (void)rtw_c2h_parse(f, n, &c);
        (void)rtw_parse_ra_rpt(f, n, &r);
        break;
    }
    case 5: {
        int rssi;

        (void)rtw_ppdu_rssi(f, n, in[0] >> 7, &rssi);
        break;
    }
    default:
        memset(&b, 0, sizeof(b));
        if (rtw_beacon_parse(f, n, 6, &b) == RTW_OK) {
            FUZZ_CHECK(b.ssid_len <= 32);
            FUZZ_CHECK(rtw_ssid_utf16(&b, w, 64) < 64);
        }
        break;
    }
    return 0;
}

static u32 beacon(u8 *f)
{
    static const u8 ies[] = { 0, 4, 't', 'e', 's', 't', 1, 8, 0x82, 0x84, 0x8b, 0x96, 0x0c, 0x12, 0x18, 0x24, 3, 1, 6,
                              45, 26, 0x6f, 0, 0x17, 0xff, 0xff, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                              0, 0, 48, 20, 1, 0, 0, 0x0f, 0xac, 4, 1, 0, 0, 0x0f, 0xac, 4, 1, 0, 0, 0x0f, 0xac, 2, 0, 0,
                              221, 7, 0, 0x50, 0xf2, 2, 0, 1, 0 };

    memset(f, 0, 36);
    f[0] = 0x80;
    memset(f + 4, 0xFF, 6);
    memcpy(f + 10, "\2\0\0\0\0\1\2\0\0\0\0\1", 12);
    f[32] = 100; f[34] = 0x11;
    memcpy(f + 36, ies, sizeof(ies));
    memset(f + 36 + sizeof(ies), 0, 4);
    return 36 + (u32)sizeof(ies) + 4;
}

/* a receive buffer: 4 bytes of rxbd info, the short RX descriptor, the packet */
static size_t rxbuf(u8 *o, u32 type, const u8 *p, u32 n)
{
    u32 w0 = n | type << 24, info = (n + 16 + 4) | 1u << 14 | 1u << 15;
    rtw_rx_pkt pkt;

    memset(o, 0, 21);
    memcpy(o + 1, &info, 4);
    memcpy(o + 5, &w0, 4);
    memcpy(o + 21, p, n);
    (void)rtw_rx_parse(o + 1, n + 20, &pkt);
    return 21 + n;
}

size_t FuzzSeed(unsigned i, uint8_t *o, size_t cap)
{
    static const u8 llc[] = { 0xaa, 0xaa, 3, 0, 0, 0, 8, 0 };
    u8 f[600];
    u32 n;

    (void)cap;
    memset(f, 0, sizeof(f));
    memset(o, 0, 600);
    switch (i) {
    case 0: n = beacon(f); return rxbuf(o, 0, f, n);
    case 1: f[0] = 0x88; f[1] = 0x42; memcpy(f + 34, llc, 8); return rxbuf(o, 0, f, 90);
    case 2: f[0] = 1; f[4] = 8; return rxbuf(o, 10, f, 24);
    case 3: f[0] = 1; f[1] = 9; return rxbuf(o, 1, f, 80);
    case 4: o[0] = 1; o[1] = 0x08; o[2] = 2; memcpy(o + 25, llc, 8); return 1 + 80;
    case 5: o[0] = 1 | 0x84; o[1] = 0x88; o[2] = 0x42; memcpy(o + 35, llc, 8); return 1 + 100;
    case 6: n = beacon(f); o[0] = 2; memcpy(o + 1, f + 24, n - 28); return 1 + n - 28;
    case 7: o[0] = 3; o[1] = 0xD0; o[25] = 3; o[26] = 0; o[27] = 1; o[28] = 2; o[29] = 0x10; return 1 + 24 + 9 + 4;
    case 8: o[0] = 3; o[1] = 0xD0; o[25] = 3; o[26] = 1; o[27] = 1; return 1 + 24 + 9 + 4;
    case 9: o[0] = 4; o[1] = 2; o[2] = 1; o[4] = 16; return 1 + 40;
    case 10: o[0] = 5; o[1] = 1; return 1 + 120;
    case 11: o[0] = 6; n = beacon(o + 1); return 1 + n;
    default: return 0;
    }
}
