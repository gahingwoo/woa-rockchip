/*
 * Host test: a QoS data frame with the Order bit carries a 4 byte HT Control
 * field after QoS control. The CCMP header and the body start after it.
 *   gcc -I.. -o htc_test htc_test.c ../rtwsta.c ../rtwh2c.c \
 *       -Wl,--unresolved-symbols=ignore-all && ./htc_test
 */
#include <stdio.h>
#include <string.h>
#include "rtwcore.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

/* QoS data from the AP, protected, optional HT Control; PN = pn, body = 4 x 0xAB */
static u32 build(u8 *f, int htc, u8 pn)
{
    u32 n = 0, i;
    u16 fc = 0x0088 | 0x0200 | 0x4000 | (htc ? 0x8000 : 0);

    memset(f, 0, 128);
    f[0] = (u8)fc; f[1] = (u8)(fc >> 8);
    f[4] = 0x02;                        /* unicast receiver */
    n = 24;
    f[n++] = 0x00; f[n++] = 0x00;       /* QoS control, TID 0 */
    if (htc) {
        f[n++] = 0xFF; f[n++] = 0xFF; f[n++] = 0xFF; f[n++] = 0xFF;
    }
    f[n++] = pn; f[n++] = 0; f[n++] = 0; f[n++] = 0x20; /* CCMP header */
    f[n++] = 0; f[n++] = 0; f[n++] = 0; f[n++] = 0;
    for (i = 0; i < 4; i++) f[n++] = 0xAB;
    n += 8;                             /* MIC */
    return n;
}

int main(void)
{
    u8 f[128], out[128];
    rtw_rxpn r;
    u32 n, m;

    /* PN: the HT Control bytes (0xFF) must not be read as a packet number */
    memset(&r, 0, sizeof(r));
    n = build(f, 1, 1);
    CHECK(rtw_rx_pn_ok(&r, f, n, 0) == 1);
    n = build(f, 0, 2);
    CHECK(rtw_rx_pn_ok(&r, f, n, 0) == 1);  /* was dropped as a replay */
    n = build(f, 1, 3);
    CHECK(rtw_rx_pn_ok(&r, f, n, 0) == 1);
    n = build(f, 1, 3);
    CHECK(rtw_rx_pn_ok(&r, f, n, 0) == 0);  /* a real replay still drops */

    /* truncated: HT Control present but no room for the CCMP header */
    n = build(f, 1, 4);
    CHECK(rtw_rx_pn_ok(&r, f, 24 + 2 + 4 + 7, 0) == 0);

    /* body: same payload with and without HT Control */
    n = build(f, 1, 5);
    m = rtw_rx_data_native(f, n + RTW_FCS_LEN, 1, out, sizeof(out));
    CHECK(m == 24 + 4);
    CHECK(out[24] == 0xAB && out[27] == 0xAB);
    n = build(f, 0, 6);
    m = rtw_rx_data_native(f, n + RTW_FCS_LEN, 1, out, sizeof(out));
    CHECK(m == 24 + 4);
    CHECK(out[24] == 0xAB && out[27] == 0xAB);

    printf(fails ? "htc_test: %d FAILED\n" : "htc_test: ok\n", fails);
    return fails != 0;
}
