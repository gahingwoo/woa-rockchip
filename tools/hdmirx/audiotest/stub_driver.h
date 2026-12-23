/* driver.h for insn.c on Linux: the types only. SPDX-License-Identifier: GPL-2.0-only */
#pragma once
#include <stddef.h>
#include <stdint.h>
typedef uint8_t UINT8, BOOLEAN;
typedef uint16_t UINT16;
typedef uint32_t UINT32, ULONG;
typedef int32_t NTSTATUS;
#define TRUE 1
#define FALSE 0
#define STATUS_SUCCESS 0
#define STATUS_UNSUCCESSFUL (-1)
#define UNREFERENCED_PARAMETER(x) (void)(x)
#define _BitScanForward(i, v) (*(i) = (ULONG)__builtin_ctz(v))
typedef struct { struct { uint32_t LowPart; }; } PHYSICAL_ADDRESS;
typedef struct {
    UINT32 ccr;
    BOOLEAN involvesDevice, toDevice;
    UINT8 Peripheral;
    int numPeriods;
    UINT32 srcAddr, dstAddr, periodBytes;
    BOOLEAN noEvent;
} XFER_SPEC, *PXFER_SPEC;
typedef struct { int unused; } PL330DMA_CONTEXT, *PPL330DMA_CONTEXT;
typedef struct {
    UINT8 Id;
    PPL330DMA_CONTEXT Device;
    struct { PHYSICAL_ADDRESS MCbus; UINT8 *MCcpu; XFER_SPEC Xfer; } Req[1];
    BOOLEAN ReqRunning, Capture;
    UINT8 Peripheral;
} PL330DMA_THREAD, *PPL330DMA_THREAD;
#include "pl330.h"
/* the C start-up code has a _start */
#define _start pl330_start
int pl330_start(PPL330DMA_THREAD Thread);
NTSTATUS SubmitAudioDMA(PPL330DMA_CONTEXT, PPL330DMA_THREAD, BOOLEAN, UINT32, UINT32, UINT32, UINT32);
NTSTATUS SubmitCaptureDMA(PPL330DMA_THREAD, UINT32, UINT32, UINT32, UINT32);
