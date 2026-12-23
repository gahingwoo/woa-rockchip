/*
 * fuzz_bwl.c - what bcmwlsdio parses out of a frame the Wi-Fi chip hands
 * over: SDPCM, BCDC, firmware events and the state they change, scan
 * results, information elements, data frames both ways. First byte: which.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */
#include "fuzz.h"
#include "../../drivers/net/bcmwlsdio/bwl.h"
#include "../../drivers/net/bcmwlsdio/bwl_regs.h"

static int no52(void *c, unsigned f, u32 a, int w, u8 *v) { (void)c; (void)f; (void)a; (void)w; *v = 0; return -1; }
static int no53(void *c, unsigned f, u32 a, int i, int w, int b, u8 *p, u32 n)
{ (void)c; (void)f; (void)a; (void)i; (void)w; (void)b; (void)p; (void)n; return -1; }
static u32 now_us(void *c) { static u32 t; (void)c; return t += 100; }
static void delay(void *c, u32 us) { (void)c; (void)us; }
static const bwl_bus_ops ops = { no52, no53, delay, NULL, now_us };

static u8 sum;
static void touch(const u8 *p, u32 n) { while (n--) sum = (u8)(sum + *p++); }

int LLVMFuzzerTestOneInput(const uint8_t *in, size_t size)
{
    static bwl_dev dev;
    static u8 bounce[8192];
    u8 out[2400], body[2400];
    bwl_bss bss;
    u32 n, blen = 0;
    int r;

    if (size < 1)
        return 0;
    n = (u32)size - 1;
    /* a copy without the selector: its end is the end of the allocation */
    switch (in[0] % 7) {
    case 0: case 1: {
        bwl_frame f;
        const u8 *p;
        u32 len;
        bwl_event ev;
        bwl_dcmd_reply rep;

        if (in[0] % 7 == 1) {           /* past the SDPCM header, whose checksum stops most changes */
            f.Payload = in + 1;
            f.PayloadLen = n;
            f.Channel = SDPCM_CH_EVENT;
        } else if (BwlSdpcmParse(in + 1, n, &f)) {
            break;
        }
        FUZZ_CHECK(f.Payload >= in + 1 && f.Payload + f.PayloadLen <= in + 1 + n);
        if (f.Channel == SDPCM_CH_CONTROL) {
            if (BwlBcdcParseDcmd(f.Payload, f.PayloadLen, &rep) == 0)
                touch(rep.Data, rep.DataLen);
            break;
        }
        if (BwlBcdcData(f.Payload, f.PayloadLen, &p, &len, NULL))
            break;
        touch(p, len);
        if (f.Channel != SDPCM_CH_EVENT || BwlEventParse(p, len, &ev))
            break;
        touch(ev.Data, ev.DataLen);
        BwlInit(&dev, &ops, NULL, bounce, sizeof(bounce));
        dev.Wlan.Link = in[0] / 7 % 5;
        dev.Wlan.Scanning = 1;
        BwlWlanEvent(&dev, &ev);
        (void)BwlAssocReqBody(&dev, body, sizeof(body));
        (void)BwlAssocRspBody(&dev, body, sizeof(body));
        break;
    }
    case 2:
        r = BwlBssInfoParse(in + 1, n, in[0] & 0x80 ? 2 : 1, &bss, body, sizeof(body), &blen);
        FUZZ_CHECK(r != 0 || (blen <= sizeof(body) && bss.SsidLen <= 32));
        break;
    case 3:
        r = BwlBssFromBody((const u8 *)"\2\0\0\0\0\1", 6, 0, -50, in + 1, n, &bss);
        FUZZ_CHECK(r != 0 || bss.SsidLen <= 32);
        break;
    case 4: {
        const u8 *ie = BwlFindIe(in + 1, n, 48);

        if (ie != NULL) {
            FUZZ_CHECK(ie + 2 + ie[1] <= in + 1 + n);
            (void)BwlRsnSecurity(ie, 0x10);
        }
        break;
    }
    case 5:
        r = BwlEthTo80211((const u8 *)"\2\0\0\0\0\1", in + 1, n, out, sizeof(out));
        FUZZ_CHECK(r <= (int)sizeof(out));
        break;
    default:
        r = Bwl80211ToEth(in + 1, n, out, sizeof(out));
        FUZZ_CHECK(r <= (int)sizeof(out));
        break;
    }
    return 0;
}

static size_t sdpcm(u8 *o, size_t cap, u8 sel, u8 ch, const u8 *pl, u32 n)
{
    int r = BwlSdpcmBuild(o + 1, (u32)cap - 1, ch, 1, pl, n, 64);

    o[0] = sel;
    if (r <= 0) abort();
    return (size_t)r + 1;
}

size_t FuzzSeed(unsigned i, uint8_t *o, size_t cap)
{
    static const u8 types[] = { E_SET_SSID, E_ASSOC, E_DEAUTH_IND, E_LINK, E_PSK_SUP, E_ESCAN_RESULT, E_IF };
    static const u8 rsn[] = { 0, 4, 't', 'e', 's', 't', 1, 4, 0x82, 0x84, 0x8b, 0x96, 48, 20, 1, 0, 0, 0x0f, 0xac, 4,
                              1, 0, 0, 0x0f, 0xac, 4, 1, 0, 0, 0x0f, 0xac, 2, 0, 0 };
    u8 e[700];
    u32 n;

    memset(e, 0, sizeof(e));
    memset(o, 0, 512);
    if (i < 2 * sizeof(types)) {        /* each with and without the SDPCM header */
        u8 *eth = e + 4, *m = eth + 24;

        e[0] = BCDC_FLAG_VER(BCDC_PROTO_VER);
        eth[12] = 0x88; eth[13] = 0x6C;
        eth[14 + 6] = 0x10; eth[14 + 7] = 0x18; eth[14 + 9] = 1;
        m[1] = 2; m[3] = 1; m[7] = types[i / 2];
        n = types[i / 2] == E_ESCAN_RESULT ? 12 + 128 + (u32)sizeof(rsn) : (u32)sizeof(rsn);
        m[22] = (u8)(n >> 8); m[23] = (u8)n;
        memcpy(m + 24, "\2\0\0\0\0\1", 6);
        if (types[i / 2] == E_ESCAN_RESULT) {
            u8 *d = m + 48, *bi = d + 12;

            m[11] = 8;                          /* partial */
            d[0] = (u8)n; d[4] = 109; d[10] = 1;
            bi[0] = 109; bi[4] = (u8)(n - 12); bi[18] = 4; memcpy(bi + 19, "test", 4);
            bi[72] = 6; bi[73] = 0x10; bi[116] = 128; bi[120] = sizeof(rsn);
            memcpy(bi + 128, rsn, sizeof(rsn));
        } else {
            memcpy(m + 48, rsn, sizeof(rsn));
        }
        if (i % 2 == 0)
            return sdpcm(o, cap, (u8)(7 * (i / 2 % 5)), SDPCM_CH_EVENT, e, 4 + 14 + 10 + 48 + n);
        o[0] = (u8)(7 * (i / 2 % 5) + 1);
        memcpy(o + 1, e, 4 + 14 + 10 + 48 + n);
        return 1 + 4 + 14 + 10 + 48 + n;
    }
    switch (i - 2 * (unsigned)sizeof(types)) {
    case 0:                                     /* a command reply */
        e[4] = 8; e[10] = 1; memcpy(e + 16, "\1\2\3\4\5\6\7\10", 8);
        return sdpcm(o, cap, 0, SDPCM_CH_CONTROL, e, 24);
    case 1:
        e[0] = BCDC_FLAG_VER(BCDC_PROTO_VER); e[16] = 8;
        return sdpcm(o, cap, 0, SDPCM_CH_DATA, e, 100);
    case 2:                                     /* a scan record */
        o[0] = 2; o[1] = 109; o[5] = 128 + sizeof(rsn); o[1 + 18] = 4; memcpy(o + 1 + 19, "test", 4);
        o[1 + 72] = 6; o[1 + 73] = 0x10; o[1 + 116] = 128; o[1 + 120] = sizeof(rsn);
        memcpy(o + 1 + 128, rsn, sizeof(rsn));
        return 1 + 128 + sizeof(rsn);
    case 3:
        o[0] = 3; o[9] = 100; o[11] = 0x11; memcpy(o + 13, rsn, sizeof(rsn));
        return 13 + sizeof(rsn);
    case 4:
        o[0] = 4; memcpy(o + 1, rsn, sizeof(rsn));
        return 1 + sizeof(rsn);
    case 5:
        o[0] = 5; o[13] = 8;
        return 80;
    case 6:
        o[0] = 6; o[1] = 0x88; o[2] = 1; memcpy(o + 27, "\xaa\xaa\3\0\0\0\10\0", 8);
        return 90;
    default:
        return 0;
    }
}
