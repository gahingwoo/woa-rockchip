/*
 * pwm_logic_test.c - host test for rkpwm's table, arithmetic and register
 * sequences (pwm_logic.h)
 *
 *   gcc -std=c99 -Wall -Wextra -Werror -o pwm_logic_test \
 *       drivers/pwm/rkpwm/test/pwm_logic_test.c && ./pwm_logic_test
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include <stdio.h>
#include <string.h>
#include "../pwm_logic.h"

static int g_fail;
#define CHECK(c, ...) do { if (!(c)) { g_fail++; printf("FAIL %d: ", __LINE__); \
                           printf(__VA_ARGS__); printf("\n"); } } while (0)

static void TestTable(void)
{
    /* fans: RK3576 PWM2 ch3 (TaishanPi 3M), ch5 (ROCK 4D), ch6 (CM5-IO);
       backlight: PWM2 ch2; RK3566 PWM0..7 are not on the header */
    static const PWM_U64 refused[] = {
        0x2ADE2000ULL, 0x2ADE3000ULL, 0x2ADE5000ULL, 0x2ADE6000ULL,
        0xFDD70000ULL, 0xFE6E0000ULL, 0xFE6F0020ULL, 0xFE700000ULL, 0xFEBF0000ULL, 0
    };
    unsigned int i, j;

    for (i = 0; i < sizeof(refused) / sizeof(refused[0]); i++) {
        CHECK(PwmSocFind("RKCP3007", refused[i]) == 0, "0x%llx refused", refused[i]);
    }
    for (i = 0; i < PWM_SOC_COUNT; i++) {
        const PWM_SOC *e = &PwmSocTable[i];
        CHECK(PwmSocFind(e->Hid, e->Base) == e, "entry %u found", i);
        CHECK(PwmSocFind("RKCP3006", e->Base) == 0, "other HID refused");
        CHECK((e->Soc == RkSocRk3576) == (e->Layout == PwmLayoutV4), "%s layout", e->Name);
        CHECK((e->Soc == RkSocRk3576) == (e->Base < 0x30000000ULL), "%s base", e->Name);
        for (j = 0; j < i; j++) {
            CHECK(strcmp(e->Name, PwmSocTable[j].Name) != 0, "%s twice", e->Name);
        }
    }
}

static void TestPeriod(void)
{
    static const PWM_U32 clocks[] = { PWM_CLOCK_MIN_HZ, 24000000, 100000000, PWM_CLOCK_MAX_HZ };
    unsigned int c;

    /* 50 Hz servo, 1 kHz, 25 kHz fan at 24 MHz */
    CHECK(PwmPsToTicks(20000000000ULL, 24000000) == 480000, "50 Hz");
    CHECK(PwmPsToTicks(1000000000ULL, 24000000) == 24000, "1 kHz");
    CHECK(PwmPsToTicks(40000000ULL, 24000000) == 960, "25 kHz");
    CHECK(PwmTicksToPs(480000, 24000000) == 20000000000ULL, "50 Hz back");
    CHECK(PwmTicksToPs(1, 24000000) == 41667, "one tick");
    CHECK(PwmTicksToPs(PWM_TICKS_MAX, 24000000) == 178956970625000ULL, "longest");

    for (c = 0; c < sizeof(clocks) / sizeof(clocks[0]); c++) {
        PWM_U32 hz = clocks[c];
        PWM_U64 min = PwmTicksToPs(PWM_TICKS_MIN, hz);
        PWM_U64 max = PwmTicksToPs(PWM_TICKS_MAX, hz);
        PWM_U32 t;

        CHECK(PwmPsToTicks(min, hz) == PWM_TICKS_MIN, "min at %u", hz);
        CHECK(PwmPsToTicks(max, hz) == PWM_TICKS_MAX, "max at %u", hz);
        CHECK(PwmPsToTicks(min - 1, hz) == 0 && PwmPsToTicks(max + 1, hz) == 0, "outside at %u", hz);
        CHECK(PwmPsToTicks(0, hz) == 0 && PwmPsToTicks(~0ULL, hz) == 0, "0 and all ones at %u", hz);
        /* every tick count survives the way to picoseconds and back */
        for (t = PWM_TICKS_MIN; t < 0xF0000000u; t += t / 7 + 1) {
            CHECK(PwmPsToTicks(PwmTicksToPs(t, hz), hz) == t, "%u at %u", t, hz);
        }
    }
}

static void TestDuty(void)
{
    static const PWM_U32 periods[] = { PWM_TICKS_MIN, 960, 480000, 0x80000001u, PWM_TICKS_MAX };
    unsigned int i;

    for (i = 0; i < sizeof(periods) / sizeof(periods[0]); i++) {
        PWM_U32 p = periods[i], last = 0;
        PWM_U64 d;

        CHECK(PwmDutyTicks(p, 0) == 0, "0 %% of %u", p);
        CHECK(PwmDutyTicks(p, ~0ULL) == p, "100 %% of %u", p);
        CHECK(PwmDutyTicks(p, 0x8000000000000000ULL) == p / 2 + (p & 1), "half of %u", p);
        for (d = 0; d < 0xF000000000000000ULL; d += 0x0123456789ABCDEFULL) {
            PWM_U32 t = PwmDutyTicks(p, d);
            CHECK(t >= last && t <= p, "monotonic at %u", p);
            last = t;
        }
    }
    /* 1.5 ms of a 20 ms servo period: 7.5 % */
    CHECK(PwmDutyTicks(480000, (PWM_U64)(0.075 * 18446744073709551615.0)) == 36000, "servo centre");
}

static int Pin(const char *s)
{
    RK_SOC_WCHAR w[16];
    unsigned int n = 0;

    while (s[n]) { w[n] = (unsigned char)s[n]; n++; }
    return PwmParsePin(w, n);
}

static void TestPin(void)
{
    CHECK(Pin("\\0") == 0 && Pin("\\7") == 7 && Pin("\\12") == 12, "pins");
    CHECK(Pin("") == -1 && Pin("\\") == -1 && Pin("0") == -1, "no pin");
    CHECK(Pin("\\0x") == -1 && Pin("\\-1") == -1 && Pin("\\\\0") == -1, "junk");
    CHECK(Pin("\\4294967296") == -1, "no wrap to pin 0");
}

/* The registers after the writes, with the write-mask rule of v4. */
static void Run(PWM_LAYOUT l, const PWM_WRITE *w, unsigned int n, PWM_U32 *regs)
{
    unsigned int i;

    CHECK(n <= PWM_WRITES_MAX, "count %u", n);
    for (i = 0; i < n; i++) {
        PWM_U32 *r = &regs[w[i].Offset / 4];
        int masked = l == PwmLayoutV4 && w[i].Offset < PWM4_PERIOD;
        PWM_U32 m = w[i].Value >> 16;

        CHECK(w[i].Offset < (l == PwmLayoutV4 ? 0x20u : 0x10u), "offset 0x%x", w[i].Offset);
        *r = masked ? ((*r & ~m) | (w[i].Value & 0xFFFF & m)) : w[i].Value;
    }
}

static void TestWrites(void)
{
    PWM_WRITE w[PWM_WRITES_MAX];
    PWM_U32 r[8];
    unsigned int n;

    /* v3: the values mainline ends up with, and no lock left behind */
    memset(r, 0, sizeof(r));
    n = PwmBuildWrites(PwmLayoutV3, 24000, 6000, 0, 1, 0, w);
    CHECK(w[0].Offset == PWM3_CTRL && (w[0].Value & PWM3_CTRL_LOCK), "v3 locks first");
    CHECK(w[n - 1].Offset == PWM3_CTRL && !(w[n - 1].Value & PWM3_CTRL_LOCK), "v3 unlocks last");
    Run(PwmLayoutV3, w, n, r);
    CHECK(r[1] == 24000 && r[2] == 6000 && r[3] == 0x0B, "v3 on, active high: 0x%x", r[3]);
    n = PwmBuildWrites(PwmLayoutV3, 24000, 6000, 1, 1, r[3], w);
    CHECK(w[0].Value == 0x4B, "v3 keeps running while locked");
    Run(PwmLayoutV3, w, n, r);
    CHECK(r[3] == 0x13, "v3 on, active low: 0x%x", r[3]);
    n = PwmBuildWrites(PwmLayoutV3, 24000, 30000, 0, 0, r[3], w);
    Run(PwmLayoutV3, w, n, r);
    CHECK(r[3] == 0x08 && r[2] == 24000, "v3 off, duty capped");

    /* v4: Rk3576PwmStart's values and order */
    memset(r, 0, sizeof(r));
    n = PwmBuildWrites(PwmLayoutV4, 960, 480, 0, 1, 0, w);
    CHECK(w[n - 1].Offset == PWM4_ENABLE && w[n - 1].Value == 0x00030003, "v4 enables last");
    CHECK(w[n - 2].Offset == PWM4_ENABLE && w[n - 2].Value == 0x00040004, "v4 commits before");
    Run(PwmLayoutV4, w, n, r);
    CHECK(r[4] == 960 && r[5] == 480 && r[6] == 0 && r[3] == 0x25 && (r[1] & 3) == 3, "v4 on");
    n = PwmBuildWrites(PwmLayoutV4, 960, 480, 1, 0, 0, w);
    CHECK(w[0].Offset == PWM4_ENABLE && w[0].Value == 0x00030000, "v4 disables first");
    Run(PwmLayoutV4, w, n, r);
    CHECK(r[3] == 0x29 && (r[1] & 3) == 0, "v4 off, active low");
    CHECK(PwmV4VersionOk(0x04000010) && !PwmV4VersionOk(0) && !PwmV4VersionOk(0xFFFFFFFFu), "version");
}

int main(void)
{
    TestTable();
    TestPeriod();
    TestDuty();
    TestPin();
    TestWrites();
    if (g_fail) {
        printf("%d failures\n", g_fail);
        return 1;
    }
    printf("pwm_logic: all checks passed\n");
    return 0;
}
