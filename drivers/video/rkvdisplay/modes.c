/*
 * modes.c - the virtual monitor's modes and its EDID (modes.h)
 *
 * Timings: VESA CVT 1.2, reduced blanking version 1. EDID: VESA E-EDID 1.4.
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */
#include "modes.h"

static const uint16_t vd_sizes[][2] = {
    { 2560, 1440 }, { 1920, 1200 }, { 1920, 1080 }, { 1680, 1050 }, { 1600, 900 },
    { 1440, 900 },  { 1280, 1024 }, { 1280, 800 },  { 1280, 720 },  { 1024, 768 },
    { 800, 600 },
};
#define VD_MODES        (sizeof(vd_sizes) / sizeof(vd_sizes[0]))
#define VD_PRODUCT      0x5600u

/* CVT reduced blanking, in pixels and lines */
#define RB_HBLANK       160u
#define RB_HFRONT       48u
#define RB_HSYNC        32u
#define RB_VFRONT       3u
#define RB_VBACK_MIN    6u
#define RB_VBLANK_US    460u
#define CLOCK_STEP      250000u

unsigned vd_mode_count(void) { return VD_MODES; }

int vd_mode_find(uint32_t w, uint32_t h)
{
    for (unsigned i = 0; i < VD_MODES; i++)
        if (vd_sizes[i][0] == w && vd_sizes[i][1] == h)
            return (int)i;
    return -1;
}

unsigned vd_mode_default(void) { return (unsigned)vd_mode_find(1920, 1080); }

/* Vertical sync width: CVT tells the aspect ratio with it. */
static uint32_t vsync_lines(uint32_t w, uint32_t h)
{
    if (w * 3 == h * 4) return 4;
    if (w * 9 == h * 16) return 5;
    if (w * 10 == h * 16) return 6;
    if (w * 4 == h * 5 || w * 9 == h * 15) return 7;
    return 10;
}

void vd_mode_timing(unsigned i, VD_TIMING *t)
{
    uint32_t w = vd_sizes[i][0], h = vd_sizes[i][1];
    /* the line time that leaves 460 us of the 1/60 s for blanking, in fs * 60 */
    uint64_t frame = 1000000000000000ull;
    uint64_t line = (frame - 60ull * RB_VBLANK_US * 1000000000ull) / h;
    uint32_t blank = (uint32_t)(60ull * RB_VBLANK_US * 1000000000ull / line) + 1;
    uint32_t least = RB_VFRONT + vsync_lines(w, h) + RB_VBACK_MIN;

    if (blank < least)
        blank = least;
    t->Width = w;
    t->Height = h;
    t->HTotal = w + RB_HBLANK;
    t->VTotal = h + blank;
    t->PixelClock = (uint32_t)(60ull * t->HTotal * t->VTotal / CLOCK_STEP) * CLOCK_STEP;
}

/* 96 dpi, so that Windows proposes 100 % scaling */
static uint32_t millimetres(uint32_t pixels) { return (pixels * 254 + 480) / 960; }

static void detailed(uint8_t *d, unsigned i)
{
    VD_TIMING t;
    uint32_t clk, vblank, wmm, hmm, vs;

    vd_mode_timing(i, &t);
    clk = t.PixelClock / 10000;
    vblank = t.VTotal - t.Height;
    wmm = millimetres(t.Width);
    hmm = millimetres(t.Height);
    vs = vsync_lines(t.Width, t.Height);
    d[0] = (uint8_t)clk;
    d[1] = (uint8_t)(clk >> 8);
    d[2] = (uint8_t)t.Width;
    d[3] = (uint8_t)RB_HBLANK;
    d[4] = (uint8_t)((t.Width >> 8) << 4);
    d[5] = (uint8_t)t.Height;
    d[6] = (uint8_t)vblank;
    d[7] = (uint8_t)((t.Height >> 8) << 4 | vblank >> 8);
    d[8] = RB_HFRONT;
    d[9] = RB_HSYNC;
    d[10] = (uint8_t)(RB_VFRONT << 4 | vs);
    d[11] = 0;
    d[12] = (uint8_t)wmm;
    d[13] = (uint8_t)hmm;
    d[14] = (uint8_t)((wmm >> 8) << 4 | hmm >> 8);
    d[15] = 0;
    d[16] = 0;
    d[17] = 0x1a;       /* digital separate sync, +hsync -vsync: reduced blanking */
}

void vd_edid_make(unsigned i, uint8_t e[VD_EDID_SIZE])
{
    /* Everything up to the detailed timings, bytes 10, 21 and 22 set below. */
    static const uint8_t head[54] = {
        0x00, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00,
        0x49, 0x76,                 /* RKV */
        0x00, VD_PRODUCT >> 8,      /* product code */
        0x01, 0x00, 0x00, 0x00,     /* serial number */
        0x01, 36,                   /* made in week 1 of 2026 */
        0x01, 0x04,                 /* EDID 1.4 */
        0xa0,                       /* digital, 8 bits a colour, interface not said */
        0x00, 0x00,                 /* size in cm */
        120,                        /* gamma 2.2 */
        0x06,                       /* sRGB; the first timing is the native one */
        0xee, 0x91, 0xa3, 0x54, 0x4c, 0x99, 0x26, 0x0f, 0x50, 0x54, /* sRGB primaries */
        0x00, 0x00, 0x00,           /* no established timings */
        1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,             /* no standard ones */
    };
    static const char name[13] = { 'R', 'K', ' ', 'V', 'i', 'r', 't', 'u', 'a', 'l', '\n', ' ', ' ' };
    uint8_t sum = 0;
    unsigned n;

    for (n = 0; n < VD_EDID_SIZE; n++)
        e[n] = n < sizeof(head) ? head[n] : 0;
    e[10] = (uint8_t)(VD_PRODUCT + i);
    e[21] = (uint8_t)((millimetres(vd_sizes[i][0]) + 5) / 10);
    e[22] = (uint8_t)((millimetres(vd_sizes[i][1]) + 5) / 10);
    detailed(e + 54, i);
    e[72 + 3] = 0xfc;               /* monitor name */
    for (n = 0; n < sizeof(name); n++)
        e[72 + 5 + n] = (uint8_t)name[n];
    e[90 + 3] = 0x10;               /* two unused descriptors */
    e[108 + 3] = 0x10;
    for (n = 0; n < VD_EDID_SIZE - 1; n++)
        sum = (uint8_t)(sum + e[n]);
    e[VD_EDID_SIZE - 1] = (uint8_t)(0u - sum);
}

int vd_edid_mode(const uint8_t *edid, unsigned size)
{
    uint8_t own[VD_EDID_SIZE];
    unsigned i, n;

    if (edid == 0 || size < VD_EDID_SIZE)
        return -1;
    i = (edid[10] | (unsigned)edid[11] << 8) - VD_PRODUCT;
    if (i >= VD_MODES)
        return -1;
    vd_edid_make(i, own);
    for (n = 0; n < VD_EDID_SIZE; n++)
        if (own[n] != edid[n])
            return -1;
    return (int)i;
}
