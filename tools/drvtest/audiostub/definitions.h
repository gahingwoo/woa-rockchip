/*
 * definitions.h - just enough of portcls, KMDF and the WDK for
 * csaudiork3x's hw.cpp, dma.cpp and minwavertstream.cpp to build on the
 * host. Found before the driver's own definitions.h (-I order); the names
 * are Microsoft's, the code behind them is ../audiotest.cpp.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */
#ifndef AUDIOSTUB_DEFINITIONS_H
#define AUDIOSTUB_DEFINITIONS_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <new>

/* SAL */
#define _In_
#define _In_opt_
#define _Out_
#define _Inout_
#define _COM_Outptr_
#define _Must_inspect_result_
#define _In_reads_(x)
#define IN
#define OUT

typedef void VOID, *PVOID, *HANDLE;
typedef unsigned char BOOLEAN, UCHAR, *PUCHAR;
typedef char CHAR;
typedef int BOOL;
typedef uint8_t UINT8;
typedef uint16_t UINT16, USHORT, WORD;
typedef uint32_t UINT32, UINT, ULONG, DWORD, *PULONG, ACCESS_MASK;
typedef int32_t INT, LONG, NTSTATUS;
typedef uint64_t UINT64, ULONGLONG;
typedef size_t SIZE_T;
typedef int64_t LONGLONG;
typedef wchar_t WCHAR;             /* -fshort-wchar */
typedef const WCHAR *PCWSTR;
typedef UCHAR KIRQL;
#define TRUE 1
#define FALSE 0
#define MAXULONG 0xFFFFFFFFu
#define UNREFERENCED_PARAMETER(x) ((void)(x))
#define ARRAYSIZE(a) (sizeof(a) / sizeof((a)[0]))
template <class T, class U> static inline T min(T a, U b) { return a < (T)b ? a : (T)b; }

#define NT_SUCCESS(s) ((NTSTATUS)(s) >= 0)
#define STATUS_SUCCESS                  ((NTSTATUS)0)
#define STATUS_UNSUCCESSFUL             ((NTSTATUS)0xC0000001)
#define STATUS_NOT_IMPLEMENTED          ((NTSTATUS)0xC0000002)
#define STATUS_INVALID_PARAMETER        ((NTSTATUS)0xC000000D)
#define STATUS_NO_SUCH_DEVICE           ((NTSTATUS)0xC000000E)
#define STATUS_NO_MEMORY                ((NTSTATUS)0xC0000017)
#define STATUS_INSUFFICIENT_RESOURCES   ((NTSTATUS)0xC000009A)
#define STATUS_NOT_SUPPORTED            ((NTSTATUS)0xC00000BB)
#define STATUS_DEVICE_NOT_CONNECTED     ((NTSTATUS)0xC000009D)
#define STATUS_INVALID_DEVICE_STATE     ((NTSTATUS)0xC0000184)

typedef union { struct { uint32_t LowPart; int32_t HighPart; }; int64_t QuadPart; } PHYSICAL_ADDRESS;
typedef struct { uint32_t Data1; uint16_t Data2, Data3; uint8_t Data4[8]; } GUID;
typedef const GUID &REFIID;
#define DEFINE_GUID(n, a, b, c, d, e, f, g, h, i, j, k) \
    static const GUID n = { a, b, c, { d, e, f, g, h, i, j, k } }; static inline void n##_used(void) { (void)n; }
static inline bool IsEqualGUIDAligned(const GUID &a, const GUID &b) { return !memcmp(&a, &b, sizeof(a)); }

typedef struct { int dummy; } MDL, *PMDL, *PKEVENT;
typedef struct _LIST_ENTRY { struct _LIST_ENTRY *Flink, *Blink; } LIST_ENTRY;
typedef void EXT_CALLBACK(void);
struct stub_object;
typedef stub_object *PDEVICE_OBJECT, *PCALLBACK_OBJECT, *PPORTEVENTS;
typedef enum { PowerDeviceD0 = 1, PowerDeviceD1, PowerDeviceD2, PowerDeviceD3 } DEVICE_POWER_STATE;
typedef enum { MmNonCached, MmCached, MmWriteCombined } MEMORY_CACHING_TYPE;
typedef enum { NonPagedPool } POOL_TYPE;
typedef void (*PINTERFACE_REFERENCE)(PVOID);
typedef void (*PINTERFACE_DEREFERENCE)(PVOID);
typedef struct { USHORT Size, Version; PVOID Context; PINTERFACE_REFERENCE InterfaceReference;
                 PINTERFACE_DEREFERENCE InterfaceDereference; } INTERFACE, *PINTERFACE;

/* what the driver calls: audiotest.cpp */
uint32_t stub_read(const volatile void *addr);
void stub_write(volatile void *addr, uint32_t v);
extern int stub_irql;
#define PASSIVE_LEVEL 0
#define APC_LEVEL 1
#define DISPATCH_LEVEL 2
#define KeGetCurrentIrql() ((KIRQL)stub_irql)
#define READ_REGISTER_ULONG(a) stub_read(a)
#define WRITE_REGISTER_ULONG(a, v) stub_write(a, v)
#define KeStallExecutionProcessor(us) ((void)(us))
#define KeFlushQueuedDpcs() ((void)0)
#define DbgPrint(...) ((void)0)
#define DPF_ENTER(x) ((void)0)
#define DPF(a, b) ((void)0)
#define ASSERT(x) ((void)0)
#define PAGED_CODE() ((void)0)
#define RtlZeroMemory(d, n) memset((void *)(d), 0, n)
#define RtlCopyMemory(d, s, n) memcpy((void *)(d), s, n)

typedef struct { int held; } KSPIN_LOCK, KGUARDED_MUTEX, KMUTEX;
extern int stub_locks;
#define KeInitializeSpinLock(l) ((l)->held = 0)
#define KeInitializeGuardedMutex(l) ((l)->held = 0)
static inline void stub_lock(int *held) { if (*held) abort(); *held = 1; stub_locks++; }
static inline void stub_unlock(int *held) { if (!*held) abort(); *held = 0; stub_locks--; }
#define KeAcquireSpinLock(l, irql) (*(irql) = (KIRQL)stub_irql, stub_irql = DISPATCH_LEVEL, stub_lock(&(l)->held))
#define KeReleaseSpinLock(l, irql) (stub_unlock(&(l)->held), stub_irql = (irql))
#define KeAcquireGuardedMutex(l) stub_lock(&(l)->held)
#define KeReleaseGuardedMutex(l) stub_unlock(&(l)->held)

/* rundown protection: a wait with somebody inside would hang here */
typedef struct { int users, down; } EX_RUNDOWN_REF;
#define ExInitializeRundownProtection(r) ((r)->users = (r)->down = 0)
static inline BOOLEAN ExAcquireRundownProtection(EX_RUNDOWN_REF *r) { if (r->down) return FALSE; r->users++; return TRUE; }
static inline void ExReleaseRundownProtection(EX_RUNDOWN_REF *r) { if (r->users-- == 0) abort(); }
static inline void ExWaitForRundownProtectionRelease(EX_RUNDOWN_REF *r) { if (r->users) abort(); r->down = 1; }

#define KeInitializeMutex(m, l) ((m)->held = 0)
#define KeWaitForSingleObject(m, r, mode, a, t) ((m)->held ? abort() : (void)((m)->held = 1))
#define KeReleaseMutex(m, w) ((m)->held = 0)

#define ExNotifyCallback(a, b, c) ((void)(a), (void)(b), (void)(c))
#define ExAllocatePoolZero(p, n, t) calloc(1, n)
#define ExFreePoolWithTag(p, t) free(p)

/* the diagnostics in the registry: never reached, diagPdo is NULL */
typedef struct { USHORT Length, MaximumLength; const WCHAR *Buffer; } UNICODE_STRING, *PUNICODE_STRING;
#define RtlInitUnicodeString(us, s) ((void)(us), (void)(s))
#define ZwSetValueKey(k, n, i, t, v, s) ((void)(k), (void)(v), STATUS_SUCCESS)
#define IoOpenDeviceRegistryKey(o, t, a, k) STATUS_UNSUCCESSFUL
#define ZwClose(k) ((void)(k))
#define RtlStringCchPrintfW(b, n, ...) stub_unused(b, n, __VA_ARGS__)
template <class... T> static inline void stub_unused(T...) {}

/* KMDF: remote I/O targets */
typedef struct stub_device *WDFDEVICE;
typedef struct stub_target *WDFIOTARGET;
typedef struct { void *ParentObject; } WDF_OBJECT_ATTRIBUTES;
typedef NTSTATUS EVT_WDF_IO_TARGET_QUERY_REMOVE(WDFIOTARGET);
typedef VOID EVT_WDF_IO_TARGET_REMOVE_CANCELED(WDFIOTARGET);
typedef VOID EVT_WDF_IO_TARGET_REMOVE_COMPLETE(WDFIOTARGET);
typedef struct {
    ULONG ShareAccess, CreateDisposition, FileAttributes;
    EVT_WDF_IO_TARGET_QUERY_REMOVE *EvtIoTargetQueryRemove;
    EVT_WDF_IO_TARGET_REMOVE_CANCELED *EvtIoTargetRemoveCanceled;
    EVT_WDF_IO_TARGET_REMOVE_COMPLETE *EvtIoTargetRemoveComplete;
} WDF_IO_TARGET_OPEN_PARAMS;
#define WDF_NO_OBJECT_ATTRIBUTES ((WDF_OBJECT_ATTRIBUTES *)NULL)
#define WDF_OBJECT_ATTRIBUTES_INIT(a) memset(a, 0, sizeof(*(a)))
#define WDF_IO_TARGET_OPEN_PARAMS_INIT_OPEN_BY_NAME(p, n, a) memset(p, 0, sizeof(*(p)))
#define GENERIC_READ 1
#define GENERIC_WRITE 2
#define FILE_SHARE_READ 1
#define FILE_SHARE_WRITE 2
#define FILE_OPEN 1
#define FILE_ATTRIBUTE_NORMAL 0
#define DECLARE_UNICODE_STRING_SIZE(n, c) UNICODE_STRING n = { 0, 0, NULL }
#define RtlUnicodeStringPrintf(us, ...) ((void)(us), STATUS_SUCCESS)
NTSTATUS WdfIoTargetCreate(WDFDEVICE d, WDF_OBJECT_ATTRIBUTES *a, WDFIOTARGET *t);
/* one context to a target, never larger than this */
void *stub_context(WDFIOTARGET t);
#define WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(type, fn) \
    static inline type *fn(WDFIOTARGET t) { return (type *)stub_context(t); }
#define WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(a, type) memset(a, 0, sizeof(*(a)))
NTSTATUS WdfIoTargetOpen(WDFIOTARGET t, WDF_IO_TARGET_OPEN_PARAMS *p);
void WdfIoTargetClose(WDFIOTARGET t);
void WdfIoTargetCloseForQueryRemove(WDFIOTARGET t);
NTSTATUS WdfIoTargetQueryForInterface(WDFIOTARGET t, const GUID *g, PINTERFACE i, USHORT size, USHORT ver, PVOID x);
void WdfObjectDelete(WDFIOTARGET t);

/* portcls */
typedef struct { UINT64 PlayOffset, WriteOffset; } KSAUDIO_POSITION;
typedef enum { KSSTATE_STOP, KSSTATE_ACQUIRE, KSSTATE_PAUSE, KSSTATE_RUN } KSSTATE;
typedef struct { ULONG FormatSize; } KSDATAFORMAT, *PKSDATAFORMAT;
typedef struct { WORD wFormatTag, nChannels; DWORD nSamplesPerSec, nAvgBytesPerSec;
                 WORD nBlockAlign, wBitsPerSample, cbSize; } WAVEFORMATEX, *PWAVEFORMATEX;
typedef struct { WAVEFORMATEX Format; WORD wValidBitsPerSample; DWORD dwChannelMask; GUID SubFormat; }
    WAVEFORMATEXTENSIBLE, *PWAVEFORMATEXTENSIBLE;
#define WAVE_FORMAT_EXTENSIBLE 0xFFFE
#define PEAKMETER_SIGNED_MAXIMUM 0x7FFF
typedef struct stub_sink *PKSJACK_SINK_INFORMATION;
typedef struct { ULONG a; } KSRTAUDIO_HWREGISTER, *PKSRTAUDIO_HWREGISTER;
typedef struct { ULONG FifoSize, ChipsetDelay, CodecDelay; } KSRTAUDIO_HWLATENCY, *PKSRTAUDIO_HWLATENCY;
typedef struct stub_rights *PCDRMRIGHTS;
#define STDMETHODIMP NTSTATUS
#define STDMETHODIMP_(t) t
struct IPortWaveRTStream {
    PMDL AllocateContiguousPagesForMdl(PHYSICAL_ADDRESS, PHYSICAL_ADDRESS, ULONG) { static MDL m; return &m; }
    void FreePagesFromMdl(PMDL) {}
    ULONG GetPhysicalPagesCount(PMDL) { return 2; }
    PHYSICAL_ADDRESS GetPhysicalPageAddress(PMDL, ULONG);
};
typedef IPortWaveRTStream *PPORTWAVERTSTREAM;
typedef enum { eOutputDevice, eInputDevice } eDeviceType;

/* minwavertstream.h's own names, without its COM bases */
struct IUnknown {};
struct IMiniportWaveRTStream : IUnknown {};
struct IDrmAudioStream : IUnknown {};
typedef IMiniportWaveRTStream *PMINIPORTWAVERTSTREAM;
typedef struct stub_unknown { void AddRef() {} } *PUNKNOWN;
struct CUnknown { CUnknown(PUNKNOWN) {} };
static const GUID IID_IUnknown = {}, IID_IMiniportWaveRTStream = {}, IID_IDrmAudioStream = {};
#define DECLARE_STD_UNKNOWN() NTSTATUS NonDelegatingQueryInterface(REFIID, PVOID *)
#define DEFINE_STD_CONSTRUCTOR(c) c(PUNKNOWN p) : CUnknown(p) {}
#define IMP_IMiniportWaveRTStream \
    NTSTATUS SetFormat(KSDATAFORMAT *); NTSTATUS SetState(KSSTATE); NTSTATUS GetPosition(KSAUDIO_POSITION *); \
    NTSTATUS AllocateAudioBuffer(ULONG, PMDL *, ULONG *, ULONG *, MEMORY_CACHING_TYPE *); \
    VOID FreeAudioBuffer(PMDL, ULONG); VOID GetHWLatency(PKSRTAUDIO_HWLATENCY); \
    NTSTATUS GetPositionRegister(PKSRTAUDIO_HWREGISTER); NTSTATUS GetClockRegister(PKSRTAUDIO_HWREGISTER)
#define IMP_IMiniportWaveRT
#define IMP_IDrmAudioStream NTSTATUS SetContentId(ULONG, PCDRMRIGHTS)
PWAVEFORMATEX GetWaveFormatEx(PKSDATAFORMAT);

/* the events of common.h's DIAG_EV_* that these files name */
enum { DIAG_EV_ALLOC_SIZE = 7, DIAG_EV_ALLOC_STATUS, DIAG_EV_SETSTATE, DIAG_EV_SETSTATE_STATUS,
       DIAG_EV_GETPOSITION, DIAG_EV_COUNT = 20 };

#endif
