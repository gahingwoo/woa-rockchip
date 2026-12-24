/*
 * wdkstub.h - just enough of the WDK for drivers/dma/pl330dma/insn.c to
 * build on the host: include it before the file (-include) and driver.h is
 * skipped.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef WDKSTUB_H
#define WDKSTUB_H
#define _PL330DMA_H_            /* driver.h: not this time */

#include <stdint.h>
#include <string.h>

typedef uint8_t UINT8;
typedef uint16_t UINT16;
typedef uint32_t UINT32;
typedef unsigned char BOOLEAN;
typedef uint32_t ULONG;
typedef int32_t NTSTATUS;
#define TRUE 1
#define FALSE 0
#define STATUS_SUCCESS              ((NTSTATUS)0)
#define STATUS_UNSUCCESSFUL         ((NTSTATUS)0xC0000001)
#define STATUS_INVALID_PARAMETER    ((NTSTATUS)0xC000000D)

typedef struct { uint32_t LowPart; } PHYSICAL_ADDRESS;

#include "../../drivers/dma/pl330dma/pl330.h"

typedef struct _XFER_SPEC {
    UINT32 ccr;
    BOOLEAN involvesDevice;
    BOOLEAN toDevice;
    UINT8 Peripheral;
    int numPeriods;
    UINT32 srcAddr;
    UINT32 dstAddr;
    UINT32 periodBytes;
} XFER_SPEC, *PXFER_SPEC;

typedef struct {
    PHYSICAL_ADDRESS MCbus;
    UINT8 *MCcpu;
    XFER_SPEC Xfer;
} PL330DMA_REQ;

typedef struct {
    UINT8 Id;
    PL330DMA_REQ Req[1];
} PL330DMA_THREAD, *PPL330DMA_THREAD;

typedef struct {
    unsigned MCBufSz;
} PL330DMA_CONTEXT, *PPL330DMA_CONTEXT;

static inline void _BitScanForward(ULONG *index, uint32_t mask)
{
    *index = (ULONG)__builtin_ctz(mask);
}

#define _start pl330_start      /* the C runtime has one */
BOOLEAN _start(PPL330DMA_THREAD Thread);
NTSTATUS SubmitAudioDMA(PPL330DMA_CONTEXT pDevice, PPL330DMA_THREAD Thread, BOOLEAN fromDevice,
                        UINT32 srcAddr, UINT32 dstAddr, UINT32 len, UINT32 periodLen);
NTSTATUS SubmitAudioDMAFrom(PPL330DMA_CONTEXT pDevice, PPL330DMA_THREAD Thread, BOOLEAN fromDevice,
                        UINT32 srcAddr, UINT32 dstAddr, UINT32 len, UINT32 periodLen, UINT32 startOffset);
#endif
