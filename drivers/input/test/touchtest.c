/*
 * touchtest.c - the touch drivers against a model of their controller
 *
 * Built twice, with gt9271's and with ft5x06's own driver.c and hid.c
 * (wdk.h stands in for the WDK). The model scans every 10 ms, fills its
 * registers and pulses the interrupt; the driver reads it over a fake I2C
 * bus that can fail; every HID report goes through check_report(), which
 * holds Microsoft's rules for a touch screen in parallel mode:
 *
 *   - a contact that went down is reported in every frame until it lifts,
 *     and once with the tip switch clear, where it last was
 *   - an ID is there once per frame, and never lifts without being down
 *   - Contact Count is the number of contacts in the frame, 1 to maximum
 *   - Scan Time is newer in each frame and follows the real time
 *
 * What the model assumes about the GT9271: it does not refill the buffer
 * until 0x814E is cleared, pulses again at each scan as long as a finger is
 * down or a frame waits, and keeps the last (empty) frame until it is read.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>

#ifdef TEST_GT
#include "../gt9271/gt9271.h"
#define NAME            "gt9271"
#define MAX_POINTS      GT_MAX_POINTS
#define IDS             16
typedef GT_DEVICE_CONTEXT CONTEXT;
typedef GT_HID_INPUT_REPORT REPORT;
EVT_WDF_INTERRUPT_ISR GtEvtInterruptIsr;
EVT_WDF_TIMER GtEvtTimer;
EVT_WDF_DEVICE_D0_ENTRY GtEvtD0Entry;
EVT_WDF_DEVICE_D0_EXIT GtEvtD0Exit;
#define Isr             GtEvtInterruptIsr
#define Timer           GtEvtTimer
#define D0Entry         GtEvtD0Entry
#define D0Exit          GtEvtD0Exit
/* dsd.c is not in this build. */
VOID GtReadMapping(PGT_DEVICE_CONTEXT Ctx, ULONG x, ULONG y) { (void)Ctx; (void)x; (void)y; }
VOID GtMapPoint(PGT_DEVICE_CONTEXT Ctx, PUSHORT X, PUSHORT Y) { (void)Ctx; (void)X; (void)Y; }
#else
#include "../ft5x06/ft5x06.h"
#define NAME            "ft5x06"
#define MAX_POINTS      FT_MAX_POINTS
#define IDS             FT_MAX_POINTS
typedef FT_DEVICE_CONTEXT CONTEXT;
typedef FT_HID_INPUT_REPORT REPORT;
EVT_WDF_INTERRUPT_ISR FtEvtInterruptIsr;
EVT_WDF_TIMER FtEvtTimer;
EVT_WDF_DEVICE_D0_ENTRY FtEvtD0Entry;
EVT_WDF_DEVICE_D0_EXIT FtEvtD0Exit;
#define Isr             FtEvtInterruptIsr
#define Timer           FtEvtTimer
#define D0Entry         FtEvtD0Entry
#define D0Exit          FtEvtD0Exit
#endif

#define MS 10000ull             /* in 100 ns */

static CONTEXT ctx;
void *test_context = &ctx;

/* ---- faults ---- */
static int fail_status, fail_points, fail_clear, fail_submit;   /* the next n fail */
static int lose_irq;                                            /* the next n are lost */
static int random_faults;

static int faulty(int *n)
{
    if (*n > 0) {
        (*n)--;
        return 1;
    }
    return random_faults && rand() % 40 == 0;
}

/* ---- time, lock, log ---- */
static ULONGLONG now = 5000 * MS, tick = 156250, timer_at;
static int locked, problems, verbose;
static const char *test_name;

ULONGLONG KeQueryInterruptTime(void) { return now / tick * tick; }
ULONGLONG KeQueryInterruptTimePrecise(PULONG64 q) { *q = now; return now; }
void test_lock(void) { assert(!locked); locked = 1; }
void test_unlock(void) { assert(locked); locked = 0; }
void test_timer_start(LONGLONG due) { timer_at = now + (ULONGLONG)-due; }
void test_timer_stop(void) { timer_at = 0; }
void test_log(const char *fmt, ...)
{
    va_list a;

    if (!verbose) {
        return;
    }
    va_start(a, fmt);
    vprintf(fmt, a);
    va_end(a);
}

static void problem(const char *fmt, ...)
{
    va_list a;

    if (problems++ < 3) {
        printf("  %s, %llu ms: ", test_name, now / MS);
        va_start(a, fmt);
        vprintf(fmt, a);
        va_end(a);
        printf("\n");
    }
}

/* ---- what Windows was told ---- */
static struct { int down; unsigned x, y; } seen[256];
static int downs, lifts, frames;
static ULONGLONG last_frame;
static USHORT last_scan;

static void check_report(const REPORT *r)
{
    int in_frame[256] = { 0 }, i;
    USHORT delta = (USHORT)(r->ScanTime - last_scan);
    LONGLONG real = (LONGLONG)((now - last_frame) / 1000);

    if (r->ContactCount < 1 || r->ContactCount > MAX_POINTS) {
        problem("contact count %u", r->ContactCount);
    }
    if (frames && real < 60000 && (delta == 0 || delta >= 0x8000)) {
        problem("scan time went from %u to %u in %lld units", last_scan, r->ScanTime, (long long)real);
    }
    for (i = 0; i < r->ContactCount && i < MAX_POINTS; i++) {
        unsigned id = r->Contact[i].ContactId, x = r->Contact[i].X, y = r->Contact[i].Y;

        if (in_frame[id]++) {
            problem("ID %u twice in a frame", id);
        }
        if (r->Contact[i].Flags & 1) {
            downs += !seen[id].down;
            seen[id].down = 1;
        } else {
            if (!seen[id].down) {
                problem("ID %u lifts but was not down", id);
            } else if (x != seen[id].x || y != seen[id].y) {
                problem("ID %u lifts away from its last position", id);
            }
            lifts++;
            seen[id].down = 0;
        }
        seen[id].x = x;
        seen[id].y = y;
    }
    for (i = 0; i < 256; i++) {
        if (seen[i].down && !in_frame[i]) {
            problem("ID %d is down but not in the frame", i);
        }
    }
    last_scan = r->ScanTime;
    last_frame = now;
    frames++;
}

NTSTATUS VhfReadReportSubmit(VHFHANDLE h, PHID_XFER_PACKET p)
{
    (void)h;
    if (faulty(&fail_submit)) {
        return STATUS_UNSUCCESSFUL;
    }
    assert(p->reportId == 1 && p->reportBufferLen == sizeof(REPORT));
    check_report((const REPORT *)p->reportBuffer);
    return STATUS_SUCCESS;
}

/* ---- the controller ---- */
static unsigned fingers;        /* bit n: the finger with track ID n is down */
static unsigned told;           /* what the last frame said */
static int irq_early;           /* the interrupt comes this many ms before the data */
static ULONGLONG ready_at;
static int garbage;             /* the next n frames have a point count of 15 */

static void put_point(UCHAR *p, unsigned id)
{
    unsigned x = 20 + id * 25, y = 30 + (unsigned)(now / MS) % 400;
#ifdef TEST_GT
    p[0] = (UCHAR)id;
    p[1] = (UCHAR)x; p[2] = (UCHAR)(x >> 8);
    p[3] = (UCHAR)y; p[4] = (UCHAR)(y >> 8);
#else
    p[0] = (UCHAR)(FT_EVENT_ON << 6 | x >> 8); p[1] = (UCHAR)x;
    p[2] = (UCHAR)(id << 4 | y >> 8); p[3] = (UCHAR)y;
#endif
}

#ifdef TEST_GT
static UCHAR regs[1 + GT_POINT_SIZE * 16];
static UCHAR next_status;

/* One scan; returns 1 if the interrupt line pulses. */
static int scan(void)
{
    unsigned id, n = 0;

    if ((regs[0] & GT_STATUS_READY) || ready_at) {
        return 1;
    }
    if (!fingers && !told) {
        return 0;
    }
    for (id = 0; id < 16; id++) {
        if (fingers >> id & 1) {
            put_point(&regs[1 + GT_POINT_SIZE * n++], id);
        }
    }
    told = fingers;
    next_status = (UCHAR)(GT_STATUS_READY | n);
    if (garbage) {
        garbage--;
        next_status = GT_STATUS_READY | 15;
        told = ~0u;             /* the next scan says it right */
    }
    ready_at = now + (ULONGLONG)irq_early * MS;
    return 1;
}

static void settle(void)
{
    if (ready_at && now >= ready_at) {
        regs[0] = next_status;
        ready_at = 0;
    }
}

NTSTATUS WdfIoTargetSendIoctlSynchronously(WDFIOTARGET t, void *q, ULONG code, WDF_MEMORY_DESCRIPTOR *in,
                                           WDF_MEMORY_DESCRIPTOR *out, WDF_REQUEST_SEND_OPTIONS *o, ULONG_PTR *bytes)
{
    SPB_TRANSFER_LIST *l = in->Buffer;
    const UCHAR *a = l->Transfers[0].Buffer;
    unsigned reg = (unsigned)a[0] << 8 | a[1], len = l->Transfers[1].Length;

    (void)t; (void)q; (void)code; (void)out; (void)o;
    now += 2 * MS / 10 + len * MS / 40;         /* 400 kHz */
    if (faulty(reg == GT_REG_STATUS ? &fail_status : &fail_points)) {
        memset(l->Transfers[1].Buffer, 0xA5, len / 2);
        return STATUS_UNSUCCESSFUL;
    }
    settle();
    assert(reg >= GT_REG_STATUS && reg - GT_REG_STATUS + len <= sizeof(regs));
    memcpy(l->Transfers[1].Buffer, regs + reg - GT_REG_STATUS, len);
    *bytes = 2 + len;
    return STATUS_SUCCESS;
}

NTSTATUS WdfIoTargetSendWriteSynchronously(WDFIOTARGET t, void *q, WDF_MEMORY_DESCRIPTOR *m, LONGLONG *off,
                                           WDF_REQUEST_SEND_OPTIONS *o, ULONG_PTR *bytes)
{
    const UCHAR *b = m->Buffer;

    (void)t; (void)q; (void)off; (void)o;
    now += MS / 10;
    if (faulty(&fail_clear)) {
        return STATUS_UNSUCCESSFUL;
    }
    assert(m->Length == 3 && b[0] == 0x81 && b[1] == 0x4E && b[2] == 0);
    regs[0] = 0;
    *bytes = 3;
    return STATUS_SUCCESS;
}
#else
static UCHAR regs[FT_FRAME_MAX];

static int scan(void)
{
    unsigned id, n = 0;

    if (!fingers && !told) {
        memset(regs + 3, 0xFF, sizeof(regs) - 3);
        return 0;
    }
    memset(regs, 0xFF, sizeof(regs));
    regs[2] = (UCHAR)__builtin_popcount(fingers);
    for (id = 0; id < IDS; id++) {
        if ((fingers | told) >> id & 1) {
            UCHAR *p = &regs[3 + 6 * n++];
            put_point(p, id);
            if (!(fingers >> id & 1)) {
                p[0] = (UCHAR)(FT_EVENT_UP << 6 | (p[0] & 0x3F));   /* once */
            }
        }
    }
    told = fingers;
    return 1;
}

static void settle(void) { }

NTSTATUS WdfIoTargetSendIoctlSynchronously(WDFIOTARGET t, void *q, ULONG code, WDF_MEMORY_DESCRIPTOR *in,
                                           WDF_MEMORY_DESCRIPTOR *out, WDF_REQUEST_SEND_OPTIONS *o, ULONG_PTR *bytes)
{
    SPB_TRANSFER_LIST *l = in->Buffer;
    unsigned len = l->Transfers[1].Length;

    (void)t; (void)q; (void)code; (void)out; (void)o;
    now += MS / 10 + len * MS / 40;
    if (faulty(&fail_status)) {
        return STATUS_UNSUCCESSFUL;
    }
    assert(*(const UCHAR *)l->Transfers[0].Buffer == FT_REG_DATA && len <= sizeof(regs));
    memcpy(l->Transfers[1].Buffer, regs, len);
    *bytes = 1 + len;
    return STATUS_SUCCESS;
}
#endif

/* ---- running it ---- */
static ULONGLONG next_scan;
static int powered;

static void step(unsigned ms)
{
    ULONGLONG end = now + ms * MS;

    while (now < end) {
        now += MS / 4;
        settle();
        if (now >= next_scan) {
            next_scan = now + 10 * MS;
            if (scan() && powered && !faulty(&lose_irq)) {
                Isr(NULL, 0);
            }
        }
        if (timer_at && now >= timer_at) {
            timer_at = 0;
            Timer(NULL);
        }
        assert(!locked);
    }
}

static void power(int on)
{
    if (on) {
        D0Entry(NULL, 0);
    } else {
        D0Exit(NULL, 0);
    }
    powered = on;
}

static int is_down(unsigned id) { return seen[id].down; }

static int down_count(void)
{
    int i, n = 0;

    for (i = 0; i < 256; i++) {
        n += seen[i].down;
    }
    return n;
}

static void begin(const char *name)
{
    test_name = name;
    memset(&ctx, 0, sizeof(ctx));
    memset(seen, 0, sizeof(seen));
    memset(regs, 0, sizeof(regs));
    fail_status = fail_points = fail_clear = fail_submit = lose_irq = random_faults = 0;
    irq_early = garbage = 0;
    fingers = told = 0;
    downs = lifts = frames = 0;
    ready_at = timer_at = 0;
    tick = 156250;
    ctx.VhfStarted = TRUE;
    ctx.Interrupt = &ctx;
    now += 10000 * MS;
    next_scan = now;
#ifndef TEST_GT
    ctx.Version = FtGeneric;
    ctx.Geo.SizeX = 480;
    ctx.Geo.SizeY = 800;
#endif
    power(1);
    step(20);
}

static int failed_tests;
static int before;

static void finish(int want)    /* touches expected, or -1 */
{
    fingers = 0;
    step(250);
    if (down_count()) {
        problem("%d contact(s) never came up", down_count());
    }
    if (downs != lifts) {
        problem("%d down, %d up", downs, lifts);
    }
    if (want >= 0 && downs != want) {
        problem("%d touches reported, %d made", downs, want);
    }
    printf("%s %-46s %s\n", NAME, test_name, problems == before ? "ok" : "FAIL");
    failed_tests += problems != before;
    before = problems = 0;
}

/* Two thumbs: the next key goes down before the last one is up. */
static int typing(int strokes)
{
    int i, cur = 0;

    for (i = 0; i < strokes; i++) {
        fingers |= 1u << cur;
        step((unsigned)(20 + rand() % 40));
        if (i + 1 < strokes && rand() % 3) {
            fingers |= 1u << !cur;              /* overlap */
            step((unsigned)(11 + rand() % 20));
            fingers &= ~(1u << cur);
            step((unsigned)(11 + rand() % 20));
            i++;
            cur = !cur;
        }
        fingers = 0;
        step((unsigned)(11 + rand() % 60));
        cur = 0;
    }
    return strokes;
}

int main(int argc, char **argv)
{
    int i, seed;

    verbose = argc > 1 && !strcmp(argv[1], "-v");
    (void)argv;
    srand(1);

    begin("one tap");
    fingers = 1; step(60);
    finish(1);

    begin("fast typing with two fingers");
    finish(typing(2000));

    begin("fast typing, 1 ms clock tick");
    tick = 10000;
    finish(typing(2000));

    begin("finger swapped between two scans");
    for (i = 0; i < 50; i++) {
        fingers = 1u << (i & 1);
        step(30);
    }
    finish(50);

    begin("finger swapped, interrupts lost");
    for (i = 0; i < 50; i++) {
        lose_irq = 2;
        fingers = 1u << (i & 1);
        step(250);
    }
    finish(50);

    begin("all fingers replaced at once");
    fingers = (1u << MAX_POINTS) - 1; step(50);
    fingers = ((1u << MAX_POINTS) - 1) << (IDS - MAX_POINTS); step(50);
    finish(MAX_POINTS + IDS - MAX_POINTS);

    begin("interrupts lost at the lift");
    fingers = 3; step(50);
    lose_irq = 10; fingers = 0; step(250);
    finish(2);

    begin("I2C error at the lift");
    for (i = 0; i < 10; i++) {
        fingers = 3; step(50);
        fail_status = 1; fingers = 0; step(300);
        if (down_count()) {
            problem("still down 300 ms after the lift");
        }
    }
    finish(20);

    begin("I2C error at the lift of one of two");
    fingers = 3; step(50);
    fail_status = 1; fingers = 1; step(300);
    if (is_down(1)) {
        problem("still down 300 ms after the lift");
    }
    finish(2);

    begin("HID report refused at the lift");
    fingers = 1; step(50);
    fail_submit = 1; fingers = 0; step(300);
    if (is_down(0)) {
        problem("still down 300 ms after the lift");
    }
    finish(1);

    begin("HID report refused, first of a new touch");
    fail_submit = 3; fingers = 1; step(100);
    finish(1);

    begin("suspend with fingers down");
    fingers = 3; step(50);
    power(0);
    if (down_count()) {
        problem("down after D0Exit");
    }
    fingers = 0; step(500);
    power(1); step(50);
    finish(2);

    begin("suspend, HID report refused");
    fingers = 3; step(50);
    fail_submit = 1; power(0);
    fingers = 0; step(500);
    power(1); step(50);
    finish(2);

#ifdef TEST_GT
    begin("I2C error between the points");
    fingers = 7; step(50);
    fail_points = 1; step(100);
    finish(3);

    begin("I2C error at the buffer clear");
    fingers = 3; step(50);
    fail_clear = 1; fingers = 0; step(300);
    if (down_count()) {
        problem("still down 300 ms after the lift");
    }
    finish(2);

    begin("frame with an impossible point count");
    fingers = 1; step(50);
    garbage = 1; step(100);
    finish(1);

    begin("interrupt ahead of the data: lift in 40 ms");
    irq_early = 3;
    fingers = 1; step(65);
    fingers = 0; step(40);
    if (down_count()) {
        problem("still down 40 ms after the lift");
    }
    finish(1);
#endif

    begin("random faults everywhere");
    for (seed = 0; seed < 20; seed++) {
        srand((unsigned)seed);
        random_faults = 1;
        for (i = 0; i < 500; i++) {
            fingers = rand() % 3 ? (unsigned)rand() & ((1u << MAX_POINTS) - 1) : 0;
            step((unsigned)(5 + rand() % 60));
            if (rand() % 100 == 0) {
                power(0); step(50); power(1);
            }
        }
        random_faults = 0;
        fingers = 0;
        step(500);
        if (down_count()) {
            problem("seed %d: %d contact(s) never came up", seed, down_count());
            memset(seen, 0, sizeof(seen));
            downs = lifts = 0;
        }
    }
    finish(-1);

    printf("%s: %d failed\n", NAME, failed_tests);
    return failed_tests != 0;
}
