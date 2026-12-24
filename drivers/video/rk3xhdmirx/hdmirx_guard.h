/*
 * hdmirx_guard.h - is the picture the receiver writes still the one the
 * buffers were made for? Plain C, so that tools/drvtest checks it on the
 * host. The DMA takes its frame size and format from the signal, so a
 * source that changes them while a stream runs changes how much is
 * written.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */
#ifndef HDMIRX_GUARD_H
#define HDMIRX_GUARD_H

/* The scan type (8:7) and pixel format (2:0) of DMA_STATUS11; not the
 * colour depth, the DMA stores 8 bits whatever it is. */
#define HRX_GUARD_FORMAT_BITS   0x187u

/* status2, status11: DMA_STATUS2 (width << 16 | height) and DMA_STATUS11
 * now; the others from when the stream was set up. */
static __inline int hrx_same_picture(unsigned long status2, unsigned long status11,
                                     unsigned long start2, unsigned long start11)
{
    return status2 == start2 && ((status11 ^ start11) & HRX_GUARD_FORMAT_BITS) == 0;
}

/* DMA_STATUS11's formats with a buffer layout: RGB, 4:2:2, 4:4:4, 4:2:0 */
static __inline int hrx_format_known(unsigned long status11)
{
    return (status11 & 7) <= 3;
}

#endif /* HDMIRX_GUARD_H */
