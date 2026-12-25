/*
 * rk3xpwm.h - Rockchip PWMv4 (RK3576) for Windows, shared declarations
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */
#pragma once

#include <ntddk.h>
#include <wdf.h>
#include "pwm_logic.h"

/* Registers of one channel block (Rk3576PwmLib.c in edk2-rk3576). */
#define RKPWM_VERSION            0x000
#define RKPWM_VERSION_MAJOR(v)   (((v) >> 24) & 0xFF)
#define RKPWM_ENABLE             0x004
#define RKPWM_ENABLE_CLK_EN      0x1U
#define RKPWM_ENABLE_EN          0x2U
#define RKPWM_ENABLE_CTRL_UPDATE 0x4U
#define RKPWM_CLK_CTRL           0x008
#define RKPWM_CLK_CTRL_WRITABLE  0xFFF7U
#define RKPWM_CTRL               0x00C
#define RKPWM_CTRL_CONTINUOUS    0x1U
#define RKPWM_CTRL_DUTY_POS      0x4U
#define RKPWM_CTRL_INACTIVE_POS  0x8U
#define RKPWM_CTRL_WRITABLE      0x3FU
#define RKPWM_PERIOD             0x010
#define RKPWM_DUTY               0x014
#define RKPWM_OFFSET             0x018
#define RKPWM_HIWORD(m, v)       (((ULONG)(m) << 16) | ((ULONG)(v) & (m)))

#define RKPWM_DEFAULT_HZ         24000000U
#define RKPWM_POOL_TAG           'mwPR'

typedef struct _RKPWM_CONTEXT {
    WDFDEVICE   Device;
    PUCHAR      Regs;
    ULONG       RegsLength;
    WDFWAITLOCK Lock;
    ULONG       ClockHz;        /* _DSD "clock-frequency" */
    CHAR        Name[32];       /* _DSD "rockchip,pwm-name" */
    ULONG       PeriodCycles;
    ULONG       DutyCycles;
    ULONGLONG   Percentage;     /* as last set, re-applied when the period changes */
    BOOLEAN     ActiveLow;
    BOOLEAN     Started;
    BOOLEAN     PinOpen;
} RKPWM_CONTEXT, *PRKPWM_CONTEXT;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(RKPWM_CONTEXT, RkPwmGetContext)

typedef struct _RKPWM_FILE {
    BOOLEAN IsPin;
} RKPWM_FILE, *PRKPWM_FILE;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(RKPWM_FILE, RkPwmGetFile)

NTSTATUS RkPwmReadConfig(_Inout_ PRKPWM_CONTEXT ctx);
