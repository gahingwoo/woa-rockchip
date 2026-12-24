/*
 * ratecontrol.c - see ratecontrol.h
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <math.h>
#include <string.h>

#include "ratecontrol.h"

#define ROW_RANGE   2       /* the RFC for this core uses 2 for H.264 */

static double limit(double v, double lo, double hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

static double budget(const RkRate *r)
{
    return r->c.bitrate / r->c.fps;
}

static double buffer(const RkRate *r)
{
    double b = r->c.buffer ? r->c.buffer : r->c.bitrate * (r->c.low_latency ? 0.5 : 1.0);

    return b < 4 * budget(r) ? 4 * budget(r) : b;
}

/* A first guess, in bits per pixel at QP 26. */
static double guess(const RkRate *r, int idr)
{
    return (idr ? 0.5 : 0.06) * r->c.width * r->c.height * pow(2, 26 / 6.0);
}

static double complexity(const RkRate *r, int idr)
{
    double x = idr ? r->x_idr : r->x_p;

    return x > 0 ? x : guess(r, idr);
}

static double qp_for(double x, double bits)
{
    return 6 * log2(x / (bits < 1 ? 1 : bits));
}

void rk_rate_config(RkRate *r, const RkRateConfig *c, int restart)
{
    if (restart || c->width != r->c.width || c->height != r->c.height) {
        memset(r, 0, sizeof(*r));
        r->qp_p = -1;
    } else if (c->bitrate && r->c.bitrate) {
        r->level *= (double)c->bitrate / r->c.bitrate;  /* the same time to pay it back */
    }
    r->c = *c;
    if (!(r->c.fps >= 1 && r->c.fps <= 1000))
        r->c.fps = 30;
    if (r->c.mode != RK_RATE_QP && r->c.bitrate < 1000)
        r->c.bitrate = 1000;
    if (!r->c.qp_min && !r->c.qp_max) {
        r->c.qp_min = 12;
        r->c.qp_max = 51;
    }
    r->c.qp_max = (int)limit(r->c.qp_max, 0, 51);
    r->c.qp_min = (int)limit(r->c.qp_min, 0, r->c.qp_max);
}

/* The most one picture may have: IDR pictures and scene changes. */
static double largest(const RkRate *r)
{
    double b = buffer(r), room = 0.6 * (b - (r->level > 0 ? r->level : 0));

    if (r->c.mode == RK_RATE_VBR && r->c.peak > r->c.bitrate && room > 0.6 * (r->c.peak - r->peak_level))
        room = 0.6 * (r->c.peak - r->peak_level);
    return limit(room, 2 * budget(r), 0.6 * b);
}

static void set(RkRate *r, double qp, double bits)
{
    RkRatePicture *p = &r->pic;

    p->qp_min = (unsigned int)r->c.qp_min;
    p->qp_max = (unsigned int)r->c.qp_max;
    p->qp = (unsigned int)limit(floor(qp + 0.5), r->c.qp_min, r->c.qp_max);
    p->qp_range = ROW_RANGE;
    p->target_bits = (unsigned int)limit(bits, 256, 2e9);
}

void rk_rate_start(RkRate *r, int idr, RkRatePicture *out)
{
    double x, target, qp;

    r->idr = idr;
    r->tries = 0;
    memset(&r->pic, 0, sizeof(r->pic));
    if (r->c.mode == RK_RATE_QP) {
        r->pic.qp = (unsigned int)limit(r->c.qp - (idr && !r->c.all_idr ? 2 : 0), 0, 51);
        *out = r->pic;
        return;
    }
    x = complexity(r, idr);
    {
        /* what was overspent comes back over this many pictures */
        double window = r->c.fps * (r->c.low_latency ? 0.5 : r->c.mode == RK_RATE_VBR ? 2.0 : 1.0);

        target = budget(r) - r->level / (window < 4 ? 4 : window);
        target = limit(target, 0.25 * budget(r), 2 * budget(r));
    }
    if (idr && !r->c.all_idr) {
        double most = largest(r);

        /* a little better than the P pictures that will follow it */
        qp = r->qp_p >= 0 ? r->qp_p : limit(qp_for(complexity(r, 0), budget(r)), r->c.qp_min, r->c.qp_max);
        qp -= 2;
        if (qp < qp_for(x, most))
            qp = qp_for(x, most);
        target = x * pow(2, -limit(qp, r->c.qp_min, r->c.qp_max) / 6);
        if (target > most)
            target = most;
    } else {
        qp = qp_for(x, target);
        if (r->qp_p >= 0)
            qp = limit(qp, r->qp_p - 3, r->qp_p + 4);
    }
    set(r, qp, target);
    *out = r->pic;
}

int rk_rate_done(RkRate *r, unsigned int bits, double qp_average, RkRatePicture *again)
{
    double x, qp, expected, most;

    if (r->c.mode == RK_RATE_QP)
        return 0;
    /* what the rows ended up with; never further away than they may move */
    qp = limit(qp_average, (double)r->pic.qp - ROW_RANGE, (double)r->pic.qp + ROW_RANGE);
    x = (bits < 64 ? 64 : bits) * pow(2, qp / 6);
    most = largest(r);
    if (!r->idr && most > 4 * budget(r))
        most = 4 * budget(r);
    if (!r->tries && bits > 1.5 * most && qp_for(x, most) > r->pic.qp + 1 && (int)r->pic.qp < r->c.qp_max) {
        r->tries = 1;
        set(r, ceil(qp_for(x, most)), most);
        *again = r->pic;
        return 1;
    }

    expected = complexity(r, r->idr) * pow(2, -qp / 6);
    if (r->idr) {
        r->x_idr = r->x_idr > 0 ? 0.5 * (r->x_idr + x) : x;
    } else {
        /* one picture far above the others is a scene change: the ones
         * after it are ordinary again */
        double part = r->x_p <= 0 ? 1 : bits > 4 * expected ? 0.15 : 0.4;

        r->x_p = part * x + (1 - part) * complexity(r, 0);
    }
    if (!r->idr || r->c.all_idr) {
        if (!r->tries)
            r->qp_p = (int)r->pic.qp;
    }
    r->level += bits - budget(r);
    /* a quiet scene may not save up more than this for later */
    most = buffer(r) * (r->c.mode == RK_RATE_VBR ? 1.0 : 0.25);
    if (r->level < -most)
        r->level = -most;
    if (r->level > 2 * buffer(r))
        r->level = 2 * buffer(r);
    if (r->c.peak) {
        r->peak_level += bits - r->c.peak / r->c.fps;
        if (r->peak_level < 0)
            r->peak_level = 0;
    }
    return 0;
}
