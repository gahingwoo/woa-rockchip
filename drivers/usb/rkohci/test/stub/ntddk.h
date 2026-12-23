/*
 * The part of the WDK, WDF and UCX that rkohci uses, for the host test: just
 * enough to compile driver.c, platform.c, hc.c and transfer.c as they are.
 * Behaviour is in test.c.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef void VOID, *PVOID;
typedef uint8_t UCHAR, *PUCHAR, BOOLEAN;
typedef uint16_t USHORT;
typedef uint32_t ULONG, *PULONG;
typedef int32_t LONG, NTSTATUS;
typedef uint64_t ULONGLONG, ULONG64;
typedef int64_t LONGLONG;
typedef uintptr_t ULONG_PTR;
typedef size_t SIZE_T;
typedef __WCHAR_TYPE__ WCHAR;
typedef const WCHAR *PCWSTR;
typedef union { LONGLONG QuadPart; struct { ULONG LowPart; LONG HighPart; }; } LARGE_INTEGER, PHYSICAL_ADDRESS;
typedef struct { const WCHAR *Buffer; } UNICODE_STRING, *PUNICODE_STRING;
typedef struct { int x; } GUID, *PGUID;
typedef PVOID PDRIVER_OBJECT, PMDL, HANDLE;

#define TRUE 1
#define FALSE 0
#define UNREFERENCED_PARAMETER(x) ((void)(x))
#define __forceinline inline
#define __int64 long long
#define __int32 int
#define _In_
#define _In_reads_bytes_(x)
#define _Out_writes_bytes_all_(x)
#define NT_SUCCESS(s) ((NTSTATUS)(s) >= 0)
#define NT_ASSERT(x) ((void)0)
#define RTL_NUMBER_OF(a) (sizeof(a) / sizeof((a)[0]))
#define RtlZeroMemory(p, n) memset((p), 0, (n))
#define RtlCopyMemory(d, s, n) memcpy((d), (s), (n))
#define RtlInitUnicodeString(u, s) ((u)->Buffer = (s))
#define min(a, b) ((a) < (b) ? (a) : (b))
#define max(a, b) ((a) > (b) ? (a) : (b))
#define PAGE_SIZE 4096u
#define ROUND_TO_PAGES(x) (((x) + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1))
#define PAGE_READWRITE 4
#define PAGE_NOCACHE 0x200
#define DPFLTR_IHVDRIVER_ID 77
#define DPFLTR_ERROR_LEVEL 0
#define DbgPrintEx(...) ((void)0)
#define KernelMode 0
#define REG_BINARY 3
#define NormalPagePriority 16
#define MdlMappingNoExecute 0x40000000

#define ST(x) ((NTSTATUS)(x))
#define STATUS_SUCCESS 0
#define STATUS_UNSUCCESSFUL ST(0xC0000001)
#define STATUS_INVALID_PARAMETER ST(0xC000000D)
#define STATUS_NO_SUCH_DEVICE ST(0xC000000E)
#define STATUS_INVALID_DEVICE_REQUEST ST(0xC0000010)
#define STATUS_INSUFFICIENT_RESOURCES ST(0xC000009A)
#define STATUS_DEVICE_POWER_FAILURE ST(0xC000009E)
#define STATUS_DEVICE_NOT_READY ST(0xC00000A3)
#define STATUS_IO_TIMEOUT ST(0xC00000B5)
#define STATUS_NOT_SUPPORTED ST(0xC00000BB)
#define STATUS_CANCELLED ST(0xC0000120)
#define STATUS_DEVICE_CONFIGURATION_ERROR ST(0xC0000182)
#define STATUS_DEVICE_BUSY ST(0x80000011)

ULONG READ_REGISTER_ULONG(volatile ULONG *r);
void WRITE_REGISTER_ULONG(volatile ULONG *r, ULONG v);
PVOID MmMapIoSpaceEx(PHYSICAL_ADDRESS pa, SIZE_T n, ULONG prot);
void MmUnmapIoSpace(PVOID va, SIZE_T n);
NTSTATUS KeDelayExecutionThread(int mode, BOOLEAN alertable, LARGE_INTEGER *t);
void KeStallExecutionProcessor(ULONG us);
ULONGLONG KeQueryInterruptTime(void);
#define KeMemoryBarrier() ((void)0)
#define ZwFlushKey(h) ((void)(h), 0)
#define MmGetSystemAddressForMdlSafe(m, p) ((PVOID)(m))
static inline LONG InterlockedIncrement(volatile LONG *p) { return ++*p; }
