/* SPDX-License-Identifier: GPL-2.0-only */
/* See ntddk.h. A WDF object is a pointer to a struct obj. */
#pragma once
typedef struct obj { void *ctx; struct obj *parent; } *WDFOBJECT;
typedef WDFOBJECT WDFDEVICE, WDFDRIVER, WDFQUEUE, WDFREQUEST, WDFINTERRUPT, WDFSPINLOCK, WDFDMAENABLER,
    WDFCOMMONBUFFER, WDFDPC, WDFTIMER, WDFWORKITEM, WDFKEY, WDFCMRESLIST;
typedef struct { int x; } WDFDEVICE_INIT, *PWDFDEVICE_INIT;
typedef enum { WdfPowerDeviceD0 = 1, WdfPowerDeviceD3 = 4, WdfPowerDeviceD3Final } WDF_POWER_DEVICE_STATE;

typedef NTSTATUS DRIVER_INITIALIZE(PDRIVER_OBJECT, PUNICODE_STRING);
typedef NTSTATUS EVT_WDF_DRIVER_DEVICE_ADD(WDFDRIVER, PWDFDEVICE_INIT);
typedef NTSTATUS EVT_WDF_DEVICE_PREPARE_HARDWARE(WDFDEVICE, WDFCMRESLIST, WDFCMRESLIST);
typedef NTSTATUS EVT_WDF_DEVICE_RELEASE_HARDWARE(WDFDEVICE, WDFCMRESLIST);
typedef NTSTATUS EVT_WDF_DEVICE_D0_ENTRY(WDFDEVICE, WDF_POWER_DEVICE_STATE);
typedef EVT_WDF_DEVICE_D0_ENTRY EVT_WDF_DEVICE_D0_EXIT, EVT_WDF_DEVICE_D0_ENTRY_POST_INTERRUPTS_ENABLED;
typedef BOOLEAN EVT_WDF_INTERRUPT_ISR(WDFINTERRUPT, ULONG);
typedef VOID EVT_WDF_INTERRUPT_DPC(WDFINTERRUPT, WDFOBJECT);
typedef NTSTATUS EVT_WDF_INTERRUPT_ENABLE(WDFINTERRUPT, WDFDEVICE);
typedef EVT_WDF_INTERRUPT_ENABLE EVT_WDF_INTERRUPT_DISABLE;
typedef VOID EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL(WDFQUEUE, WDFREQUEST, size_t, size_t, ULONG);
typedef VOID EVT_WDF_IO_QUEUE_IO_DEFAULT(WDFQUEUE, WDFREQUEST);
typedef VOID EVT_WDF_IO_QUEUE_IO_CANCELED_ON_QUEUE(WDFQUEUE, WDFREQUEST);
typedef VOID EVT_WDF_REQUEST_CANCEL(WDFREQUEST);
typedef VOID EVT_WDF_DPC(WDFDPC);
typedef VOID EVT_WDF_TIMER(WDFTIMER);
typedef VOID EVT_WDF_WORKITEM(WDFWORKITEM);

typedef struct { ULONG DriverPoolTag; } WDF_DRIVER_CONFIG;
typedef struct { void *EvtDevicePrepareHardware, *EvtDeviceReleaseHardware, *EvtDeviceD0Entry, *EvtDeviceD0Exit,
    *EvtDeviceD0EntryPostInterruptsEnabled; } WDF_PNPPOWER_EVENT_CALLBACKS;
typedef struct { WDFOBJECT ParentObject; } WDF_OBJECT_ATTRIBUTES;
typedef struct { void *EvtIoDeviceControl, *EvtIoDefault, *EvtIoCanceledOnQueue; } WDF_IO_QUEUE_CONFIG;
typedef struct { int x; void *EvtInterruptEnable, *EvtInterruptDisable; } WDF_INTERRUPT_CONFIG;
typedef struct { int x; } WDF_DPC_CONFIG, WDF_TIMER_CONFIG, WDF_WORKITEM_CONFIG,
    WDF_DMA_ENABLER_CONFIG;
typedef struct { int Type; struct { struct { PVOID Arg1; } Others; } Parameters; } WDF_REQUEST_PARAMETERS;
enum { WdfRequestTypeDeviceControlInternal = 15 };
enum { CmResourceTypeMemory = 3 };
typedef struct { UCHAR Type; struct { struct { PHYSICAL_ADDRESS Start; ULONG Length; } Memory; } u; }
    CM_PARTIAL_RESOURCE_DESCRIPTOR, *PCM_PARTIAL_RESOURCE_DESCRIPTOR;

#define WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(t, n) static inline t *n(WDFOBJECT o) { return (t *)o->ctx; }
#define WDF_NO_OBJECT_ATTRIBUTES NULL
#define WDF_NO_HANDLE NULL
#define WDF_REL_TIMEOUT_IN_MS(x) (-(LONGLONG)(x) * 10000)
#define WDF_DRIVER_CONFIG_INIT(c, f) ((void)(f), (c)->DriverPoolTag = 0)
#define WDF_PNPPOWER_EVENT_CALLBACKS_INIT(c) memset((c), 0, sizeof(*(c)))
#define WDF_OBJECT_ATTRIBUTES_INIT(a) memset((a), 0, sizeof(*(a)))
#define WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(a, t) memset((a), 0, sizeof(*(a)))
#define WDF_INTERRUPT_CONFIG_INIT(c, i, d) ((void)(i), (void)(d), (c)->x = 0)
#define WDF_DPC_CONFIG_INIT(c, f) ((void)(f), (c)->x = 0)
#define WDF_TIMER_CONFIG_INIT(c, f) ((void)(f), (c)->x = 0)
#define WDF_TIMER_CONFIG_INIT_PERIODIC(c, f, p) ((void)(f), (c)->x = 0)
#define WDF_WORKITEM_CONFIG_INIT(c, f) ((void)(f), (c)->x = 0)
#define WDF_DMA_ENABLER_CONFIG_INIT(c, p, n) ((c)->x = 0)
#define WDF_IO_QUEUE_CONFIG_INIT(c, d) memset((c), 0, sizeof(*(c)))
#define WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(c, d) memset((c), 0, sizeof(*(c)))
#define WDF_REQUEST_PARAMETERS_INIT(p) memset((p), 0, sizeof(*(p)))
/* DriverEntry and EvtDeviceAdd are compiled, not run */
#define WdfDriverCreate(...) STATUS_UNSUCCESSFUL
#define WdfDeviceInitSetPnpPowerEventCallbacks(i, c) ((void)(c))
#define WdfDeviceCreate(i, a, d) (*(d) = NULL, STATUS_UNSUCCESSFUL)
#define WdfSpinLockCreate(a, l) (*(l) = NULL, STATUS_UNSUCCESSFUL)
#define WdfInterruptCreate(d, c, a, i) (*(i) = NULL, STATUS_UNSUCCESSFUL)
#define WdfDpcCreate(c, a, d) (*(d) = NULL, STATUS_UNSUCCESSFUL)
#define WdfTimerCreate(c, a, t) (*(t) = NULL, STATUS_UNSUCCESSFUL)
#define WdfWorkItemCreate(c, a, w) (*(w) = NULL, STATUS_UNSUCCESSFUL)
#define WdfIoQueueCreate(d, c, a, q) ((void)(c), STATUS_UNSUCCESSFUL)
#define WdfDmaEnablerCreate(d, c, a, e) (*(e) = NULL, STATUS_SUCCESS)
#define WdfWorkItemEnqueue(w) ((void)(w))
#define WdfWorkItemGetParentObject(w) ((w)->parent)
#define WdfTimerGetParentObject(t) ((t)->parent)
#define WdfDpcGetParentObject(d) ((d)->parent)
#define WdfInterruptGetDevice(i) ((i)->parent)
#define WdfIoQueueGetDevice(q) ((q)->parent)
#define WdfInterruptAcquireLock(i) ((void)(i))
#define WdfInterruptReleaseLock(i) ((void)(i))
#define WdfInterruptQueueDpcForIsr(i) ((void)(i))
#define WdfDpcEnqueue(d) ((void)(d))
#define WdfCmResourceListGetCount(l) ((ULONG)((l) != NULL))
#define WdfCmResourceListGetDescriptor(l, i) ((PCM_PARTIAL_RESOURCE_DESCRIPTOR)(l)->ctx)
#define WdfCommonBufferGetAlignedVirtualAddress(b) testDma
#define WdfGetDriver() NULL
#define KEY_READ 1
#define KEY_SET_VALUE 2
#define PLUGPLAY_REGKEY_DEVICE 1
#define WdfDriverOpenParametersRegistryKey(d, a, o, k) (*(k) = NULL, STATUS_UNSUCCESSFUL)
#define WdfDeviceOpenRegistryKey(d, t, a, o, k) (*(k) = NULL, STATUS_UNSUCCESSFUL)
#define WdfRegistryQueryULong(k, n, v) ((void)(k), (void)(n), (void)(v), STATUS_UNSUCCESSFUL)
#define WdfRegistryAssignULong(k, n, v) ((void)(n), 0)
#define WdfRegistryAssignValue(k, n, t, l, v) ((void)(n), 0)
#define WdfRegistryClose(k) ((void)(k))
#define WdfRegistryWdmGetHandle(k) ((HANDLE)(k))

extern PUCHAR testDma;
void WdfSpinLockAcquire(WDFSPINLOCK l);
void WdfSpinLockRelease(WDFSPINLOCK l);
BOOLEAN WdfTimerStart(WDFTIMER t, LONGLONG due);
BOOLEAN WdfTimerStop(WDFTIMER t, BOOLEAN wait);
NTSTATUS WdfCommonBufferCreate(WDFDMAENABLER e, size_t n, WDF_OBJECT_ATTRIBUTES *a, WDFCOMMONBUFFER *b);
PHYSICAL_ADDRESS WdfCommonBufferGetAlignedLogicalAddress(WDFCOMMONBUFFER b);
void WdfRequestGetParameters(WDFREQUEST r, WDF_REQUEST_PARAMETERS *p);
void WdfRequestComplete(WDFREQUEST r, NTSTATUS s);
NTSTATUS WdfRequestMarkCancelableEx(WDFREQUEST r, EVT_WDF_REQUEST_CANCEL *f);
NTSTATUS WdfRequestUnmarkCancelable(WDFREQUEST r);
WDFQUEUE WdfRequestGetIoQueue(WDFREQUEST r);
