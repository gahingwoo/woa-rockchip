/*
 * eqosdmatest - host test for drivers/net/dwc_eqos/eqos_dma_state.h: which
 * DMA_Debug_Status0 values let a stopped queue free its memory.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include <stdio.h>
#include "../../drivers/net/dwc_eqos/eqos_dma_state.h"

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
    /* at DISPATCH_LEVEL: well under the 100 ms a single DPC may take */
    if (EQOS_TX_FLUSH_POLLS * EQOS_POLL_US > 10000u) {
        printf("FAIL the flush wait is too long\n");
        bad = 1;
    }
    printf("eqosdmatest: %s\n", bad ? "FAILED" : "all passed");
    return bad;
}
