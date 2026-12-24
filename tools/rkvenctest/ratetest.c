/*
 * ratetest.c - the rate control of tools/rkvencmft against a simulated
 * encoder: bits follow a scene's complexity and the QP with an
 * exponent of its own and noise, and the rows move the QP by up to 2.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../rkvencmft/ratecontrol.h"

static unsigned int seed;

static double noise(void)
{
    seed = seed * 1103515245u + 12345u;
    return ((seed >> 16) & 0x7FFF) / 32767.0;
}

typedef struct {
    const char *name;
    unsigned int w, h, fps, bitrate;
    int mode, low_latency, gop;     /* gop 0: only the first picture is an IDR picture */
    double idr, p;                  /* bits per pixel at QP 26 */
    int scene;                      /* pictures between scene changes, 0: none */
    double error;                   /* allowed, of the average rate; 0: only an upper bound */
    double largest;                 /* allowed, in seconds of the rate, after the first second */
} Case;

static const Case cases[] = {
    { "720p30 4M", 1280, 720, 30, 4000000, RK_RATE_CBR, 0, 0, 0.5, 0.06, 0, 0.03, 0.3 },
    { "720p30 4M low latency", 1280, 720, 30, 4000000, RK_RATE_CBR, 1, 0, 0.5, 0.06, 0, 0.03, 0.2 },
    { "720p30 300k", 1280, 720, 30, 300000, RK_RATE_CBR, 1, 0, 0.5, 0.06, 0, 0.05, 0.3 },
    { "1080p60 12M, GOP 120, scenes", 1920, 1080, 60, 12000000, RK_RATE_CBR, 0, 120, 0.6, 0.08, 97, 0.05, 0.65 },
    { "1080p60 12M VBR", 1920, 1080, 60, 12000000, RK_RATE_VBR, 0, 120, 0.6, 0.08, 97, 0.05, 0.65 },
    { "1080p30 2.5M, GOP 60, busy", 1920, 1080, 30, 2500000, RK_RATE_CBR, 0, 60, 1.2, 0.3, 45, 0.06, 0.65 },
    { "1080p15 screen", 1920, 1080, 15, 2000000, RK_RATE_CBR, 1, 0, 0.3, 0.0005, 0, 0, 0.7 },
    { "360p30 500k, short GOP", 640, 360, 30, 500000, RK_RATE_CBR, 0, 15, 0.7, 0.08, 0, 0.05, 0.65 },
    { "720p30 all IDR 20M", 1280, 720, 30, 20000000, RK_RATE_CBR, 0, 1, 0.5, 0.06, 0, 0.05, 0.2 },
};

static int run(const Case *c, double slope)
{
    unsigned int n = c->fps * 20, i, redone = 0, bits = 0;
    double total = 0, biggest = 0, qsum = 0, step = 0, scale = 1, rate, worst_second = 0, last_qp = -1;
    double *all = calloc(n, sizeof(double));
    RkRateConfig cfg;
    RkRatePicture p;
    RkRate r;
    int bad = 0;

    if (!all)
        exit(1);
    memset(&cfg, 0, sizeof(cfg));
    cfg.mode = c->mode;
    cfg.width = c->w;
    cfg.height = c->h;
    cfg.fps = c->fps;
    cfg.bitrate = c->bitrate;
    cfg.low_latency = c->low_latency;
    cfg.all_idr = c->gop == 1;
    seed = 1;
    rk_rate_config(&r, &cfg, 1);
    for (i = 0; i < n; i++) {
        int idr = !i || (c->gop && i % (unsigned int)c->gop == 0), cut = c->scene && i && i % (unsigned int)c->scene == 0;
        double eff, base;

        if (cut)
            scale = 0.5 + 1.5 * noise();
        base = (idr || cut ? c->idr : c->p) * scale * c->w * c->h * (0.85 + 0.3 * noise());
        rk_rate_start(&r, idr, &p);
        do {
            double want;

            if (p.qp < p.qp_min || p.qp > p.qp_max || p.qp_max > 51 || !p.target_bits || p.qp_range != 2) {
                printf("%s: picture %u: bad parameters\n", c->name, i);
                bad = 1;
            }
            want = 26 + slope * log2(base / p.target_bits);
            eff = fmin(fmax(want, p.qp - 2.0), p.qp + 2.0);
            eff = fmin(fmax(eff, p.qp_min), p.qp_max);
            bits = (unsigned int)(base * pow(2, (26 - eff) / slope)) + 400;
            redone++;
        } while (rk_rate_done(&r, bits, eff, &p));
        all[i] = bits;
        total += bits;
        qsum += eff;
        if (last_qp >= 0 && !idr)
            step = fmax(step, fabs(eff - last_qp));
        last_qp = eff;
        if (i >= c->fps && bits > biggest)
            biggest = bits;
        if (i + 1 >= c->fps) {
            double s = 0;
            unsigned int k;

            for (k = 0; k < c->fps; k++)
                s += all[i - k];
            worst_second = fmax(worst_second, s / c->bitrate);
        }
    }
    redone -= n;
    rate = total / 20 / c->bitrate;
    /* at the highest QP there is nothing left to give up */
    if ((c->error ? fabs(rate - 1) > c->error : rate > 1.02) && !(rate > 1 && qsum / n > 50))
        bad = 1;
    if (biggest / c->bitrate > c->largest || worst_second > 2.1)
        bad = 1;
    printf("%-30s slope %.1f: %.3f of the rate, first picture %.2f s, largest later %.2f s, worst second %.2f, "
           "QP %.1f, largest step %.1f, %u redone%s\n",
           c->name, slope, rate, all[0] / c->bitrate, biggest / c->bitrate, worst_second, qsum / n, step, redone,
           bad ? "  FAIL" : "");
    free(all);
    return bad;
}

int main(void)
{
    static const double slopes[] = { 2, 3, 5, 6, 8 };
    unsigned int i, k;
    int bad = 0;

    for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
        for (k = 0; k < sizeof(slopes) / sizeof(slopes[0]); k++)
            bad += run(&cases[i], slopes[k]);

    /* the rate drops to a quarter in the middle, as a congested call does */
    {
        RkRateConfig cfg = { RK_RATE_CBR, 0, 1280, 720, 30, 2000000, 0, 0, 1, 0, 0, 0 };
        RkRatePicture p;
        RkRate r;
        double after = 0;

        rk_rate_config(&r, &cfg, 1);
        for (i = 0; i < 600; i++) {
            unsigned int bits;

            if (i == 300) {
                cfg.bitrate = 500000;
                rk_rate_config(&r, &cfg, 0);
            }
            rk_rate_start(&r, !i, &p);
            do
                bits = (unsigned int)((i ? 0.06 : 0.5) * 1280 * 720 * pow(2, (26.0 - p.qp) / 6));
            while (rk_rate_done(&r, bits, p.qp, &p));
            if (i >= 315 && i < 345)
                after += bits;
        }
        printf("rate change 2M to 500k: %.2f of the new rate in the second that starts half a second later\n",
               after / 500000);
        bad += after / 500000 > 1.3;
    }
    printf("%s\n", bad ? "rate control: FAIL" : "rate control: all cases in range");
    return bad != 0;
}
