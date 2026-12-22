/*
 * driver.c - rkpwm: DriverEntry, the device and its registers
 *
 * One ACPI\RKCP3007 device is one PWM channel. The firmware publishes one
 * for each PWM pin of a board's 40-pin header while "40-pin PWM" is on in
 * setup; it has set the pin and the channel's clock by then, and says the
 * clock rate in _DSD ("clock-frequency"). This driver touches only the
 * channel's own registers.
 *
 * The output starts off, goes off when the program that drives it closes
 * it, and goes off when the device stops.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include <initguid.h>
#include "rkpwm.h"
#include <devpropdef.h>
#include <devpkey.h>
#include <pwm.h>
#include <acpiioct.h>
#include <ntstrsafe.h>
#include "../../include/rk_soc_km.h"

DRIVER_INITIALIZE DriverEntry;
static EVT_WDF_DRIVER_DEVICE_ADD RkPwmEvtDeviceAdd;
static EVT_WDF_DEVICE_PREPARE_HARDWARE RkPwmEvtPrepareHardware;
static EVT_WDF_DEVICE_RELEASE_HARDWARE RkPwmEvtReleaseHardware;
static EVT_WDF_DEVICE_D0_ENTRY RkPwmEvtD0Entry;
static EVT_WDF_DEVICE_D0_EXIT RkPwmEvtD0Exit;

static ULONG
RkPwmRead(_In_ PRKPWM_DEVICE Dev, _In_ ULONG Offset)
{
    return READ_REGISTER_ULONG((volatile ULONG *)(Dev->Regs + Offset));
}

/* The waveform in Dev, on or off. */
_Use_decl_annotations_
NTSTATUS
RkPwmApply(PRKPWM_DEVICE Dev, BOOLEAN On)
{
    PWM_WRITE writes[PWM_WRITES_MAX];
    unsigned int count;
    unsigned int i;
    ULONG ctrl = 0;

    if (Dev->Soc->Layout == PwmLayoutV3) {
        ctrl = RkPwmRead(Dev, PWM3_CTRL);
    }
    count = PwmBuildWrites(Dev->Soc->Layout, Dev->PeriodTicks,
                           PwmDutyTicks(Dev->PeriodTicks, Dev->Duty),
                           Dev->ActiveLow, On, ctrl, writes);
    for (i = 0; i < count; i++) {
        WRITE_REGISTER_ULONG((volatile ULONG *)(Dev->Regs + writes[i].Offset), writes[i].Value);
    }
    Dev->Started = On;

    /*
     * A v4 channel that was left in one-shot mode can switch itself off
     * right after the enable. Say so instead of reporting a running output.
     */
    if (On && Dev->Soc->Layout == PwmLayoutV4 &&
        (RkPwmRead(Dev, PWM4_ENABLE) & PWM4_ENABLE_BOTH) != PWM4_ENABLE_BOTH) {
        RKPWM_ERR("%s did not stay enabled (ENABLE 0x%08lx)", Dev->Soc->Name,
                  RkPwmRead(Dev, PWM4_ENABLE));
        Dev->Started = FALSE;
        return STATUS_IO_DEVICE_ERROR;
    }
    return STATUS_SUCCESS;
}

/* Off, 0 %, active high: what a program finds when it opens the pin. */
_Use_decl_annotations_
VOID
RkPwmResetPin(PRKPWM_DEVICE Dev)
{
    Dev->Duty = 0;
    Dev->ActiveLow = FALSE;
    (VOID)RkPwmApply(Dev, FALSE);
}

/* "clock-frequency" from _DSD (UUID daffd814-6eba-4d8c-8a91-bc9bbf4aa301). */
static ULONG
RkPwmClockFromAcpi(_In_ WDFDEVICE Device)
{
    static const GUID dsdUuid = {
        0xdaffd814, 0x6eba, 0x4d8c, { 0x8a, 0x91, 0xbc, 0x9b, 0xbf, 0x4a, 0xa3, 0x01 }
    };
    static const CHAR name[] = "clock-frequency";
    DECLSPEC_ALIGN(8) UCHAR inBuf[sizeof(ACPI_GET_DEVICE_SPECIFIC_DATA) + sizeof(name)];
    DECLSPEC_ALIGN(8) UCHAR outBuf[sizeof(ACPI_EVAL_OUTPUT_BUFFER_V1) + 16];
    PACPI_GET_DEVICE_SPECIFIC_DATA in = (PACPI_GET_DEVICE_SPECIFIC_DATA)inBuf;
    PACPI_EVAL_OUTPUT_BUFFER_V1 out = (PACPI_EVAL_OUTPUT_BUFFER_V1)outBuf;
    WDF_MEMORY_DESCRIPTOR inDesc;
    WDF_MEMORY_DESCRIPTOR outDesc;
    NTSTATUS status;

    RtlZeroMemory(inBuf, sizeof(inBuf));
    RtlZeroMemory(outBuf, sizeof(outBuf));
    in->Signature = IOCTL_ACPI_GET_DEVICE_SPECIFIC_DATA_SIGNATURE;
    in->Section = dsdUuid;
    in->PropertyNameLength = sizeof(name);
    RtlCopyMemory(in->PropertyName, name, sizeof(name));

    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&inDesc, inBuf,
        (ULONG)(FIELD_OFFSET(ACPI_GET_DEVICE_SPECIFIC_DATA, PropertyName) + sizeof(name)));
    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&outDesc, outBuf, sizeof(outBuf));
    status = WdfIoTargetSendInternalIoctlSynchronously(
        WdfDeviceGetIoTarget(Device), NULL, IOCTL_ACPI_GET_DEVICE_SPECIFIC_DATA,
        &inDesc, &outDesc, NULL, NULL);
    if (!NT_SUCCESS(status) || out->Signature != ACPI_EVAL_OUTPUT_BUFFER_SIGNATURE_V1 ||
        out->Count < 1 || out->Argument[0].Type != ACPI_METHOD_ARGUMENT_INTEGER ||
        out->Argument[0].DataLength < sizeof(ULONG)) {
        return 0;
    }
    return out->Argument[0].Argument;
}

/*
 * Name the interface and open it to ordinary programs. KMDF registers and
 * enables the interface itself; registering it here again only returns its
 * name (IoRegisterDeviceInterface is documented to). Without these
 * properties the interface still works by its path, so a failure is logged
 * and no more.
 */
static VOID
RkPwmNameInterface(_In_ PRKPWM_DEVICE Dev)
{
    UNICODE_STRING link = { 0 };
    DEVPROP_BOOLEAN restricted = DEVPROP_FALSE;
    WCHAR name[16];
    NTSTATUS status;

    status = IoRegisterDeviceInterface(WdfDeviceWdmGetPhysicalDevice(Dev->Device),
                                       &GUID_DEVINTERFACE_PWM_CONTROLLER, NULL, &link);
    if (!NT_SUCCESS(status)) {
        RKPWM_ERR("IoRegisterDeviceInterface 0x%08lx", status);
        return;
    }
    status = IoSetDeviceInterfacePropertyData(&link, &DEVPKEY_DeviceInterface_Restricted, 0, 0,
                                              DEVPROP_TYPE_BOOLEAN, sizeof(restricted), &restricted);
    if (!NT_SUCCESS(status)) {
        RKPWM_ERR("interface property Restricted 0x%08lx", status);
    }
    (VOID)RtlStringCchPrintfW(name, ARRAYSIZE(name), L"%S", Dev->Soc->Name);
    status = IoSetDeviceInterfacePropertyData(&link, &DEVPKEY_DeviceInterface_SchematicName, 0, 0,
                                              DEVPROP_TYPE_STRING,
                                              (ULONG)((wcslen(name) + 1) * sizeof(WCHAR)), name);
    if (!NT_SUCCESS(status)) {
        RKPWM_ERR("interface property SchematicName 0x%08lx", status);
    }
    RtlFreeUnicodeString(&link);
}

_Use_decl_annotations_
static NTSTATUS
RkPwmEvtPrepareHardware(WDFDEVICE Device, WDFCMRESLIST ResourcesRaw, WDFCMRESLIST ResourcesTranslated)
{
    PRKPWM_DEVICE dev = RkPwmGetDevice(Device);
    PCM_PARTIAL_RESOURCE_DESCRIPTOR mem = NULL;
    WCHAR ids[RK_SOC_HWID_CHARS];
    WCHAR text[160];
    ULONG idChars = 0;
    ULONG clock;
    ULONG i;
    int hid = -1;

    UNREFERENCED_PARAMETER(ResourcesRaw);

    for (i = 0; i < WdfCmResourceListGetCount(ResourcesTranslated); i++) {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR d = WdfCmResourceListGetDescriptor(ResourcesTranslated, i);
        if (d != NULL && d->Type == CmResourceTypeMemory && mem == NULL) {
            mem = d;
        }
    }
    if (mem == NULL) {
        RKPWM_ERR("no register window");
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }

    if (NT_SUCCESS(RkSocQueryHardwareIds(WdfDeviceWdmGetPhysicalDevice(Device), ids, &idChars))) {
        hid = RkSocMatchHid((const RK_SOC_WCHAR *)ids, idChars, PwmSocHids,
                            (unsigned int)PWM_SOC_HID_COUNT);
    }
    dev->Soc = (hid < 0) ? NULL :
        PwmSocFind(PwmSocHids[hid], (PWM_U64)mem->u.Memory.Start.QuadPart);
    if (dev->Soc == NULL || mem->u.Memory.Length < dev->Soc->RegsMin) {
        (VOID)RtlStringCchPrintfW(text, ARRAYSIZE(text),
            L"rkpwm: not started: 0x%I64X is not a header PWM channel this driver knows; "
            L"nothing was mapped", mem->u.Memory.Start.QuadPart);
        RkSocLogRefusal(WdfDeviceWdmGetDeviceObject(Device), STATUS_NOT_SUPPORTED, text);
        return STATUS_NOT_SUPPORTED;
    }

    clock = RkPwmClockFromAcpi(Device);
    dev->ClockHz = (clock >= PWM_CLOCK_MIN_HZ && clock <= PWM_CLOCK_MAX_HZ) ?
        clock : RKPWM_DEFAULT_CLOCK_HZ;

    dev->RegsLength = mem->u.Memory.Length;
    dev->Regs = (volatile UCHAR *)MmMapIoSpaceEx(mem->u.Memory.Start, dev->RegsLength,
                                                 PAGE_READWRITE | PAGE_NOCACHE);
    if (dev->Regs == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    /* read only: a gated clock or a wrong base shows here, before any write */
    if (dev->Soc->Layout == PwmLayoutV4 && !PwmV4VersionOk(RkPwmRead(dev, PWM4_VERSION))) {
        (VOID)RtlStringCchPrintfW(text, ARRAYSIZE(text),
            L"rkpwm: not started: %S has VERSION 0x%08X, not a version 4 PWM",
            dev->Soc->Name, RkPwmRead(dev, PWM4_VERSION));
        RkSocLogRefusal(WdfDeviceWdmGetDeviceObject(Device), STATUS_NOT_SUPPORTED, text);
        return STATUS_NOT_SUPPORTED;
    }

    dev->PeriodTicks = PwmPsToTicks(RKPWM_DEFAULT_PERIOD_PS, dev->ClockHz);
    RkPwmNameInterface(dev);
    RKPWM_LOG("%s on %s, %lu Hz", dev->Soc->Name, RkSocName(dev->Soc->Soc), dev->ClockHz);
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
static NTSTATUS
RkPwmEvtReleaseHardware(WDFDEVICE Device, WDFCMRESLIST ResourcesTranslated)
{
    PRKPWM_DEVICE dev = RkPwmGetDevice(Device);

    UNREFERENCED_PARAMETER(ResourcesTranslated);

    if (dev->Regs != NULL) {
        MmUnmapIoSpace((PVOID)dev->Regs, dev->RegsLength);
        dev->Regs = NULL;
    }
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
static NTSTATUS
RkPwmEvtD0Entry(WDFDEVICE Device, WDF_POWER_DEVICE_STATE PreviousState)
{
    PRKPWM_DEVICE dev = RkPwmGetDevice(Device);

    UNREFERENCED_PARAMETER(PreviousState);

    WdfWaitLockAcquire(dev->Lock, NULL);
    (VOID)RkPwmApply(dev, FALSE);
    WdfWaitLockRelease(dev->Lock);
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
static NTSTATUS
RkPwmEvtD0Exit(WDFDEVICE Device, WDF_POWER_DEVICE_STATE TargetState)
{
    PRKPWM_DEVICE dev = RkPwmGetDevice(Device);

    UNREFERENCED_PARAMETER(TargetState);

    WdfWaitLockAcquire(dev->Lock, NULL);
    (VOID)RkPwmApply(dev, FALSE);
    WdfWaitLockRelease(dev->Lock);
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
static NTSTATUS
RkPwmEvtDeviceAdd(WDFDRIVER Driver, PWDFDEVICE_INIT DeviceInit)
{
    /* SYSTEM and administrators all, users read and write, as rk3xuart */
    DECLARE_CONST_UNICODE_STRING(sddl, L"D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;UD)(A;;GRGW;;;BU)");
    WDF_PNPPOWER_EVENT_CALLBACKS pnp;
    WDF_FILEOBJECT_CONFIG fcfg;
    WDF_OBJECT_ATTRIBUTES attr;
    WDF_IO_QUEUE_CONFIG qcfg;
    WDFDEVICE device;
    PRKPWM_DEVICE dev;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(Driver);

    status = WdfDeviceInitAssignSDDLString(DeviceInit, &sddl);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    WdfDeviceInitSetDeviceType(DeviceInit, FILE_DEVICE_CONTROLLER);

    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnp);
    pnp.EvtDevicePrepareHardware = RkPwmEvtPrepareHardware;
    pnp.EvtDeviceReleaseHardware = RkPwmEvtReleaseHardware;
    pnp.EvtDeviceD0Entry = RkPwmEvtD0Entry;
    pnp.EvtDeviceD0Exit = RkPwmEvtD0Exit;
    WdfDeviceInitSetPnpPowerEventCallbacks(DeviceInit, &pnp);

    WDF_FILEOBJECT_CONFIG_INIT(&fcfg, RkPwmEvtFileCreate, WDF_NO_EVENT_CALLBACK, RkPwmEvtFileCleanup);
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attr, RKPWM_FILE);
    WdfDeviceInitSetFileObjectConfig(DeviceInit, &fcfg, &attr);

    /* everything takes the wait lock, so it all runs at PASSIVE_LEVEL */
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attr, RKPWM_DEVICE);
    attr.ExecutionLevel = WdfExecutionLevelPassive;
    status = WdfDeviceCreate(&DeviceInit, &attr, &device);
    if (!NT_SUCCESS(status)) {
        RKPWM_ERR("WdfDeviceCreate 0x%08lx", status);
        return status;
    }
    dev = RkPwmGetDevice(device);
    dev->Device = device;

    WDF_OBJECT_ATTRIBUTES_INIT(&attr);
    attr.ParentObject = device;
    status = WdfWaitLockCreate(&attr, &dev->Lock);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&qcfg, WdfIoQueueDispatchSequential);
    qcfg.EvtIoDeviceControl = RkPwmEvtIoDeviceControl;
    status = WdfIoQueueCreate(device, &qcfg, WDF_NO_OBJECT_ATTRIBUTES, WDF_NO_HANDLE);
    if (!NT_SUCCESS(status)) {
        RKPWM_ERR("WdfIoQueueCreate 0x%08lx", status);
        return status;
    }

    return WdfDeviceCreateDeviceInterface(device, &GUID_DEVINTERFACE_PWM_CONTROLLER, NULL);
}

_Use_decl_annotations_
NTSTATUS
DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    WDF_DRIVER_CONFIG config;

    WDF_DRIVER_CONFIG_INIT(&config, RkPwmEvtDeviceAdd);
    return WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &config,
                           WDF_NO_HANDLE);
}
