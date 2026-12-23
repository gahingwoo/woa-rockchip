/*
 * main.c - host test of the HDMI IN sound's arithmetic
 * (drivers/video/rk3xhdmirx/audio_math.c). run.sh builds and runs it.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../../drivers/video/rk3xhdmirx/audio_math.h"

static int fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); \
    printf(__VA_ARGS__); printf("\n"); } } while (0)

static const unsigned rates[7] = { 32000, 44100, 48000, 88200, 96000, 176400, 192000 };
#define GPLL 1188000000u

/* ACR packets as a source builds them, HDMI 1.4b tables 7-1 to 7-3 */
static void test_acr(void)
{
    static const struct { unsigned tmds, n, cts, fs; } v[] = {
        { 25200000, 4096, 25200, 32000 },   { 25200000, 6272, 28000, 44100 },
        { 25200000, 6144, 25200, 48000 },   { 74250000, 6272, 82500, 44100 },
        { 74250000, 6144, 74250, 48000 },   { 148500000, 4096, 148500, 32000 },
        { 148500000, 6272, 165000, 44100 }, { 148500000, 6144, 148500, 48000 },
        { 148500000, 12544, 165000, 88200 }, { 148500000, 12288, 148500, 96000 },
        { 148500000, 25088, 165000, 176400 }, { 148500000, 24576, 148500, 192000 },
        { 297000000, 4704, 247500, 44100 }, { 297000000, 5120, 247500, 48000 },
        { 74175824, 11648, 140625, 48000 }, { 185625000, 6144, 185625, 48000 },
    };
    unsigned i, cts, n, hz;

    for (i = 0; i < sizeof(v) / sizeof(v[0]); i++) {
        unsigned pb3 = ((v[i].cts >> 16) & 0xf) << 8 | ((v[i].cts >> 8) & 0xff) << 16 | (v[i].cts & 0xff) << 24;
        unsigned pb7 = ((v[i].n >> 16) & 0xf) | ((v[i].n >> 8) & 0xff) << 8 | (v[i].n & 0xff) << 16;

        hxa_acr(pb3 | 0xf0f1, pb7 | 0xf00000f0, &cts, &n);  /* reserved bits set */
        CHECK(cts == v[i].cts && n == v[i].n, "acr %u %u, want %u %u", cts, n, v[i].cts, v[i].n);
        hz = hxa_fs_measured(v[i].tmds / 4000, cts, n);
        CHECK(hxa_fs_nearest(hz) == v[i].fs, "fs %u -> %u, want %u", hz, hxa_fs_nearest(hz), v[i].fs);
    }
    CHECK(hxa_fs_measured(37125, 0, 6144) == 0 && hxa_fs_measured(37125, 74250, 0) == 0, "zero CTS or N");
    CHECK(hxa_fs_nearest(46000) == 0 && hxa_fs_nearest(0) == 0 && hxa_fs_nearest(768000) == 0, "odd rates");
    CHECK(hxa_rate_supported(44100) && !hxa_rate_supported(44101) && !hxa_rate_supported(0), "supported");
}

static void test_clock(void)
{
    unsigned i, j;
    double worst = 0;

    /* GPLL 1188 MHz = 24 * 198 / 2 / 2, AUPLL 786.432 MHz = 24 * 262.144 / 2 / 4 */
    CHECK(hxa_pll_hz(198, 2 | 1 << 6, 0) == GPLL, "gpll %u", hxa_pll_hz(198, 2 | 1 << 6, 0));
    CHECK(abs((int)hxa_pll_hz(262, 2 | 2 << 6, 9437) - 786431991) < 1000, "aupll %u", hxa_pll_hz(262, 2 | 2 << 6, 9437));
    CHECK(hxa_pll_hz(198, 2 | 1 << 6 | 1 << 13, 0) == 0 && hxa_pll_hz(0, 0, 0) == 0, "pll off");

    for (i = 0; i < 7; i++) {
        double prev = 0;
        for (j = 0; j <= 3000; j += 10) {
            int ppm = (int)j - 1500;
            unsigned long long want = hxa_audclk_mhz(rates[i], ppm);
            unsigned f = hxa_frac(want, GPLL), m = f >> 16, n = f & 0xffff;
            double got = (double)GPLL * m / n, err = (got / (want / 1000.0) - 1) * 1e6;

            CHECK(m != 0 && n >= 20 * m, "%u Hz %d ppm: %u/%u", rates[i], ppm, m, n);
            if (fabs(err) > worst) worst = fabs(err);
            CHECK(got >= prev, "%u Hz %d ppm: not monotonic", rates[i], ppm);
            prev = got;
        }
        CHECK(fabs((double)hxa_frac_rate_mhz(hxa_frac(hxa_audclk_mhz(rates[i], 0), GPLL), GPLL) / 1000 / 128 - rates[i]) < 0.01,
              "%u exact", rates[i]);
    }
    /* next to a fraction like 1/290 the nearest other one is 15 ppm away */
    CHECK(worst < 7.7, "clock error %.3f ppm", worst);
    printf("clock: worst error %.3f ppm\n", worst);
    CHECK(hxa_frac(0, GPLL) == 0 && hxa_frac(5, 0) == 0, "frac 0");
}

/* The FIFO with a source that is off by some ppm; unit: how much one sample counts. */
static void test_servo(void)
{
    static const int offs[] = { -1000, -500, -100, -20, 0, 20, 100, 500, 1000 };
    unsigned r, o, u;
    double lo = 1e9, hi = 0;

    for (r = 0; r < 7; r++) for (o = 0; o < 9; o++) for (u = 1; u <= 4; u *= 2) {
        hxa_servo s;
        double fill = HXA_FIFO_TARGET, t = 0;
        double fmin = fill, fmax = fill;

        if (u == 4 && abs(offs[o]) > 500) continue;     /* past what a source does */
        hxa_servo_init(&s);
        while (t < 600) {
            double ms = hxa_servo_step(&s, (int)fill);
            fill += (double)rates[r] * (offs[o] - s.Ppm) * 1e-6 * ms / 1000 * u;
            t += ms / 1000;
            if (fill < fmin) fmin = fill;
            if (fill > fmax) fmax = fill;
        }
        /* mute thresholds 0x8 and 0x178, times 4 */
        CHECK(fmin > 32 && fmax < 1504, "%u Hz %d ppm unit %u: fill %.0f..%.0f", rates[r], offs[o], u, fmin, fmax);
        CHECK(abs(s.Ppm) <= HXA_SERVO_MAX_PPM, "clamp");
        if (fmin < lo) lo = fmin;
        if (fmax > hi) hi = fmax;
    }
    printf("servo: FIFO %.0f to %.0f of 32 to 1504\n", lo, hi);
}

static void test_status(void)
{
    hxa_chstat c;
    unsigned char e[256], o[256];
    unsigned i, s;
    hxa_look l;

    hxa_channel_status(0x02000004, 0x0000000b, &c);
    CHECK(!c.NonPcm && c.Rate == 48000 && c.WordBits == 24, "48k 24: %u %u %u", c.NonPcm, c.Rate, c.WordBits);
    hxa_channel_status(0x00000002, 0x00000002, &c);
    CHECK(c.NonPcm && c.Rate == 44100 && c.WordBits == 16, "AC-3");

    memset(e, 0, sizeof(e));
    e[126] = 1; e[128] = 2; e[129] = 3; e[130] = 4 + 3 + 4 + 4;
    e[132] = 0x42; e[133] = 0x90; e[134] = 0x1f;
    e[135] = 0x23; e[136] = 0x09; e[137] = 0x07; e[138] = 0x07;
    e[139] = 0x83; e[140] = 0x01;
    memcpy(o, e, 256);
    CHECK(hxa_edid_lpcm_rates(e, 256, 0x7f) == 1 && e[137] == 0x7f, "sad");
    for (i = 128, s = 0; i < 256; i++) s += e[i];
    CHECK((s & 0xff) == 0, "checksum");
    for (i = 0; i < 255; i++) CHECK(i == 137 || e[i] == o[i], "byte %u changed", i);
    e[130] = 200;
    CHECK(hxa_edid_lpcm_rates(e, 256, 0x7f) == 0, "bad length");
    CHECK(hxa_edid_lpcm_rates(e, 128, 0x7f) == 0, "one block");
    e[130] = 9; e[135] = 0x3f;
    CHECK(hxa_edid_lpcm_rates(e, 256, 0x7f) == 0, "block past the end");

    memset(&l, 0, sizeof(l));
    l.Locked = 1; l.FsNow = l.FsSet = 48000;
    CHECK(hxa_judge(&l) == HXA_OK, "ok");
    l.Mute = 1; CHECK(hxa_judge(&l) == HXA_MUTED, "mute"); l.Mute = 0;
    l.NonPcm = 1; CHECK(hxa_judge(&l) == HXA_MUTED, "non pcm"); l.NonPcm = 0;
    l.FsNow = 44100; l.FsMismatch = 1; CHECK(hxa_judge(&l) == HXA_MUTED, "first mismatch");
    l.FsMismatch = 2; CHECK(hxa_judge(&l) == HXA_RESTART, "second mismatch");
    l.FsNow = 48000; l.FsMismatch = 0; l.FifoError = 1; CHECK(hxa_judge(&l) == HXA_RESTART, "fifo");
    l.Locked = 0; CHECK(hxa_judge(&l) == HXA_LOST, "lost");
    l.Locked = 1; l.AcrMissing = HXA_ACR_MISS_MAX; CHECK(hxa_judge(&l) == HXA_LOST, "no acr");

    CHECK(hxa_ring_advance(100, 200, 4096) == 100 && hxa_ring_advance(4000, 96, 4096) == 192 &&
          hxa_ring_advance(5, 5, 4096) == 0, "ring");
}

#define FSIZE (1u << 20)
static hxa_s32 fbuf[FSIZE * 2];

/* Least squares fit of a sine at w: amplitude and what is left over, in dB. */
static double residual(const hxa_s32 *x, unsigned n, double w, double *amp)
{
    double sc = 0, cc = 0, ss = 0, xs = 0, xc = 0, a, b, det, e = 0;
    unsigned i;

    for (i = 0; i < n; i++) {
        double s = sin(w * i), c = cos(w * i);
        ss += s * s; cc += c * c; sc += s * c; xs += x[2 * i] * s; xc += x[2 * i] * c;
    }
    det = ss * cc - sc * sc;
    a = (xs * cc - xc * sc) / det;
    b = (xc * ss - xs * sc) / det;
    for (i = 0; i < n; i++) {
        double d = x[2 * i] - a * sin(w * i) - b * cos(w * i);
        e += d * d;
    }
    *amp = sqrt(a * a + b * b);
    return 10 * log10(e / n / (*amp * *amp / 2) + 1e-30);
}

static void test_resample(void)
{
    static hxa_mix m;
    static hxa_s32 in[200000 * 2];
    hxa_fifo f;
    unsigned a, b, i;
    double worst = -999, gain = 0;

    for (a = 0; a < 7; a++) for (b = 0; b < 7; b++) {
        unsigned src = rates[a], dst = rates[b], n = src / 2, got, off = 0, low = src < dst ? src : dst;
        static const double tones[] = { 997, 0.38 };
        unsigned t;

        for (t = 0; t < 2; t++) {
            double hz = t ? tones[1] * low : tones[0], amp, db;

            hxa_fifo_init(&f, fbuf, FSIZE, FSIZE);
            hxa_mix_init(&m, &f, dst);
            hxa_mix_begin(&m, src);
            for (i = 0; i < n; i++) {
                in[2 * i] = (hxa_s32)lrint(0.5 * 2147483647.0 * sin(2 * M_PI * hz * i / src));
                in[2 * i + 1] = -in[2 * i];
            }
            for (i = 0; i < n; i += off) {
                off = 100 + (i * 7) % 900;
                if (off > n - i) off = n - i;
                hxa_mix_push(&m, in + 2 * i, off);
            }
            hxa_mix_end(&m);
            got = hxa_fifo_level(&f);
            CHECK(abs((int)got - (int)(dst / 2)) <= 2 + (int)(dst / src), "%u to %u: %u frames, want %u", src, dst, got, dst / 2);
            for (i = 0; i < got; i++) {
                if (abs(fbuf[2 * i] + fbuf[2 * i + 1]) > 2) break;
            }
            CHECK(i == got, "%u to %u: left and right differ at %u", src, dst, i);
            db = residual(fbuf + 2 * (dst / 50), got - dst / 25, 2 * M_PI * hz / dst, &amp);
            CHECK(db < (src == dst ? -150 : -78), "%u to %u, %.0f Hz: residual %.1f dB", src, dst, hz, db);
            if (src != dst && db > worst) worst = db;
            amp = fabs(20 * log10(amp / (0.5 * 2147483647.0)));
            CHECK(amp < 0.05, "%u to %u, %.0f Hz: gain error %.3f dB", src, dst, hz, amp);
            if (amp > gain) gain = amp;
        }
        /* a tone above the target's Nyquist frequency has to be gone */
        if (dst < src) {
            double hz = 0.53 * dst, p = 0;

            hxa_fifo_init(&f, fbuf, FSIZE, FSIZE);
            hxa_mix_init(&m, &f, dst);
            hxa_mix_begin(&m, src);
            for (i = 0; i < n; i++) {
                in[2 * i] = in[2 * i + 1] = (hxa_s32)lrint(0.5 * 2147483647.0 * sin(2 * M_PI * hz * i / src));
            }
            hxa_mix_push(&m, in, n);
            got = hxa_fifo_level(&f);
            for (i = dst / 50; i < got; i++) p += (double)fbuf[2 * i] * fbuf[2 * i];
            p = 10 * log10(p / got / (0.125 * 4.6e18) + 1e-30);
            CHECK(p < -70, "%u to %u: alias %.1f dB", src, dst, p);
        }
    }
    printf("resampler: worst residual %.1f dB, gain error %.3f dB\n", worst, gain);
}

/* Full scale in and out: saturate, never wrap. */
static void test_extremes(void)
{
    static hxa_mix m;
    static hxa_s32 in[4000 * 2];
    hxa_fifo f;
    unsigned i, n;

    for (i = 0; i < 4000; i++) {
        in[2 * i] = (i / 20) & 1 ? 0x7fffffff : -0x7fffffff - 1;
        in[2 * i + 1] = 0x7fffff00;
    }
    hxa_fifo_init(&f, fbuf, FSIZE, FSIZE);
    hxa_mix_init(&m, &f, 48000);
    hxa_mix_begin(&m, 44100);
    hxa_mix_push(&m, in, 4000);
    n = hxa_fifo_level(&f);
    for (i = 1000; i < n; i++) {
        double pos = (double)i * 44100 / 48000;
        double ph = fmod(pos, 40);
        if ((ph > 5 && ph < 15) && fbuf[2 * i] > -1500000000) break;
        if ((ph > 25 && ph < 35) && fbuf[2 * i] < 1500000000) break;
        if (fbuf[2 * i + 1] < 2130000000) break;
    }
    CHECK(i == n, "wrapped at %u: %d %d", i, fbuf[2 * i], fbuf[2 * i + 1]);
}

static void test_fifo(void)
{
    static hxa_s32 b[16 * 2];
    static hxa_mix m;
    unsigned char o[64];
    hxa_fifo f;
    unsigned i;

    hxa_fifo_init(&f, b, 16, 10);
    f.Wr = f.Rd = 0xfffffffa;               /* across the wrap of the counters */
    hxa_mix_init(&m, &f, 48000);
    hxa_mix_silence(&m, 12);
    CHECK(hxa_fifo_level(&f) == 10 && f.Dropped == 2, "level %u dropped %u", hxa_fifo_level(&f), f.Dropped);
    CHECK(hxa_fifo_read(&f, o, 4, 16) == 4 && hxa_fifo_level(&f) == 6, "read");
    CHECK(hxa_fifo_read(&f, o, 8, 16) == 6 && hxa_fifo_read(&f, o, 8, 16) == 0, "read out");

    hxa_fifo_init(&f, b, 16, 16);
    b[0] = 0x12345600; b[1] = -0x12345600; b[2] = 0x7fffffff; b[3] = -0x7fffffff - 1;
    f.Wr = 2;
    CHECK(hxa_fifo_read(&f, o, 2, 24) == 2, "24");
    CHECK(o[0] == 0x56 && o[1] == 0x34 && o[2] == 0x12 && o[3] == 0xaa && o[4] == 0xcb && o[5] == 0xed, "24 bytes");
    CHECK(o[6] == 0xff && o[7] == 0xff && o[8] == 0x7f && o[9] == 0 && o[10] == 0 && o[11] == 0x80, "24 ends");
    f.Rd = 0;
    CHECK(hxa_fifo_read(&f, o, 2, 32) == 2 && o[0] == 0 && o[1] == 0x56 && o[3] == 0x12, "32");
    /* every 16 bit value comes back exactly */
    for (i = 0; i < 65536; i++) {
        b[0] = (hxa_s32)(i << 16); f.Rd = 0; f.Wr = 1;
        hxa_fifo_read(&f, o, 1, 16);
        if ((o[0] | o[1] << 8) != (int)i) break;
    }
    CHECK(i == 65536, "16 bit at %u", i);
}

/* The largest step between frames that a tone of this level can explain, and more. */
static double jump(const hxa_s32 *x, unsigned from, unsigned to)
{
    double worst = 0;
    unsigned i;

    for (i = from + 1; i + 1 < to; i++) {
        double d = fabs((double)x[2 * i - 2] - 2.0 * x[2 * i] + x[2 * i + 2]);
        if (d > worst) worst = d;
    }
    return worst / 2147483648.0;
}

/*
 * A source that changes its rate: tone, 30 ms of rubbish the verdict keeps
 * out, silence, tone at the next rate, for every pair and three client rates.
 * No click: the second difference stays what the tone itself has.
 */
static void test_change(void)
{
    static const unsigned dsts[] = { 44100, 48000, 96000 };
    static hxa_mix m;
    static hxa_s32 in[200000 * 2];
    hxa_fifo f;
    unsigned a, b, d, k, i;
    double worst = 0;

    for (d = 0; d < 3; d++) for (a = 0; a < 7; a++) for (b = 0; b < 7; b++) {
        unsigned dst = dsts[d];
        double hz = 440, w = 2 * M_PI * hz / dst, tone = 0.9 * w * w, j;
        unsigned src[2], n;

        src[0] = rates[a]; src[1] = rates[b];
        hxa_fifo_init(&f, fbuf, FSIZE, FSIZE);
        hxa_mix_init(&m, &f, dst);
        hxa_mix_silence(&m, dst / 50);
        for (k = 0; k < 2; k++) {
            n = src[k] / 5 + 37 * a + 11 * b;       /* ends anywhere in the period */
            for (i = 0; i < n; i++) {
                in[2 * i] = in[2 * i + 1] = (hxa_s32)lrint(0.9 * 2147483647.0 * cos(2 * M_PI * hz * i / src[k]));
            }
            hxa_mix_begin(&m, src[k]);
            for (i = 0; i < n; i += src[k] / 100) {
                hxa_mix_push(&m, in + 2 * i, src[k] / 100 < n - i ? src[k] / 100 : n - i);
            }
            hxa_mix_end(&m);
            hxa_mix_push(&m, in, 1000);             /* after the end: nothing */
            hxa_mix_silence(&m, dst / 20);
        }
        j = jump(fbuf, 0, hxa_fifo_level(&f)) / tone;
        /* the ends of a 5 ms ramp add some; a cut tone gives 100 and more */
        CHECK(j < 6, "%u to %u at %u: step %.1f times the tone's", src[0], src[1], dst, j);
        if (j > worst) worst = j;
    }
    printf("rate change: largest step %.1f times the tone's own\n", worst);

    /* a stretch shorter than the fade */
    hxa_fifo_init(&f, fbuf, FSIZE, FSIZE);
    hxa_mix_init(&m, &f, 48000);
    hxa_mix_begin(&m, 48000);
    hxa_mix_push(&m, in, 100);
    CHECK(hxa_fifo_level(&f) == 0, "held back");
    hxa_mix_end(&m);
    CHECK(hxa_fifo_level(&f) == 100 && fbuf[0] == 0 && fbuf[198] == 0, "short stretch");
}

int main(void)
{
    hxa_init_table();
    test_acr();
    test_clock();
    test_servo();
    test_status();
    test_resample();
    test_extremes();
    test_fifo();
    test_change();
    printf("%d checks, %d failed\n", checks, fails);
    return fails != 0;
}
