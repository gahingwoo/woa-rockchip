/*
 * driver.c - rktsadc: a Windows temperature sensor for one TSADC channel
 *
 * A KMDF function driver for ACPI\RKCP0E50, one device per TSADC channel
 * that the firmware ties to an ACPI thermal zone. Same driver on the
 * RK3576 and the RK3588: it does not touch the TSADC. The temperature
 * comes from the device's own AML method RTMP, which returns what the
 * zone's _TMP returns (Thermal.asl: data register, the mainline
 * rockchip_thermal.c code table, the RK3576 OTP trim, and TBAD while the
 * TSADC is not running). One conversion, in one place, already used by
 * the zones and the fan trip points.
 *
 * The model is Microsoft Learn, "Thermal management in Windows", section
 * "Temperature sensor" (implementation 1): the zone names this device in
 * its Microsoft thermal extensions _DSM (UUID 14d399cd-..., function 2)
 * and depends on it with _DEP; the ACPI driver then sends
 * IOCTL_THERMAL_READ_TEMPERATURE here instead of evaluating _TMP, keeps
 * one request waiting with the zone's next trip points as Low/High, and
 * may send one with Timeout 0 to read now. A waiting request completes
 * when the temperature leaves [Low, High] or its Timeout runs out
 * (-1: never). Microsoft's simsensor sample (Windows-driver-samples,
 * thermal/simsensor) shows the same contract with a simulated sensor.
 *
 * The TSADC here has no interrupt wired up by the firmware (auto mode,
 * TSHUT to the CRU only), so the driver reads the sensor every
 * PollIntervalMs (default 1000 ms) while a request waits, and not at all
 * when none does. A wrong reading must not look cool: when RTMP cannot be
 * evaluated or returns nonsense the driver reports 100.0 C, the value the
 * firmware's zones use for an untrusted reading (below _CRT, so it never
 * shuts the machine down, but enough to run a fan).
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include <ntddk.h>
#include <wdf.h>
#include <poclass.h>
#include <acpiioct.h>

#include "tsadc_logic.h"

#define TS_LOG(fmt, ...) \
    DbgPrintEx(DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL, "rktsadc: " fmt "\n", __VA_ARGS__)

/* "RTMP", as the ACPI driver wants a method name: first letter lowest */
#define TS_METHOD_RTMP  ((ULONG)'PMTR')

typedef struct _TS_CONTEXT {
    WDFDEVICE   Device;
    WDFQUEUE    Pending;        /* manual: requests waiting for a trip or a timeout */
    WDFTIMER    Timer;
    WDFWAITLOCK Lock;           /* the scan, Suspended, Temperature */
    BOOLEAN     Suspended;      /* between self-managed I/O suspend and restart */
    ULONG       PollMs;
    ULONG       Temperature;    /* last reading, tenths of a kelvin */
    ULONG       Reads;
    ULONG       ReadErrors;
    BOOLEAN     ErrorLogged;
} TS_CONTEXT, *PTS_CONTEXT;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(TS_CONTEXT, TsGetContext)

typedef struct _TS_REQUEST {
    ULONG    Low;
    ULONG    High;
    LONGLONG Deadline;          /* system time, or TS_NO_DEADLINE */
} TS_REQUEST, *PTS_REQUEST;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(TS_REQUEST, TsGetRequest)

DRIVER_INITIALIZE DriverEntry;
EVT_WDF_DRIVER_DEVICE_ADD TsEvtDeviceAdd;
EVT_WDF_DEVICE_SELF_MANAGED_IO_INIT TsEvtSelfManagedIoInit;
EVT_WDF_DEVICE_SELF_MANAGED_IO_RESTART TsEvtSelfManagedIoRestart;
EVT_WDF_DEVICE_SELF_MANAGED_IO_SUSPEND TsEvtSelfManagedIoSuspend;
EVT_WDF_DEVICE_SELF_MANAGED_IO_CLEANUP TsEvtSelfManagedIoCleanup;
EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL TsEvtIoDeviceControl;
EVT_WDF_IO_QUEUE_IO_INTERNAL_DEVICE_CONTROL TsEvtIoInternalDeviceControl;
EVT_WDF_TIMER TsEvtTimer;

static LONGLONG TsNow(VOID)
{
    LARGE_INTEGER t;

    KeQuerySystemTime(&t);
    return t.QuadPart;
}

/*
 * Evaluate RTMP on this device. Tenths of a kelvin, or TS_TEMP_UNTRUSTED
 * when the method is missing, fails or returns something that is not a
 * temperature.
 */
_IRQL_requires_(PASSIVE_LEVEL)
static
ULONG
TsReadLocked(
    _In_ PTS_CONTEXT Ctx
    )
{
    ACPI_EVAL_INPUT_BUFFER in;
    union {
        ACPI_EVAL_OUTPUT_BUFFER Buffer;
        UCHAR Bytes[sizeof(ACPI_EVAL_OUTPUT_BUFFER) + 16];
    } out;
    WDF_MEMORY_DESCRIPTOR inDesc, outDesc;
    ULONG_PTR returned = 0;
    ULONGLONG value = 0;
    NTSTATUS status;

    RtlZeroMemory(&in, sizeof(in));
    RtlZeroMemory(&out, sizeof(out));
    in.Signature = ACPI_EVAL_INPUT_BUFFER_SIGNATURE;
    in.MethodNameAsUlong = TS_METHOD_RTMP;

    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&inDesc, &in, (ULONG)sizeof(in));
    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&outDesc, &out, (ULONG)sizeof(out));
    status = WdfIoTargetSendInternalIoctlSynchronously(WdfDeviceGetIoTarget(Ctx->Device), NULL,
                                                       IOCTL_ACPI_EVAL_METHOD, &inDesc, &outDesc,
                                                       NULL, &returned);
    Ctx->Reads++;

    if (NT_SUCCESS(status) &&
        (out.Buffer.Signature != ACPI_EVAL_OUTPUT_BUFFER_SIGNATURE ||
         out.Buffer.Count < 1 ||
         out.Buffer.Argument[0].Type != ACPI_METHOD_ARGUMENT_INTEGER ||
         out.Buffer.Argument[0].DataLength == 0 ||
         out.Buffer.Argument[0].DataLength > sizeof(value))) {
        status = STATUS_ACPI_INVALID_DATA;
    }
    if (NT_SUCCESS(status)) {
        RtlCopyMemory(&value, out.Buffer.Argument[0].Data, out.Buffer.Argument[0].DataLength);
        if (!ts_temperature_plausible(value)) {
            status = STATUS_ACPI_INVALID_DATA;
        }
    }

    if (!NT_SUCCESS(status)) {
        Ctx->ReadErrors++;
        if (!Ctx->ErrorLogged) {
            Ctx->ErrorLogged = TRUE;
            TS_LOG("RTMP failed (0x%08X, value %I64u); reporting %u until it works",
                   status, value, TS_TEMP_UNTRUSTED);
        }
        return TS_TEMP_UNTRUSTED;
    }

    return (ULONG)value;
}

/* Complete one request with the temperature, or with an error when its
 * output buffer cannot hold it. */
static
VOID
TsComplete(
    _In_ WDFREQUEST Request,
    _In_ ULONG Temperature
    )
{
    PULONG buf = NULL;
    size_t len;
    NTSTATUS status;

    status = WdfRequestRetrieveOutputBuffer(Request, sizeof(ULONG), (PVOID *)&buf, &len);
    if (NT_SUCCESS(status)) {
        *buf = Temperature;
        WdfRequestCompleteWithInformation(Request, STATUS_SUCCESS, sizeof(ULONG));
    } else {
        WdfRequestComplete(Request, status);
    }
}

/*
 * Read the sensor, complete every waiting request that is done, and arm
 * the timer for the next read if any is left. Called with Ctx->Lock held.
 */
_IRQL_requires_(PASSIVE_LEVEL)
static
VOID
TsScanLocked(
    _In_ PTS_CONTEXT Ctx
    )
{
    WDFREQUEST cur = NULL;
    WDFREQUEST prev;
    WDFREQUEST got = NULL;
    LONGLONG now;
    LONGLONG earliest = TS_NO_DEADLINE;
    BOOLEAN waiting = FALSE;
    NTSTATUS status;
    ULONG restarts = 0;

    Ctx->Temperature = TsReadLocked(Ctx);
    now = TsNow();

    /*
     * Walk the manual queue: find the next request before handling the
     * current one, so that taking the current one out does not lose the
     * place. A request cancelled under the walk makes the find fail with
     * STATUS_NOT_FOUND; start over then (already kept ones are simply seen
     * again; the decision is the same).
     */
    status = WdfIoQueueFindRequest(Ctx->Pending, NULL, NULL, NULL, &cur);
    while (NT_SUCCESS(status)) {
        PTS_REQUEST r;

        prev = cur;
        cur = NULL;
        status = WdfIoQueueFindRequest(Ctx->Pending, prev, NULL, NULL, &cur);

        r = TsGetRequest(prev);
        if (ts_request_done(Ctx->Temperature, r->Low, r->High, r->Deadline, now)) {
            if (NT_SUCCESS(WdfIoQueueRetrieveFoundRequest(Ctx->Pending, prev, &got))) {
                TsComplete(got, Ctx->Temperature);
            }
        } else {
            waiting = TRUE;
            if (r->Deadline != TS_NO_DEADLINE && (earliest == TS_NO_DEADLINE || r->Deadline < earliest)) {
                earliest = r->Deadline;
            }
        }
        WdfObjectDereference(prev);

        if (status == STATUS_NOT_FOUND && restarts++ < 16) {
            earliest = TS_NO_DEADLINE;
            waiting = FALSE;
            cur = NULL;
            status = WdfIoQueueFindRequest(Ctx->Pending, NULL, NULL, NULL, &cur);
        }
    }
    if (cur != NULL) {
        WdfObjectDereference(cur);
    }

    /* After 16 restarts something keeps cancelling: poll again anyway. */
    if (restarts > 16) {
        waiting = TRUE;
    }

    if (waiting && !Ctx->Suspended) {
        WdfTimerStart(Ctx->Timer, -ts_next_wait(now, Ctx->PollMs, earliest));
    }
}

VOID
TsEvtTimer(
    _In_ WDFTIMER Timer
    )
{
    PTS_CONTEXT ctx = TsGetContext(WdfTimerGetParentObject(Timer));

    WdfWaitLockAcquire(ctx->Lock, NULL);
    if (!ctx->Suspended) {
        TsScanLocked(ctx);
    }
    WdfWaitLockRelease(ctx->Lock);
}

static
VOID
TsReadTemperature(
    _In_ PTS_CONTEXT Ctx,
    _In_ WDFREQUEST Request
    )
{
    PTHERMAL_WAIT_READ wait = NULL;
    PTS_REQUEST r = NULL;
    WDF_OBJECT_ATTRIBUTES attr;
    size_t len;
    PVOID out = NULL;
    LONGLONG now;
    LONGLONG deadline;
    ULONG low, high;
    NTSTATUS status;

    status = WdfRequestRetrieveInputBuffer(Request, sizeof(THERMAL_WAIT_READ), (PVOID *)&wait, &len);
    if (NT_SUCCESS(status)) {
        status = WdfRequestRetrieveOutputBuffer(Request, sizeof(ULONG), &out, &len);
    }
    if (!NT_SUCCESS(status)) {
        WdfRequestComplete(Request, status);
        return;
    }

    low = wait->LowTemperature;
    high = wait->HighTemperature;

    WdfWaitLockAcquire(Ctx->Lock, NULL);

    now = TsNow();
    deadline = ts_deadline(now, wait->Timeout);
    Ctx->Temperature = TsReadLocked(Ctx);

    if (ts_request_done(Ctx->Temperature, low, high, deadline, now)) {
        TsComplete(Request, Ctx->Temperature);
        WdfWaitLockRelease(Ctx->Lock);
        return;
    }

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attr, TS_REQUEST);
    status = WdfObjectAllocateContext(Request, &attr, (PVOID *)&r);
    if (NT_SUCCESS(status)) {
        r->Low = low;
        r->High = high;
        r->Deadline = deadline;
        status = WdfRequestForwardToIoQueue(Request, Ctx->Pending);
    }
    if (!NT_SUCCESS(status)) {
        WdfWaitLockRelease(Ctx->Lock);
        WdfRequestComplete(Request, status);
        return;
    }

    /* Rescan: arms the timer for the poll or this request's deadline. */
    TsScanLocked(Ctx);
    WdfWaitLockRelease(Ctx->Lock);
}

static
VOID
TsForward(
    _In_ WDFQUEUE Queue,
    _In_ WDFREQUEST Request
    )
{
    WDF_REQUEST_SEND_OPTIONS opts;

    WDF_REQUEST_SEND_OPTIONS_INIT(&opts, WDF_REQUEST_SEND_OPTION_SEND_AND_FORGET);
    WdfRequestFormatRequestUsingCurrentType(Request);
    if (!WdfRequestSend(Request, WdfDeviceGetIoTarget(WdfIoQueueGetDevice(Queue)), &opts)) {
        WdfRequestComplete(Request, WdfRequestGetStatus(Request));
    }
}

VOID
TsEvtIoDeviceControl(
    _In_ WDFQUEUE Queue,
    _In_ WDFREQUEST Request,
    _In_ size_t OutputBufferLength,
    _In_ size_t InputBufferLength,
    _In_ ULONG IoControlCode
    )
{
    UNREFERENCED_PARAMETER(OutputBufferLength);
    UNREFERENCED_PARAMETER(InputBufferLength);

    if (IoControlCode == IOCTL_THERMAL_READ_TEMPERATURE) {
        TsReadTemperature(TsGetContext(WdfIoQueueGetDevice(Queue)), Request);
        return;
    }

    /* Everything else belongs to the ACPI driver below. */
    TsForward(Queue, Request);
}

VOID
TsEvtIoInternalDeviceControl(
    _In_ WDFQUEUE Queue,
    _In_ WDFREQUEST Request,
    _In_ size_t OutputBufferLength,
    _In_ size_t InputBufferLength,
    _In_ ULONG IoControlCode
    )
{
    UNREFERENCED_PARAMETER(OutputBufferLength);
    UNREFERENCED_PARAMETER(InputBufferLength);
    UNREFERENCED_PARAMETER(IoControlCode);

    TsForward(Queue, Request);
}

NTSTATUS
TsEvtSelfManagedIoInit(
    _In_ WDFDEVICE Device
    )
{
    PTS_CONTEXT ctx = TsGetContext(Device);

    WdfWaitLockAcquire(ctx->Lock, NULL);
    ctx->Suspended = FALSE;
    ctx->Temperature = TsReadLocked(ctx);
    TS_LOG("started: %u.%u K, poll %u ms", ctx->Temperature / 10, ctx->Temperature % 10, ctx->PollMs);
    WdfWaitLockRelease(ctx->Lock);
    return STATUS_SUCCESS;
}

NTSTATUS
TsEvtSelfManagedIoRestart(
    _In_ WDFDEVICE Device
    )
{
    PTS_CONTEXT ctx = TsGetContext(Device);

    WdfWaitLockAcquire(ctx->Lock, NULL);
    ctx->Suspended = FALSE;
    TsScanLocked(ctx);
    WdfWaitLockRelease(ctx->Lock);
    return STATUS_SUCCESS;
}

NTSTATUS
TsEvtSelfManagedIoSuspend(
    _In_ WDFDEVICE Device
    )
{
    PTS_CONTEXT ctx = TsGetContext(Device);

    /* No reads while the device is out of D0; waiting requests stay queued
     * (the queue is not power-managed) and are seen again on restart. */
    WdfWaitLockAcquire(ctx->Lock, NULL);
    ctx->Suspended = TRUE;
    WdfWaitLockRelease(ctx->Lock);
    WdfTimerStop(ctx->Timer, TRUE);
    return STATUS_SUCCESS;
}

VOID
TsEvtSelfManagedIoCleanup(
    _In_ WDFDEVICE Device
    )
{
    PTS_CONTEXT ctx = TsGetContext(Device);

    WdfWaitLockAcquire(ctx->Lock, NULL);
    ctx->Suspended = TRUE;
    WdfWaitLockRelease(ctx->Lock);
    WdfTimerStop(ctx->Timer, TRUE);
}

static
ULONG
TsQueryPollMs(
    _In_ WDFDEVICE Device
    )
{
    DECLARE_CONST_UNICODE_STRING(name, L"PollIntervalMs");
    WDFKEY key;
    ULONG value = 0;
    int present = 0;

    if (NT_SUCCESS(WdfDeviceOpenRegistryKey(Device, PLUGPLAY_REGKEY_DEVICE, KEY_READ,
                                            WDF_NO_OBJECT_ATTRIBUTES, &key))) {
        present = NT_SUCCESS(WdfRegistryQueryULong(key, &name, &value));
        WdfRegistryClose(key);
    }
    return ts_poll_interval(present, value);
}

NTSTATUS
TsEvtDeviceAdd(
    _In_ WDFDRIVER Driver,
    _Inout_ PWDFDEVICE_INIT DeviceInit
    )
{
    WDF_PNPPOWER_EVENT_CALLBACKS pnp;
    WDF_OBJECT_ATTRIBUTES attr;
    WDF_IO_QUEUE_CONFIG qcfg;
    WDF_TIMER_CONFIG tcfg;
    WDFDEVICE device;
    WDFQUEUE queue;
    PTS_CONTEXT ctx;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(Driver);

    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnp);
    pnp.EvtDeviceSelfManagedIoInit = TsEvtSelfManagedIoInit;
    pnp.EvtDeviceSelfManagedIoRestart = TsEvtSelfManagedIoRestart;
    pnp.EvtDeviceSelfManagedIoSuspend = TsEvtSelfManagedIoSuspend;
    pnp.EvtDeviceSelfManagedIoCleanup = TsEvtSelfManagedIoCleanup;
    WdfDeviceInitSetPnpPowerEventCallbacks(DeviceInit, &pnp);

    /* Every callback at PASSIVE_LEVEL: the AML evaluation is synchronous. */
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attr, TS_CONTEXT);
    attr.ExecutionLevel = WdfExecutionLevelPassive;
    status = WdfDeviceCreate(&DeviceInit, &attr, &device);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    ctx = TsGetContext(device);
    ctx->Device = device;
    ctx->Temperature = TS_TEMP_UNTRUSTED;
    ctx->Suspended = TRUE;
    ctx->PollMs = TsQueryPollMs(device);

    status = WdfWaitLockCreate(WDF_NO_OBJECT_ATTRIBUTES, &ctx->Lock);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&qcfg, WdfIoQueueDispatchParallel);
    qcfg.EvtIoDeviceControl = TsEvtIoDeviceControl;
    qcfg.EvtIoInternalDeviceControl = TsEvtIoInternalDeviceControl;
    status = WdfIoQueueCreate(device, &qcfg, WDF_NO_OBJECT_ATTRIBUTES, &queue);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    /* Waiting requests. Not power-managed: they wait through a Dx and
     * are rescanned at restart; the framework cancels them at removal. */
    WDF_IO_QUEUE_CONFIG_INIT(&qcfg, WdfIoQueueDispatchManual);
    qcfg.PowerManaged = WdfFalse;
    status = WdfIoQueueCreate(device, &qcfg, WDF_NO_OBJECT_ATTRIBUTES, &ctx->Pending);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    /* One-shot, re-armed by each scan that leaves a request waiting. */
    WDF_TIMER_CONFIG_INIT(&tcfg, TsEvtTimer);
    WDF_OBJECT_ATTRIBUTES_INIT(&attr);
    attr.ParentObject = device;
    attr.ExecutionLevel = WdfExecutionLevelPassive;
    status = WdfTimerCreate(&tcfg, &attr, &ctx->Timer);
    return status;
}

NTSTATUS
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath
    )
{
    WDF_DRIVER_CONFIG config;

    WDF_DRIVER_CONFIG_INIT(&config, TsEvtDeviceAdd);
    return WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &config, WDF_NO_HANDLE);
}
