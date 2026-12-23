/*
 * eqosdmatest - host test for drivers/net/dwc_eqos: which DMA_Debug_Status0
 * values let a stopped queue free its memory (eqos_dma_state.h), and that a
 * link change during a link update is not lost (eqos_link_work.h).
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include <stdio.h>
#include "../../drivers/net/dwc_eqos/eqos_dma_state.h"

#define InterlockedIncrement(p)         __atomic_add_fetch((p), 1, __ATOMIC_SEQ_CST)
#define InterlockedExchangeAdd(p, v)    __atomic_fetch_add((p), (v), __ATOMIC_SEQ_CST)
#include "../../drivers/net/dwc_eqos/eqos_link_work.h"

/* the cable, what Windows was told last, and changes still to come */
static struct { long pending; int link, told, changes, updates; } net;

static void
Update(void *Context)
{
    int link = net.link;        /* the status register */

    (void)Context;
    net.updates++;
    while (net.changes > 0) {   /* the _DSM; the work item runs again on another thread */
        net.changes--;
        net.link++;
        EqosLinkWorkRun(&net.pending, Update, 0);
        if (net.changes % 2) {
            break;              /* now and then the next one waits for the next round */
        }
    }
    net.told = link;            /* NetAdapterSetLinkState */
}

int
main(void)
{
    int bad = 0;
    unsigned int s, other;

    for (s = 0; s < 16; s++) {
        /* the other engine's state, the AXI bits and channel 1 must not matter */
        for (other = 0; other < 16; other++) {
            unsigned int noise = 0x00FF0003u;
            int rx = EqosRxDmaQuiet(noise | other << 12 | s << 8);
            int tx = EqosTxDmaQuiet(noise | s << 12 | other << 8);

            if (rx != (s == 0 || s == 4)) {
                printf("FAIL rx state %u beside tx state %u: %d\n", s, other, rx);
                bad = 1;
            }
            if (tx != (s == 0 || s == 6)) {
                printf("FAIL tx state %u beside rx state %u: %d\n", s, other, tx);
                bad = 1;
            }
        }
    }
    /* a 9018-byte frame at 1 Gbit/s, 8 ns a byte, fits the wait ten times over */
    if (EQOS_DMA_STOP_POLLS * EQOS_POLL_US < 10u * 73u) {
        printf("FAIL the stop wait is too short\n");
        bad = 1;
    }
    for (s = 0; s < 8; s++) {
        net.changes = (int)s;
        net.link++;
        net.updates = 0;
        EqosLinkWorkRun(&net.pending, Update, 0);
        if (net.told != net.link || net.pending != 0 || net.changes != 0) {
            printf("FAIL %u link changes during an update: told %d, link %d, pending %ld\n", s, net.told, net.link,
                   net.pending);
            bad = 1;
        }
        if (s == 0 && net.updates != 1) {
            printf("FAIL one change, %d updates\n", net.updates);
            bad = 1;
        }
    }
    printf("eqosdmatest: %s\n", bad ? "FAILED" : "all passed");
    return bad;
}
