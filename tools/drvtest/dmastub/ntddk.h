/*
 * ntddk.h - just enough of the WDK and KMDF for pl330dma's dmacontroller.c
 * and threads.c to build on the host, with the driver's own driver.h. The
 * other headers here are empty. The code behind the names is
 * ../dmactest.c.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */
#ifndef DMASTUB_NTDDK_H
#define DMASTUB_NTDDK_H

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define IN
#define OUT
typedef void VOID, *PVOID, *HANDLE, *WDFDEVICE, *WDFINTERRUPT, *WDFOBJECT, *PMDL;
typedef unsigned char BOOLEAN;
typedef uint8_t UINT8;
typedef uint16_t UINT16, USHORT;
typedef uint32_t UINT32, ULONG;
typedef int32_t NTSTATUS;
typedef int64_t LONGLONG;
typedef size_t SIZE_T;
typedef unsigned char KIRQL;
typedef int KSPIN_LOCK;
#define TRUE 1
#define FALSE 0
#define MAXUINT32 0xFFFFFFFFu
#define UNREFERENCED_PARAMETER(x) ((void)(x))
#define NT_SUCCESS(s) ((s) >= 0)
#define STATUS_SUCCESS                  ((NTSTATUS)0)
#define STATUS_INVALID_PARAMETER        ((NTSTATUS)0xC000000D)
#define STATUS_NO_MEMORY                ((NTSTATUS)0xC0000017)
#define STATUS_INSUFFICIENT_RESOURCES   ((NTSTATUS)0xC000009A)
#define STATUS_IO_TIMEOUT               ((NTSTATUS)0xC00000B5)
typedef union { struct { uint32_t LowPart; int32_t HighPart; }; int64_t QuadPart; } LARGE_INTEGER, PHYSICAL_ADDRESS;
typedef struct { int32_t ReferenceCount; } *PDEVICE_OBJECT;
typedef struct { USHORT Size, Version; PVOID Context, InterfaceReference, InterfaceDereference; } INTERFACE;
#define DEFINE_GUID(n, ...) extern const int n

typedef void DRIVER_INITIALIZE(void), EVT_WDF_DRIVER_UNLOAD(void), EVT_WDF_DRIVER_DEVICE_ADD(void),
    EVT_WDF_IO_QUEUE_IO_INTERNAL_DEVICE_CONTROL(void);
typedef BOOLEAN EVT_WDF_INTERRUPT_ISR(WDFINTERRUPT, ULONG);
typedef void EVT_WDF_INTERRUPT_DPC(WDFINTERRUPT, WDFOBJECT);
typedef NTSTATUS EVT_WDF_DEVICE_D0_EXIT_PRE_INTERRUPTS_DISABLED(WDFDEVICE, int);
#define WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(type, fn) type *fn(WDFDEVICE d);
#define WdfInterruptGetDevice(i) (i)
#define WdfInterruptQueueDpcForIsr(i) ((void)(i))

#define KeAcquireSpinLock(l, i) (*(i) = 0, (void)(*(l) ? abort() : (void)(*(l) = 1)))
#define KeReleaseSpinLock(l, i) ((void)(i), *(l) = 0)
#define KeStallExecutionProcessor(us) stub_wait(us)
#define YieldProcessor() stub_wait(1)
void stub_wait(ULONG us);
void KeQuerySystemTimePrecise(LARGE_INTEGER *t);
#define InterlockedIncrement(p) (++*(p))
#define InterlockedDecrement(p) (--*(p))
#define __dsb(x) ((void)0)
#define RtlZeroMemory(d, n) memset(d, 0, n)
#define NonPagedPool 0
#define MmWriteCombined 0
#define ExAllocatePoolZero(p, n, t) calloc(1, n)
#define ExFreePoolWithTag(p, t) free(p)
static inline PHYSICAL_ADDRESS MmGetPhysicalAddress(PVOID p) { PHYSICAL_ADDRESS a; a.QuadPart = (int64_t)(intptr_t)p; return a; }
#define MmAllocateContiguousMemorySpecifyCache(n, a, b, c, d) ((void)(a), (void)(b), (void)(c), calloc(1, n))
#define MmFreeContiguousMemory(p) free(p)

#endif
