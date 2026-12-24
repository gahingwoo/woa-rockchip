/*
 * winstub.h - just enough of the WDK for wdital.c (the
 * WDI data path of bcmwlwdi) to build on the host, for run.sh.
 *
 * Other CPUs: every lock release and every call out of the driver is a
 * place where one may run. Preempt(), in the test, is called at each.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */
#pragma once

#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void Preempt(void);

/* SAL and language */
#define _In_
#define _Out_
#define _Inout_
#define _In_opt_
#define _Out_opt_
#define _In_reads_(x)
#define _In_reads_opt_(x)
#define _In_reads_bytes_(x)
#define _In_reads_bytes_opt_(x)
#define _Out_writes_(x)
#define _Out_writes_bytes_(x)
#define _Printf_format_string_
#define EXTERN_C
#define EXTERN_C_START
#define EXTERN_C_END
#define UNREFERENCED_PARAMETER(x) ((void)(x))
#define RTL_NUMBER_OF(a) (sizeof(a) / sizeof((a)[0]))
#ifndef min
#define min(a, b) ((a) < (b) ? (a) : (b))
#endif

typedef void VOID, *PVOID;
typedef char CHAR, *PCHAR;
typedef const char *PCSTR;
typedef unsigned char UCHAR, *PUCHAR, UINT8, BOOLEAN;
typedef signed char INT8;
typedef unsigned short USHORT, UINT16, WCHAR, *PWCHAR, *PWCH;
typedef const wchar_t *PCWSTR;
typedef uint32_t ULONG, *PULONG, UINT32, UINT, ACCESS_MASK;
typedef int32_t LONG, INT32, NTSTATUS, NDIS_STATUS;
typedef size_t SIZE_T;
typedef uint64_t ULONG64, POOL_FLAGS;
typedef uint8_t KIRQL;
typedef struct { USHORT Length, MaximumLength; PWCH Buffer; } UNICODE_STRING;
typedef struct { int64_t QuadPart; } PHYSICAL_ADDRESS, LARGE_INTEGER;
#define TRUE 1
#define FALSE 0
#define PASSIVE_LEVEL 0
#define NT_SUCCESS(s) ((s) >= 0)
#define STATUS_SUCCESS 0
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009A)
#define IO_NO_INCREMENT 0

#define RtlCopyMemory memcpy
#define RtlZeroMemory(d, n) memset((d), 0, (n))
#define RtlFillMemory(d, n, v) memset((d), (v), (n))
#define POOL_FLAG_NON_PAGED 0
#define ExAllocatePool2(f, n, t) calloc(1, (n))
#define ExFreePoolWithTag(p, t) free(p)
#define InterlockedExchange(p, v) __atomic_exchange_n((p), (v), __ATOMIC_SEQ_CST)
#define InterlockedIncrement(p) __atomic_add_fetch((p), 1, __ATOMIC_SEQ_CST)
#define KeGetCurrentIrql() 1            /* no registry writes from the test */
#define KeQueryInterruptTime() 0

/* a lock taken twice, or held across a call out of the driver, is a fault of its own */
typedef int KSPIN_LOCK;
typedef int KEVENT;
extern int Held;
static inline void KeInitializeSpinLock(KSPIN_LOCK *L) { *L = 0; }
static inline void Acquire(KSPIN_LOCK *L) { assert(!*L); *L = 1; Held++; }
static inline void Release(KSPIN_LOCK *L) { assert(*L); *L = 0; if (--Held == 0) Preempt(); }
static inline void Out(void) { assert(Held == 0); Preempt(); }
#define KeAcquireSpinLock(L, i) (*(i) = 0, Acquire(L))
#define KeReleaseSpinLock(L, i) ((void)(i), Release(L))
extern int Wakes;
#define KeSetEvent(e, i, w) ((void)(e), (void)Wakes++)

typedef struct WDFDEVICE__ *WDFDEVICE;
typedef void *WDFOBJECT, *WDFWORKITEM, *WDFKEY, *WDFDMAENABLER, *WDFCOMMONBUFFER, *WDFCMRESLIST;
typedef void *PDEVICE_OBJECT, *PKTHREAD, *PWDFDEVICE_INIT, *NDIS_HANDLE;
typedef struct { int x; } SDBUS_INTERFACE_STANDARD;
typedef int SDBUS_PROPERTY;
#define WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(T, F) \
    static inline __attribute__((unused)) T *F(void *o) { return *(T **)o; }
