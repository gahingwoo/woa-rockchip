/*
 * rkimx415_ioctl.h - the interface of rkimx415.sys, for tools\camtest
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef RKIMX415_IOCTL_H
#define RKIMX415_IOCTL_H

/* \\.\RKIMX415 */
#define RKIMX415_DOS_NAME        L"\\DosDevices\\RKIMX415"
#define RKIMX415_USER_PATH       L"\\\\.\\RKIMX415"

#define RKIMX415_INTERFACE_VERSION  1

#ifndef CTL_CODE
#define CTL_CODE(t, f, m, a) (((t) << 16) | ((a) << 14) | ((f) << 2) | (m))
#define METHOD_BUFFERED   0
#define FILE_ANY_ACCESS   0
#endif

#define RKIMX415_DEVICE_TYPE     0x8E2Fu

/* out RKIMX415_INFO */
#define IOCTL_RKIMX415_GET_INFO  CTL_CODE(RKIMX415_DEVICE_TYPE, 0x800, METHOD_BUFFERED, FILE_ANY_ACCESS)
/* in RKIMX415_PROBE, out RKIMX415_INFO: power cycle with this polarity, read the id */
#define IOCTL_RKIMX415_PROBE     CTL_CODE(RKIMX415_DEVICE_TYPE, 0x801, METHOD_BUFFERED, FILE_ANY_ACCESS)
/* in RKIMX415_REG, out RKIMX415_REG: read one register (the sensor must be on) */
#define IOCTL_RKIMX415_READ_REG  CTL_CODE(RKIMX415_DEVICE_TYPE, 0x802, METHOD_BUFFERED, FILE_ANY_ACCESS)

typedef struct _RKIMX415_INFO {
    unsigned int Size;              /* sizeof(RKIMX415_INFO) */
    unsigned int Version;           /* RKIMX415_INTERFACE_VERSION */
    unsigned int I2cTargets;        /* I2cSerialBus in _CRS */
    unsigned int I2cUsed;           /* index of the one that answered, or ~0 */
    unsigned int Gpios;             /* GpioIo in _CRS: reset, pwdn, power */
    unsigned int RunHigh;           /* IMX415_RUN_HIGH_* in use */
    unsigned int Powered;
    unsigned int IdStatus;          /* NTSTATUS of the last id read */
    unsigned int SensorInfo;        /* the 16 bits at 0x3F12 */
    unsigned int Model;             /* low 12 bits; 0x514 is an IMX415 */
} RKIMX415_INFO;

typedef struct _RKIMX415_PROBE {
    unsigned int RunHigh;           /* IMX415_RUN_HIGH_* */
    unsigned int LeaveOn;           /* 0: power the module down afterwards */
} RKIMX415_PROBE;

typedef struct _RKIMX415_REG {
    unsigned int Reg;               /* 16-bit register address */
    unsigned int Value;             /* one byte */
} RKIMX415_REG;

#endif /* RKIMX415_IOCTL_H */
