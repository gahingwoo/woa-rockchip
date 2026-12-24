/*
 * test_pwm_logic.c - host test of pwm_logic.c
 *   gcc -Wall -Wextra -I.. -o test_pwm_logic test_pwm_logic.c ../pwm_logic.c && ./test_pwm_logic
 * Build with -DRKPWM_TEST_WRONG to see one deliberately wrong expectation fail.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */
#include <stdio.h>
#include <inttypes.h>
#include "pwm_logic.h"

static int Fails;

#define EQ(expr, want) do { \
    uint64_t g_ = (uint64_t)(expr), w_ = (uint64_t)(want); \
    if (g_ != w_) { Fails++; printf("FAIL %s: got %" PRIu64 " want %" PRIu64 "\n", #expr, g_, w_); } \
} while (0)

int
main(void)
{
    const uint32_t Hz = 24000000;

    /* One 24 MHz cycle is 41666.67 ps. */
    EQ(RkPwmCyclesToPs(Hz, 1), 41667);
    EQ(RkPwmCyclesToPs(Hz, 24000), 1000000000ULL);          /* 1 kHz */
    EQ(RkPwmMinPeriodPs(Hz), 83333);
    EQ(RkPwmMaxPeriodPs(Hz), 178956970625000ULL);           /* 178.96 s */
    EQ(RkPwmCyclesToPs(0, 5), 0);

    EQ(RkPwmPsToCycles(Hz, 1000000000ULL), 24000);          /* 1 kHz */
    EQ(RkPwmPsToCycles(Hz, 40000000ULL), 960);              /* 25 kHz fan */
    EQ(RkPwmPsToCycles(Hz, 20000000000ULL), 480000);        /* 50 Hz servo */
    EQ(RkPwmPsToCycles(Hz, 1), RKPWM_MIN_CYCLES);           /* clamp low */
    EQ(RkPwmPsToCycles(Hz, UINT64_MAX), RKPWM_MAX_CYCLES);  /* clamp high, no overflow */
    EQ(RkPwmPsToCycles(Hz, 0), 0);
    EQ(RkPwmPsToCycles(0, 1000), 0);
    /* Round trip: the actual period maps back to the same cycle count. */
    EQ(RkPwmPsToCycles(Hz, RkPwmCyclesToPs(Hz, 961)), 961);
    EQ(RkPwmPsToCycles(Hz, RkPwmMaxPeriodPs(Hz)), RKPWM_MAX_CYCLES);

    EQ(RkPwmPercentToDuty(24000, 0), 0);
    EQ(RkPwmPercentToDuty(24000, UINT64_MAX), 24000);
    EQ(RkPwmPercentToDuty(24000, UINT64_MAX / 2), 12000);
    EQ(RkPwmPercentToDuty(24000, UINT64_MAX / 4), 6000);
    EQ(RkPwmPercentToDuty(RKPWM_MAX_CYCLES, UINT64_MAX), RKPWM_MAX_CYCLES);
    EQ(RkPwmPercentToDuty(3, UINT64_MAX / 2), 1);           /* just under 1.5 */
    EQ(RkPwmPercentToDuty(3, UINT64_MAX / 2 + 1), 2);

    EQ(RkPwmDutyToPercent(24000, 0), 0);
    EQ(RkPwmDutyToPercent(24000, 24000), UINT64_MAX);
    EQ(RkPwmDutyToPercent(24000, 30000), UINT64_MAX);
    EQ(RkPwmDutyToPercent(0, 1), 0);
    EQ(RkPwmPercentToDuty(24000, RkPwmDutyToPercent(24000, 7777)), 7777);
    EQ(RkPwmPercentToDuty(RKPWM_MAX_CYCLES, RkPwmDutyToPercent(RKPWM_MAX_CYCLES, 123456789)), 123456789);
#ifdef RKPWM_TEST_WRONG
    EQ(RkPwmPsToCycles(Hz, 1000000000ULL), 24001);
#endif
    printf(Fails ? "%d FAILED\n" : "all passed\n", Fails);
    return Fails != 0;
}
