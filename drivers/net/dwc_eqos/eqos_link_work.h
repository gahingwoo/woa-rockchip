/*
 * eqos_link_work.h - dwc_eqos: every link change gets looked at
 *
 * The link interrupt queues a work item. KMDF queues it again while it still
 * runs, and then runs it on a second thread at the same time. The second one
 * used to leave at once because the first was busy. But the first may have
 * read the link before the change (it then spends its time in the firmware's
 * TX clock _DSM), and nothing looked again: Windows showed the cable as
 * unplugged, or the MAC kept the speed of a moment ago, until the next plug.
 *
 * So the second one leaves a count, and the first goes round again.
 *
 * Plain C with no headers, shared by the driver and tools/eqosdmatest, which
 * brings its own Interlocked functions.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#ifndef EQOS_LINK_WORK_H
#define EQOS_LINK_WORK_H

/* Pending: 0 when nobody runs; else the runs asked for and not done. */
static __inline void
EqosLinkWorkRun(long volatile *Pending, void (*Update)(void *), void *Context)
{
    long seen = 1;

    if (InterlockedIncrement(Pending) != 1) {
        return;                     /* the one that runs goes round again */
    }
    for (;;) {
        Update(Context);
        /* asked for during the update: it may have read too early */
        if (InterlockedExchangeAdd(Pending, -seen) == seen) {
            return;
        }
        seen = InterlockedExchangeAdd(Pending, 0);
    }
}

#endif /* EQOS_LINK_WORK_H */
