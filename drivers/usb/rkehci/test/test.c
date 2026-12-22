/*
 * test.c - host test of ehci_core.c against the simulated controller
 *
 * make run. Every test runs with several seeds: the seed decides where in
 * the core's work the controller gets to run.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */
#include "sim.h"

static EHCI_CORE core;
#define C (&core)

static struct {
    EU8 *buffer;
    int busy, done;
    EHCI_RESULT result;
    EU32 bytes;
} xfer[EHCI_PIPES];

static int tick_armed, watchdog = 1;
static EU32 tick_due, events;

/* ---- The core's surroundings ---- */

void EhciOsBarrier(void)
{
}

EU32 EhciOsNowMs(void *Os)
{
    (void)Os;
    return sim_uframes / 8;
}

void EhciOsSleepMs(void *Os, EU32 Ms)
{
    EU32 n;

    (void)Os;
    for (n = 0; n < Ms * 8; n++)
        sim_uframe();
}

void EhciOsArmTick(void *Os, EU32 Ms)
{
    EU32 due = sim_uframes / 8 + Ms;

    (void)Os;
    CHECK(Ms);
    if (tick_armed && (int)(due - tick_due) >= 0)
        return;
    tick_armed = 1;
    tick_due = due;
}

void EhciOsCopy(void *Os, EU32 Pipe, EU8 *Dev, EU32 Offset, EU32 Length, int ToDevice)
{
    (void)Os;
    CHECK(xfer[Pipe].busy && Length && Offset + Length <= core.Pipes[Pipe].Length);
    CHECK(Dev >= sim_bounce && Dev + Length <= sim_bounce + BOUNCE_SIZE);
    if (ToDevice)
        memcpy(Dev, xfer[Pipe].buffer + Offset, Length);
    else
        memcpy(xfer[Pipe].buffer + Offset, Dev, Length);
}

void EhciOsTransferDone(void *Os, EU32 Pipe)
{
    (void)Os;
    CHECK(xfer[Pipe].busy);         /* exactly once */
    CHECK(!core.Pipes[Pipe].Active);
    xfer[Pipe].busy = 0;
    xfer[Pipe].done = 1;
    xfer[Pipe].result = core.Pipes[Pipe].Result;
    xfer[Pipe].bytes = core.Pipes[Pipe].Done;
}

/* ---- Harness ---- */

static void step(void)
{
    EU32 status;

    sim_uframe();
    if (sim_irq(&status))
        events |= EhciCoreInterrupt(C, status);
    if (tick_armed && (int)(sim_uframes / 8 - tick_due) >= 0) {
        EU32 next;

        tick_armed = 0;
        next = EhciCoreTick(C);
        if (next)
            EhciOsArmTick(NULL, next);
        if (EhciPortNews(C))
            events |= EHCI_EVENT_PORTS;
    }
    if (watchdog && sim_uframes % 800 == 0)
        events |= EhciCoreInterrupt(C, 0);
}

static void steps(unsigned n)
{
    while (n--)
        step();
}

static void setup(unsigned seed)
{
    sim_reset(seed);
    memset(&core, 0, sizeof(core));
    memset(xfer, 0, sizeof(xfer));
    tick_armed = 0;
    events = 0;
    watchdog = 1;
    CHECK(EhciCoreInit(C, NULL));
    EhciCoreSetMemory(C, sim_desc, DESC_PA);
}

/* Started, with a high speed device enabled on the port. */
static void start(unsigned seed)
{
    setup(seed);
    sim_attach(EHCI_SPEED_HIGH);
    CHECK(EhciCoreStart(C));
    CHECK(EhciPortSet(C, 1, HUB_PORT_RESET));
    steps(70 * 8);
    CHECK(EhciPortStatus(C, 1) == (0x0503u | 0x11u << 16));
    CHECK(EhciPortClear(C, 1, HUB_C_PORT_RESET) && EhciPortClear(C, 1, HUB_C_PORT_CONNECTION));
}

/* A pipe for a simulated endpoint. */
static EU32 open_pipe(SIM_EP *e, EU8 interval)
{
    EU8 slots = e->type == EHCI_TYPE_BULK ? EHCI_BULK_SLOTS : 1;
    EU32 region, i, p;
    EHCI_PIPE *P;

    for (region = 0; region < EHCI_PIPES; region++) {
        for (i = 0; i < EHCI_PIPES; i++)
            if (core.Pipes[i].InUse &&
                core.Pipes[i].BouncePa == BOUNCE_PA + region * EHCI_BULK_SLOTS * EHCI_SLOT_BYTES)
                break;
        if (i == EHCI_PIPES)
            break;
    }
    CHECK(region < EHCI_PIPES);
    region *= EHCI_BULK_SLOTS * EHCI_SLOT_BYTES;
    p = EhciPipeAlloc(C, e->type, sim_bounce + region, BOUNCE_PA + region, slots);
    CHECK(p != EHCI_NONE);
    P = &core.Pipes[p];
    P->Endpoint = e->number;
    P->In = e->in;
    P->Speed = e->speed;
    P->MaxPacket = e->mps;
    P->Interval = interval;
    P->Address = e->address;
    P->HubAddress = e->hub;
    P->HubPort = e->port;
    EhciPipeSetup(C, p);
    if (!EhciPipeSchedule(C, p)) {
        EhciPipeRelease(C, p);
        return EHCI_NONE;
    }
    return p;
}

static void submit(EU32 p, const EU8 *s, EU8 *buffer, EU32 length, int in)
{
    xfer[p].buffer = buffer;
    xfer[p].busy = 1;
    xfer[p].done = 0;
    CHECK(EhciPipeSubmit(C, p, s, length, in));
}

static void wait_for(EU32 p, unsigned ms)
{
    unsigned end = sim_uframes + ms * 8;

    while (!xfer[p].done) {
        CHECK((int)(sim_uframes - end) < 0);
        step();
    }
}

static EU8 buffer[1 << 20], other[1 << 20];

static void fill(EU8 *to, unsigned stream, unsigned offset, unsigned length)
{
    unsigned i;

    for (i = 0; i < length; i++)
        to[i] = sim_byte(stream, offset + i);
}

static int same(const EU8 *data, unsigned stream, unsigned offset, unsigned length)
{
    unsigned i;

    for (i = 0; i < length; i++)
        if (data[i] != sim_byte(stream, offset + i))
            return 0;
    return 1;
}

static EHCI_RESULT control(EU32 p, EU8 type, EU8 request, unsigned value, unsigned length, EU8 *data)
{
    EU8 s[8] = { type, request, (EU8)value, (EU8)(value >> 8), 0, 0, (EU8)length, (EU8)(length >> 8) };

    submit(p, s, data, length, type & 0x80);
    wait_for(p, 500);
    return xfer[p].result;
}

/* ---- Tests ---- */

static void test_ports(unsigned seed)
{
    EU32 s;
    int companion;

    /* Full speed: one reset, then it is the companion's until it is unplugged. */
    setup(seed);
    sim_ppc = seed & 1;
    CHECK(EhciCoreInit(C, NULL));
    CHECK(EhciCoreStart(C));
    CHECK(sim_reg(EHCI_CONFIGFLAG) == 1);
    CHECK(EhciPortStatus(C, 1) == 0x100);
    sim_attach(EHCI_SPEED_FULL);
    steps(8);
    CHECK(events & EHCI_EVENT_PORTS);
    CHECK(EhciPortStatus(C, 1) == (0x101u | 1u << 16));
    EhciPortClear(C, 1, HUB_C_PORT_CONNECTION);
    events = 0;
    EhciPortSet(C, 1, HUB_PORT_RESET);
    CHECK(EhciPortStatus(C, 1) & 0x10);
    CHECK(!sim_ports_companion);
    steps(70 * 8);
    CHECK(sim_ports_companion && core.Handoffs == 1);
    CHECK(events & EHCI_EVENT_PORTS);
    s = EhciPortStatus(C, 1);
    CHECK(s == (0x100u | 0x11u << 16));     /* powered, empty; reset and connection changed */
    EhciPortClear(C, 1, HUB_C_PORT_CONNECTION);
    EhciPortClear(C, 1, HUB_C_PORT_RESET);
    CHECK(EhciPortStatus(C, 1) == 0x100);
    /* unplugged there, a high speed device comes: ours again */
    sim_detach();
    EhciPortClear(C, 1, HUB_C_PORT_CONNECTION);
    sim_attach(EHCI_SPEED_HIGH);
    EhciPortSet(C, 1, HUB_PORT_RESET);
    steps(70 * 8);
    CHECK(!sim_ports_companion);
    CHECK((EhciPortStatus(C, 1) & 0xFFFF) == 0x503);
    EhciPortClear(C, 1, HUB_PORT_ENABLE);
    CHECK((EhciPortStatus(C, 1) & 0xFFFF) == 0x101);
    if (sim_ppc) {
        EhciPortClear(C, 1, HUB_PORT_POWER);
        CHECK(!(EhciPortStatus(C, 1) & 0x100));
        EhciPortSet(C, 1, HUB_PORT_POWER);
        CHECK(EhciPortStatus(C, 1) & 0x100);
    }
    CHECK(!EhciPortSet(C, 1, 99) && !EhciPortClear(C, 1, 99));

    /* Low speed: no reset needed. Without a companion it stays here, not enabled. */
    for (companion = 0; companion < 2; companion++) {
        setup(seed);
        sim_n_cc = companion;
        CHECK(EhciCoreInit(C, NULL) && EhciCoreStart(C));
        sim_attach(EHCI_SPEED_LOW);
        CHECK(EhciPortStatus(C, 1) == (0x301u | 1u << 16));
        (void)EhciPortNews(C);
        EhciPortSet(C, 1, HUB_PORT_RESET);
        CHECK(sim_ports_companion == companion);
        if (companion)
            CHECK(EhciPortNews(C));
        steps(70 * 8);
        CHECK(EhciPortStatus(C, 1) >> 16 & 0x10);
        CHECK(!(EhciPortStatus(C, 1) & 2));
        CHECK(!sim_ports_companion || companion);
    }

    /* Stopped, the ports go back to the companion. */
    start(seed);
    EhciCoreStop(C);
    CHECK(sim_reg(EHCI_CONFIGFLAG) == 0 && !(sim_reg(EHCI_USBCMD) & EHCI_CMD_RS));
}

static void test_control(unsigned seed)
{
    static const unsigned lengths[] = { 0, 1, 8, 18, 63, 64, 65, 255, 512, 4096, 4097, 16383, 16384 };
    SIM_EP *e;
    EU32 p;
    unsigned i, n;

    start(seed);
    e = sim_add_ep(0, 0, 0, EHCI_TYPE_CONTROL, EHCI_SPEED_HIGH, 64);
    e->nak = seed % 60;
    p = open_pipe(e, 0);

    CHECK(control(p, 0, 5, 9, 0, NULL) == EhciOk && e->address == 9);
    core.Pipes[p].Address = 9;
    EhciPipeSetup(C, p);

    for (i = 0; i < sizeof(lengths) / sizeof(lengths[0]); i++) {
        n = lengths[i];
        memset(buffer, 0, n + 1);
        CHECK(control(p, 0x80, 1, n, n, buffer) == EhciOk);
        CHECK(xfer[p].bytes == n && same(buffer, 9, 0, n) && e->stage == 2);
        /* the device has less than was asked for */
        if (n) {
            memset(buffer, 0, n + 1);
            CHECK(control(p, 0x80, 1, n / 3, n, buffer) == EhciOk);
            CHECK(xfer[p].bytes == n / 3 && same(buffer, 9, 0, n / 3) && !buffer[n / 3 + 1]);
            CHECK(e->stage == 2);
        }
        fill(buffer, 3, 0, n);
        CHECK(control(p, 0, 2, 0, n, buffer) == EhciOk);
        CHECK(xfer[p].bytes == n && !memcmp(e->out, buffer, n) && e->stage == 2);
        /* a stall ends one request, not the pipe */
        CHECK(control(p, i & 1 ? 0x80 : 0, 0x7F, 0, i & 2 ? 64 : 0, buffer) == EhciStall);
        CHECK(!core.Pipes[p].Halted);
    }
    CHECK(!EhciPipeSubmit(C, p, buffer, EHCI_MAX_CONTROL + 1, 1));
    CHECK(!EhciPipeSubmit(C, p, NULL, 8, 1));

    /* no answer at all */
    e->dead = 1;
    CHECK(control(p, 0x80, 1, 18, 18, buffer) == EhciXactError && xfer[p].bytes == 0);
    e->dead = 0;
    CHECK(control(p, 0x80, 1, 18, 18, buffer) == EhciOk && xfer[p].bytes == 18);
    CHECK(!core.LostDoorbells);
}

static void test_bulk(unsigned seed)
{
    static const unsigned lengths[] = { 0, 1, 31, 511, 512, 513, 16383, 16384, 16385, 65536, 65537,
                                        100000, 131072, 1 << 20 };
    SIM_EP *in, *out;
    EU32 pi, po;
    unsigned i, n, at;

    start(seed);
    in = sim_add_ep(5, 1, 1, EHCI_TYPE_BULK, EHCI_SPEED_HIGH, 512);
    out = sim_add_ep(5, 2, 0, EHCI_TYPE_BULK, EHCI_SPEED_HIGH, 512);
    in->nak = out->nak = seed % 50;
    pi = open_pipe(in, 0);
    po = open_pipe(out, 0);
    for (i = 0; i < sizeof(lengths) / sizeof(lengths[0]); i++) {
        n = lengths[i];
        /* both ways at once */
        at = in->total;
        if (n)
            submit(pi, NULL, other, n, 1);
        fill(buffer, 2, out->total, n);
        submit(po, NULL, buffer, n, 0);
        wait_for(po, 2000);
        CHECK(xfer[po].result == EhciOk && xfer[po].bytes == n);
        if (!n)
            continue;
        wait_for(pi, 2000);
        CHECK(xfer[pi].result == EhciOk && xfer[pi].bytes == n && same(other, 1, at, n));
        CHECK(in->total == at + n);
    }
}

static void test_short(unsigned seed)
{
    SIM_EP *e;
    EU32 p;
    unsigned i, n, want, expect;

    start(seed);
    e = sim_add_ep(5, 1, 1, EHCI_TYPE_BULK, EHCI_SPEED_HIGH, 512);
    e->nak = seed % 50;
    p = open_pipe(e, 0);
    for (i = 0; i < 60; i++) {
        n = 1 + sim_random(90000);
        want = 1 + sim_random(120000);
        e->short_at = n;
        e->total = 0;
        submit(p, NULL, buffer, want, 1);
        wait_for(p, 2000);
        if (n % 512 == 0)
            continue;               /* no short packet: the device goes on */
        expect = n < want ? n : want;
        CHECK(xfer[p].result == EhciOk && xfer[p].bytes == expect && same(buffer, 1, 0, expect));
        CHECK(e->total == expect);  /* and nothing was read past it */
        steps(sim_random(20));
    }
}

static void test_stall(unsigned seed)
{
    SIM_EP *e;
    EU32 p;
    unsigned i, at;

    start(seed);
    e = sim_add_ep(5, 1, 1, EHCI_TYPE_BULK, EHCI_SPEED_HIGH, 512);
    p = open_pipe(e, 0);
    for (i = 0; i < 20; i++) {
        at = 512 * sim_random(200);
        e->total = 0;
        e->stall_at = at;
        submit(p, NULL, buffer, 120000, 1);
        wait_for(p, 2000);
        CHECK(xfer[p].result == EhciStall && xfer[p].bytes == at && same(buffer, 1, 0, at));
        CHECK(core.Pipes[p].Halted);

        /* a request that is sent before the reset waits for it */
        memset(buffer, 0, 5000);
        submit(p, NULL, buffer, 5000, 1);
        steps(200);
        CHECK(!xfer[p].done);
        e->halted = 0;
        e->toggle = 0;
        e->stall_at = -1;
        at = e->total;
        EhciPipeReset(C, p, 0);
        wait_for(p, 500);
        CHECK(xfer[p].result == EhciOk && xfer[p].bytes == 5000 && same(buffer, 1, at, 5000));

        /* reset without a stall, also right after a short packet */
        e->short_at = 700;
        e->total = 0;
        submit(p, NULL, buffer, 60000, 1);
        wait_for(p, 500);
        CHECK(xfer[p].bytes == 700);
        e->short_at = 0;
        e->toggle = 0;
        EhciPipeReset(C, p, 0);
        steps(sim_random(20));
    }
    /* A retry that worked before the stall leaves an error bit: still a stall. */
    submit(p, NULL, buffer, 512, 1);
    wait_for(p, 100);
    e->stall_at = e->total;
    e->xact = 40;
    for (i = 0; i < 40; i++) {
        EU32 token;

        submit(p, NULL, buffer, 512, 1);
        wait_for(p, 500);
        token = core.LastErrorToken;
        CHECK(xfer[p].result == (EHCI_TOK_CERR(token) ? EhciStall : EhciXactError));
        e->halted = 0;
        e->toggle = 0;
        EhciPipeReset(C, p, 0);
    }
    e->xact = 0;
    e->stall_at = -1;
    e->overshoot = 1;
    submit(p, NULL, buffer, 100, 1);
    wait_for(p, 100);
    CHECK(xfer[p].result == EhciBabble);
}

/* Cancel at any moment: what the device sent is what the client gets, and the pipe goes on. */
static void test_cancel(unsigned seed)
{
    SIM_EP *in, *out, *ctl;
    EU32 pi, po, pc;
    unsigned i, start_in, start_out, cancelled = 0, finished = 0;
    static const EU8 get[8] = { 0x80, 1, 0, 16, 0, 0, 0, 16 };

    start(seed);
    in = sim_add_ep(5, 1, 1, EHCI_TYPE_BULK, EHCI_SPEED_HIGH, 512);
    out = sim_add_ep(5, 2, 0, EHCI_TYPE_BULK, EHCI_SPEED_HIGH, 512);
    ctl = sim_add_ep(5, 0, 0, EHCI_TYPE_CONTROL, EHCI_SPEED_HIGH, 64);
    in->nak = out->nak = 30;
    pi = open_pipe(in, 0);
    po = open_pipe(out, 0);
    pc = open_pipe(ctl, 0);
    for (i = 0; i < 150; i++) {
        unsigned n = 1 + sim_random(100000);

        start_in = in->total;
        start_out = out->total;
        in->nak = sim_random(10) ? 30 : 100;    /* sometimes nothing comes at all */
        submit(pi, NULL, other, n, 1);
        fill(buffer, 2, out->total, n);
        submit(po, NULL, buffer, n, 0);
        submit(pc, get, buffer + 200000, 4096, 1);
        steps(sim_random(60));
        EhciPipeAbort(C, pi, EhciCancelled);
        steps(sim_random(3));
        EhciPipeAbort(C, po, EhciTimedOut);
        EhciPipeAbort(C, pc, EhciCancelled);
        wait_for(pi, 100);
        wait_for(po, 100);
        wait_for(pc, 100);
        CHECK(xfer[pi].result == EhciOk || xfer[pi].result == EhciCancelled);
        CHECK(xfer[po].result == EhciOk || xfer[po].result == EhciTimedOut);
        CHECK(xfer[pi].bytes == in->total - start_in && same(other, 1, start_in, xfer[pi].bytes));
        CHECK(xfer[po].bytes == out->total - start_out);
        *(xfer[pi].result == EhciOk ? &finished : &cancelled) += 1;
        CHECK(!core.Pipes[pi].Halted);
    }
    CHECK(cancelled && !core.LostDoorbells);
    (void)finished;
}

/* Interrupt endpoints, direct and through a hub's transaction translator. */
static void test_interrupt(unsigned seed)
{
    SIM_EP *e[24];
    EU32 p[24];
    unsigned i, round, got[24] = { 0 };
    static EU8 report[24][64];

    start(seed);
    for (i = 0; i < 24; i++) {
        EU8 speed = i < 4 ? EHCI_SPEED_HIGH : i & 1 ? EHCI_SPEED_LOW : EHCI_SPEED_FULL;
        EU8 interval = i < 4 ? (EU8)(1 + i * 2) : (EU8)(8 + i);

        e[i] = sim_add_ep((EU8)(10 + i), 1, 1, EHCI_TYPE_INTERRUPT, speed, i < 4 ? 64 : 8);
        if (i >= 4) {
            e[i]->hub = (EU8)(3 + i % 3);
            e[i]->port = (EU8)(1 + i % 4);
        }
        p[i] = open_pipe(e[i], interval);
        CHECK(p[i] != EHCI_NONE);
        submit(p[i], NULL, report[i], 8, 1);
    }
    for (round = 0; round < 3000; round++) {
        if (round < 2500)
            for (i = 0; i < 24; i++)
                if (!sim_random(40) && e[i]->pending < 3)
                    e[i]->pending++;
        step();
        for (i = 0; i < 24; i++) {
            if (!xfer[p[i]].done)
                continue;
            CHECK(xfer[p[i]].result == EhciOk && xfer[p[i]].bytes == 8);
            CHECK(same(report[i], 1, got[i], 8));
            got[i] += 8;
            submit(p[i], NULL, report[i], 8, 1);
        }
    }
    for (i = 0; i < 24; i++) {
        /* asked at least as often as the endpoint wants, after the first time */
        unsigned interval = i < 4 ? 1u << (i * 2) : (8 + i) * 8;

        CHECK(got[i] == e[i]->total && !e[i]->pending && got[i]);
        e[i]->max_gap = 0;
        steps(600);
        CHECK(e[i]->max_gap && e[i]->max_gap <= interval);
    }
    /* unplugged one by one, in any order */
    for (i = 0; i < 24; i++) {
        unsigned k = (i * 7 + seed) % 24;

        EhciPipeRelease(C, p[k]);
        steps(sim_random(30));
        if (core.Pipes[p[k]].InUse)
            CHECK(core.Pipes[p[k]].Free);
    }
    steps(400);
    for (i = 0; i < EHCI_PIPES; i++)
        CHECK(!core.Pipes[i].InUse);
    for (i = 0; i < EHCI_MAX_INTERVAL * 8; i++)
        CHECK(core.FrameLoad[i / 8][i % 8] == 0);
    for (i = 0; i < 24; i++)
        CHECK(!sim_reachable(p[i]));
}

/* The periodic schedule never takes more than its 80 percent, and says so. */
static void test_bandwidth(unsigned seed)
{
    unsigned i, n = 0;
    EU32 first = EHCI_NONE, p;

    start(seed);
    for (i = 0; i < 40; i++) {
        SIM_EP *e = sim_add_ep((EU8)(1 + i), 1, 1, EHCI_TYPE_INTERRUPT, EHCI_SPEED_HIGH, 1024);

        p = open_pipe(e, 1);
        if (p == EHCI_NONE)
            break;
        if (first == EHCI_NONE)
            first = p;
        n++;
    }
    CHECK(n >= 4 && n < 8);
    EhciPipeRelease(C, first);
    steps(100);
    p = open_pipe(&sim_eps[0], 1);
    CHECK(p != EHCI_NONE);
}

/* Packets that do not divide a slot, and transfers longer than one. */
static void test_odd_packets(unsigned seed)
{
    SIM_EP *e;
    EU32 p;

    start(seed);
    e = sim_add_ep(5, 1, 1, EHCI_TYPE_INTERRUPT, EHCI_SPEED_HIGH, 48);
    e->short_at = 1u << 30;     /* streams full packets */
    e->pending = 1u << 30;
    e->full = 1;
    p = open_pipe(e, 1);
    submit(p, NULL, buffer, 40032, 1);  /* 834 packets */
    wait_for(p, 1000);
    CHECK(xfer[p].result == EhciOk && xfer[p].bytes == 40032 && same(buffer, 1, 0, 40032));

    /* full speed bulk through a translator */
    e = sim_add_ep(6, 2, 1, EHCI_TYPE_BULK, EHCI_SPEED_FULL, 64);
    e->hub = 3;
    e->port = 2;
    p = open_pipe(e, 0);
    submit(p, NULL, buffer, 50000, 1);
    wait_for(p, 1000);
    CHECK(xfer[p].result == EhciOk && xfer[p].bytes == 50000 && same(buffer, 2, 0, 50000));
    /* and a low speed device's default pipe */
    e = sim_add_ep(7, 0, 0, EHCI_TYPE_CONTROL, EHCI_SPEED_LOW, 8);
    e->hub = 3;
    e->port = 4;
    p = open_pipe(e, 0);
    CHECK(control(p, 0x80, 1, 18, 64, buffer) == EhciOk && xfer[p].bytes == 18);
}

/* Pulled out in the middle of a copy. */
static void test_unplug(unsigned seed)
{
    SIM_EP *in, *out, *hid;
    EU32 pi, po, ph;

    start(seed);
    in = sim_add_ep(5, 1, 1, EHCI_TYPE_BULK, EHCI_SPEED_HIGH, 512);
    out = sim_add_ep(5, 2, 0, EHCI_TYPE_BULK, EHCI_SPEED_HIGH, 512);
    hid = sim_add_ep(5, 3, 1, EHCI_TYPE_INTERRUPT, EHCI_SPEED_HIGH, 8);
    pi = open_pipe(in, 0);
    po = open_pipe(out, 0);
    ph = open_pipe(hid, 4);
    submit(pi, NULL, other, 1 << 20, 1);
    fill(buffer, 2, 0, 1 << 20);
    submit(po, NULL, buffer, 1 << 20, 0);
    submit(ph, NULL, buffer, 8, 1);
    steps(sim_random(40));
    events = 0;
    in->dead = out->dead = hid->dead = 1;
    sim_detach();
    if (seed & 1) {
        /* the endpoints go first, with their transfers on them */
        EhciPipeRelease(C, pi);
        EhciPipeRelease(C, po);
        EhciPipeRelease(C, ph);
    }
    wait_for(pi, 100);
    wait_for(po, 100);
    wait_for(ph, 100);
    CHECK(xfer[pi].result != EhciOk && xfer[po].result != EhciOk && xfer[ph].result != EhciOk);
    CHECK(same(other, 1, 0, xfer[pi].bytes) && xfer[pi].bytes == in->total);
    CHECK(events & EHCI_EVENT_PORTS);
    CHECK((EhciPortStatus(C, 1) & 0xFFFF) == 0x100);
    EhciPipeRelease(C, pi);
    EhciPipeRelease(C, po);
    EhciPipeRelease(C, ph);
    steps(100);
    CHECK(!core.Pipes[pi].InUse && !core.Pipes[po].InUse && !core.Pipes[ph].InUse);

    /* the next one works */
    memset(sim_eps, 0, sizeof(sim_eps));
    sim_attach(EHCI_SPEED_HIGH);
    EhciPortSet(C, 1, HUB_PORT_RESET);
    steps(70 * 8);
    in = sim_add_ep(6, 1, 1, EHCI_TYPE_BULK, EHCI_SPEED_HIGH, 512);
    pi = open_pipe(in, 0);
    submit(pi, NULL, other, 70000, 1);
    wait_for(pi, 500);
    CHECK(xfer[pi].result == EhciOk && same(other, 1, 0, 70000));
}

static void test_power(unsigned seed)
{
    SIM_EP *e;
    EU32 p;
    unsigned end;

    start(seed);
    e = sim_add_ep(5, 1, 1, EHCI_TYPE_BULK, EHCI_SPEED_HIGH, 512);
    p = open_pipe(e, 0);
    submit(p, NULL, buffer, 3000, 1);
    wait_for(p, 100);

    /* the hub driver suspends and resumes the port */
    EhciPortSet(C, 1, HUB_PORT_SUSPEND);
    CHECK(EhciPortStatus(C, 1) & 4);
    EhciPortClear(C, 1, HUB_PORT_SUSPEND);
    CHECK(!(EhciPortStatus(C, 1) >> 16 & 4));
    steps(40 * 8);
    CHECK(!(EhciPortStatus(C, 1) & 4) && (EhciPortStatus(C, 1) >> 16 & 4));
    EhciPortClear(C, 1, HUB_C_PORT_SUSPEND);
    CHECK(!(EhciPortStatus(C, 1) >> 16));

    /* the device wakes up by itself */
    EhciPortSet(C, 1, HUB_PORT_SUSPEND);
    sim_wake = 1;
    events = 0;
    steps(40 * 8);
    CHECK(!(EhciPortStatus(C, 1) & 4) && (EhciPortStatus(C, 1) >> 16 & 4) && (events & EHCI_EVENT_PORTS));
    EhciPortClear(C, 1, HUB_C_PORT_SUSPEND);

    /* the system sleeps, the controller keeps its state */
    EhciCoreSuspend(C);
    EhciCoreEndWaits(C);
    CHECK(!(sim_reg(EHCI_USBCMD) & EHCI_CMD_RS) && (sim_reg(EHCI_PORTSC(1)) & EHCI_PORT_SUSP));
    CHECK(EhciCoreInterrupt(C, 0) == 0);
    tick_armed = 0;
    CHECK(EhciCoreResume(C));
    CHECK((sim_reg(EHCI_PORTSC(1)) & (EHCI_PORT_SUSP | EHCI_PORT_PE)) == EHCI_PORT_PE);
    submit(p, NULL, buffer, 30000, 1);
    wait_for(p, 100);
    CHECK(xfer[p].result == EhciOk && same(buffer, 1, 3000, 30000));

    /* or it does not: start over, the device shows up as new */
    EhciCoreSuspend(C);
    EhciCoreEndWaits(C);
    sim_lose_power();
    tick_armed = 0;
    CHECK(!EhciCoreResume(C));
    CHECK(EhciCoreStart(C));
    CHECK(EhciPortStatus(C, 1) == (0x101u | 1u << 16));
    CHECK(EhciPortNews(C));

    /* a controller reset ends what was running */
    start(seed);
    e = sim_add_ep(5, 1, 1, EHCI_TYPE_BULK, EHCI_SPEED_HIGH, 512);
    p = open_pipe(e, 0);
    submit(p, NULL, buffer, 100000, 1);
    steps(4);
    EhciCoreStop(C);
    EhciCoreFailAll(C);
    CHECK(xfer[p].done && xfer[p].result == EhciGone);
    tick_armed = 0;
    CHECK(EhciCoreStart(C));
    e->total = 0;
    e->toggle = 0;
    CHECK(EhciPipeSchedule(C, p));
    submit(p, NULL, buffer, 100000, 1);
    wait_for(p, 200);
    CHECK(xfer[p].result == EhciOk && same(buffer, 1, 0, 100000));

    /* the driver is removed: endpoints are deleted after the registers are gone */
    e = sim_add_ep(5, 3, 1, EHCI_TYPE_INTERRUPT, EHCI_SPEED_HIGH, 8);
    p = open_pipe(e, 4);
    submit(p, NULL, buffer, 8, 1);
    steps(20);
    EhciCoreStop(C);
    sim_unmapped = 1;
    EhciCoreFailAll(C);
    CHECK(xfer[p].done && xfer[p].result == EhciGone);
    for (p = 0; p < EHCI_PIPES; p++) {
        EhciPipeRelease(C, p);
        CHECK(!core.Pipes[p].InUse);
    }
    CHECK(!EhciCoreInterrupt(C, 0) && !EhciCoreTick(C));
    sim_unmapped = 0;
    tick_armed = 0;
    CHECK(EhciCoreStart(C));

    /* the frame number goes on past the register's end */
    end = EhciCoreFrame(C);
    steps(5000 * 8);
    CHECK(EhciCoreFrame(C) - end == 5000);
}

/* Interrupts that never come: the 100 ms watchdog and the ticks finish the work. */
static void test_lost_events(unsigned seed)
{
    SIM_EP *e;
    EU32 p, status;
    unsigned i;

    start(seed);
    e = sim_add_ep(5, 1, 1, EHCI_TYPE_BULK, EHCI_SPEED_HIGH, 512);
    p = open_pipe(e, 0);
    submit(p, NULL, buffer, 200000, 1);
    for (i = 0; i < 20000 && !xfer[p].done; i++) {
        sim_uframe();
        (void)sim_irq(&status);         /* swallowed */
        if (sim_uframes % 800 == 0)
            (void)EhciCoreInterrupt(C, 0);
    }
    CHECK(xfer[p].done && xfer[p].bytes == 200000 && same(buffer, 1, 0, 200000));

    /* the doorbell is never answered: given up after a while, no hang */
    sim_no_doorbell = 1;
    e->nak = 100;
    submit(p, NULL, buffer, 1000, 1);
    steps(10);
    EhciPipeAbort(C, p, EhciCancelled);
    wait_for(p, 300);
    CHECK(xfer[p].result == EhciCancelled && core.LostDoorbells == 1);

    /* the controller is gone from the bus */
    CHECK(EhciCoreInterrupt(C, 0xFFFFFFFF) == EHCI_EVENT_GONE);
    CHECK(EhciCoreInterrupt(C, EHCI_STS_HSE) & EHCI_EVENT_HOST_ERROR);
}

/* Everything at once, for a long time. */
static void test_soak(unsigned seed)
{
    static EU8 data[16][70000];
    SIM_EP *e[16];
    EU32 p[16];
    unsigned i, round, from[16], ends = 0;

    start(seed);
    for (i = 0; i < 16; i++) {
        EU8 type = i % 4 == 3 ? EHCI_TYPE_INTERRUPT : EHCI_TYPE_BULK;

        e[i] = sim_add_ep((EU8)(1 + i), 1, i % 4 != 1, type, EHCI_SPEED_HIGH, type == EHCI_TYPE_BULK ? 512 : 8);
        e[i]->nak = sim_random(80);
        p[i] = EHCI_NONE;
    }
    for (round = 0; round < 12000; round++) {
        i = sim_random(16);
        if (p[i] == EHCI_NONE) {
            e[i]->toggle = 0;
            p[i] = open_pipe(e[i], 5);
            CHECK(p[i] != EHCI_NONE);
        } else if (xfer[p[i]].done) {
            EU32 n = xfer[p[i]].bytes;

            CHECK(xfer[p[i]].result == EhciOk || xfer[p[i]].result == EhciCancelled);
            CHECK(n == e[i]->total - from[i]);
            if (e[i]->in)
                CHECK(same(data[i], 1, from[i], n));
            xfer[p[i]].done = 0;
            ends++;
        } else if (!xfer[p[i]].busy) {
            EU32 n = e[i]->type == EHCI_TYPE_BULK ? sim_random(70000) : 8;

            if (!sim_random(10)) {
                EhciPipeRelease(C, p[i]);
                p[i] = EHCI_NONE;
                continue;
            }
            from[i] = e[i]->total;
            if (!e[i]->in)
                fill(data[i], 1, from[i], n);
            if (e[i]->type == EHCI_TYPE_INTERRUPT)
                e[i]->pending = sim_random(3);
            submit(p[i], NULL, data[i], n, e[i]->in);
        } else if (!sim_random(12)) {
            EhciPipeAbort(C, p[i], EhciCancelled);
        }
        step();
    }
    CHECK(ends > 500 && !core.LostDoorbells);
}

int main(void)
{
    static const struct {
        const char *name;
        void (*run)(unsigned);
        unsigned seeds;
    } tests[] = {
        { "ports and companion", test_ports, 4 },
        { "control", test_control, 20 },
        { "bulk", test_bulk, 8 },
        { "short packets", test_short, 20 },
        { "stall, reset, errors", test_stall, 20 },
        { "cancel and timeout", test_cancel, 20 },
        { "interrupt and split", test_interrupt, 10 },
        { "bandwidth", test_bandwidth, 2 },
        { "odd packets, translator", test_odd_packets, 10 },
        { "unplug", test_unplug, 60 },
        { "suspend, reset", test_power, 10 },
        { "lost interrupts", test_lost_events, 5 },
        { "soak", test_soak, 20 },
    };
    unsigned i, seed;

    for (i = 0; i < sizeof(tests) / sizeof(tests[0]); i++) {
        sim_test = tests[i].name;
        for (seed = 1; seed <= tests[i].seeds; seed++)
            tests[i].run(seed);
        printf("ok  %-24s %u seeds\n", tests[i].name, tests[i].seeds);
        fflush(stdout);
    }
    return 0;
}
