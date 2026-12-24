/*
 * driver.c - Rockchip PWMv4 (RK3576) channel as a Windows PWM controller
 *
 * A KMDF function driver for ACPI\RKCP3007.  The firmware describes one
 * device per PWM channel (one 4 KiB register block, no interrupt), has
 * already muxed the pin and enabled the clocks, and gives the counter clock
 * in _DSD "clock-frequency".  Each device is one PWM controller with one pin
 * (pin 0) and implements the DDI in the WDK's shared/pwm.h:
 * GUID_DEVINTERFACE_PWM_CONTROLLER and the ten IOCTL_PWM_*.
 *
 * Opening the interface with no file name is the controller; opening
 * "<interface>\0" is the pin, exclusive.  Pin IOCTLs need the pin handle.
 * The output stops when the pin handle closes and on D0Exit.
 *
 * Register order follows Rk3576PwmLib.c (edk2-rk3576): PERIOD, DUTY, OFFSET,
 * CTRL, then ENABLE.CTRL_UPDATE_EN, then ENABLE.{CLK_EN,EN}.
 *
 * STATE: skeleton.  NOT COMPILED WITH THE WDK, never run on a board.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */
#include "rk3xpwm.h"
#include <initguid.h>
#include <pwm.h>

DRIVER_INITIALIZE DriverEntry;
EVT_WDF_DRIVER_DEVICE_ADD RkPwmEvtDeviceAdd;
EVT_WDF_DEVICE_PREPARE_HARDWARE RkPwmEvtPrepareHardware;
EVT_WDF_DEVICE_RELEASE_HARDWARE RkPwmEvtReleaseHardware;
EVT_WDF_DEVICE_D0_ENTRY RkPwmEvtD0Entry;
EVT_WDF_DEVICE_D0_EXIT RkPwmEvtD0Exit;
EVT_WDF_DEVICE_FILE_CREATE RkPwmEvtFileCreate;
EVT_WDF_FILE_CLOSE RkPwmEvtFileClose;
EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL RkPwmEvtIoDeviceControl;

static VOID
Wr(_In_ PRKPWM_CONTEXT ctx, _In_ ULONG off, _In_ ULONG v)
{
    WRITE_REGISTER_ULONG((PULONG)(ctx->Regs + off), v);
}

static VOID
RkPwmStopLocked(_In_ PRKPWM_CONTEXT ctx)
{
    if (ctx->Regs != NULL) {
        Wr(ctx, RKPWM_ENABLE, RKPWM_HIWORD(RKPWM_ENABLE_EN, 0));
    }
    ctx->Started = FALSE;
}

/* Program period, duty and polarity, commit, and enable if Started. */
static VOID
RkPwmApplyLocked(_In_ PRKPWM_CONTEXT ctx)
{
    ULONG ctrl = RKPWM_CTRL_CONTINUOUS;

    /* To check on a board: that these two bits give active high / active low. */
    ctrl |= ctx->ActiveLow ? RKPWM_CTRL_INACTIVE_POS : RKPWM_CTRL_DUTY_POS;

    ctx->DutyCycles = RkPwmPercentToDuty(ctx->PeriodCycles, ctx->Percentage);
    Wr(ctx, RKPWM_CLK_CTRL, RKPWM_HIWORD(RKPWM_CLK_CTRL_WRITABLE, 0));
    Wr(ctx, RKPWM_PERIOD, ctx->PeriodCycles);
    Wr(ctx, RKPWM_DUTY, ctx->DutyCycles);
    Wr(ctx, RKPWM_OFFSET, 0);
    Wr(ctx, RKPWM_CTRL, RKPWM_HIWORD(RKPWM_CTRL_WRITABLE, ctrl));
    Wr(ctx, RKPWM_ENABLE, RKPWM_HIWORD(RKPWM_ENABLE_CTRL_UPDATE, RKPWM_ENABLE_CTRL_UPDATE));
    if (ctx->Started) {
        Wr(ctx, RKPWM_ENABLE,
           RKPWM_HIWORD(RKPWM_ENABLE_CLK_EN | RKPWM_ENABLE_EN,
                        RKPWM_ENABLE_CLK_EN | RKPWM_ENABLE_EN));
    }
}

NTSTATUS
RkPwmEvtPrepareHardware(_In_ WDFDEVICE Device, _In_ WDFCMRESLIST Raw, _In_ WDFCMRESLIST Translated)
{
    PRKPWM_CONTEXT ctx = RkPwmGetContext(Device);
    ULONG i, version;

    UNREFERENCED_PARAMETER(Raw);
    for (i = 0; i < WdfCmResourceListGetCount(Translated); i++) {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR d = WdfCmResourceListGetDescriptor(Translated, i);
        if (d->Type == CmResourceTypeMemory && ctx->Regs == NULL) {
            ctx->RegsLength = d->u.Memory.Length;
            ctx->Regs = MmMapIoSpaceEx(d->u.Memory.Start, ctx->RegsLength,
                                       PAGE_READWRITE | PAGE_NOCACHE);
        }
    }
    if (ctx->Regs == NULL || ctx->RegsLength < RKPWM_OFFSET + 4) {
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }
    version = READ_REGISTER_ULONG((PULONG)(ctx->Regs + RKPWM_VERSION));
    if (RKPWM_VERSION_MAJOR(version) != 0x04) {
        return STATUS_NOT_SUPPORTED;    /* not a PWMv4 block, or its pclk is off */
    }
    (void)RkPwmReadConfig(ctx);
    if (ctx->PeriodCycles == 0) {
        ctx->PeriodCycles = RkPwmPsToCycles(ctx->ClockHz, 1000000000ULL);   /* 1 kHz */
    }
    return STATUS_SUCCESS;
}

NTSTATUS
RkPwmEvtReleaseHardware(_In_ WDFDEVICE Device, _In_ WDFCMRESLIST Translated)
{
    PRKPWM_CONTEXT ctx = RkPwmGetContext(Device);

    UNREFERENCED_PARAMETER(Translated);
    if (ctx->Regs != NULL) {
        MmUnmapIoSpace(ctx->Regs, ctx->RegsLength);
        ctx->Regs = NULL;
    }
    return STATUS_SUCCESS;
}

NTSTATUS
RkPwmEvtD0Entry(_In_ WDFDEVICE Device, _In_ WDF_POWER_DEVICE_STATE Previous)
{
    UNREFERENCED_PARAMETER(Device);
    UNREFERENCED_PARAMETER(Previous);
    /* Output stays as the firmware left it until a pin handle starts it. */
    return STATUS_SUCCESS;
}

NTSTATUS
RkPwmEvtD0Exit(_In_ WDFDEVICE Device, _In_ WDF_POWER_DEVICE_STATE Target)
{
    PRKPWM_CONTEXT ctx = RkPwmGetContext(Device);

    UNREFERENCED_PARAMETER(Target);
    WdfWaitLockAcquire(ctx->Lock, NULL);
    RkPwmStopLocked(ctx);
    WdfWaitLockRelease(ctx->Lock);
    return STATUS_SUCCESS;
}

VOID
RkPwmEvtFileCreate(_In_ WDFDEVICE Device, _In_ WDFREQUEST Request, _In_ WDFFILEOBJECT FileObject)
{
    PRKPWM_CONTEXT ctx = RkPwmGetContext(Device);
    PRKPWM_FILE file = RkPwmGetFile(FileObject);
    PUNICODE_STRING name = WdfFileObjectGetFileName(FileObject);
    NTSTATUS status = STATUS_SUCCESS;
    USHORT chars = (name != NULL) ? name->Length / sizeof(WCHAR) : 0;

    file->IsPin = FALSE;
    if (chars == 0) {
        /* The controller. */
    } else if (chars == 2 && name->Buffer[0] == L'\\' && name->Buffer[1] == L'0') {
        /* Pin 0, the only one.  To check: the name format against Microsoft's sample. */
        WdfWaitLockAcquire(ctx->Lock, NULL);
        if (ctx->PinOpen) {
            status = STATUS_SHARING_VIOLATION;
        } else {
            ctx->PinOpen = TRUE;
            file->IsPin = TRUE;
        }
        WdfWaitLockRelease(ctx->Lock);
    } else {
        status = STATUS_NO_SUCH_FILE;
    }
    WdfRequestComplete(Request, status);
}

VOID
RkPwmEvtFileClose(_In_ WDFFILEOBJECT FileObject)
{
    PRKPWM_CONTEXT ctx = RkPwmGetContext(WdfFileObjectGetDevice(FileObject));

    if (RkPwmGetFile(FileObject)->IsPin) {
        WdfWaitLockAcquire(ctx->Lock, NULL);
        RkPwmStopLocked(ctx);
        ctx->PinOpen = FALSE;
        WdfWaitLockRelease(ctx->Lock);
    }
}

#define IN_BUF(type, p)  WdfRequestRetrieveInputBuffer(Request, sizeof(type), (PVOID *)&(p), NULL)
#define OUT_BUF(type, p) WdfRequestRetrieveOutputBuffer(Request, sizeof(type), (PVOID *)&(p), NULL)

VOID
RkPwmEvtIoDeviceControl(_In_ WDFQUEUE Queue, _In_ WDFREQUEST Request, _In_ size_t OutLen,
                        _In_ size_t InLen, _In_ ULONG Code)
{
    PRKPWM_CONTEXT ctx = RkPwmGetContext(WdfIoQueueGetDevice(Queue));
    BOOLEAN isPin = RkPwmGetFile(WdfRequestGetFileObject(Request))->IsPin;
    NTSTATUS status = STATUS_SUCCESS;
    ULONG_PTR info = 0;

    UNREFERENCED_PARAMETER(OutLen);
    UNREFERENCED_PARAMETER(InLen);

    /* Pin requests only on the pin handle; controller requests on either. */
    switch (Code) {
    case IOCTL_PWM_PIN_GET_ACTIVE_DUTY_CYCLE_PERCENTAGE:
    case IOCTL_PWM_PIN_SET_ACTIVE_DUTY_CYCLE_PERCENTAGE:
    case IOCTL_PWM_PIN_GET_POLARITY:
    case IOCTL_PWM_PIN_SET_POLARITY:
    case IOCTL_PWM_PIN_START:
    case IOCTL_PWM_PIN_STOP:
    case IOCTL_PWM_PIN_IS_STARTED:
        if (!isPin) {
            WdfRequestComplete(Request, STATUS_INVALID_DEVICE_REQUEST);
            return;
        }
        break;
    default:
        break;
    }

    WdfWaitLockAcquire(ctx->Lock, NULL);
    switch (Code) {
    case IOCTL_PWM_CONTROLLER_GET_INFO: {
        PWM_CONTROLLER_INFO *o;
        status = OUT_BUF(PWM_CONTROLLER_INFO, o);
        if (NT_SUCCESS(status)) {
            o->Size = sizeof(*o);
            o->PinCount = 1;
            o->MinimumPeriod = RkPwmMinPeriodPs(ctx->ClockHz);
            o->MaximumPeriod = RkPwmMaxPeriodPs(ctx->ClockHz);
            info = sizeof(*o);
        }
        break;
    }
    case IOCTL_PWM_CONTROLLER_GET_ACTUAL_PERIOD: {
        PWM_CONTROLLER_GET_ACTUAL_PERIOD_OUTPUT *o;
        status = OUT_BUF(PWM_CONTROLLER_GET_ACTUAL_PERIOD_OUTPUT, o);
        if (NT_SUCCESS(status)) {
            o->ActualPeriod = RkPwmCyclesToPs(ctx->ClockHz, ctx->PeriodCycles);
            info = sizeof(*o);
        }
        break;
    }
    case IOCTL_PWM_CONTROLLER_SET_DESIRED_PERIOD: {
        PWM_CONTROLLER_SET_DESIRED_PERIOD_INPUT *in;
        PWM_CONTROLLER_SET_DESIRED_PERIOD_OUTPUT *o;
        status = IN_BUF(PWM_CONTROLLER_SET_DESIRED_PERIOD_INPUT, in);
        if (NT_SUCCESS(status)) {
            status = OUT_BUF(PWM_CONTROLLER_SET_DESIRED_PERIOD_OUTPUT, o);
        }
        if (NT_SUCCESS(status)) {
            ULONGLONG want = in->DesiredPeriod;     /* METHOD_BUFFERED: in and o alias */
            if (want < RkPwmMinPeriodPs(ctx->ClockHz) || want > RkPwmMaxPeriodPs(ctx->ClockHz)) {
                status = STATUS_INVALID_PARAMETER;
                break;
            }
            ctx->PeriodCycles = RkPwmPsToCycles(ctx->ClockHz, want);
            RkPwmApplyLocked(ctx);
            o->ActualPeriod = RkPwmCyclesToPs(ctx->ClockHz, ctx->PeriodCycles);
            info = sizeof(*o);
        }
        break;
    }
    case IOCTL_PWM_PIN_GET_ACTIVE_DUTY_CYCLE_PERCENTAGE: {
        PWM_PIN_GET_ACTIVE_DUTY_CYCLE_PERCENTAGE_OUTPUT *o;
        status = OUT_BUF(PWM_PIN_GET_ACTIVE_DUTY_CYCLE_PERCENTAGE_OUTPUT, o);
        if (NT_SUCCESS(status)) {
            o->Percentage = ctx->Percentage;
            info = sizeof(*o);
        }
        break;
    }
    case IOCTL_PWM_PIN_SET_ACTIVE_DUTY_CYCLE_PERCENTAGE: {
        PWM_PIN_SET_ACTIVE_DUTY_CYCLE_PERCENTAGE_INPUT *in;
        status = IN_BUF(PWM_PIN_SET_ACTIVE_DUTY_CYCLE_PERCENTAGE_INPUT, in);
        if (NT_SUCCESS(status)) {
            ctx->Percentage = in->Percentage;
            RkPwmApplyLocked(ctx);
        }
        break;
    }
    case IOCTL_PWM_PIN_GET_POLARITY: {
        PWM_PIN_GET_POLARITY_OUTPUT *o;
        status = OUT_BUF(PWM_PIN_GET_POLARITY_OUTPUT, o);
        if (NT_SUCCESS(status)) {
            o->Polarity = ctx->ActiveLow ? PWM_ACTIVE_LOW : PWM_ACTIVE_HIGH;
            info = sizeof(*o);
        }
        break;
    }
    case IOCTL_PWM_PIN_SET_POLARITY: {
        PWM_PIN_SET_POLARITY_INPUT *in;
        status = IN_BUF(PWM_PIN_SET_POLARITY_INPUT, in);
        if (NT_SUCCESS(status)) {
            if (in->Polarity != PWM_ACTIVE_HIGH && in->Polarity != PWM_ACTIVE_LOW) {
                status = STATUS_INVALID_PARAMETER;
            } else if (ctx->Started && (in->Polarity == PWM_ACTIVE_LOW) != ctx->ActiveLow) {
                status = STATUS_INVALID_DEVICE_STATE;   /* to check: the DDI's rule */
            } else {
                ctx->ActiveLow = (in->Polarity == PWM_ACTIVE_LOW);
                RkPwmApplyLocked(ctx);
            }
        }
        break;
    }
    case IOCTL_PWM_PIN_START:
        ctx->Started = TRUE;
        RkPwmApplyLocked(ctx);
        break;
    case IOCTL_PWM_PIN_STOP:
        RkPwmStopLocked(ctx);
        break;
    case IOCTL_PWM_PIN_IS_STARTED: {
        PWM_PIN_IS_STARTED_OUTPUT *o;
        status = OUT_BUF(PWM_PIN_IS_STARTED_OUTPUT, o);
        if (NT_SUCCESS(status)) {
            o->IsStarted = ctx->Started;
            info = sizeof(*o);
        }
        break;
    }
    default:
        status = STATUS_INVALID_DEVICE_REQUEST;
        break;
    }
    WdfWaitLockRelease(ctx->Lock);
    WdfRequestCompleteWithInformation(Request, status, info);
}

NTSTATUS
RkPwmEvtDeviceAdd(_In_ WDFDRIVER Driver, _Inout_ PWDFDEVICE_INIT Init)
{
    WDF_PNPPOWER_EVENT_CALLBACKS pnp;
    WDF_FILEOBJECT_CONFIG fileCfg;
    WDF_OBJECT_ATTRIBUTES attr;
    WDF_IO_QUEUE_CONFIG qCfg;
    WDFDEVICE device;
    PRKPWM_CONTEXT ctx;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(Driver);

    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnp);
    pnp.EvtDevicePrepareHardware = RkPwmEvtPrepareHardware;
    pnp.EvtDeviceReleaseHardware = RkPwmEvtReleaseHardware;
    pnp.EvtDeviceD0Entry = RkPwmEvtD0Entry;
    pnp.EvtDeviceD0Exit = RkPwmEvtD0Exit;
    WdfDeviceInitSetPnpPowerEventCallbacks(Init, &pnp);

    WDF_FILEOBJECT_CONFIG_INIT(&fileCfg, RkPwmEvtFileCreate, RkPwmEvtFileClose, WDF_NO_EVENT_CALLBACK);
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attr, RKPWM_FILE);
    WdfDeviceInitSetFileObjectConfig(Init, &fileCfg, &attr);

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attr, RKPWM_CONTEXT);
    status = WdfDeviceCreate(&Init, &attr, &device);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    ctx = RkPwmGetContext(device);
    ctx->Device = device;

    WDF_OBJECT_ATTRIBUTES_INIT(&attr);
    attr.ParentObject = device;
    status = WdfWaitLockCreate(&attr, &ctx->Lock);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    /* Sequential and power managed: no request reaches the registers outside D0. */
    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&qCfg, WdfIoQueueDispatchSequential);
    qCfg.EvtIoDeviceControl = RkPwmEvtIoDeviceControl;
    status = WdfIoQueueCreate(device, &qCfg, WDF_NO_OBJECT_ATTRIBUTES, WDF_NO_HANDLE);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    /*
     * To do: the interface properties Windows.Devices.Pwm may want (friendly
     * name from ctx->Name, restricted flag).  pwm.h names none, so none is set.
     */
    return WdfDeviceCreateDeviceInterface(device, &GUID_DEVINTERFACE_PWM_CONTROLLER, NULL);
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    WDF_DRIVER_CONFIG cfg;

    WDF_DRIVER_CONFIG_INIT(&cfg, RkPwmEvtDeviceAdd);
    return WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &cfg, WDF_NO_HANDLE);
}
