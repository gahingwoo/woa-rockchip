/*
 * audio_math.c - the arithmetic of the HDMI IN sound (see audio_math.h)
 *
 * hxa_acr, hxa_fs_measured and hxa_servo_step follow mainline Linux
 * drivers/media/platform/synopsys/hdmirx/snps_hdmirx.c (hdmirx_audio_fs,
 * hdmirx_audio_clk_adjust; Copyright (C) 2025 Collabora, Ltd., Rockchip
 * Electronics, Igor Paunovic; GPL-2.0). The rest is written for this driver,
 * from the RK3588 TRM, IEC 60958-3 and CTA-861.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "audio_math.h"

#if defined(_MSC_VER)
#include <intrin.h>
#define HXA_BARRIER()   __dmb(_ARM64_BARRIER_ISH)
#else
#define HXA_BARRIER()   __sync_synchronize()
#endif

static const hxa_u32 hxa_rates[7] = { 32000, 44100, 48000, 88200, 96000, 176400, 192000 };

/* ---- clock recovery ------------------------------------------------------ */

void
hxa_acr(hxa_u32 Pb3_0, hxa_u32 Pb7_4, hxa_u32 *Cts, hxa_u32 *N)
{
    /* TRM 25.6.1.7: CTS = PB1[3:0] PB2 PB3, N = PB4[3:0] PB5 PB6 */
    *Cts = ((Pb3_0 >> 8) & 0xf) << 16 | ((Pb3_0 >> 16) & 0xff) << 8 | ((Pb3_0 >> 24) & 0xff);
    *N = (Pb7_4 & 0xf) << 16 | ((Pb7_4 >> 8) & 0xff) << 8 | ((Pb7_4 >> 16) & 0xff);
}

hxa_u32
hxa_fs_measured(hxa_u32 TmdsQpKhz, hxa_u32 Cts, hxa_u32 N)
{
    hxa_u64 hz;

    if (Cts == 0 || N == 0) {
        return 0;
    }
    hz = (hxa_u64)(TmdsQpKhz & 0xfffff) * 4000u * N / ((hxa_u64)Cts * 128u);
    return hz > 0xffffffffu ? 0 : (hxa_u32)hz;
}

hxa_u32
hxa_fs_nearest(hxa_u32 Hz)
{
    hxa_u32 i;

    for (i = 0; i < 7; i++) {
        hxa_u32 r = hxa_rates[i];
        hxa_u32 d = Hz > r ? Hz - r : r - Hz;

        if (d <= r / 100) {
            return r;
        }
    }
    return 0;
}

int
hxa_rate_supported(hxa_u32 Hz)
{
    return Hz != 0 && hxa_fs_nearest(Hz) == Hz;
}

hxa_u32
hxa_pll_hz(hxa_u32 Con0, hxa_u32 Con1, hxa_u32 Con2)
{
    hxa_s64 m = Con0 & 0x3ff;
    hxa_u32 p = Con1 & 0x3f;
    hxa_u32 s = (Con1 >> 6) & 7;
    hxa_s64 k = (hxa_s64)(hxa_s16)(Con2 & 0xffff);

    if (m < 64 || p == 0 || (Con1 & (1u << 13)) != 0 || (Con0 & (1u << 15)) != 0) {
        return 0;       /* not set up, powered down, or bypassed */
    }
    return (hxa_u32)((((m * 65536 + k) * 24000000) / p / 65536) >> s);
}

static hxa_u64
hxa_absdiff(hxa_u64 A, hxa_u64 B)
{
    return A > B ? A - B : B - A;
}

/* Continued fraction of Num / Den, the last term cut to what fits 16 bits. */
hxa_u32
hxa_frac(hxa_u64 RateMilliHz, hxa_u32 SrcHz)
{
    const hxa_u64 num = RateMilliHz, den = (hxa_u64)SrcHz * 1000u;
    hxa_u64 a = num, b = den;
    hxa_u64 p0 = 0, q0 = 1, p1 = 1, q1 = 0;

    if (num == 0 || den == 0 || num >= den) {
        return 0;
    }
    while (b != 0) {
        hxa_u64 t = a / b, r = a % b, p2 = p0 + t * p1, q2 = q0 + t * q1;

        if (p2 > 0xffff || q2 > 0xffff) {
            hxa_u64 k = t, kp, ps, qs;

            if (p1 != 0) {
                kp = (0xffff - p0) / p1;
                k = kp < k ? kp : k;
            }
            if (q1 != 0) {
                kp = (0xffff - q0) / q1;
                k = kp < k ? kp : k;
            }
            ps = p0 + k * p1;
            qs = q0 + k * q1;
            /* the nearer of the cut term and the last whole one */
            if (qs != 0 && ps != 0 &&
                (q1 == 0 || p1 == 0 ||
                 hxa_absdiff(num * qs, ps * den) * q1 < hxa_absdiff(num * q1, p1 * den) * qs)) {
                p1 = ps;
                q1 = qs;
            }
            break;
        }
        p0 = p1;
        q0 = q1;
        p1 = p2;
        q1 = q2;
        a = b;
        b = r;
    }
    return (hxa_u32)(p1 << 16 | q1);
}

hxa_u64
hxa_frac_rate_mhz(hxa_u32 Frac, hxa_u32 SrcHz)
{
    hxa_u32 n = Frac & 0xffff;

    return n == 0 ? 0 : (hxa_u64)SrcHz * 1000u * (Frac >> 16) / n;
}

hxa_u64
hxa_audclk_mhz(hxa_u32 Fs, hxa_s32 Ppm)
{
    return (hxa_u64)((hxa_s64)Fs * 128 * (1000000 + Ppm) / 1000);
}

void
hxa_servo_init(hxa_servo *S)
{
    S->Ppm = 0;
    S->Prev = 0;
}

hxa_u32
hxa_servo_step(hxa_servo *S, hxa_s32 Fill)
{
    hxa_s32 total = Fill - HXA_FIFO_TARGET;
    hxa_s32 single = Fill - S->Prev;
    hxa_s32 off = total < 0 ? -total : total;
    hxa_s32 ppm = 10;
    hxa_u32 ms = 500;

    if (Fill == 0) {
        S->Prev = 0;
        return 200;
    }
    if (off > 200) {
        ppm += 200;
        ms -= 100;
    }
    if (off > 100) {
        ppm += 200;
        ms -= 100;
    }
    if (off > 32) {
        ppm += 20;
        ms -= 100;
    }
    if (off > 16) {
        ppm += 20;
    }
    /* only while it still moves away from the target */
    if (total > 16 && single > 0) {
        S->Ppm += ppm;
    } else if (total < -16 && single < 0) {
        S->Ppm -= ppm;
    }
    if (S->Ppm > HXA_SERVO_MAX_PPM) {
        S->Ppm = HXA_SERVO_MAX_PPM;
    } else if (S->Ppm < -HXA_SERVO_MAX_PPM) {
        S->Ppm = -HXA_SERVO_MAX_PPM;
    }
    S->Prev = Fill;
    return ms;
}

/* ---- what the source says ------------------------------------------------ */

void
hxa_channel_status(hxa_u32 Lo, hxa_u32 Hi, hxa_chstat *C)
{
    static const hxa_u8 bits20[8] = { 0, 16, 18, 0, 19, 20, 17, 0 };    /* IEC 60958-3 byte 4 */

    C->NonPcm = (hxa_u8)((Lo >> 1) & 1);
    switch ((Lo >> 24) & 0xf) {
    case 0x0: C->Rate = 44100;  break;
    case 0x2: C->Rate = 48000;  break;
    case 0x3: C->Rate = 32000;  break;
    case 0x8: C->Rate = 88200;  break;
    case 0xa: C->Rate = 96000;  break;
    case 0xc: C->Rate = 176400; break;
    case 0xe: C->Rate = 192000; break;
    default:  C->Rate = 0;      break;
    }
    C->WordBits = bits20[(Hi >> 1) & 7];
    if (C->WordBits != 0 && (Hi & 1)) {
        C->WordBits = (hxa_u8)(C->WordBits + 4);
    }
}

int
hxa_edid_lpcm_rates(hxa_u8 *Edid, hxa_u32 Size, hxa_u8 Rates)
{
    hxa_u8 *x, sum = 0;
    hxa_u32 i, j, end;
    int found = 0;

    if (Size < 256 || Edid[126] == 0 || Edid[128] != 0x02) {
        return 0;
    }
    x = Edid + 128;
    end = x[2];
    if (end < 4 || end > 127) {
        return 0;
    }
    for (i = 4; i < end; i += 1u + (x[i] & 0x1fu)) {
        hxa_u32 len = x[i] & 0x1f;

        if (i + len >= end) {
            break;
        }
        if ((x[i] >> 5) == 1) {                     /* audio data block */
            for (j = 0; j + 3 <= len; j += 3) {
                if (((x[i + 1 + j] >> 3) & 0xf) == 1) {     /* L-PCM */
                    x[i + 2 + j] = (hxa_u8)(Rates & 0x7f);
                    found = 1;
                }
            }
        }
    }
    for (i = 0; i < 127; i++) {
        sum = (hxa_u8)(sum + x[i]);
    }
    x[127] = (hxa_u8)(0u - sum);
    return found;
}

/* ---- the verdict ----------------------------------------------------------- */

hxa_verdict
hxa_judge(const hxa_look *L)
{
    if (!L->Locked || L->AcrMissing >= HXA_ACR_MISS_MAX) {
        return HXA_LOST;
    }
    if (L->FifoError || L->RxOverrun || L->DmaStall >= HXA_STALL_MAX ||
        L->FsMismatch >= HXA_MISMATCH_MAX) {
        return HXA_RESTART;
    }
    if (L->Mute || L->NonPcm || L->FsNow != L->FsSet) {
        return HXA_MUTED;
    }
    return HXA_OK;
}

hxa_u32
hxa_ring_advance(hxa_u32 Prev, hxa_u32 Now, hxa_u32 Size)
{
    return Now >= Prev ? Now - Prev : Size - Prev + Now;
}

/* ---- the software FIFO ------------------------------------------------------ */

void
hxa_fifo_init(hxa_fifo *F, hxa_s32 *Buf, hxa_u32 Size, hxa_u32 Limit)
{
    F->Buf = Buf;
    F->Size = Size;
    F->Limit = Limit < Size ? Limit : Size;
    F->Wr = 0;
    F->Rd = 0;
    F->Dropped = 0;
}

hxa_u32
hxa_fifo_level(const hxa_fifo *F)
{
    hxa_u32 n = F->Wr - F->Rd;

    return n > F->Size ? 0 : n;
}

static void
hxa_fifo_put(hxa_fifo *F, hxa_s32 L, hxa_s32 R)
{
    hxa_u32 wr = F->Wr, i;

    if (wr - F->Rd >= F->Limit) {
        F->Dropped++;
        return;
    }
    i = (wr & (F->Size - 1)) * 2;
    F->Buf[i] = L;
    F->Buf[i + 1] = R;
    HXA_BARRIER();
    F->Wr = wr + 1;
}

/* To Bits bits with rounding, saturated; a source with no more bits is exact. */
static hxa_s32
hxa_round(hxa_s32 V, hxa_u32 Bits)
{
    hxa_s32 shift = (hxa_s32)(32 - Bits);
    hxa_s64 r = ((hxa_s64)V + ((hxa_s64)1 << (shift - 1))) >> shift;
    hxa_s64 max = ((hxa_s64)1 << (Bits - 1)) - 1;

    return (hxa_s32)(r > max ? max : r);
}

hxa_u32
hxa_fifo_read(hxa_fifo *F, void *Out, hxa_u32 Frames, hxa_u32 ContainerBits)
{
    hxa_u8 *o = (hxa_u8 *)Out;
    hxa_u32 n = hxa_fifo_level(F), rd = F->Rd, i, c;

    HXA_BARRIER();
    if (n > Frames) {
        n = Frames;
    }
    for (i = 0; i < n; i++) {
        const hxa_s32 *s = &F->Buf[((rd + i) & (F->Size - 1)) * 2];

        for (c = 0; c < 2; c++) {
            hxa_s32 v = s[c];

            if (ContainerBits == 16) {
                v = hxa_round(v, 16);
                *o++ = (hxa_u8)(v & 0xff);
                *o++ = (hxa_u8)((v >> 8) & 0xff);
            } else if (ContainerBits == 24) {
                v = hxa_round(v, 24);
                *o++ = (hxa_u8)(v & 0xff);
                *o++ = (hxa_u8)((v >> 8) & 0xff);
                *o++ = (hxa_u8)((v >> 16) & 0xff);
            } else {
                *o++ = (hxa_u8)(v & 0xff);
                *o++ = (hxa_u8)((v >> 8) & 0xff);
                *o++ = (hxa_u8)((v >> 16) & 0xff);
                *o++ = (hxa_u8)((v >> 24) & 0xff);
            }
        }
    }
    HXA_BARRIER();
    F->Rd = rd + n;
    return n;
}

/* ---- sample rate conversion --------------------------------------------------- */

/*
 * A Kaiser windowed sinc (beta 8, about 80 dB), 32 zero crossings each side,
 * cut at 471/512 of the lower Nyquist frequency, 256 steps per zero crossing
 * with linear interpolation between them. Q24.
 */
#define HXA_CUT_NUM     471     /* of 512 */
static hxa_s32 hxa_tab[HXA_TAB + 1];

/* sin(2 pi T / 2^32) in Q30 */
static hxa_s64
hxa_sin(hxa_u32 T)
{
    static const hxa_s32 div[6] = { 156, 110, 72, 42, 20, 6 };
    const hxa_s64 one = (hxa_s64)1 << 30;
    hxa_u32 q = T >> 30, t = T & 0x3fffffff, i;
    hxa_s64 y, y2, s = one;

    if (q & 1) {
        t = 0x40000000u - t;
    }
    y = ((hxa_s64)t * 1686629713) >> 30;    /* pi / 2 in Q30 */
    y2 = (y * y) >> 30;
    for (i = 0; i < 6; i++) {
        s = one - ((y2 * s) >> 30) / div[i];
    }
    s = (y * s) >> 30;
    return (q & 2) ? -s : s;
}

/* Bessel I0(sqrt(4 Y)), Y and the result in Q20 */
static hxa_s64
hxa_i0(hxa_s64 Y)
{
    hxa_s64 t = (hxa_s64)1 << 20, sum = t;
    hxa_s32 k;

    for (k = 1; k < 48 && t != 0; k++) {
        t = ((t * Y) >> 20) / ((hxa_s64)k * k);
        sum += t;
    }
    return sum;
}

void
hxa_init_table(void)
{
    const hxa_s64 norm = hxa_i0((hxa_s64)16 << 20);     /* beta^2 / 4 */
    hxa_s64 i;

    for (i = 0; i < HXA_TAB; i++) {
        hxa_s64 v = (hxa_s64)1 << 24, w;

        if (i != 0) {
            /* pi * (471 / 512) * (i / 256) in Q28 */
            hxa_s64 arg = (hxa_s64)843314857 * HXA_CUT_NUM * i / (512 * HXA_PHASES);

            v = hxa_sin((hxa_u32)((hxa_u64)(i * HXA_CUT_NUM) << 14)) * ((hxa_s64)1 << 22) / arg;
        }
        w = (hxa_i0((((hxa_s64)1 << 26) - i * i) / 4) << 24) / norm;
        hxa_tab[i] = (hxa_s32)(((v * w) >> 24) * HXA_CUT_NUM / 512);
    }
    hxa_tab[HXA_TAB] = 0;
}

static void
hxa_res_init(hxa_res *R, hxa_u32 Src, hxa_u32 Dst)
{
    hxa_u32 low = Src < Dst ? Src : Dst, i;

    R->Src = Src;
    R->Dst = Dst;
    R->Half = (HXA_ZC * Src + low - 1) / low + 1;
    R->Step = (hxa_u32)(((hxa_u64)HXA_PHASES << 16) * low / Src);
    R->GainQ20 = (hxa_u32)(((hxa_u64)1 << 20) * low / Src);
    R->Num = 0;
    R->Pos = R->Half;
    R->Fill = R->Half;
    for (i = 0; i < R->Half * 2; i++) {
        R->In[i] = 0;
    }
}

static hxa_s64
hxa_coef(hxa_u32 X)
{
    hxa_u32 i = X >> 16;
    hxa_s64 a = hxa_tab[i], b = hxa_tab[i + 1];

    return a + (((b - a) * (hxa_s64)(X & 0xffff)) >> 16);
}

static hxa_s32
hxa_res_gain(hxa_s64 Acc, hxa_u32 GainQ20)
{
    hxa_s64 v = ((Acc >> 16) * (hxa_s64)GainQ20 + ((hxa_s64)1 << 27)) >> 28;

    if (v > 0x7fffffff) {
        return 0x7fffffff;
    }
    if (v < -(hxa_s64)0x7fffffff - 1) {
        return -0x7fffffff - 1;
    }
    return (hxa_s32)v;
}

static void
hxa_res_run(hxa_res *R, hxa_fifo *Out)
{
    const hxa_u32 end = (hxa_u32)(HXA_ZC * HXA_PHASES) << 16;
    hxa_u32 keep, i;

    while (R->Pos + R->Half < R->Fill) {
        hxa_u32 off = (hxa_u32)((hxa_u64)R->Num * R->Step / R->Dst);
        hxa_s64 l = 0, r = 0;
        const hxa_s32 *s;
        hxa_u32 x;

        for (x = off, s = &R->In[R->Pos * 2]; x < end; x += R->Step, s -= 2) {
            hxa_s64 c = hxa_coef(x);

            l += c * s[0];
            r += c * s[1];
        }
        for (x = R->Step - off, s = &R->In[R->Pos * 2 + 2]; x < end; x += R->Step, s += 2) {
            hxa_s64 c = hxa_coef(x);

            l += c * s[0];
            r += c * s[1];
        }
        hxa_fifo_put(Out, hxa_res_gain(l, R->GainQ20), hxa_res_gain(r, R->GainQ20));
        R->Pos += R->Src / R->Dst;
        R->Num += R->Src % R->Dst;
        if (R->Num >= R->Dst) {
            R->Num -= R->Dst;
            R->Pos++;
        }
    }
    /* keep Half frames before the next output point */
    keep = R->Pos - R->Half;
    if (keep > R->Fill) {
        keep = R->Fill;
    }
    for (i = keep * 2; i < R->Fill * 2; i++) {
        R->In[i - keep * 2] = R->In[i];
    }
    R->Fill -= keep;
    R->Pos -= keep;
}

static void
hxa_res_put(hxa_res *R, hxa_fifo *Out, hxa_s32 L, hxa_s32 Rt)
{
    if (R->Src == R->Dst) {
        hxa_fifo_put(Out, L, Rt);
        return;
    }
    R->In[R->Fill * 2] = L;
    R->In[R->Fill * 2 + 1] = Rt;
    if (++R->Fill == 2 * HXA_HALF_MAX + HXA_CHUNK) {
        hxa_res_run(R, Out);
    }
}

/* ---- the mixer ------------------------------------------------------------------ */

void
hxa_mix_init(hxa_mix *M, hxa_fifo *Out, hxa_u32 Dst)
{
    M->Out = Out;
    M->Dst = Dst;
    M->Running = 0;
    M->Fade = 0;
    M->In = 0;
    M->HoldPos = 0;
    M->HoldCount = 0;
}

void
hxa_mix_begin(hxa_mix *M, hxa_u32 Src)
{
    hxa_res_init(&M->Res, Src, M->Dst);
    M->Fade = Src * HXA_FADE_MS / 1000;
    M->In = 0;
    M->HoldPos = 0;
    M->HoldCount = 0;
    M->Running = 1;
}

static hxa_s32
hxa_scale(hxa_s32 V, hxa_u32 Num, hxa_u32 Den)
{
    return (hxa_s32)((hxa_s64)V * (hxa_s64)Num / (hxa_s64)Den);
}

void
hxa_mix_push(hxa_mix *M, const hxa_s32 *Frames, hxa_u32 Count)
{
    hxa_u32 i;

    if (!M->Running) {
        return;
    }
    for (i = 0; i < Count; i++, Frames += 2) {
        hxa_s32 l = Frames[0], r = Frames[1];
        hxa_s32 *h = &M->Hold[M->HoldPos * 2];

        if (M->In < M->Fade) {
            l = hxa_scale(l, M->In, M->Fade);
            r = hxa_scale(r, M->In, M->Fade);
            M->In++;
        }
        if (M->HoldCount == M->Fade) {
            hxa_res_put(&M->Res, M->Out, h[0], h[1]);
        } else {
            M->HoldCount++;
        }
        h[0] = l;
        h[1] = r;
        if (++M->HoldPos == M->Fade) {
            M->HoldPos = 0;
        }
    }
    if (M->Res.Src != M->Res.Dst) {
        hxa_res_run(&M->Res, M->Out);
    }
}

void
hxa_mix_end(hxa_mix *M)
{
    hxa_u32 i, pos;

    if (!M->Running) {
        return;
    }
    M->Running = 0;
    pos = M->HoldCount == M->Fade ? M->HoldPos : 0;
    for (i = 0; i < M->HoldCount; i++) {
        const hxa_s32 *h = &M->Hold[pos * 2];
        hxa_u32 left = M->HoldCount - 1 - i;

        hxa_res_put(&M->Res, M->Out, hxa_scale(h[0], left, M->HoldCount), hxa_scale(h[1], left, M->HoldCount));
        if (++pos == M->Fade) {
            pos = 0;
        }
    }
    M->HoldCount = 0;
    if (M->Res.Src != M->Res.Dst) {
        for (i = 0; i < M->Res.Half; i++) {
            hxa_res_put(&M->Res, M->Out, 0, 0);
        }
        hxa_res_run(&M->Res, M->Out);
    }
}

void
hxa_mix_silence(hxa_mix *M, hxa_u32 Count)
{
    hxa_u32 i;

    for (i = 0; i < Count; i++) {
        hxa_fifo_put(M->Out, 0, 0);
    }
}
