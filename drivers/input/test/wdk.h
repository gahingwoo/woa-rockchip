/*
 * wdk.h - just enough of the WDK for gt9271 and ft5x06 (driver.c, hid.c) to
 * build on the host. Every WDK header of theirs is a link in the build
 * folder to this file. touchtest.c gives the functions that matter; the
 * PnP start path only has to compile.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */
#ifndef TOUCH_WDK_H
#define TOUCH_WDK_H

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <assert.h>

#define _In_
#define _Out_
#define _Inout_
#define _In_opt_
#define _In_z_
#define _In_reads_(n)
#define _In_reads_opt_(n)
#define _In_reads_bytes_(n)
#define _Out_writes_bytes_(n)
#define _IRQL_requires_(n)
#define UNREFERENCED_PARAMETER(p) ((void)(p))
#define C_ASSERT(e) _Static_assert(e, #e)

#define VOID void
typedef void *PVOID, *HANDLE;
typedef unsigned char UCHAR, *PUCHAR, BOOLEAN;
typedef uint16_t USHORT, *PUSHORT;
typedef uint32_t ULONG, *PULONG;
typedef int32_t LONG, NTSTATUS;
typedef int64_t LONGLONG;
typedef uint64_t ULONGLONG, ULONG64, *PULONG64;
typedef uintptr_t ULONG_PTR;
typedef const char *PCSTR;
typedef const wchar_t *PCWSTR;
typedef union { struct { ULONG LowPart; LONG HighPart; }; LONGLONG QuadPart; } LARGE_INTEGER;
typedef struct { int unused; } UNICODE_STRING, *PUNICODE_STRING;
#define TRUE 1
#define FALSE 0

#define NT_SUCCESS(s)                   ((NTSTATUS)(s) >= 0)
#define STATUS_SUCCESS                  ((NTSTATUS)0)
#define STATUS_UNSUCCESSFUL             ((NTSTATUS)0xC0000001)
#define STATUS_CRC_ERROR                ((NTSTATUS)0xC000003F)
#define STATUS_BUFFER_OVERFLOW          ((NTSTATUS)0x80000005)
#define STATUS_BUFFER_TOO_SMALL         ((NTSTATUS)0xC0000023)
#define STATUS_NOT_SUPPORTED            ((NTSTATUS)0xC00000BB)
#define STATUS_DEVICE_PROTOCOL_ERROR    ((NTSTATUS)0xC0000186)
#define STATUS_NOT_FOUND                ((NTSTATUS)0xC0000225)
#define STATUS_DEVICE_NOT_CONNECTED     ((NTSTATUS)0xC000009D)

#define RtlZeroMemory(p, n)     memset(p, 0, n)
#define RtlCopyMemory(d, s, n)  memcpy(d, s, n)
#define RtlInitUnicodeString(u, s) ((void)(u), (void)(s))
#define DbgPrintEx(id, level, ...) test_log(__VA_ARGS__)
void test_log(const char *fmt, ...);
#define KernelMode 0
#define KeDelayExecutionThread(m, a, t) ((void)(t))
#define GENERIC_READ 1
#define GENERIC_WRITE 2
#define KEY_READ 1
#define PLUGPLAY_REGKEY_DEVICE 1

/* Time: the first moves only with the clock tick, the second always. */
ULONGLONG KeQueryInterruptTime(void);
ULONGLONG KeQueryInterruptTimePrecise(PULONG64 Qpc);

/* ---- WDF ---- */
typedef struct test_device *WDFDEVICE;
typedef void *WDFIOTARGET, *WDFINTERRUPT, *WDFWAITLOCK, *WDFOBJECT, *WDFDRIVER, *WDFCMRESLIST, *WDFKEY;
typedef void *WDFTIMER;
typedef void *PWDFDEVICE_INIT, *PDRIVER_OBJECT;
typedef int WDF_POWER_DEVICE_STATE;
#define WDF_NO_OBJECT_ATTRIBUTES NULL
#define WDF_NO_HANDLE NULL
#define WdfExecutionLevelPassive 1

typedef NTSTATUS DRIVER_INITIALIZE(PDRIVER_OBJECT, PUNICODE_STRING);
typedef NTSTATUS EVT_WDF_DRIVER_DEVICE_ADD(WDFDRIVER, PWDFDEVICE_INIT);
typedef VOID EVT_WDF_OBJECT_CONTEXT_CLEANUP(WDFOBJECT);
typedef NTSTATUS EVT_WDF_DEVICE_PREPARE_HARDWARE(WDFDEVICE, WDFCMRESLIST, WDFCMRESLIST);
typedef NTSTATUS EVT_WDF_DEVICE_RELEASE_HARDWARE(WDFDEVICE, WDFCMRESLIST);
typedef NTSTATUS EVT_WDF_DEVICE_D0_ENTRY(WDFDEVICE, WDF_POWER_DEVICE_STATE);
typedef NTSTATUS EVT_WDF_DEVICE_D0_EXIT(WDFDEVICE, WDF_POWER_DEVICE_STATE);
typedef BOOLEAN EVT_WDF_INTERRUPT_ISR(WDFINTERRUPT, ULONG);
typedef VOID EVT_WDF_TIMER(WDFTIMER);

extern void *test_context;      /* the one device's context */
#define WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(type, fn) \
    static inline type *fn(WDFDEVICE d) { (void)d; return (type *)test_context; }
#define WdfInterruptGetDevice(i)    ((void)(i), (WDFDEVICE)0)
#define WdfTimerGetParentObject(t)  ((void)(t), (WDFDEVICE)0)

void test_lock(void), test_unlock(void);
void test_timer_start(LONGLONG Due);
#define WdfWaitLockAcquire(l, t)    ((void)(l), test_lock())
#define WdfWaitLockRelease(l)       ((void)(l), test_unlock())
#define WDF_REL_TIMEOUT_IN_MS(ms)   (-(LONGLONG)(ms) * 10000)
#define WdfTimerStart(t, due)       ((void)(t), test_timer_start(due))
void test_timer_stop(void);
#define WdfTimerStop(t, wait)       ((void)(t), test_timer_stop())

typedef struct { PVOID Buffer; ULONG Length; } WDF_MEMORY_DESCRIPTOR;
#define WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(d, b, n) ((d)->Buffer = (b), (d)->Length = (ULONG)(n))
typedef struct { LONGLONG Timeout; } WDF_REQUEST_SEND_OPTIONS;
#define WDF_REQUEST_SEND_OPTION_TIMEOUT 1
#define WDF_REQUEST_SEND_OPTIONS_INIT(o, f) ((o)->Timeout = 0)
#define WDF_REQUEST_SEND_OPTIONS_SET_TIMEOUT(o, t) ((o)->Timeout = (t))
#define IOCTL_SPB_EXECUTE_SEQUENCE 1
#define IOCTL_GPIO_WRITE_PINS 2
NTSTATUS WdfIoTargetSendIoctlSynchronously(WDFIOTARGET, void *, ULONG, WDF_MEMORY_DESCRIPTOR *,
                                           WDF_MEMORY_DESCRIPTOR *, WDF_REQUEST_SEND_OPTIONS *, ULONG_PTR *);
NTSTATUS WdfIoTargetSendWriteSynchronously(WDFIOTARGET, void *, WDF_MEMORY_DESCRIPTOR *, LONGLONG *,
                                           WDF_REQUEST_SEND_OPTIONS *, ULONG_PTR *);

/* ---- SPB ---- */
enum { SpbTransferDirectionToDevice, SpbTransferDirectionFromDevice };
typedef struct { int Direction; PVOID Buffer; ULONG Length; } SPB_TRANSFER_LIST_ENTRY;
typedef struct { ULONG TransferCount; SPB_TRANSFER_LIST_ENTRY Transfers[2]; } SPB_TRANSFER_LIST;
#define SPB_TRANSFER_LIST_AND_ENTRIES(n) struct { SPB_TRANSFER_LIST List; }
#define SPB_TRANSFER_LIST_INIT(l, n) ((l)->TransferCount = (n))
static inline SPB_TRANSFER_LIST_ENTRY SPB_TRANSFER_LIST_ENTRY_INIT_SIMPLE(int dir, ULONG delay, PVOID b, ULONG n)
{
    SPB_TRANSFER_LIST_ENTRY e = { dir, b, n };
    (void)delay;
    return e;
}

/* ---- VHF ---- */
typedef void *VHFHANDLE, *VHFOPERATIONHANDLE;
typedef struct { PUCHAR reportBuffer; ULONG reportBufferLen; UCHAR reportId; } HID_XFER_PACKET, *PHID_XFER_PACKET;
typedef VOID EVT_VHF_ASYNC_OPERATION(PVOID, VHFOPERATIONHANDLE, PVOID, PHID_XFER_PACKET);
NTSTATUS VhfReadReportSubmit(VHFHANDLE, PHID_XFER_PACKET);
#define VhfAsyncOperationComplete(h, s) ((void)(h), (void)(s))
#define VhfStart(h) ((void)(h), STATUS_SUCCESS)
#define VhfDelete(h, w) ((void)(h))
#define VhfCreate(c, h) ((void)(c), *(h) = NULL, STATUS_SUCCESS)
typedef struct { PVOID VhfClientContext; EVT_VHF_ASYNC_OPERATION *EvtVhfAsyncOperationGetFeature; } VHF_CONFIG;
#define VHF_CONFIG_INIT(c, dev, len, desc) ((void)(len), (void)(desc), memset(c, 0, sizeof(*(c))))

/* ---- the start path: compiled, never called ---- */
enum { CmResourceTypeConnection = 1, CmResourceTypeInterrupt };
enum { CM_RESOURCE_CONNECTION_CLASS_GPIO = 1, CM_RESOURCE_CONNECTION_CLASS_SERIAL };
enum { CM_RESOURCE_CONNECTION_TYPE_SERIAL_I2C = 1, CM_RESOURCE_CONNECTION_TYPE_GPIO_IO };
typedef struct { UCHAR Type; union { struct { UCHAR Class, Type; ULONG IdLowPart; LONG IdHighPart; } Connection; } u; }
    CM_PARTIAL_RESOURCE_DESCRIPTOR, *PCM_PARTIAL_RESOURCE_DESCRIPTOR;
#define WdfCmResourceListGetCount(l) ((void)(l), 0u)
#define WdfCmResourceListGetDescriptor(l, i) ((void)(l), (void)(i), (PCM_PARTIAL_RESOURCE_DESCRIPTOR)0)
typedef struct { BOOLEAN PassiveHandling; PCM_PARTIAL_RESOURCE_DESCRIPTOR InterruptRaw, InterruptTranslated; } WDF_INTERRUPT_CONFIG;
#define WDF_INTERRUPT_CONFIG_INIT(c, isr, dpc) memset(c, 0, sizeof(*(c)))
#define WdfInterruptCreate(d, c, a, i) ((void)(d), (void)(c), (void)(i), STATUS_SUCCESS)
#define RESOURCE_HUB_PATH_SIZE 64
#define DECLARE_UNICODE_STRING_SIZE(n, s) UNICODE_STRING n = { 0 }
#define RESOURCE_HUB_CREATE_PATH_FROM_ID(p, l, h) ((void)(p), (void)(l), (void)(h), STATUS_SUCCESS)
typedef struct { WDFOBJECT ParentObject; int ExecutionLevel; EVT_WDF_OBJECT_CONTEXT_CLEANUP *EvtCleanupCallback; } WDF_OBJECT_ATTRIBUTES;
#define WDF_OBJECT_ATTRIBUTES_INIT(a) memset(a, 0, sizeof(*(a)))
#define WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(a, t) memset(a, 0, sizeof(*(a)))
typedef struct { int unused; } WDF_IO_TARGET_OPEN_PARAMS;
#define WDF_IO_TARGET_OPEN_PARAMS_INIT_OPEN_BY_NAME(o, p, a) ((void)(o), (void)(p))
#define WdfIoTargetCreate(d, a, t) ((void)(d), (void)(a), (void)(t), STATUS_SUCCESS)
#define WdfIoTargetOpen(t, o) ((void)(t), (void)(o), STATUS_SUCCESS)
#define WdfIoTargetClose(t) ((void)(t))
#define WdfObjectDelete(o) ((void)(o))
typedef struct {
    EVT_WDF_DEVICE_PREPARE_HARDWARE *EvtDevicePrepareHardware;
    EVT_WDF_DEVICE_RELEASE_HARDWARE *EvtDeviceReleaseHardware;
    EVT_WDF_DEVICE_D0_ENTRY *EvtDeviceD0Entry;
    EVT_WDF_DEVICE_D0_EXIT *EvtDeviceD0Exit;
} WDF_PNPPOWER_EVENT_CALLBACKS;
#define WDF_PNPPOWER_EVENT_CALLBACKS_INIT(p) memset(p, 0, sizeof(*(p)))
#define WdfDeviceInitSetPnpPowerEventCallbacks(i, p) ((void)(i), (void)(p))
#define WdfDeviceCreate(i, a, d) ((void)(i), (void)(a), *(d) = NULL, STATUS_SUCCESS)
#define WdfWaitLockCreate(a, l) ((void)(a), (void)(l), STATUS_SUCCESS)
typedef struct { BOOLEAN AutomaticSerialization; } WDF_TIMER_CONFIG;
#define WDF_TIMER_CONFIG_INIT(c, f) ((void)(c), (void)(f))
#define WdfTimerCreate(c, a, t) ((void)(c), (void)(a), (void)(t), STATUS_SUCCESS)
#define WdfDeviceWdmGetDeviceObject(d) ((void)(d), (PVOID)0)
typedef struct { int unused; } WDF_DRIVER_CONFIG;
#define WDF_DRIVER_CONFIG_INIT(c, f) ((void)(c), (void)(f))
#define WdfDriverCreate(o, r, a, c, d) ((void)(o), (void)(r), (void)(c), STATUS_SUCCESS)
#define WdfRegistryQueryULong(k, n, v) ((void)(k), (void)(n), *(v) = 0, STATUS_NOT_FOUND)
#define WdfDeviceOpenRegistryKey(d, t, m, a, k) ((void)(d), (void)(k), STATUS_NOT_FOUND)
#define WdfRegistryClose(k) ((void)(k))

/* rk_dsd_km.h: not this time */
#define RK_DSD_KM_H
typedef struct { int unused; } RK_DSD;
#define RkDsdRead(d, s) ((void)(d), (void)(s), STATUS_NOT_FOUND)
#define RkDsdGetBool(s, n) ((void)(s), (void)(n), FALSE)
#define RkDsdGetU32(s, n, v) ((void)(s), (void)(n), (void)(v), FALSE)
#define RkDsdFree(s) ((void)(s))
#endif
