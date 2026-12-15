/*
 * rtw8852be.h - Realtek RTL8852BE (PCIe Wi-Fi 6) probe driver, first step
 * of a Windows driver for the TaishanPi 4M's M.2 E-key card. See DESIGN.md.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#pragma once

#include <ntddk.h>
#include <wdf.h>
#include <ntstrsafe.h>

#include "rtw89_regs.h"
#include "rtwfw.h"

#define RTW_POOL_TAG        'b8tR'
#define RTW_DEFAULT_FW_DIR  L"\\SystemRoot\\System32\\drivers\\rtw89"
#define RTW_FW_MAX_BYTES    (4u * 1024u * 1024u)

/* The DMA rings the probe allocates (not programmed into the chip). */
enum {
    RTW_RING_ACH0 = 0,  /* TX, best effort */
    RTW_RING_CH12,      /* TX, firmware download and H2C commands */
    RTW_RING_RXQ,       /* RX, frames */
    RTW_RING_RPQ,       /* RX, TX completion reports */
    RTW_RING_COUNT
};

typedef struct _RTW_DEVICE_CONTEXT {
    WDFDEVICE Device;

    PUCHAR Mmio;
    SIZE_T MmioLength;
    PHYSICAL_ADDRESS MmioPhys;

    WDFDMAENABLER Dma;
    NTSTATUS DmaStatus;
    WDFCOMMONBUFFER Ring[RTW_RING_COUNT];

    ULONG ChipCv;
    BOOLEAN ChipAlive;
} RTW_DEVICE_CONTEXT, *PRTW_DEVICE_CONTEXT;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(RTW_DEVICE_CONTEXT, RtwGetContext)

#define RTW_LOG(fmt, ...) \
    DbgPrintEx(DPFLTR_IHVNETWORK_ID, DPFLTR_INFO_LEVEL, "rtw8852be: " fmt "\n", __VA_ARGS__)

/* driver.c: values under the device's Device Parameters key */
VOID RtwRegULong(_In_ PRTW_DEVICE_CONTEXT Ctx, _In_ PCWSTR Name, _In_ ULONG Value);
VOID RtwRegString(_In_ PRTW_DEVICE_CONTEXT Ctx, _In_ PCWSTR Name, _In_ _Printf_format_string_ PCWSTR Format, ...);
NTSTATUS RtwRegQueryULong(_In_ PRTW_DEVICE_CONTEXT Ctx, _In_ PCWSTR Name, _Out_ PULONG Value);

/* probe.c */
VOID RtwProbePci(_In_ PRTW_DEVICE_CONTEXT Ctx);
NTSTATUS RtwProbeResources(_In_ PRTW_DEVICE_CONTEXT Ctx, _In_ WDFCMRESLIST Raw, _In_ WDFCMRESLIST Translated);
VOID RtwProbeChip(_In_ PRTW_DEVICE_CONTEXT Ctx);
VOID RtwProbeDma(_In_ PRTW_DEVICE_CONTEXT Ctx);
VOID RtwFreeDma(_In_ PRTW_DEVICE_CONTEXT Ctx);
VOID RtwProbeFirmware(_In_ PRTW_DEVICE_CONTEXT Ctx);
