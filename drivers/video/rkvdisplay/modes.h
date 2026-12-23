/*
 * modes.h - the virtual monitor's modes and its EDID
 *
 * Plain C, no Windows header: tools/rkvdisplay/tests builds it on Linux.
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */
#ifndef RKVDISPLAY_MODES_H
#define RKVDISPLAY_MODES_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VD_EDID_SIZE    128
/* "RKV". Not registered with the UEFI Forum. */
#define VD_EDID_PREFIX  L"DISPLAY#RKV"

typedef struct {
    uint32_t Width, Height;
    uint32_t HTotal, VTotal;
    uint32_t PixelClock;        /* Hz */
} VD_TIMING;

unsigned vd_mode_count(void);
/* Timing of mode i, CVT with reduced blanking at 60 Hz. */
void vd_mode_timing(unsigned i, VD_TIMING *t);
/* Index of a size, or -1. */
int vd_mode_find(uint32_t w, uint32_t h);
/* Index of 1920x1080. */
unsigned vd_mode_default(void);

/*
 * The EDID with mode i preferred. i is in the product code too, so Windows
 * keeps the layout of each preferred size apart: a newly chosen size takes
 * effect although an older one was remembered.
 */
void vd_edid_make(unsigned i, uint8_t edid[VD_EDID_SIZE]);
/* Preferred mode of an EDID made here, or -1 for any other. */
int vd_edid_mode(const uint8_t *edid, unsigned size);

#ifdef __cplusplus
}
#endif
#endif
