/*
 * mshcbusytest - how dwcmshc ends a write while the SD card still signals
 * busy, with the driver's own functions (extract.sh takes them out of
 * dwcmshc.cpp) and a card and a port driver made of a clock.
 *
 *   mshcbusytest     exit 0 if every check passes
 *
 * The port driver ends a request itself after 10 s for data and 1 s for a
 * command (sdport.sys 10.0.22621, SdhostIssueRequest), resets the host and
 * takes the request back.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */
#include <stdint.h>
#include <stdio.h>

typedef void VOID, *PVOID, *PDEVICE_OBJECT;
typedef uint32_t ULONG;
typedef int32_t LONG, NTSTATUS;
typedef uint64_t ULONGLONG;
typedef int64_t LONGLONG;
typedef uint8_t BOOLEAN;
typedef union { LONGLONG QuadPart; } LARGE_INTEGER;

#define TRUE 1
#define FALSE 0
#define _In_
#define _In_opt_
#define UNREFERENCED_PARAMETER(x) ((void)(x))
#define NT_SUCCESS(s) ((s) >= 0)
#define STATUS_SUCCESS 0
#define STATUS_IO_TIMEOUT ((NTSTATUS)0xC00000B5)
#define PASSIVE_LEVEL 0
#define DISPATCH_LEVEL 2
#define KernelMode 0
#define MSHC_STATUS 0x48
#define MSHC_STATUS_DATA_BUSY (1u << 9)
#define MSHC_LOG_ERROR(...) ((void)0)

typedef enum { SdTransferTypeUndefined, SdTransferTypeNone, SdTransferTypeSingleBlock, SdTransferTypeMultiBlock } SD_TT;
typedef struct { struct { SD_TT TransferType; } Command; } SDPORT_REQUEST, *PSDPORT_REQUEST;
typedef struct {
    volatile LONG Shutdown, BusyWorkerActive;
    PSDPORT_REQUEST volatile SdportRequest, BusyRequest, LocalRequest;
} MSHC_EXTENSION, *PMSHC_EXTENSION;

static MSHC_EXTENSION ext;
static SDPORT_REQUEST req;
static ULONGLONG now, busyUntil, timerAt, spun;     /* microseconds */
static int irql, ended, gone, bad;
static NTSTATUS result;

static int failures;
#define CHECK(c, ...) do { if (!(c)) { failures++; printf("FAIL %s:%d: ", __func__, __LINE__); \
    printf(__VA_ARGS__); printf("\n"); } } while (0)

static void pass(ULONGLONG us)
{
    now += us;
    if (now >= timerAt && !ended && !gone) {
        /* sdport's timer: the host is reset and the request is sdport's again */
        ext.SdportRequest = NULL;
        gone = 1;
    }
}

static ULONG MshcReadRegister(PMSHC_EXTENSION e, ULONG reg)
{
    (void)e; (void)reg;
    return now < busyUntil ? MSHC_STATUS_DATA_BUSY : 0;
}
static VOID SdPortWait(ULONG us) { spun += us; pass(us); }
static int KeGetCurrentIrql(void) { return irql; }
static ULONGLONG KeQueryInterruptTime(void) { return now * 10; }
static NTSTATUS KeDelayExecutionThread(int mode, BOOLEAN alertable, LARGE_INTEGER *t)
{
    (void)mode; (void)alertable;
    CHECK(irql == PASSIVE_LEVEL, "a sleep at IRQL %d", irql);
    pass((ULONGLONG)-t->QuadPart / 10 < 15600 ? 15600 : (ULONGLONG)-t->QuadPart / 10);
    return STATUS_SUCCESS;
}
static PVOID InterlockedExchangePointer(PVOID volatile *p, PVOID v) { PVOID o = *p; *p = v; return o; }
static PVOID InterlockedCompareExchangePointer(PVOID volatile *p, PVOID v, PVOID c)
{
    PVOID o = *p;
    if (o == c) *p = v;
    return o;
}
static LONG InterlockedDecrement(volatile LONG *p) { return --*p; }

static VOID MshcCompleteRequest(PMSHC_EXTENSION e, PSDPORT_REQUEST r, NTSTATUS s)
{
    (void)e;
    if (r != &req || gone)
        bad++;              /* sdport may have given the memory to another request */
    ended++;
    result = s;
}
static VOID MshcCompleteRequestAfterBusy(PMSHC_EXTENSION, PSDPORT_REQUEST);

#include "functions.inc"

/* busyMs of busy after the transfer, which took dataMs of sdport's time. */
static void run(SD_TT type, ULONG dataMs, ULONG busyMs)
{
    ext = (MSHC_EXTENSION){ 0 };
    req.Command.TransferType = type;
    now = 1000000;
    timerAt = now + (type == SdTransferTypeNone ? 1000000u : 10000000u);
    now += dataMs * 1000ull;
    busyUntil = now + busyMs * 1000ull;
    spun = 0;
    ended = gone = bad = 0;
    irql = PASSIVE_LEVEL;
    ext.SdportRequest = ext.BusyRequest = &req;
    ext.BusyWorkerActive = 1;
    MshcCompleteRequestBusyWorker(NULL, &ext);
    CHECK(ext.BusyWorkerActive == 0, "the worker is still counted");
    CHECK(bad == 0, "a request sdport had taken back was completed (%u ms of busy)", busyMs);
    CHECK(ended + gone == 1, "ended %d times, taken back %d", ended, gone);
    CHECK(spun <= 200000, "%llu ms of spinning", (unsigned long long)spun / 1000);
}

int main(void)
{
    static const ULONG spec[] = { 0, 1, 90, 110, 250, 500, 3000 };
    unsigned i;

    /* SD: up to 250 ms of busy for a write, 500 ms on SDXC; cards have been seen to take 3 s */
    for (i = 0; i < sizeof(spec) / sizeof(spec[0]); i++) {
        run(SdTransferTypeMultiBlock, 20, spec[i]);
        CHECK(ended && result == STATUS_SUCCESS, "a write with %u ms of busy failed: 0x%08X", spec[i], (unsigned)result);
    }
    run(SdTransferTypeNone, 1, 400);
    CHECK(ended && result == STATUS_SUCCESS, "a command with 400 ms of busy");

    /* a card that never lets go: an error, before sdport's own timer */
    run(SdTransferTypeMultiBlock, 20, 60000);
    CHECK(ended && result == STATUS_IO_TIMEOUT && now < timerAt, "a dead card, data");
    run(SdTransferTypeNone, 1, 60000);
    CHECK(ended && result == STATUS_IO_TIMEOUT && now < timerAt, "a dead card, command");

    /* the data took long: sdport's timer first, and the request is not touched */
    run(SdTransferTypeMultiBlock, 3000, 60000);
    CHECK(gone && !ended, "sdport had ended it");

    /* a local request waits in the DPC: short, and no sleep there */
    ext = (MSHC_EXTENSION){ 0 };
    ext.LocalRequest = &req;
    req.Command.TransferType = SdTransferTypeNone;
    timerAt = ~0ull;
    busyUntil = now + 60000000u;
    ended = gone = bad = 0;
    spun = 0;
    irql = DISPATCH_LEVEL;
    MshcCompleteRequestAfterBusy(&ext, &req);
    CHECK(ended == 1 && result == STATUS_IO_TIMEOUT && spun <= 200000, "local request");

    printf("mshcbusytest: %d failed\n", failures);
    return failures != 0;
}
