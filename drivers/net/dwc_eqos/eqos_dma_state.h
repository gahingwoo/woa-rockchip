/*
 * eqos_dma_state.h - dwc_eqos: is a channel 0 DMA engine off the bus
 *
 * Clearing Start in DMA_CHx_Rx_Control or DMA_CHx_Tx_Control does not stop
 * the engine at once: it finishes the frame it is on, then writes that
 * descriptor back. The queue's descriptor ring, and the buffers behind it,
 * are freed as soon as EvtStop returns, so EvtStop has to see the engine
 * stopped first. DMA_Debug_Status0 (0x100C) says what it is doing:
 *   RPS0 [11:8]   0 stopped, 1 fetching a descriptor, 3 waiting for a frame,
 *                 4 suspended, 5 closing a descriptor, 6 writing a time
 *                 stamp, 7 writing a frame
 *   TPS0 [15:12]  0 stopped, 1 fetching a descriptor, 2 waiting for status,
 *                 3 reading a frame, 4 writing a time stamp, 6 suspended,
 *                 7 closing a descriptor
 * Stopped and suspended touch no memory (a suspended engine needs a tail
 * pointer write to go on, and nobody writes one after the cancel).
 *
 * Plain C with no headers, shared by the driver and tools/eqosdmatest.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#ifndef EQOS_DMA_STATE_H
#define EQOS_DMA_STATE_H

/* Bounded waits, in polls of EQOS_POLL_US. Both can run at DISPATCH_LEVEL. */
#define EQOS_POLL_US            20u
#define EQOS_DMA_STOP_POLLS     50u     /* 1 ms: a 9 KB frame at 1 Gbit/s takes 72 us */
#define EQOS_TX_FLUSH_POLLS     100u    /* 2 ms */

static __inline int EqosRxDmaQuiet(unsigned int DebugStatus0)
{
    unsigned int const s = (DebugStatus0 >> 8) & 0xFu;

    return s == 0u || s == 4u;
}

static __inline int EqosTxDmaQuiet(unsigned int DebugStatus0)
{
    unsigned int const s = (DebugStatus0 >> 12) & 0xFu;

    return s == 0u || s == 6u;
}

#endif /* EQOS_DMA_STATE_H */
