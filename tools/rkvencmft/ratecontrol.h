/*
 * ratecontrol.h - picks the QP and the bit target of each picture
 *
 * Used by the encoder MFT and tools/rkvencrun. The bits of a picture are
 * taken as complexity * 2^(-QP / 6), with one running complexity for IDR
 * and one for P pictures. A leaky bucket holds what was spent over the
 * wanted rate; the next pictures pay it back over about a second. Inside a
 * picture the encoder moves the QP row by row (qp_range, target_bits).
 *
 * For each picture: rk_rate_start(), encode, then rk_rate_done(). When that
 * returns 1 the picture came out far too large: encode it once more with
 * the new parameters (RKVENC_FLAG_REDO) and call rk_rate_done() again.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef RKVENC_RATECONTROL_H
#define RKVENC_RATECONTROL_H

#ifdef __cplusplus
extern "C" {
#endif

enum { RK_RATE_QP, RK_RATE_CBR, RK_RATE_VBR };

typedef struct {
    int          mode;
    int          qp;                /* RK_RATE_QP: of the P pictures */
    unsigned int width, height;
    double       fps;
    unsigned int bitrate;           /* bits a second */
    unsigned int peak;              /* RK_RATE_VBR: 0, or the most over one second */
    unsigned int buffer;            /* bits; 0: one second, half a second for low latency */
    int          low_latency;
    int          all_idr;           /* no P pictures */
    int          qp_min, qp_max;    /* 0, 0: 12 to 51 */
} RkRateConfig;

typedef struct {
    unsigned int qp, qp_range, qp_min, qp_max;      /* as in RKVENC_ENCODE_IN */
    unsigned int target_bits;
} RkRatePicture;

typedef struct {
    RkRateConfig  c;
    double        x_idr, x_p;       /* complexity, 0: not known yet */
    int           qp_p;             /* of the last P picture, -1: none */
    double        level;            /* bits over the wanted rate, at least -reserve */
    double        peak_level;
    /* the picture being encoded */
    int           idr, tries;
    RkRatePicture pic;
} RkRate;

/* Start, or change the rate in the middle of a stream (what is known about
 * the pictures stays when the size does). */
void rk_rate_config(RkRate *r, const RkRateConfig *c, int restart);
void rk_rate_start(RkRate *r, int idr, RkRatePicture *out);

/* qp_average: what the encoder reports, over all macroblocks. */
int  rk_rate_done(RkRate *r, unsigned int bits, double qp_average, RkRatePicture *again);

#ifdef __cplusplus
}
#endif

#endif
