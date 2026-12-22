/*
 * pwm_logic.h - rkpwm: the channels it knows, and its arithmetic
 *
 * One ACPI device is one PWM channel with one output pin. Two register
 * layouts, from mainline Linux:
 *
 *   v3  RK3566 (drivers/pwm/pwm-rockchip.c, "rockchip,rk3328-pwm"):
 *       PERIOD 0x04, DUTY 0x08, CTRL 0x0C, 16 bytes per channel. CTRL:
 *       enable [0], continuous [1], duty polarity [3], inactive polarity
 *       [4], lock [6]. Four channels share one 4 KiB page.
 *   v4  RK3576 (the "rockchip,rk3576-pwm" series): ENABLE 0x04, CLK_CTRL
 *       0x08, CTRL 0x0C, PERIOD 0x10, DUTY 0x14, OFFSET 0x18, 4 KiB per
 *       channel. ENABLE, CLK_CTRL and CTRL take a write mask in [31:16].
 *
 * The table lists only channels that a board has on its 40-pin header. The
 * fan and backlight channels (RK3576 PWM2 channels 2, 3, 5 and 6) are left
 * out on purpose, so the driver refuses them whatever a firmware declares.
 * The TaishanPi 4M (RK3588) has no header, so there is no RK3588 entry.
 *
 * Periods are in picoseconds and duty cycles are fractions of 2^64 - 1, the
 * units of Windows' pwm.h.
 *
 * Plain C with no headers, shared by the driver and test/pwm_logic_test.c.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#ifndef PWM_LOGIC_H
#define PWM_LOGIC_H

#include "../../include/rk_soc.h"

typedef unsigned long long PWM_U64;
typedef unsigned int PWM_U32;

typedef enum _PWM_LAYOUT {
    PwmLayoutV3 = 3,
    PwmLayoutV4 = 4
} PWM_LAYOUT;

typedef struct _PWM_SOC {
    const char *Hid;
    RK_SOC Soc;
    PWM_U64 Base;
    PWM_LAYOUT Layout;
    PWM_U32 RegsMin;            /* the window must reach this far */
    const char *Name;           /* the name programs see */
} PWM_SOC;

static const PWM_SOC PwmSocTable[] = {
    { "RKCP3007", RkSocRk3566, 0xFE6F0000ULL, PwmLayoutV3, 0x10, "PWM8" },
    { "RKCP3007", RkSocRk3566, 0xFE6F0010ULL, PwmLayoutV3, 0x10, "PWM9" },
    { "RKCP3007", RkSocRk3566, 0xFE700020ULL, PwmLayoutV3, 0x10, "PWM14" },
    { "RKCP3007", RkSocRk3566, 0xFE700030ULL, PwmLayoutV3, 0x10, "PWM15" },
    { "RKCP3007", RkSocRk3576, 0x2ADD0000ULL, PwmLayoutV4, 0x20, "PWM1_CH0" },
    { "RKCP3007", RkSocRk3576, 0x2ADD1000ULL, PwmLayoutV4, 0x20, "PWM1_CH1" },
    { "RKCP3007", RkSocRk3576, 0x2ADD2000ULL, PwmLayoutV4, 0x20, "PWM1_CH2" },
    { "RKCP3007", RkSocRk3576, 0x2ADD3000ULL, PwmLayoutV4, 0x20, "PWM1_CH3" },
    { "RKCP3007", RkSocRk3576, 0x2ADD4000ULL, PwmLayoutV4, 0x20, "PWM1_CH4" },
    { "RKCP3007", RkSocRk3576, 0x2ADD5000ULL, PwmLayoutV4, 0x20, "PWM1_CH5" },
    { "RKCP3007", RkSocRk3576, 0x2ADE0000ULL, PwmLayoutV4, 0x20, "PWM2_CH0" },
    { "RKCP3007", RkSocRk3576, 0x2ADE1000ULL, PwmLayoutV4, 0x20, "PWM2_CH1" },
};
#define PWM_SOC_COUNT   (sizeof(PwmSocTable) / sizeof(PwmSocTable[0]))

static const char *const PwmSocHids[] = { "RKCP3007" };
#define PWM_SOC_HID_COUNT   (sizeof(PwmSocHids) / sizeof(PwmSocHids[0]))

/* The entry for this HID at this register base, or 0. */
static __inline const PWM_SOC *
PwmSocFind(const char *Hid, PWM_U64 Base)
{
    unsigned int i;

    for (i = 0; i < PWM_SOC_COUNT; i++) {
        if (RkSocHidEqual(PwmSocTable[i].Hid, Hid) && PwmSocTable[i].Base == Base) {
            return &PwmSocTable[i];
        }
    }
    return 0;
}

#define PWM_CLOCK_MIN_HZ    1000000u        /* what a sane _DSD can say */
#define PWM_CLOCK_MAX_HZ    200000000u
#define PWM_TICKS_MIN       10u             /* shortest period: 10 % duty steps */
#define PWM_TICKS_MAX       0xFFFFFFFFu
#define PWM_PS_PER_US       1000000ULL
#define PWM_US_PER_S        1000000ULL

/* Clock ticks as picoseconds, to the nearest one. */
static __inline PWM_U64
PwmTicksToPs(PWM_U32 Ticks, PWM_U32 ClockHz)
{
    PWM_U64 us = (Ticks * PWM_US_PER_S) / ClockHz;
    PWM_U64 rest = (Ticks * PWM_US_PER_S) % ClockHz;

    return us * PWM_PS_PER_US + (rest * PWM_PS_PER_US + ClockHz / 2) / ClockHz;
}

/*
 * A period in picoseconds as clock ticks, to the nearest one. Returns 0 (no
 * valid tick count is 0) when the hardware cannot make it.
 */
static __inline PWM_U32
PwmPsToTicks(PWM_U64 Ps, PWM_U32 ClockHz)
{
    PWM_U64 ticks;

    if (Ps < PwmTicksToPs(PWM_TICKS_MIN, ClockHz) ||
        Ps > PwmTicksToPs(PWM_TICKS_MAX, ClockHz)) {
        return 0;
    }
    ticks = ((Ps / PWM_PS_PER_US) * ClockHz +
             ((Ps % PWM_PS_PER_US) * ClockHz) / PWM_PS_PER_US + PWM_US_PER_S / 2) / PWM_US_PER_S;
    if (ticks < PWM_TICKS_MIN) {
        ticks = PWM_TICKS_MIN;
    }
    if (ticks > PWM_TICKS_MAX) {
        ticks = PWM_TICKS_MAX;
    }
    return (PWM_U32)ticks;
}

/* The active part of a period: Percentage / (2^64 - 1) of it, rounded. */
static __inline PWM_U32
PwmDutyTicks(PWM_U32 PeriodTicks, PWM_U64 Percentage)
{
    PWM_U64 low = ((Percentage & 0xFFFFFFFFULL) * PeriodTicks) >> 32;

    return (PWM_U32)(((Percentage >> 32) * PeriodTicks + low + 0x80000000ULL) >> 32);
}

/*
 * The pin number in a path "\<number>" (Chars characters, not terminated),
 * or -1. An empty path is the controller itself and is not handled here.
 */
static __inline int
PwmParsePin(const RK_SOC_WCHAR *Path, unsigned int Chars)
{
    unsigned int i;
    int pin = 0;

    if (Chars < 2 || Chars > 5 || Path[0] != '\\') {
        return -1;
    }
    for (i = 1; i < Chars; i++) {
        if (Path[i] < '0' || Path[i] > '9') {
            return -1;
        }
        pin = pin * 10 + (Path[i] - '0');
    }
    return pin;
}

/* v3 registers */
#define PWM3_PERIOD             0x04
#define PWM3_DUTY               0x08
#define PWM3_CTRL               0x0C
#define PWM3_CTRL_ENABLE        0x01u
#define PWM3_CTRL_CONTINUOUS    0x02u
#define PWM3_CTRL_DUTY_POS      0x08u
#define PWM3_CTRL_INACTIVE_POS  0x10u
#define PWM3_CTRL_LOCK          0x40u

/* v4 registers */
#define PWM4_VERSION            0x00
#define PWM4_ENABLE             0x04
#define PWM4_CLK_CTRL           0x08
#define PWM4_CTRL               0x0C
#define PWM4_PERIOD             0x10
#define PWM4_DUTY               0x14
#define PWM4_OFFSET             0x18
#define PWM4_ENABLE_BOTH        0x03u       /* clock [0] and output [1] */
#define PWM4_ENABLE_UPDATE      0x04u       /* commit the other registers */
#define PWM4_CLK_CTRL_MASK      0xFFF7u
#define PWM4_CTRL_MASK          0x3Fu
#define PWM4_CTRL_CONTINUOUS    0x01u
#define PWM4_CTRL_DUTY_POS      0x04u
#define PWM4_CTRL_INACTIVE_POS  0x08u
#define PWM4_CTRL_UNALIGNED     0x20u

#define PWM_HIWORD(Mask, Value) (((PWM_U32)(Mask) << 16) | ((PWM_U32)(Value) & (Mask)))

/* VERSION of a v4 block: major version 4 in [31:24]. */
static __inline int
PwmV4VersionOk(PWM_U32 Version)
{
    return (Version >> 24) == 4;
}

typedef struct _PWM_WRITE {
    PWM_U32 Offset;
    PWM_U32 Value;
} PWM_WRITE;

#define PWM_WRITES_MAX  8

/*
 * The register writes, in order, that give the channel this waveform and
 * switch it on or off. Ctrl is what CTRL reads now (v3 only).
 *
 * v3: lock, period and duty, then CTRL without the lock, so that everything
 * takes effect together at the next period, as mainline does.
 *
 * v4 on: parameters, CTRL and the commit first, then the enable. That is
 * edk2-rk3576's Rk3576PwmStart: from reset a channel enabled first runs in
 * one-shot mode and switches itself off again. On a running channel the
 * commit alone changes the waveform and the enable changes nothing.
 * v4 off: the enable bits first, then the same writes, mainline's order.
 */
static __inline unsigned int
PwmBuildWrites(PWM_LAYOUT Layout, PWM_U32 Period, PWM_U32 Duty, int ActiveLow, int On,
               PWM_U32 Ctrl, PWM_WRITE Out[PWM_WRITES_MAX])
{
    unsigned int n = 0;
    PWM_U32 v;

    if (Duty > Period) {
        Duty = Period;
    }

    if (Layout == PwmLayoutV3) {
        Out[n].Offset = PWM3_CTRL;
        Out[n++].Value = Ctrl | PWM3_CTRL_LOCK;
        Out[n].Offset = PWM3_PERIOD;
        Out[n++].Value = Period;
        Out[n].Offset = PWM3_DUTY;
        Out[n++].Value = Duty;
        v = ActiveLow ? PWM3_CTRL_INACTIVE_POS : PWM3_CTRL_DUTY_POS;
        if (On) {
            v |= PWM3_CTRL_ENABLE | PWM3_CTRL_CONTINUOUS;
        }
        Out[n].Offset = PWM3_CTRL;
        Out[n++].Value = v;
        return n;
    }

    if (!On) {
        Out[n].Offset = PWM4_ENABLE;
        Out[n++].Value = PWM_HIWORD(PWM4_ENABLE_BOTH, 0);
    }
    Out[n].Offset = PWM4_CLK_CTRL;
    Out[n++].Value = PWM_HIWORD(PWM4_CLK_CTRL_MASK, 0);
    Out[n].Offset = PWM4_PERIOD;
    Out[n++].Value = Period;
    Out[n].Offset = PWM4_DUTY;
    Out[n++].Value = Duty;
    Out[n].Offset = PWM4_OFFSET;
    Out[n++].Value = 0;
    v = PWM4_CTRL_CONTINUOUS | PWM4_CTRL_UNALIGNED |
        (ActiveLow ? PWM4_CTRL_INACTIVE_POS : PWM4_CTRL_DUTY_POS);
    Out[n].Offset = PWM4_CTRL;
    Out[n++].Value = PWM_HIWORD(PWM4_CTRL_MASK, v);
    Out[n].Offset = PWM4_ENABLE;
    Out[n++].Value = PWM_HIWORD(PWM4_ENABLE_UPDATE, PWM4_ENABLE_UPDATE);
    if (On) {
        Out[n].Offset = PWM4_ENABLE;
        Out[n++].Value = PWM_HIWORD(PWM4_ENABLE_BOTH, PWM4_ENABLE_BOTH);
    }
    return n;
}

#endif /* PWM_LOGIC_H */
