/*
 * rkpwm.h - rkpwm: one PWM channel for programs (Windows' pwm.h interface)
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#ifndef RKPWM_H
#define RKPWM_H

#include <ntddk.h>
#include <wdf.h>
#include "pwm_logic.h"

#define RKPWM_LOG(fmt, ...) \
    DbgPrintEx(DPFLTR_IHVDRIVER_ID, DPFLTR_INFO_LEVEL, "rkpwm: " fmt "\n", ##__VA_ARGS__)
#define RKPWM_ERR(fmt, ...) \
    DbgPrintEx(DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL, "rkpwm: " fmt "\n", ##__VA_ARGS__)

#define RKPWM_DEFAULT_CLOCK_HZ  24000000u
#define RKPWM_DEFAULT_PERIOD_PS 1000000000ULL   /* 1 kHz until a program says otherwise */

typedef struct _RKPWM_DEVICE {
    WDFDEVICE Device;
    volatile UCHAR *Regs;
    SIZE_T RegsLength;
    const PWM_SOC *Soc;
    ULONG ClockHz;

    /* All below under Lock. */
    WDFWAITLOCK Lock;
    ULONG PeriodTicks;
    ULONGLONG Duty;             /* PWM_PERCENTAGE */
    BOOLEAN ActiveLow;
    BOOLEAN Started;
    WDFFILEOBJECT ControllerWriter;
    WDFFILEOBJECT PinWriter;
} RKPWM_DEVICE, *PRKPWM_DEVICE;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(RKPWM_DEVICE, RkPwmGetDevice)

typedef struct _RKPWM_FILE {
    BOOLEAN IsPin;
} RKPWM_FILE, *PRKPWM_FILE;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(RKPWM_FILE, RkPwmGetFile)

/* driver.c; Lock held (or before the device can be opened) */
NTSTATUS RkPwmApply(_In_ PRKPWM_DEVICE Dev, _In_ BOOLEAN On);
VOID RkPwmResetPin(_In_ PRKPWM_DEVICE Dev);

/* ioctl.c */
EVT_WDF_DEVICE_FILE_CREATE RkPwmEvtFileCreate;
EVT_WDF_FILE_CLEANUP RkPwmEvtFileCleanup;
EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL RkPwmEvtIoDeviceControl;

#endif /* RKPWM_H */
