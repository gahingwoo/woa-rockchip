/*
 * fuzz_usbpd.c - rkusbcpd's port against a FUSB302 whose every register
 * reads what the input says: whatever the partner or a broken bus gives,
 * the worker's calls return. An input that runs out starts again.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */
#include "fuzz.h"
#include "../../drivers/usb/rkusbcpd/fusb302.h"

typedef struct { const uint8_t *in; size_t n, at; upd_u64 now; unsigned long reads; } CHIP;

static int rd(void *c, upd_u8 r, upd_u8 *v)
{
    CHIP *s = c;

    s->now += 50;
    /* the port's own time limits end every wait; this one is the test's */
    FUZZ_CHECK(++s->reads < 20000000ul);
    *v = r == 1 ? 0x91 : s->in[s->at++ % s->n];
    return 1;
}
static int wr(void *c, upd_u8 r, upd_u8 v) { (void)r; (void)v; ((CHIP *)c)->now += 50; return 1; }
static int rdn(void *c, upd_u8 r, upd_u8 *b, upd_u32 n) { while (n--) rd(c, r, b++); return 1; }
static int wrn(void *c, upd_u8 r, const upd_u8 *b, upd_u32 n) { (void)r; (void)b; ((CHIP *)c)->now += 50 * n; return 1; }
static void dly(void *c, upd_u32 us) { ((CHIP *)c)->now += us; }
static upd_u64 now(void *c) { return ((CHIP *)c)->now; }
static void vbus(void *c, int on) { (void)c; (void)on; }

int LLVMFuzzerTestOneInput(const uint8_t *in, size_t size)
{
    CHIP s = { in, size, 0, 0, 0 };
    FUSB_OPS ops = { &s, rd, wr, rdn, wrn, dly, now, vbus, NULL };
    RK_PORT port;
    int i;

    if (size == 0)
        return 0;
    RkPortInit(&port, &ops, 1500, 1, 0);
    RkPortStart(&port);
    for (i = 0; i < 4; i++)
        (void)RkPortPoll(&port);
    return 0;
}

size_t FuzzSeed(unsigned i, uint8_t *o, size_t cap)
{
    unsigned k;

    (void)cap;
    if (i == 0) { o[0] = 0; return 1; }
    if (i == 1) { memset(o, 0x20, 40); return 40; }
    if (i == 2) { for (k = 0; k < 200; k++) o[k] = (uint8_t)(k * 37); return 200; }
    if (i == 3) {                       /* a sink on CC1, a message in the FIFO */
        static const uint8_t m[] = { 0x82, 0x82, 0x81, 0x00, 0x00, 0xE0, 0x6F, 0x51, 0x01, 0x80, 0x00, 0xFF, 1, 2, 3, 4 };
        memcpy(o, m, sizeof(m));
        return sizeof(m);
    }
    return 0;
}
