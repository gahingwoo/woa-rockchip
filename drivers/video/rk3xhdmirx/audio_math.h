/*
 * audio_math.h - the arithmetic of the HDMI IN sound, without the hardware
 *
 * Clock recovery (ACR N/CTS, the PLL and the fractional divider, the FIFO
 * servo), channel status, the EDID's audio block, the verdict on the state of
 * the receiver, and the way from the captured samples to the client: fades,
 * sample rate conversion, a software FIFO. No Windows header, no floating
 * point: the same file builds on Linux for tools/hdmirx/audiotest.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#pragma once

typedef unsigned char       hxa_u8;
typedef signed short        hxa_s16;
typedef signed int          hxa_s32;
typedef unsigned int        hxa_u32;
typedef signed long long    hxa_s64;
typedef unsigned long long  hxa_u64;

#define HXA_RATE_MIN        32000u
#define HXA_RATE_MAX        192000u

/* ---- clock recovery ------------------------------------------------------ */

/* PKTDEC_ACR_PB3_0 and PB7_4 hold the packet bytes with byte 0 in bits 7:0. */
void hxa_acr(hxa_u32 Pb3_0, hxa_u32 Pb7_4, hxa_u32 *Cts, hxa_u32 *N);
/* fs = TMDS clock * N / (128 * CTS); the register is TMDS clock / 4 in kHz. */
hxa_u32 hxa_fs_measured(hxa_u32 TmdsQpKhz, hxa_u32 Cts, hxa_u32 N);
/* The supported rate within 1 %, or 0. */
hxa_u32 hxa_fs_nearest(hxa_u32 Hz);
int hxa_rate_supported(hxa_u32 Hz);

/* Output of an RK3588 PLL in Hz from its CON0..CON2 (24 MHz in), or 0. */
hxa_u32 hxa_pll_hz(hxa_u32 Con0, hxa_u32 Con1, hxa_u32 Con2);
/* Best M/N with 16 bits each for RateMilliHz / (SrcHz * 1000); M in 31:16. */
hxa_u32 hxa_frac(hxa_u64 RateMilliHz, hxa_u32 SrcHz);
hxa_u64 hxa_frac_rate_mhz(hxa_u32 Frac, hxa_u32 SrcHz);
/* 128 * Fs * (1 + Ppm / 1e6), in mHz. */
hxa_u64 hxa_audclk_mhz(hxa_u32 Fs, hxa_s32 Ppm);

/* Keeps the receiver's audio FIFO near its target by trimming the clock. */
#define HXA_FIFO_TARGET     512
#define HXA_SERVO_MAX_PPM   1500
typedef struct {
    hxa_s32 Ppm;
    hxa_s32 Prev;
} hxa_servo;
void hxa_servo_init(hxa_servo *S);
/* Returns the ms until the next step; S->Ppm is the trim to use. */
hxa_u32 hxa_servo_step(hxa_servo *S, hxa_s32 Fill);

/* ---- what the source says ------------------------------------------------ */

typedef struct {
    hxa_u8  NonPcm;         /* byte 0 bit 1: compressed data, never play it */
    hxa_u8  WordBits;       /* 0 not told */
    hxa_u32 Rate;           /* 0 not told */
} hxa_chstat;
/* The first 8 channel status bytes, byte 0 in bits 7:0 of Lo. */
void hxa_channel_status(hxa_u32 Lo, hxa_u32 Hi, hxa_chstat *C);

/* Set the rates (CTA-861 SAD byte 2, bits 0..6 = 32..192 kHz) of the L-PCM
 * entry in the CTA extension and mend the checksum. Returns 1 if found. */
int hxa_edid_lpcm_rates(hxa_u8 *Edid, hxa_u32 Size, hxa_u8 Rates);

/* ---- the verdict of one look at the receiver ------------------------------ */

typedef enum {
    HXA_OK = 0,             /* sound */
    HXA_MUTED,              /* leave the hardware running, play silence */
    HXA_RESTART,            /* stop the capture and set it up again */
    HXA_LOST                /* no source, or a source without sound */
} hxa_verdict;

typedef struct {
    int     Locked;         /* TMDS lock, HDMI (not DVI), same lock as at the start */
    int     AcrMissing;     /* looks in a row without an ACR packet */
    hxa_u32 FsNow;          /* hxa_fs_nearest() of this look */
    hxa_u32 FsSet;          /* what the clock is set to */
    int     FsMismatch;     /* looks in a row with FsNow != FsSet, this one included */
    int     FifoError;      /* under or overflow */
    int     RxOverrun;      /* I2S FIFO overrun: left and right may be swapped */
    int     DmaStall;       /* looks in a row without a new sample */
    int     Mute;           /* the receiver's own mute status */
    int     NonPcm;
} hxa_look;
#define HXA_ACR_MISS_MAX    5
#define HXA_MISMATCH_MAX    2
#define HXA_STALL_MAX       4
hxa_verdict hxa_judge(const hxa_look *L);

/* Bytes the DMA has written since Prev, both offsets into a ring. */
hxa_u32 hxa_ring_advance(hxa_u32 Prev, hxa_u32 Now, hxa_u32 Size);

/* ---- the software FIFO: one writer, one reader, stereo frames -------------- */

typedef struct {
    hxa_s32 *Buf;           /* Size * 2 samples */
    hxa_u32  Size;          /* frames, a power of two */
    hxa_u32  Limit;         /* frames held at most */
    volatile hxa_u32 Wr, Rd;
    hxa_u32  Dropped;
} hxa_fifo;
void hxa_fifo_init(hxa_fifo *F, hxa_s32 *Buf, hxa_u32 Size, hxa_u32 Limit);
hxa_u32 hxa_fifo_level(const hxa_fifo *F);
/* Copies up to Frames as 16, 24 (3 bytes) or 32 bit little endian. */
hxa_u32 hxa_fifo_read(hxa_fifo *F, void *Out, hxa_u32 Frames, hxa_u32 ContainerBits);

/* ---- sample rate conversion ------------------------------------------------ */

#define HXA_ZC              32      /* zero crossings each side */
#define HXA_PHASES          256
#define HXA_TAB             (HXA_ZC * HXA_PHASES + 1)
#define HXA_HALF_MAX        194     /* 32 * 192000 / 32000, and 2 */
#define HXA_CHUNK           256

typedef struct {
    hxa_u32 Src, Dst;
    hxa_u32 Half;           /* source frames each side of the output point */
    hxa_u32 Step;           /* table steps per source frame, Q16 */
    hxa_u32 GainQ20;
    hxa_u32 Pos;            /* source frame at or before the output point */
    hxa_u32 Num;            /* and the fraction after it, Num / Dst */
    hxa_u32 Fill;
    hxa_s32 In[(2 * HXA_HALF_MAX + HXA_CHUNK) * 2];
} hxa_res;

/* Fills the filter table; once, before the first hxa_mix_begin. */
void hxa_init_table(void);

/* ---- from the captured frames to the software FIFO -------------------------- */

#define HXA_FADE_MS         5
#define HXA_HOLD_MAX        (HXA_RATE_MAX * HXA_FADE_MS / 1000)

typedef struct {
    hxa_fifo *Out;
    hxa_u32  Dst;
    int      Running;
    hxa_u32  Fade;          /* frames of a fade, at the source's rate */
    hxa_u32  In;            /* frames of the fade in done */
    hxa_u32  HoldPos, HoldCount;
    hxa_s32  Hold[HXA_HOLD_MAX * 2];
    hxa_res  Res;
} hxa_mix;

void hxa_mix_init(hxa_mix *M, hxa_fifo *Out, hxa_u32 Dst);
/* A stretch of good sound at Src starts: fade in. */
void hxa_mix_begin(hxa_mix *M, hxa_u32 Src);
/* Good frames; the last HXA_FADE_MS stay back so that the end can fade out. */
void hxa_mix_push(hxa_mix *M, const hxa_s32 *Frames, hxa_u32 Count);
/* The stretch ends: fade out what was held back. */
void hxa_mix_end(hxa_mix *M);
void hxa_mix_silence(hxa_mix *M, hxa_u32 Count);
