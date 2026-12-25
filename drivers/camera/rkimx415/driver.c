/*
 * driver.c - step 1 of the IMX415 camera: power the module, read its id
 *
 * A KMDF function driver for ACPI\RKCP0415. _CRS carries
 *   I2cSerialBus  one per address the module may answer on (the TaishanPi
 *                 3M camera answers on 0x1A or 0x37, depending on the module)
 *   GpioIo        reset (XCLR), power-down, supply enable, in this order;
 *                 the later ones may be missing
 * The input clock (37.125 MHz) and its pin are the firmware's job.
 *
 * At start the driver powers the module up, takes the sensor out of
 * standby, reads SENSOR_INFO (0x3F12), prints it, and powers the module
 * down again. Nothing captures yet. \\.\RKIMX415 (rkimx415_ioctl.h) lets
 * tools\camtest repeat the probe with another pin polarity, because the
 * device trees disagree on what level releases reset.
 *
 * The sensor knowledge is in imx415.h, after the Linux driver
 * drivers/media/i2c/imx415.c (GPL-2.0).
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include <ntddk.h>
#include <wdf.h>
#define RESHUB_USE_HELPER_ROUTINES
#include <reshub.h>
#include <spb.h>
#include <gpio.h>

#include "imx415.h"
#include "rkimx415_ioctl.h"

#define CAM_MAX_I2C         2
#define CAM_I2C_TIMEOUT_MS  100
#define CAM_NO_TARGET       0xFFFFFFFFu
/* Reset and power-down low while running, supply enable high. */
#define CAM_DEFAULT_RUN_HIGH    IMX415_RUN_HIGH_POWER

#define CAM_LOG(fmt, ...) \
    DbgPrintEx(DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL, "rkimx415: " fmt "\n", __VA_ARGS__)

typedef struct _CAM_CONTEXT {
    WDFDEVICE       Device;
    WDFWAITLOCK     Lock;
    ULONG           I2cCount;
    LARGE_INTEGER   I2cId[CAM_MAX_I2C];
    WDFIOTARGET     I2c[CAM_MAX_I2C];
    ULONG           GpioCount;
    LARGE_INTEGER   GpioId[IMX415_LINE_COUNT];
    WDFIOTARGET     Gpio[IMX415_LINE_COUNT];
    ULONG           I2cUsed;
    ULONG           RunHigh;
    BOOLEAN         Powered;
    NTSTATUS        IdStatus;
    ULONG           SensorInfo;
} CAM_CONTEXT, *PCAM_CONTEXT;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(CAM_CONTEXT, CamGetContext)

DRIVER_INITIALIZE DriverEntry;
EVT_WDF_DRIVER_DEVICE_ADD CamEvtDeviceAdd;
EVT_WDF_DEVICE_PREPARE_HARDWARE CamEvtPrepareHardware;
EVT_WDF_DEVICE_RELEASE_HARDWARE CamEvtReleaseHardware;
EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL CamEvtIoDeviceControl;

static
VOID
CamSleepUs(
    _In_ ULONG Us
    )
{
    LARGE_INTEGER t;

    t.QuadPart = -10LL * (LONGLONG)Us;
    KeDelayExecutionThread(KernelMode, FALSE, &t);
}

static
NTSTATUS
CamSend(
    _In_ WDFIOTARGET Target,
    _In_ ULONG Ioctl,
    _In_ PVOID Buffer,
    _In_ ULONG Length,
    _Out_opt_ PULONG_PTR Bytes
    )
{
    WDF_MEMORY_DESCRIPTOR in;
    WDF_REQUEST_SEND_OPTIONS opts;

    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&in, Buffer, Length);
    WDF_REQUEST_SEND_OPTIONS_INIT(&opts, WDF_REQUEST_SEND_OPTION_TIMEOUT);
    WDF_REQUEST_SEND_OPTIONS_SET_TIMEOUT(&opts, WDF_REL_TIMEOUT_IN_MS(CAM_I2C_TIMEOUT_MS));
    return WdfIoTargetSendIoctlSynchronously(Target, NULL, Ioctl, &in, NULL, &opts, Bytes);
}

static
NTSTATUS
CamReadReg(
    _In_ WDFIOTARGET Target,
    _In_ ULONG Reg,
    _Out_writes_bytes_(Length) PUCHAR Buffer,
    _In_ ULONG Length
    )
{
    SPB_TRANSFER_LIST_AND_ENTRIES(2) seq;
    UCHAR addr[2];
    ULONG_PTR bytes = 0;
    NTSTATUS status;

    Imx415RegAddress(Reg, addr);
    SPB_TRANSFER_LIST_INIT(&seq.List, 2);
    seq.List.Transfers[0] = SPB_TRANSFER_LIST_ENTRY_INIT_SIMPLE(
        SpbTransferDirectionToDevice, 0, addr, sizeof(addr));
    seq.List.Transfers[1] = SPB_TRANSFER_LIST_ENTRY_INIT_SIMPLE(
        SpbTransferDirectionFromDevice, 0, Buffer, Length);

    status = CamSend(Target, IOCTL_SPB_EXECUTE_SEQUENCE, &seq, sizeof(seq), &bytes);
    if (NT_SUCCESS(status) && bytes != sizeof(addr) + Length) {
        status = STATUS_DEVICE_PROTOCOL_ERROR;
    }
    return status;
}

static
NTSTATUS
CamWriteReg(
    _In_ WDFIOTARGET Target,
    _In_ ULONG Reg,
    _In_ UCHAR Value
    )
{
    WDF_MEMORY_DESCRIPTOR mem;
    WDF_REQUEST_SEND_OPTIONS opts;
    UCHAR msg[3];
    ULONG_PTR bytes = 0;
    NTSTATUS status;

    Imx415RegAddress(Reg, msg);
    msg[2] = Value;
    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&mem, msg, sizeof(msg));
    WDF_REQUEST_SEND_OPTIONS_INIT(&opts, WDF_REQUEST_SEND_OPTION_TIMEOUT);
    WDF_REQUEST_SEND_OPTIONS_SET_TIMEOUT(&opts, WDF_REL_TIMEOUT_IN_MS(CAM_I2C_TIMEOUT_MS));
    status = WdfIoTargetSendWriteSynchronously(Target, NULL, &mem, NULL, &opts, &bytes);
    if (NT_SUCCESS(status) && bytes != sizeof(msg)) {
        status = STATUS_DEVICE_PROTOCOL_ERROR;
    }
    return status;
}

/* Lines the firmware did not give are skipped. */
static
VOID
CamPower(
    _In_ PCAM_CONTEXT Ctx,
    _In_ BOOLEAN On
    )
{
    IMX415_STEP steps[IMX415_LINE_COUNT];
    ULONG n = Imx415PowerSteps(On, Ctx->RunHigh, steps);
    ULONG i;

    for (i = 0; i < n; i++) {
        UCHAR level = steps[i].Level;
        NTSTATUS status;

        if (steps[i].Line >= Ctx->GpioCount || Ctx->Gpio[steps[i].Line] == NULL) {
            continue;
        }
        status = CamSend(Ctx->Gpio[steps[i].Line], IOCTL_GPIO_WRITE_PINS, &level, sizeof(level), NULL);
        if (!NT_SUCCESS(status)) {
            CAM_LOG("line %u to %u failed 0x%08X", steps[i].Line, level, status);
        }
        CamSleepUs(steps[i].DelayUs);
    }
    Ctx->Powered = On;
}

/* Power up, leave standby, read the id on each address until one answers. */
static
NTSTATUS
CamProbe(
    _In_ PCAM_CONTEXT Ctx,
    _In_ ULONG RunHigh,
    _In_ BOOLEAN LeaveOn
    )
{
    NTSTATUS status = STATUS_DEVICE_NOT_CONNECTED;
    UCHAR raw[2] = { 0, 0 };
    ULONG i;

    if (Ctx->Powered) {
        CamPower(Ctx, FALSE);
    }
    Ctx->RunHigh = RunHigh & IMX415_RUN_HIGH_ALL;
    Ctx->I2cUsed = CAM_NO_TARGET;
    Ctx->SensorInfo = 0;
    CamPower(Ctx, TRUE);

    for (i = 0; i < Ctx->I2cCount; i++) {
        status = CamWriteReg(Ctx->I2c[i], IMX415_REG_MODE, IMX415_MODE_OPERATING);
        if (!NT_SUCCESS(status)) {
            CAM_LOG("address %u: no answer to the wake-up write (0x%08X)", i, status);
            continue;
        }
        CamSleepUs(IMX415_WAKEUP_US);
        status = CamReadReg(Ctx->I2c[i], IMX415_REG_SENSOR_INFO, raw, sizeof(raw));
        (VOID)CamWriteReg(Ctx->I2c[i], IMX415_REG_MODE, IMX415_MODE_STANDBY);
        if (NT_SUCCESS(status)) {
            Ctx->I2cUsed = i;
            Ctx->SensorInfo = raw[0] | ((ULONG)raw[1] << 8);
            if (!Imx415IsImx415(raw)) {
                status = STATUS_DEVICE_DATA_ERROR;
            }
            break;
        }
    }
    Ctx->IdStatus = status;
    CAM_LOG("polarity 0x%X: address index %d, SENSOR_INFO 0x%04X, model 0x%03X, %s (0x%08X)",
            Ctx->RunHigh, (LONG)Ctx->I2cUsed, Ctx->SensorInfo, Imx415Model(raw),
            NT_SUCCESS(status) ? "IMX415 found" : "no IMX415", status);
    if (!LeaveOn) {
        CamPower(Ctx, FALSE);
    }
    return status;
}

static
VOID
CamFillInfo(
    _In_ PCAM_CONTEXT Ctx,
    _Out_ RKIMX415_INFO *Out
    )
{
    RtlZeroMemory(Out, sizeof(*Out));
    Out->Size = sizeof(*Out);
    Out->Version = RKIMX415_INTERFACE_VERSION;
    Out->I2cTargets = Ctx->I2cCount;
    Out->I2cUsed = Ctx->I2cUsed;
    Out->Gpios = Ctx->GpioCount;
    Out->RunHigh = Ctx->RunHigh;
    Out->Powered = Ctx->Powered;
    Out->IdStatus = (unsigned int)Ctx->IdStatus;
    Out->SensorInfo = Ctx->SensorInfo;
    Out->Model = Ctx->SensorInfo & IMX415_SENSOR_INFO_MASK;
}

VOID
CamEvtIoDeviceControl(
    _In_ WDFQUEUE Queue,
    _In_ WDFREQUEST Request,
    _In_ size_t OutputBufferLength,
    _In_ size_t InputBufferLength,
    _In_ ULONG IoControlCode
    )
{
    PCAM_CONTEXT ctx = CamGetContext(WdfIoQueueGetDevice(Queue));
    ULONG_PTR info = 0;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(OutputBufferLength);
    UNREFERENCED_PARAMETER(InputBufferLength);

    WdfWaitLockAcquire(ctx->Lock, NULL);
    switch (IoControlCode) {
    case IOCTL_RKIMX415_GET_INFO: {
        RKIMX415_INFO *out;

        status = WdfRequestRetrieveOutputBuffer(Request, sizeof(*out), (PVOID *)&out, NULL);
        if (NT_SUCCESS(status)) {
            CamFillInfo(ctx, out);
            info = sizeof(*out);
        }
        break;
    }

    case IOCTL_RKIMX415_PROBE: {
        RKIMX415_PROBE *in;
        RKIMX415_PROBE req;
        RKIMX415_INFO *out;

        status = WdfRequestRetrieveInputBuffer(Request, sizeof(*in), (PVOID *)&in, NULL);
        if (!NT_SUCCESS(status)) {
            break;
        }
        /* METHOD_BUFFERED: in and out share one buffer, so copy first. */
        req = *in;
        status = WdfRequestRetrieveOutputBuffer(Request, sizeof(*out), (PVOID *)&out, NULL);
        if (!NT_SUCCESS(status)) {
            break;
        }
        if ((req.RunHigh & ~IMX415_RUN_HIGH_ALL) != 0) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }
        /* The answer is in the structure; a missing sensor is not an I/O error. */
        (VOID)CamProbe(ctx, req.RunHigh, req.LeaveOn != 0);
        CamFillInfo(ctx, out);
        info = sizeof(*out);
        break;
    }

    case IOCTL_RKIMX415_READ_REG: {
        RKIMX415_REG *io;
        UCHAR value = 0;

        status = WdfRequestRetrieveInputBuffer(Request, sizeof(*io), (PVOID *)&io, NULL);
        if (!NT_SUCCESS(status)) {
            break;
        }
        status = WdfRequestRetrieveOutputBuffer(Request, sizeof(*io), (PVOID *)&io, NULL);
        if (!NT_SUCCESS(status)) {
            break;
        }
        if (io->Reg > 0xFFFF) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }
        if (!ctx->Powered || ctx->I2cUsed >= ctx->I2cCount) {
            status = STATUS_INVALID_DEVICE_STATE;
            break;
        }
        status = CamReadReg(ctx->I2c[ctx->I2cUsed], io->Reg, &value, 1);
        if (NT_SUCCESS(status)) {
            io->Value = value;
            info = sizeof(*io);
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

static
NTSTATUS
CamOpen(
    _In_ WDFDEVICE Device,
    _In_ LARGE_INTEGER Id,
    _Out_ WDFIOTARGET *Target
    )
{
    DECLARE_UNICODE_STRING_SIZE(path, RESOURCE_HUB_PATH_SIZE);
    WDF_OBJECT_ATTRIBUTES attr;
    WDF_IO_TARGET_OPEN_PARAMS open;
    NTSTATUS status;

    *Target = NULL;
    status = RESOURCE_HUB_CREATE_PATH_FROM_ID(&path, Id.LowPart, Id.HighPart);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    WDF_OBJECT_ATTRIBUTES_INIT(&attr);
    attr.ParentObject = Device;
    status = WdfIoTargetCreate(Device, &attr, Target);
    if (!NT_SUCCESS(status)) {
        *Target = NULL;
        return status;
    }
    WDF_IO_TARGET_OPEN_PARAMS_INIT_OPEN_BY_NAME(&open, &path, GENERIC_READ | GENERIC_WRITE);
    status = WdfIoTargetOpen(*Target, &open);
    if (!NT_SUCCESS(status)) {
        WdfObjectDelete(*Target);
        *Target = NULL;
    }
    return status;
}

NTSTATUS
CamEvtPrepareHardware(
    _In_ WDFDEVICE Device,
    _In_ WDFCMRESLIST ResourcesRaw,
    _In_ WDFCMRESLIST ResourcesTranslated
    )
{
    PCAM_CONTEXT ctx = CamGetContext(Device);
    PCM_PARTIAL_RESOURCE_DESCRIPTOR desc;
    ULONG count, i;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(ResourcesRaw);

    ctx->I2cCount = 0;
    ctx->GpioCount = 0;
    ctx->I2cUsed = CAM_NO_TARGET;
    ctx->RunHigh = CAM_DEFAULT_RUN_HIGH;
    ctx->IdStatus = STATUS_DEVICE_NOT_CONNECTED;

    count = WdfCmResourceListGetCount(ResourcesTranslated);
    for (i = 0; i < count; i++) {
        desc = WdfCmResourceListGetDescriptor(ResourcesTranslated, i);
        if (desc == NULL || desc->Type != CmResourceTypeConnection) {
            continue;
        }
        if (desc->u.Connection.Class == CM_RESOURCE_CONNECTION_CLASS_SERIAL &&
            desc->u.Connection.Type == CM_RESOURCE_CONNECTION_TYPE_SERIAL_I2C &&
            ctx->I2cCount < CAM_MAX_I2C) {
            ctx->I2cId[ctx->I2cCount].LowPart = desc->u.Connection.IdLowPart;
            ctx->I2cId[ctx->I2cCount].HighPart = desc->u.Connection.IdHighPart;
            ctx->I2cCount++;
        } else if (desc->u.Connection.Class == CM_RESOURCE_CONNECTION_CLASS_GPIO &&
                   desc->u.Connection.Type == CM_RESOURCE_CONNECTION_TYPE_GPIO_IO &&
                   ctx->GpioCount < IMX415_LINE_COUNT) {
            ctx->GpioId[ctx->GpioCount].LowPart = desc->u.Connection.IdLowPart;
            ctx->GpioId[ctx->GpioCount].HighPart = desc->u.Connection.IdHighPart;
            ctx->GpioCount++;
        }
    }
    if (ctx->I2cCount == 0) {
        CAM_LOG("no I2cSerialBus in _CRS%s", "");
        return STATUS_NOT_FOUND;
    }

    for (i = 0; i < ctx->I2cCount; i++) {
        status = CamOpen(Device, ctx->I2cId[i], &ctx->I2c[i]);
        if (!NT_SUCCESS(status)) {
            CAM_LOG("opening I2C connection %u failed 0x%08X", i, status);
            return status;
        }
    }
    for (i = 0; i < ctx->GpioCount; i++) {
        status = CamOpen(Device, ctx->GpioId[i], &ctx->Gpio[i]);
        if (!NT_SUCCESS(status)) {
            CAM_LOG("opening GPIO %u failed 0x%08X", i, status);
            return status;
        }
    }

    /*
     * The device starts whether or not a sensor answers: camtest can then
     * try the other polarities, and an empty connector is not an error.
     */
    CAM_LOG("%u I2C addresses, %u GPIO lines", ctx->I2cCount, ctx->GpioCount);
    (VOID)CamProbe(ctx, CAM_DEFAULT_RUN_HIGH, FALSE);
    return STATUS_SUCCESS;
}

NTSTATUS
CamEvtReleaseHardware(
    _In_ WDFDEVICE Device,
    _In_ WDFCMRESLIST ResourcesTranslated
    )
{
    PCAM_CONTEXT ctx = CamGetContext(Device);
    ULONG i;

    UNREFERENCED_PARAMETER(ResourcesTranslated);

    if (ctx->Powered) {
        CamPower(ctx, FALSE);
    }
    for (i = 0; i < CAM_MAX_I2C; i++) {
        if (ctx->I2c[i] != NULL) {
            WdfIoTargetClose(ctx->I2c[i]);
            WdfObjectDelete(ctx->I2c[i]);
            ctx->I2c[i] = NULL;
        }
    }
    for (i = 0; i < IMX415_LINE_COUNT; i++) {
        if (ctx->Gpio[i] != NULL) {
            WdfIoTargetClose(ctx->Gpio[i]);
            WdfObjectDelete(ctx->Gpio[i]);
            ctx->Gpio[i] = NULL;
        }
    }
    ctx->I2cCount = 0;
    ctx->GpioCount = 0;
    return STATUS_SUCCESS;
}

NTSTATUS
CamEvtDeviceAdd(
    _In_ WDFDRIVER Driver,
    _Inout_ PWDFDEVICE_INIT DeviceInit
    )
{
    WDF_PNPPOWER_EVENT_CALLBACKS pnp;
    WDF_OBJECT_ATTRIBUTES attr;
    WDF_IO_QUEUE_CONFIG qcfg;
    WDFDEVICE device;
    PCAM_CONTEXT ctx;
    UNICODE_STRING link;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(Driver);

    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnp);
    pnp.EvtDevicePrepareHardware = CamEvtPrepareHardware;
    pnp.EvtDeviceReleaseHardware = CamEvtReleaseHardware;
    WdfDeviceInitSetPnpPowerEventCallbacks(DeviceInit, &pnp);

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attr, CAM_CONTEXT);
    status = WdfDeviceCreate(&DeviceInit, &attr, &device);
    if (!NT_SUCCESS(status)) {
        CAM_LOG("WdfDeviceCreate failed 0x%08X", status);
        return status;
    }
    ctx = CamGetContext(device);
    ctx->Device = device;

    WDF_OBJECT_ATTRIBUTES_INIT(&attr);
    attr.ParentObject = device;
    status = WdfWaitLockCreate(&attr, &ctx->Lock);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&qcfg, WdfIoQueueDispatchSequential);
    qcfg.EvtIoDeviceControl = CamEvtIoDeviceControl;
    status = WdfIoQueueCreate(device, &qcfg, WDF_NO_OBJECT_ATTRIBUTES, WDF_NO_HANDLE);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    RtlInitUnicodeString(&link, RKIMX415_DOS_NAME);
    status = WdfDeviceCreateSymbolicLink(device, &link);
    if (!NT_SUCCESS(status)) {
        CAM_LOG("WdfDeviceCreateSymbolicLink failed 0x%08X", status);
        return status;
    }
    return STATUS_SUCCESS;
}

NTSTATUS
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath
    )
{
    WDF_DRIVER_CONFIG config;

    WDF_DRIVER_CONFIG_INIT(&config, CamEvtDeviceAdd);
    return WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES,
                           &config, WDF_NO_HANDLE);
}
