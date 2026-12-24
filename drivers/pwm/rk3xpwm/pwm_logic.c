/*
 * pwm_logic.c - arithmetic of the Rockchip PWMv4 driver, no OS headers
 *
 * Everything is done in 64 bit integers with an explicit 128 bit product
 * (two 64 bit halves), so it builds the same with MSVC for ARM64 and with a
 * host gcc for the test in test/.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */
#include "pwm_logic.h"

/* (a * b + add) / d for 64 bit a, b, d; saturates at UINT64_MAX. d != 0. */
static uint64_t
MulDiv64(uint64_t a, uint64_t b, uint64_t add, uint64_t d)
{
    uint64_t a0 = (uint32_t)a, a1 = a >> 32, b0 = (uint32_t)b, b1 = b >> 32;
    uint64_t p00 = a0 * b0, p01 = a0 * b1, p10 = a1 * b0, p11 = a1 * b1;
    uint64_t mid = (p00 >> 32) + (uint32_t)p01 + (uint32_t)p10;
    uint64_t lo = (mid << 32) | (uint32_t)p00;
    uint64_t hi = p11 + (p01 >> 32) + (p10 >> 32) + (mid >> 32);
    uint64_t q = 0, r = 0;
    int i;

    lo += add;
    if (lo < add) {
        hi++;
    }
    if (hi >= d) {
        return UINT64_MAX;
    }
    /* 128 by 64 bit long division, one bit at a time; hi < d so q fits. */
    r = hi;
    for (i = 63; i >= 0; i--) {
        uint64_t top = r >> 63;
        r = (r << 1) | ((lo >> i) & 1);
        q <<= 1;
        if (top || r >= d) {
            r -= d;
            q |= 1;
        }
    }
    return q;
}

uint64_t
RkPwmCyclesToPs(uint32_t hz, uint32_t cycles)
{
    if (hz == 0) {
        return 0;
    }
    return MulDiv64(cycles, RKPWM_PS_PER_SEC, hz / 2, hz);
}

uint64_t
RkPwmMinPeriodPs(uint32_t hz)
{
    return RkPwmCyclesToPs(hz, RKPWM_MIN_CYCLES);
}

uint64_t
RkPwmMaxPeriodPs(uint32_t hz)
{
    return RkPwmCyclesToPs(hz, RKPWM_MAX_CYCLES);
}

uint32_t
RkPwmPsToCycles(uint32_t hz, uint64_t ps)
{
    uint64_t c;

    if (hz == 0 || ps == 0) {
        return 0;
    }
    c = MulDiv64(ps, hz, RKPWM_PS_PER_SEC / 2, RKPWM_PS_PER_SEC);
    if (c < RKPWM_MIN_CYCLES) {
        return RKPWM_MIN_CYCLES;
    }
    if (c > RKPWM_MAX_CYCLES) {
        return RKPWM_MAX_CYCLES;
    }
    return (uint32_t)c;
}

uint32_t
RkPwmPercentToDuty(uint32_t periodCycles, uint64_t percentage)
{
    uint64_t d = MulDiv64(percentage, periodCycles, UINT64_MAX / 2, UINT64_MAX);

    return d > periodCycles ? periodCycles : (uint32_t)d;
}

uint64_t
RkPwmDutyToPercent(uint32_t periodCycles, uint32_t dutyCycles)
{
    if (periodCycles == 0) {
        return 0;
    }
    if (dutyCycles >= periodCycles) {
        return UINT64_MAX;
    }
    return MulDiv64(dutyCycles, UINT64_MAX, periodCycles / 2, periodCycles);
}
