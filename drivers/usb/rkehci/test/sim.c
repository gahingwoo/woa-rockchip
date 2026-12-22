/*
 * sim.c - the simulated EHCI controller (sim.h)
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */
#include "sim.h"

const char *sim_test = "?";
unsigned sim_seed, sim_uframes;
EU8 sim_desc[EHCI_DESC_BYTES] __attribute__((aligned(4096)));
EU8 sim_bounce[BOUNCE_SIZE] __attribute__((aligned(4096)));
SIM_EP sim_eps[64];
int sim_ports_companion, sim_no_doorbell, sim_race, sim_n_cc, sim_ppc, sim_wake, sim_unmapped;

static EU32 regs[EHCI_REG_SPAN / 4];
static int attached, attached_speed, resetting, in_controller;
static unsigned rng;

/* The transaction under way on the async ring. */
static EU32 async_at;           /* the queue head to visit next, already fetched */
static int async_busy;
static EU32 busy_qh, qh_copy[12];

/* Split transactions of the periodic schedule: start split seen in this frame. */
static unsigned split_frame[EHCI_PIPES];
/* When the periodic schedule last fetched a queue head: it may keep it for a frame. */
static unsigned fetched_at[EHCI_PIPES];

/*
 * Isochronous descriptors: the running frame's and the next one's are in the
 * controller, which works on its copy and writes back what it has done.
 */
static struct {
    int have;
    EU32 frame, count;
    struct {
        EU32 pa, split, started, got;
        EU32 w[32];
    } d[EHCI_ISO_PIPES];
} held[2];
static SIM_ISO iso_log[64][SIM_ISO_LOG];
static unsigned frame_last, frame_high;
static unsigned hub_bytes[128][8], hub_frame;
int sim_skip;

#define OP(r) regs[(CAPLEN + (r)) / 4]

unsigned sim_random(unsigned n)
{
    rng = rng * 1103515245u + 12345u;
    return n ? (rng >> 12) % n : 0;
}

EU8 sim_byte(unsigned stream, unsigned offset)
{
    return (EU8)(offset * 7 + (offset >> 8) * 13 + (offset >> 16) * 5 + stream * 31);
}

EU32 sim_reg(EU32 op)
{
    return OP(op);
}

static EU8 *mem(EU32 pa, EU32 len)
{
    if (pa >= DESC_PA && pa + len <= DESC_PA + sizeof(sim_desc))
        return sim_desc + (pa - DESC_PA);
    CHECK(pa >= BOUNCE_PA && pa + len <= BOUNCE_PA + BOUNCE_SIZE);
    return sim_bounce + (pa - BOUNCE_PA);
}

static EU32 rd(EU32 pa)
{
    EU32 v;

    CHECK(!(pa & 3));
    memcpy(&v, mem(pa, 4), 4);
    return v;
}

static void wr(EU32 pa, EU32 v)
{
    memcpy(mem(pa, 4), &v, 4);
}

static int pipe_of(EU32 qh)
{
    if (qh < DESC_PA + EHCI_OFF_PIPES)
        return -1;
    CHECK((qh - DESC_PA - EHCI_OFF_PIPES) % EHCI_PIPE_STRIDE == 0);
    return (int)((qh - DESC_PA - EHCI_OFF_PIPES) / EHCI_PIPE_STRIDE);
}

/* ---- Devices ---- */

SIM_EP *sim_add_ep(EU8 address, EU8 number, EU8 in, EU8 type, EU8 speed, EU16 mps)
{
    int i;

    for (i = 0; sim_eps[i].used; i++) {
        CHECK(i < 63);
        CHECK(!address || sim_eps[i].address != address || sim_eps[i].number != number || sim_eps[i].in != in);
    }
    memset(&sim_eps[i], 0, sizeof(sim_eps[i]));
    sim_eps[i].used = 1;
    sim_eps[i].address = address;
    sim_eps[i].number = number;
    sim_eps[i].in = in;
    sim_eps[i].type = type;
    sim_eps[i].speed = speed;
    sim_eps[i].mps = mps;
    sim_eps[i].stall_at = -1;
    return &sim_eps[i];
}

enum { ACK, NAK, STALL, NOTHING, BABBLE };

/* Control: 0x80 0x01 sends wValue bytes, 0x00 0x02 takes wLength, 0x00 0x05 is SET_ADDRESS. */
static int ep0(SIM_EP *e, EU32 pid, EU8 *data, unsigned want, unsigned *got, int toggle)
{
    unsigned len = e->setup[6] | e->setup[7] << 8, n;
    int in = e->setup[0] & 0x80;

    if (pid == EHCI_TOK_PID_SETUP) {
        CHECK(want == 8 && !toggle);
        memcpy(e->setup, data, 8);
        e->stage = 1;
        e->ctl_done = 0;
        *got = 8;
        return ACK;
    }
    CHECK(e->stage == 1);
    if (e->setup[1] == 0x7F)
        return STALL;
    if ((pid == EHCI_TOK_PID_IN) == !!in && len) {
        n = want < e->mps ? want : e->mps;
        CHECK(toggle == (int)(~(e->ctl_done / e->mps) & 1));
        if (in) {
            unsigned have = (e->setup[2] | e->setup[3] << 8) - e->ctl_done, i;

            if (n > have)
                n = have;
            for (i = 0; i < n; i++)
                data[i] = sim_byte(e->address, e->ctl_done + i);
        } else {
            memcpy(e->out + e->ctl_done, data, n);
        }
        e->ctl_done += n;
        *got = n;
        return ACK;
    }
    /* status */
    CHECK(toggle && want == 0);
    if (!in)
        CHECK(e->ctl_done == len);
    e->stage = 2;
    if (e->setup[1] == 0x05)
        e->address = e->setup[2];
    *got = 0;
    return ACK;
}

static int transact(EU32 ch, EU32 caps, EU32 pid, EU8 *data, unsigned want, unsigned *got, int toggle)
{
    unsigned address = ch & 0x7F, number = ch >> 8 & 0xF, i, n;
    SIM_EP *e = NULL;

    *got = 0;
    for (i = 0; i < 64; i++) {
        SIM_EP *x = &sim_eps[i];
        if (x->used && x->address == address && x->number == number &&
            (x->type == EHCI_TYPE_CONTROL || x->in == (pid == EHCI_TOK_PID_IN)))
            e = x;
    }
    if (!e || e->dead)
        return NOTHING;
    CHECK((ch >> 12 & 3) == e->speed);
    CHECK((ch >> 16 & 0x7FF) == e->mps);
    CHECK((caps >> 16 & 0x7F) == e->hub && (caps >> 23 & 0x7F) == e->port);
    CHECK(!!(ch & EHCI_CHAR_DTC) == (e->type == EHCI_TYPE_CONTROL));
    CHECK(!!(ch & EHCI_CHAR_C) == (e->type == EHCI_TYPE_CONTROL && e->speed != EHCI_SPEED_HIGH));
    if (e->halted && pid != EHCI_TOK_PID_SETUP)
        return STALL;
    if (e->xact && sim_random(100) < e->xact)
        return NOTHING;
    if (pid != EHCI_TOK_PID_SETUP && e->nak && sim_random(100) < e->nak)
        return NAK;
    if (e->type == EHCI_TYPE_CONTROL)
        return ep0(e, pid, data, want, got, toggle);

    if (e->type == EHCI_TYPE_INTERRUPT) {
        unsigned gap = sim_uframes - e->last_uframe;
        if (gap > e->max_gap)
            e->max_gap = gap;
        e->last_uframe = sim_uframes;
        if (e->in && !e->pending)
            return NAK;
    }
    if (e->stall_at >= 0 && (long)e->total >= e->stall_at) {
        e->halted = 1;
        return STALL;
    }
    CHECK(toggle == e->toggle);
    n = want < e->mps ? want : e->mps;
    if (e->in) {
        /* A device that streams full packets does not know how much is wanted. */
        if (e->full && want < e->mps) {
            e->halted = 1;
            return BABBLE;
        }
        if (e->type == EHCI_TYPE_INTERRUPT && !e->short_at) {
            if (n > 8)
                n = 8;
            e->pending--;
        } else if (e->short_at && e->total % e->short_at + n >= e->short_at) {
            n = e->short_at - e->total % e->short_at;
        }
        if (e->overshoot) {
            e->halted = 1;
            return BABBLE;
        }
        for (i = 0; i < n; i++)
            data[i] = sim_byte(number, e->total + i);
    } else {
        for (i = 0; i < n; i++)
            CHECK(data[i] == sim_byte(number, e->total + i));
    }
    e->total += n;
    e->toggle ^= 1;
    *got = n;
    return ACK;
}

/* ---- Isochronous endpoints ---- */

SIM_ISO *sim_iso_log(SIM_EP *e, unsigned time)
{
    return &iso_log[e - sim_eps][time % SIM_ISO_LOG];
}

unsigned sim_sum(const EU8 *data, unsigned length)
{
    unsigned h = 2166136261u, i;

    for (i = 0; i < length; i++)
        h = (h ^ data[i]) * 16777619u;
    return h;
}

unsigned sim_frame(void)
{
    return frame_high + frame_last;
}

static void count_frame(void)
{
    unsigned f = OP(EHCI_FRINDEX) >> 3 & 0x7FF;

    if (f < frame_last)
        frame_high += 0x800;
    frame_last = f;
}

static SIM_EP *iso_ep(EU32 address, EU32 number, EU32 in)
{
    int i;

    for (i = 0; i < 64; i++)
        if (sim_eps[i].used && sim_eps[i].type == EHCI_TYPE_ISO && sim_eps[i].address == address &&
            sim_eps[i].number == number && sim_eps[i].in == in)
            return sim_eps[i].dead ? NULL : &sim_eps[i];
    return NULL;
}

/* One packet. Returns its length, or -1: nobody there. */
static int iso_packet(SIM_EP *e, EU32 in, EU8 *data, unsigned asked, unsigned time)
{
    SIM_ISO *l;
    unsigned n = asked, i;

    if (!e)
        return -1;
    if (in) {
        n = e->full_iso ? (unsigned)e->mps * e->mult : sim_random((unsigned)e->mps * e->mult + 1);
        CHECK(n <= asked);
        for (i = 0; i < n; i++)
            data[i] = sim_byte(e->total * 3 + e->number, i);
    }
    l = sim_iso_log(e, time);
    CHECK(l->time != time + 1);         /* once a micro-frame */
    l->time = time + 1;
    l->length = n;
    l->sum = sim_sum(data, n);
    e->total++;
    return (int)n;
}

/* A transaction of a high speed descriptor. */
static void run_itd(EU32 *w, EU32 pa, EU32 uf, unsigned time)
{
    static EU8 packet[4096];
    EU32 t = w[1 + uf], i, in = w[10] >> 11 & 1, len = t >> 16 & 0xFFF, page = t >> 12 & 7, off = t & 0xFFF;
    SIM_EP *e;
    int n;

    if (!(t & EHCI_ITD_ACTIVE))
        return;
    e = iso_ep(w[9] & 0x7F, w[9] >> 8 & 0xF, in);
    if (e)
        CHECK(e->speed == EHCI_SPEED_HIGH && (w[10] & 0x7FF) == e->mps && (w[11] & 3) == e->mult);
    CHECK(len <= 3072);
    if (!in)
        for (i = 0; i < len; i++) {
            CHECK(page + (off + i) / 4096 < 7);
            packet[i] = *mem((w[9 + page + (off + i) / 4096] & ~0xFFFu) + (off + i) % 4096, 1);
        }
    n = iso_packet(e, in, packet, len, time);
    if (in && n >= 0)
        for (i = 0; i < (EU32)n; i++) {
            CHECK(page + (off + i) / 4096 < 7);
            *mem((w[9 + page + (off + i) / 4096] & ~0xFFFu) + (off + i) % 4096, 1) = packet[i];
        }
    t &= ~EHCI_ITD_ACTIVE;
    if (in)
        t = (t & ~0x0FFF0000u) | (n < 0 ? EHCI_ITD_XACT : (EU32)n << 16);
    if (t & EHCI_ITD_IOC)
        OP(EHCI_USBSTS) |= EHCI_STS_INT;
    w[1 + uf] = t;
    wr(pa + EHCI_ITD_TOKEN(uf), t);
}

/* A micro-frame of a split one. */
static void run_sitd(EU32 *w, EU32 pa, EU32 *started, EU32 *got, EU32 uf, unsigned time, int skipped)
{
    static EU8 packet[1024];
    EU32 t = w[3], in = w[1] >> 31, len = t >> 16 & 0x3FF, s = w[2] & 0xFF, c = w[2] >> 8 & 0xFF, i, first;
    SIM_EP *e;
    int n;

    if (!(t & EHCI_SITD_ACTIVE) || !((s | c) >> uf & 1))
        return;
    for (first = 0; !(s >> first & 1); first++)
        ;
    if (skipped) {
        if (!*started)
            return;             /* never begun: it stays active */
        t = (t & ~EHCI_SITD_ACTIVE) | EHCI_TOK_MMF;
        goto done;
    }
    e = iso_ep(w[1] & 0x7F, w[1] >> 8 & 0xF, in);
    if (e)
        CHECK(e->speed == EHCI_SPEED_FULL && (w[1] >> 16 & 0x7F) == e->hub && (w[1] >> 24 & 0x7F) == e->port);
    if (!in) {
        EU32 parts = len ? (len + 187) / 188 : 1;

        CHECK(!c && (w[5] & 7) == parts && (w[5] >> 3 & 3) == (parts > 1 ? 1u : 0u));
        if (uf != first + *started)
            return;             /* begun late: not at all */
        if (++*started < parts)
            return;
        for (i = 0; i < len; i++)
            packet[i] = *mem(w[4] + i, 1);
        for (i = 0; i < len; i += 188)
            hub_bytes[w[1] >> 16 & 0x7F][first + 1 + i / 188] += len - i < 188 ? len - i : 188;
        (void)iso_packet(e, 0, packet, len, time - uf + first);
        t = (t & ~(EHCI_SITD_ACTIVE | 0x03FF0000u));
        goto done;
    }
    if (s >> uf & 1) {
        CHECK(s == 1u << first && c && (c & -c) == s << 2);
        *started = 1;
        n = iso_packet(e, 1, packet, len, time);
        *got = n < 0 ? 0xFFFF : (EU32)n;
        if (n > 0)
            for (i = 0; i < (EU32)n; i++)
                *mem(w[4] + i, 1) = packet[i];
        for (i = 0; n > 0 && i < (EU32)n; i += 188)
            hub_bytes[w[1] >> 16 & 0x7F][first + 1 + i / 188] += (EU32)n - i < 188 ? (EU32)n - i : 188;
        return;
    }
    if (!*started)
        return;
    if (*got == 0xFFFF)
        t = (t & ~EHCI_SITD_ACTIVE) | EHCI_SITD_ERR;
    else if ((uf - first - 1) * 188 >= *got)
        t = (t & ~(EHCI_SITD_ACTIVE | 0x03FF0000u)) | (len - *got) << 16;
    else {
        CHECK(c >> (uf + 1));   /* there is a complete split left for the rest */
        return;
    }
done:
    if (t & EHCI_SITD_IOC)
        OP(EHCI_USBSTS) |= EHCI_STS_INT;
    w[3] = t;
    wr(pa + EHCI_SITD_STATE, t);
}

static void hold(EU32 frame)
{
    EU32 at, i, n = frame & 1;

    if (held[n].have && held[n].frame == frame)
        return;
    memset(&held[n], 0, sizeof(held[n]));
    held[n].have = 1;
    held[n].frame = frame;
    for (at = rd(OP(EHCI_PERIODICLISTBASE) + frame % EHCI_FRAMES * 4); !(at & EHCI_T) && (at & 6) != EHCI_LINK_QH;) {
        EU32 k = held[n].count++;

        CHECK(k < EHCI_ISO_PIPES);
        held[n].d[k].pa = at & EHCI_PTR_MASK;
        held[n].d[k].split = (at & 6) == EHCI_LINK_SITD;
        for (i = 0; i < 32; i++)
            held[n].d[k].w[i] = rd(held[n].d[k].pa + i * 4);
        at = held[n].d[k].w[0];
    }
}

static void run_iso(void)
{
    EU32 frame = OP(EHCI_FRINDEX) >> 3, uf = OP(EHCI_FRINDEX) & 7, i, k;
    unsigned time = sim_frame() * 8 + uf;

    if (hub_frame != sim_frame()) {
        hub_frame = sim_frame();
        for (i = 0; i < 128; i++)
            for (k = 0; k < 8; k++)
                CHECK(hub_bytes[i][k] <= 188);
        memset(hub_bytes, 0, sizeof(hub_bytes));
    }
    hold(frame);
    hold((frame + 1) & 0x7FF);
    for (i = 0; i < held[frame & 1].count; i++) {
        EU32 *w = held[frame & 1].d[i].w, pa = held[frame & 1].d[i].pa;

        /* What says where and to whom must not change while it is here. */
        for (k = 0; k < 9; k++)
            CHECK(held[frame & 1].d[i].split ? k > 1 || w[1 + k] == rd(pa + 4 + k * 4) :
                  k > 6 || w[9 + k] == rd(pa + 36 + k * 4));
        if (held[frame & 1].d[i].split) {
            CHECK(!w[7] && !w[8] && w[6] == EHCI_T);
            run_sitd(w, pa, &held[frame & 1].d[i].started, &held[frame & 1].d[i].got,
                     uf, time, sim_skip > 0);
        } else {
            for (k = 16; k < 23; k++)
                CHECK(!w[k]);
            if (sim_skip <= 0)
                run_itd(w, pa, uf, time);
        }
    }
}

/* 1: an iTD, 2: an siTD, 0: the controller does not have it. */
static int is_held(EU32 pa)
{
    EU32 n, i;

    for (n = 0; n < 2; n++)
        for (i = 0; held[n].have && i < held[n].count; i++)
            if (held[n].d[i].pa == pa)
                return held[n].d[i].split ? 2 : 1;
    return 0;
}

/* ---- Queue heads ---- */

/* Fetch a queue head and advance its queue. 1: qh_copy holds an active transfer (EHCI 4.10.2). */
static int fetch(EU32 qh)
{
    EU32 token, next, i;

    for (i = 0; i < 12; i++)
        qh_copy[i] = rd(qh + i * 4);
    token = qh_copy[6];
    if (token & EHCI_TOK_HALTED)
        return 0;
    if (token & EHCI_TOK_ACTIVE)
        return 1;
    next = EHCI_TOK_LEFT(token) && !(qh_copy[5] & EHCI_T) ? qh_copy[5] : qh_copy[4];
    if (next & EHCI_T)
        return 0;
    CHECK(!(next & 0x1F));
    if (!(rd(next + EHCI_TD_TOKEN) & EHCI_TOK_ACTIVE))
        return 0;
    qh_copy[3] = next;
    qh_copy[4] = rd(next + EHCI_TD_NEXT);
    qh_copy[5] = rd(next + EHCI_TD_ALT);
    qh_copy[6] = rd(next + EHCI_TD_TOKEN);
    for (i = 0; i < 5; i++) {
        qh_copy[7 + i] = rd(next + EHCI_TD_BUF(i));
        CHECK(rd(next + EHCI_TD_BUFHI(i)) == 0);
    }
    if (!(qh_copy[1] & EHCI_CHAR_DTC))
        qh_copy[6] = (qh_copy[6] & ~EHCI_TOK_DT) | (token & EHCI_TOK_DT);
    for (i = 3; i < 12; i++)
        wr(qh + i * 4, qh_copy[i]);
    return 1;
}

/* One transaction of qh_copy, and the write-back. */
static void execute(EU32 qh)
{
    static EU8 packet[1024];
    EU32 token = qh_copy[6], mps = qh_copy[1] >> 16 & 0x7FF, left = EHCI_TOK_LEFT(token);
    EU32 want = left < mps ? left : mps, page = token >> 12 & 7, off = qh_copy[7] & 0xFFF, i;
    EU32 pid = token & (3u << 8);
    unsigned got;
    int r;

    CHECK(token & EHCI_TOK_ACTIVE);
    CHECK(want <= sizeof(packet));
    if (pid != EHCI_TOK_PID_IN) {
        for (i = 0; i < want; i++) {
            EU32 p = page + (off + i) / 4096;
            CHECK(p < 5);
            packet[i] = *mem((qh_copy[7 + p] & ~0xFFFu) + (off + i) % 4096, 1);
        }
    }
    r = transact(qh_copy[1], qh_copy[2], pid, packet, want, &got, !!(token & EHCI_TOK_DT));
    switch (r) {
    case NAK:
        return;
    case NOTHING:
        token |= EHCI_TOK_XACT;
        token -= 1u << 10;
        if (!EHCI_TOK_CERR(token))
            token = (token & ~EHCI_TOK_ACTIVE) | EHCI_TOK_HALTED;
        break;
    case STALL:
        token = (token & ~EHCI_TOK_ACTIVE) | EHCI_TOK_HALTED;
        break;
    case BABBLE:
        token = (token & ~EHCI_TOK_ACTIVE) | EHCI_TOK_HALTED | EHCI_TOK_BABBLE;
        break;
    default:
        if (pid == EHCI_TOK_PID_IN) {
            for (i = 0; i < got; i++) {
                EU32 p = page + (off + i) / 4096;
                CHECK(p < 5);
                *mem((qh_copy[7 + p] & ~0xFFFu) + (off + i) % 4096, 1) = packet[i];
            }
        }
        off += got;
        page += off / 4096;
        off %= 4096;
        left -= got;
        token = (token & 0x80000000u) | left << 16 | (token & 0x8FFF) | (page & 7) << 12;
        token ^= EHCI_TOK_DT;
        qh_copy[7] = (qh_copy[7] & ~0xFFFu) | off;
        if (!left || got < mps) {
            token &= ~EHCI_TOK_ACTIVE;
            if ((token & EHCI_TOK_IOC) || left)
                OP(EHCI_USBSTS) |= EHCI_STS_INT;
        }
        break;
    }
    if (token & EHCI_TOK_HALTED)
        OP(EHCI_USBSTS) |= EHCI_STS_ERRINT;
    qh_copy[6] = token;
    for (i = 3; i < 12; i++)
        wr(qh + i * 4, qh_copy[i]);
    if (!(token & EHCI_TOK_ACTIVE))
        wr((qh_copy[3] & EHCI_PTR_MASK) + EHCI_TD_TOKEN, token);
}

/* ---- Schedules ---- */

static int running(void)
{
    return (OP(EHCI_USBCMD) & EHCI_CMD_RS) != 0;
}

/* Half a transaction: fetch a queue head, or finish the one that was fetched. */
static void async_step(void)
{
    EU32 qh, link;

    if (!running() || !(OP(EHCI_USBCMD) & EHCI_CMD_ASE))
        return;
    if (async_busy) {
        execute(busy_qh);
        async_busy = 0;
        return;
    }
    qh = async_at & EHCI_PTR_MASK;
    link = rd(qh);
    CHECK(!(link & EHCI_T) && (link & 6) == EHCI_LINK_QH);
    if (pipe_of(qh) < 0) {
        CHECK(rd(qh + EHCI_QH_CHAR) & EHCI_CHAR_H);
        /* Once around: nothing older than the doorbell is held any more. */
        if ((OP(EHCI_USBCMD) & EHCI_CMD_IAAD) && !sim_no_doorbell) {
            OP(EHCI_USBCMD) &= ~EHCI_CMD_IAAD;
            OP(EHCI_USBSTS) |= EHCI_STS_IAA;
        }
    } else {
        CHECK(!(rd(qh + EHCI_QH_CAPS) & 0xFFFF));
        if (fetch(qh)) {
            busy_qh = qh;
            async_busy = 1;
        }
    }
    async_at = link;
}

static void periodic(void)
{
    EU32 uf = OP(EHCI_FRINDEX) & 7, frame = OP(EHCI_FRINDEX) >> 3, at;
    int steps = 0;

    run_iso();
    if (sim_skip > 0) {
        sim_skip--;
        return;
    }
    at = rd(OP(EHCI_PERIODICLISTBASE) + frame % EHCI_FRAMES * 4);
    while (!(at & EHCI_T) && (at & 6) != EHCI_LINK_QH)
        at = rd(at & EHCI_PTR_MASK);
    while (!(at & EHCI_T)) {
        EU32 qh = at & EHCI_PTR_MASK, caps, s, c;
        int pipe = pipe_of(qh), saved = async_busy;
        EU32 keep[12];

        CHECK((at & 6) == EHCI_LINK_QH && pipe >= 0 && ++steps <= EHCI_PIPES);
        fetched_at[pipe] = sim_uframes;
        caps = rd(qh + EHCI_QH_CAPS);
        s = caps & 0xFF;
        c = caps >> 8 & 0xFF;
        CHECK(s);
        memcpy(keep, qh_copy, sizeof(keep));
        if ((rd(qh + EHCI_QH_CHAR) >> 12 & 3) == EHCI_SPEED_HIGH) {
            CHECK(!c);
            if ((s >> uf & 1) && fetch(qh))
                execute(qh);
        } else {
            CHECK((s & (s - 1)) == 0 && c && (c & -c) >= s << 2);
            if (s >> uf & 1)
                split_frame[pipe] = frame + 1;
            else if ((c >> uf & 1) && split_frame[pipe] == frame + 1) {
                split_frame[pipe] = 0;
                if (fetch(qh))
                    execute(qh);
            }
        }
        memcpy(qh_copy, keep, sizeof(keep));
        async_busy = saved;
        at = rd(qh);
    }
}

void sim_uframe(void)
{
    int i;

    in_controller = 1;
    sim_uframes++;
    if (running()) {
        OP(EHCI_FRINDEX) = (OP(EHCI_FRINDEX) + 1) & 0x3FFF;
        count_frame();
        if (OP(EHCI_USBCMD) & EHCI_CMD_PSE)
            periodic();
        for (i = 0; i < 24; i++)
            async_step();
    }
    if (sim_wake) {
        sim_wake = 0;
        CHECK(OP(EHCI_PORTSC(1)) & EHCI_PORT_SUSP);
        OP(EHCI_PORTSC(1)) |= EHCI_PORT_FPR;
        OP(EHCI_USBSTS) |= EHCI_STS_PCD;
    }
    in_controller = 0;
}

static int in_ring(EU32 qh, EU32 from)
{
    int n;

    for (n = 0; n <= EHCI_PIPES + 1; n++) {
        if ((from & EHCI_PTR_MASK) == qh)
            return 1;
        from = rd(from & EHCI_PTR_MASK);
        if (pipe_of(from & EHCI_PTR_MASK) < 0)
            break;
    }
    return 0;
}

int sim_reachable(EU32 pipe)
{
    EU32 qh = DESC_PA + EHCI_OFF_PIPES + pipe * EHCI_PIPE_STRIDE, i;

    if (!running())
        return 0;
    if (fetched_at[pipe] && sim_uframes - fetched_at[pipe] < 8)
        return 1;
    if ((async_busy && busy_qh == qh) || in_ring(qh, async_at) ||
        in_ring(qh, DESC_PA + EHCI_OFF_HEAD))
        return 1;
    for (i = 0; i < EHCI_MAX_INTERVAL; i++) {
        EU32 at = rd(DESC_PA + i * 4);
        while (!(at & EHCI_T)) {
            if ((at & 6) == EHCI_LINK_QH && (at & EHCI_PTR_MASK) == qh)
                return 1;
            at = rd(at & EHCI_PTR_MASK);
        }
    }
    return 0;
}

/* ---- What the core sees ---- */

static void race(void)
{
    if (in_controller || !sim_race || (int)sim_random(100) >= sim_race)
        return;
    in_controller = 1;
    async_step();
    in_controller = 0;
}

EU32 EhciDevRd(volatile void *P)
{
    race();
    CHECK(((unsigned long)P & 3) == 0);
    return *(volatile EU32 *)P;
}

void EhciDevWr(volatile void *P, EU32 V)
{
    unsigned long at = (unsigned long)((EU8 *)(unsigned long)P - sim_desc);

    race();
    CHECK((at & 3) == 0 && at < sizeof(sim_desc));
    if (at >= EHCI_OFF_ISO && running()) {
        EU32 word = (EU32)((at - EHCI_OFF_ISO) % EHCI_ISO_STRIDE);

        /* A frame the controller has fetched is too late to be started. */
        switch (is_held((EU32)(DESC_PA + at - word))) {
        case 1:
            CHECK(word < 4 || word >= 36 || !(V & EHCI_ITD_ACTIVE));
            break;
        case 2:
            CHECK(word != EHCI_SITD_STATE || !(V & EHCI_SITD_ACTIVE));
            break;
        }
    } else if (at >= EHCI_OFF_PIPES && running()) {
        EU32 pipe = (EU32)((at - EHCI_OFF_PIPES) / EHCI_PIPE_STRIDE);
        EU32 word = (EU32)((at - EHCI_OFF_PIPES) % EHCI_PIPE_STRIDE);
        EU32 base = (EU32)(EHCI_OFF_PIPES + pipe * EHCI_PIPE_STRIDE);
        EU32 token;

        /* A queue head that is running, and still in reach, is the controller's. */
        if (word >= EHCI_QH_CHAR && word < EHCI_PIPE_OFF_TD) {
            memcpy(&token, sim_desc + base + EHCI_QH_TOKEN, 4);
            CHECK(!(token & EHCI_TOK_ACTIVE) || !sim_reachable(pipe));
        }
    }
    *(volatile EU32 *)P = V;
    race();
}

EU32 EhciOsRead(void *Os, EU32 Reg)
{
    (void)Os;
    CHECK(!sim_unmapped);
    if (Reg == 0)
        return 0x01000000u | CAPLEN;
    if (Reg == EHCI_HCSPARAMS)
        return 1u | (sim_ppc ? EHCI_HCS_PPC : 0) | (EU32)sim_n_cc << 12;
    if (Reg == EHCI_HCCPARAMS)
        return EHCI_HCC_64BIT;
    CHECK(Reg < EHCI_REG_SPAN && !(Reg & 3));
    if (Reg == CAPLEN + EHCI_USBSTS)
        return regs[Reg / 4] | (running() ? 0 : EHCI_STS_HALTED);
    return regs[Reg / 4];
}

static void write_port(EU32 v)
{
    EU32 p = OP(EHCI_PORTSC(1));

    p &= ~(v & EHCI_PORT_CHANGES);
    if (!(v & EHCI_PORT_PE) && (p & EHCI_PORT_PE))
        p &= ~EHCI_PORT_PE;
    if (sim_ppc)
        p = (p & ~EHCI_PORT_PP) | (v & EHCI_PORT_PP);
    if ((v & EHCI_PORT_OWNER) && !(p & EHCI_PORT_OWNER)) {
        CHECK(sim_n_cc && !(p & EHCI_PORT_PE) && !(p & EHCI_PORT_PR));
        CHECK(attached_speed != EHCI_SPEED_HIGH);
        sim_ports_companion = 1;
        p = (p | EHCI_PORT_OWNER | EHCI_PORT_CSC) & ~(EHCI_PORT_CCS | EHCI_PORT_LS_MASK);
        OP(EHCI_USBSTS) |= EHCI_STS_PCD;
    }
    if ((v & EHCI_PORT_PR) && !(p & EHCI_PORT_PR)) {
        CHECK(running() && !(v & EHCI_PORT_PE));
        p |= EHCI_PORT_PR;
        resetting = (int)sim_uframes;
    } else if (!(v & EHCI_PORT_PR) && (p & EHCI_PORT_PR)) {
        if (running())
            CHECK((int)sim_uframes - resetting >= 50 * 8);
        p &= ~EHCI_PORT_PR;
        if (attached && attached_speed == EHCI_SPEED_HIGH)
            p |= EHCI_PORT_PE;
    }
    if ((v & EHCI_PORT_SUSP) && (p & EHCI_PORT_PE))
        p |= EHCI_PORT_SUSP;
    if ((v & EHCI_PORT_FPR) && !(p & EHCI_PORT_FPR)) {
        CHECK(running() && (p & EHCI_PORT_SUSP));
        p |= EHCI_PORT_FPR;
        resetting = (int)sim_uframes;
    } else if (!(v & EHCI_PORT_FPR) && (p & EHCI_PORT_FPR)) {
        CHECK((int)sim_uframes - resetting >= 20 * 8);
        p &= ~(EHCI_PORT_FPR | EHCI_PORT_SUSP);
    }
    OP(EHCI_PORTSC(1)) = p;
}

static void port_power_on(void)
{
    OP(EHCI_PORTSC(1)) = (sim_ppc ? 0 : EHCI_PORT_PP) | (attached ? EHCI_PORT_CCS | EHCI_PORT_CSC : 0) |
                         (attached && attached_speed == EHCI_SPEED_LOW ? EHCI_PORT_LS_K : 0);
}

void EhciOsWrite(void *Os, EU32 Reg, EU32 V)
{
    EU32 op = Reg - CAPLEN;

    (void)Os;
    CHECK(!sim_unmapped);
    CHECK(Reg >= CAPLEN && Reg < EHCI_REG_SPAN && !(Reg & 3));
    switch (op) {
    case EHCI_USBCMD:
        if (V & EHCI_CMD_HCRESET) {
            CHECK(!running());
            memset(regs, 0, sizeof(regs));
            port_power_on();
            sim_ports_companion = 0;
            async_busy = 0;
            count_frame();
            return;
        }
        if (V & EHCI_CMD_IAAD)
            CHECK((V & EHCI_CMD_ASE) && !(OP(op) & EHCI_CMD_IAAD));
        if ((V & EHCI_CMD_RS) && !running()) {
            async_at = OP(EHCI_ASYNCLISTADDR);
            async_busy = 0;
            held[0].have = held[1].have = 0;
            CHECK(OP(EHCI_PERIODICLISTBASE) == DESC_PA);
        }
        OP(op) = V;
        return;
    case EHCI_USBSTS:
        OP(op) &= ~(V & EHCI_STS_ACK);
        return;
    case EHCI_PERIODICLISTBASE:
    case EHCI_ASYNCLISTADDR:
        CHECK(!running());
        OP(op) = V;
        return;
    case EHCI_PORTSC(1):
        write_port(V);
        return;
    default:
        OP(op) = V;
        return;
    }
}

int sim_irq(EU32 *status)
{
    *status = OP(EHCI_USBSTS) & OP(EHCI_USBINTR);
    OP(EHCI_USBSTS) &= ~*status;
    return *status != 0;
}

void sim_attach(int speed)
{
    attached = 1;
    attached_speed = speed;
    OP(EHCI_PORTSC(1)) |= EHCI_PORT_CCS | EHCI_PORT_CSC | (speed == EHCI_SPEED_LOW ? EHCI_PORT_LS_K : 0);
    OP(EHCI_USBSTS) |= EHCI_STS_PCD;
}

void sim_detach(void)
{
    EU32 p = OP(EHCI_PORTSC(1));

    attached = 0;
    if (p & EHCI_PORT_PE)
        p |= EHCI_PORT_PEC;
    p = (p | EHCI_PORT_CSC) & ~(EHCI_PORT_CCS | EHCI_PORT_PE | EHCI_PORT_OWNER | EHCI_PORT_LS_MASK | EHCI_PORT_SUSP);
    sim_ports_companion = 0;
    OP(EHCI_PORTSC(1)) = p;
    OP(EHCI_USBSTS) |= EHCI_STS_PCD;
}

void sim_lose_power(void)
{
    memset(regs, 0, sizeof(regs));
    async_busy = 0;
    port_power_on();
}

void sim_reset(unsigned seed)
{
    memset(regs, 0, sizeof(regs));
    memset(sim_desc, 0xA5, sizeof(sim_desc));
    memset(sim_bounce, 0x5A, sizeof(sim_bounce));
    memset(sim_eps, 0, sizeof(sim_eps));
    memset(split_frame, 0, sizeof(split_frame));
    memset(fetched_at, 0, sizeof(fetched_at));
    memset(held, 0, sizeof(held));
    memset(iso_log, 0, sizeof(iso_log));
    memset(hub_bytes, 0, sizeof(hub_bytes));
    frame_last = frame_high = hub_frame = 0;
    sim_skip = 0;
    attached = resetting = async_busy = 0;
    sim_no_doorbell = sim_unmapped = sim_wake = sim_ports_companion = 0;
    sim_ppc = 0;
    sim_n_cc = 1;
    sim_race = 20;
    sim_seed = seed;
    rng = seed * 2654435761u + 1;
    sim_uframes = 0;
    port_power_on();
}
