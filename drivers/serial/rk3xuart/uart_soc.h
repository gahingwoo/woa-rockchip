/*
 * uart_soc.h - rk3xuart: the UARTs of each SoC, by register base
 *
 * The number gives the port its first choice of COM name. The firmware
 * console, which is also the kernel debugger's port, is marked: the driver
 * refuses it whatever a table says.
 *
 *   RK3576  rk3576.dtsi, console UART0
 *   RK3566  rk356x-base.dtsi, console UART2 (0xFE660000)
 *
 * Plain C with no headers, shared by the driver and tools/socidtest.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#ifndef UART_SOC_H
#define UART_SOC_H

#include "../../include/rk_soc.h"

typedef struct _UART_SOC {
    RK_SOC Soc;
    unsigned long long Base;
    unsigned int Index;
    int Console;
} UART_SOC;

static const UART_SOC UartSocTable[] = {
    { RkSocRk3576, 0x2AD40000ULL, 0, 1 },
    { RkSocRk3576, 0x27310000ULL, 1, 0 },
    { RkSocRk3576, 0x2AD50000ULL, 2, 0 },
    { RkSocRk3576, 0x2AD60000ULL, 3, 0 },
    { RkSocRk3576, 0x2AD70000ULL, 4, 0 },
    { RkSocRk3576, 0x2AD80000ULL, 5, 0 },
    { RkSocRk3576, 0x2AD90000ULL, 6, 0 },
    { RkSocRk3576, 0x2ADA0000ULL, 7, 0 },
    { RkSocRk3576, 0x2ADB0000ULL, 8, 0 },
    { RkSocRk3576, 0x2ADC0000ULL, 9, 0 },
    { RkSocRk3576, 0x2AFC0000ULL, 10, 0 },
    { RkSocRk3576, 0x2AFD0000ULL, 11, 0 },
    { RkSocRk3566, 0xFDD50000ULL, 0, 0 },
    { RkSocRk3566, 0xFE650000ULL, 1, 0 },
    { RkSocRk3566, 0xFE660000ULL, 2, 1 },
    { RkSocRk3566, 0xFE670000ULL, 3, 0 },
    { RkSocRk3566, 0xFE680000ULL, 4, 0 },
    { RkSocRk3566, 0xFE690000ULL, 5, 0 },
    { RkSocRk3566, 0xFE6A0000ULL, 6, 0 },
    { RkSocRk3566, 0xFE6B0000ULL, 7, 0 },
    { RkSocRk3566, 0xFE6C0000ULL, 8, 0 },
    { RkSocRk3566, 0xFE6D0000ULL, 9, 0 },
};
#define UART_SOC_COUNT  (sizeof(UartSocTable) / sizeof(UartSocTable[0]))

/* The UART at this register base, or 0. */
static __inline const UART_SOC *
UartSocFind(unsigned long long Base)
{
    unsigned int i;

    for (i = 0; i < UART_SOC_COUNT; i++) {
        if (UartSocTable[i].Base == Base) {
            return &UartSocTable[i];
        }
    }
    return 0;
}

#endif /* UART_SOC_H */
