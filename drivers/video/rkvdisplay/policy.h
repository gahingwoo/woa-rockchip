/*
 * policy.h - when the virtual monitor is plugged in, and what to do about
 * repeated failures
 *
 * Plain C, no Windows header: tools/rkvdisplay/tests builds it on Linux.
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */
#ifndef RKVDISPLAY_POLICY_H
#define RKVDISPLAY_POLICY_H

#include <stdint.h>

/*
 * After the driver starts (at boot), a real monitor gets this long to appear
 * first, so that Windows makes it the main display.
 */
#define VD_START_MS     10000u
/* A real monitor came: Windows gets this long to light it. */
#define VD_CAME_MS      1500u
/* The last one went: longer than a cable or link that comes straight back. */
#define VD_GONE_MS      3000u

#define VD_FOREVER      0xffffffffu     /* INFINITE */

typedef struct {
    int      mode;              /* 0 off, 1 on, 2 only while there is no real monitor */
    int      given_up;
    int      connected;         /* the virtual monitor, now */
    unsigned real;              /* real monitors, now */
    int      starting;          /* the settings are those found at the start */
    uint64_t now, started, changed; /* ms; changed: when real last went to or from 0 */
} VD_POLICY;

/* Should the virtual monitor be plugged in? *wait: when to ask again, in ms. */
static inline int vd_want(const VD_POLICY *p, uint32_t *wait)
{
    uint64_t due;
    int want;

    *wait = VD_FOREVER;
    if (p->mode == 0 || p->given_up)
        return 0;
    if (p->mode == 1) {
        if (p->connected || !p->starting)
            return 1;
        want = 1;
        due = p->real ? p->changed + VD_CAME_MS : p->started + VD_START_MS;
        if (due > p->started + VD_START_MS)
            due = p->started + VD_START_MS;
    } else {
        want = p->real == 0;
        if (want == p->connected)
            return want;
        due = p->changed + (want ? VD_GONE_MS : VD_CAME_MS);
        if (want && p->starting && due < p->started + VD_START_MS)
            due = p->started + VD_START_MS;
    }
    if (p->now >= due)
        return want;
    *wait = (uint32_t)(due - p->now);
    return p->connected;
}

/*
 * Failures of a swap chain. VD_FAIL_LIMIT within VD_FAIL_WINDOW ms: on the
 * GPU, ask Windows for its software adapter; after that, unplug the monitor,
 * so that no part of the desktop stays on a screen that shows nothing.
 */
#define VD_FAIL_LIMIT   5
#define VD_FAIL_WINDOW  60000u

typedef enum { VD_RETRY = 0, VD_GO_SOFTWARE = 1, VD_GIVE_UP = 2 } VD_ACTION;

typedef struct {
    uint64_t t[VD_FAIL_LIMIT];
    unsigned n;
    int      software;          /* set by VD_GO_SOFTWARE, or because it was chosen */
} VD_FAILS;

static inline void vd_fails_reset(VD_FAILS *f, int software)
{
    f->n = 0;
    f->software = software;
}

static inline VD_ACTION vd_fail(VD_FAILS *f, uint64_t now, int on_software)
{
    unsigned i, k = 0;

    for (i = 0; i < f->n; i++)
        if (now - f->t[i] < VD_FAIL_WINDOW)
            f->t[k++] = f->t[i];
    f->t[k++] = now;
    f->n = k;
    if (k < VD_FAIL_LIMIT)
        return VD_RETRY;
    f->n = 0;
    if (on_software || f->software)
        return VD_GIVE_UP;
    f->software = 1;
    return VD_GO_SOFTWARE;
}

#endif
