/*
 * dmabuffer.h - the size of a WaveRT buffer, as plain C so that
 * tools/drvtest checks it on the host. The size a program asks for ends up
 * in the PL330's microcode (drivers/dma/pl330dma/insn.c): each half of the
 * buffer is one period, which needs at least one 32-byte burst and has to
 * fit the program's 8-bit jumps.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-or-later OR MS-PL
 */
#ifndef CSAUDIORK3X_DMABUFFER_H
#define CSAUDIORK3X_DMABUFFER_H

#define RK_DMA_BUFFER_MIN   64u
#define RK_DMA_BUFFER_MAX   (512u * 1024u)

/* The size to allocate for a request, a whole number of frames; 0 when
 * the request cannot be met. A larger request gets a smaller buffer. */
static __inline unsigned long rk_dma_buffer_size(unsigned long requested, unsigned long blockAlign)
{
    unsigned long size = requested > RK_DMA_BUFFER_MAX ? RK_DMA_BUFFER_MAX : requested;

    if (blockAlign == 0)
        return 0;
    size -= size % blockAlign;
    return size < RK_DMA_BUFFER_MIN ? 0 : size;
}

/* The DMA's address as a place in the buffer. It stands one past the end
 * until the next round starts, and at an address of some earlier transfer
 * until the first round starts: then it is still at start. */
static __inline unsigned int rk_dma_position(unsigned int address, unsigned int base,
                                             unsigned int size, unsigned int start)
{
    unsigned int offset = address - base;

    if (offset == size)
        return 0;
    return offset < size ? offset : start;
}

#endif
