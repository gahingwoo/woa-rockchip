/*
 * driver.c - KMDF entry points of the rtw8852be probe: bind the RTL8852BE,
 * run the read-only probe steps in probe.c at PrepareHardware and record
 * each result under the device's Device Parameters key. No network
 * interface, no interrupts, nothing programmed into the chip's DMA engine.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "rtw8852be.h"

DRIVER_INITIALIZE DriverEntry;
static EVT_WDF_DRIVER_DEVICE_ADD RtwEvtDeviceAdd;
static EVT_WDF_DEVICE_PREPARE_HARDWARE RtwEvtPrepareHardware;
static EVT_WDF_DEVICE_RELEASE_HARDWARE RtwEvtReleaseHardware;

#pragma alloc_text(INIT, DriverEntry)
#pragma alloc_text(PAGE, RtwEvtDeviceAdd)
#pragma alloc_text(PAGE, RtwEvtPrepareHardware)
#pragma alloc_text(PAGE, RtwEvtReleaseHardware)

/* ------------------------------------------------------------- registry */

static NTSTATUS
RtwOpenKey(_In_ PRTW_DEVICE_CONTEXT Ctx, _In_ ACCESS_MASK Access, _Out_ WDFKEY *Key)
{
    return WdfDeviceOpenRegistryKey(Ctx->Device, PLUGPLAY_REGKEY_DEVICE, Access,
                                    WDF_NO_OBJECT_ATTRIBUTES, Key);
}

VOID
RtwRegULong(_In_ PRTW_DEVICE_CONTEXT Ctx, _In_ PCWSTR Name, _In_ ULONG Value)
{
    WDFKEY key;
    UNICODE_STRING name;

    if (NT_SUCCESS(RtwOpenKey(Ctx, KEY_SET_VALUE, &key))) {
        RtlInitUnicodeString(&name, Name);
        (VOID)WdfRegistryAssignULong(key, &name, Value);
        WdfRegistryClose(key);
    }
}

VOID
RtwRegString(_In_ PRTW_DEVICE_CONTEXT Ctx, _In_ PCWSTR Name, _In_ _Printf_format_string_ PCWSTR Format, ...)
{
    WCHAR buf[384];
    va_list args;
    WDFKEY key;
    UNICODE_STRING name;
    size_t chars = 0;

    va_start(args, Format);
    if (!NT_SUCCESS(RtlStringCchVPrintfW(buf, ARRAYSIZE(buf), Format, args))) {
        buf[ARRAYSIZE(buf) - 1] = L'\0';
    }
    va_end(args);
    (VOID)RtlStringCchLengthW(buf, ARRAYSIZE(buf), &chars);

    if (NT_SUCCESS(RtwOpenKey(Ctx, KEY_SET_VALUE, &key))) {
        RtlInitUnicodeString(&name, Name);
        (VOID)WdfRegistryAssignValue(key, &name, REG_SZ, (ULONG)((chars + 1) * sizeof(WCHAR)), buf);
        WdfRegistryClose(key);
    }
}

NTSTATUS
RtwRegQueryULong(_In_ PRTW_DEVICE_CONTEXT Ctx, _In_ PCWSTR Name, _Out_ PULONG Value)
{
    WDFKEY key;
    UNICODE_STRING name;
    NTSTATUS status;

    *Value = 0;
    status = RtwOpenKey(Ctx, KEY_READ, &key);
    if (NT_SUCCESS(status)) {
        RtlInitUnicodeString(&name, Name);
        status = WdfRegistryQueryULong(key, &name, Value);
        WdfRegistryClose(key);
    }
    return status;
}

/* ------------------------------------------------------------------ PnP */

static NTSTATUS
RtwEvtPrepareHardware(_In_ WDFDEVICE Device, _In_ WDFCMRESLIST Raw, _In_ WDFCMRESLIST Translated)
{
    PRTW_DEVICE_CONTEXT ctx = RtwGetContext(Device);
    NTSTATUS status;

    PAGED_CODE();

    RtwRegString(ctx, L"LastStep", L"pci config");
    RtwProbePci(ctx);

    RtwRegString(ctx, L"LastStep", L"resources");
    status = RtwProbeResources(ctx, Raw, Translated);
    RtwRegULong(ctx, L"MapStatus", (ULONG)status);
    if (NT_SUCCESS(status)) {
        RtwRegString(ctx, L"LastStep", L"chip registers");
        RtwProbeChip(ctx);
    }

    RtwRegString(ctx, L"LastStep", L"dma rings");
    RtwProbeDma(ctx);

    RtwRegString(ctx, L"LastStep", L"firmware file");
    RtwProbeFirmware(ctx);

    RtwRegString(ctx, L"LastStep", L"done");
    RtwRegString(ctx, L"ProbeState", L"%s", ctx->ChipAlive ? L"probed" : L"probed: chip not readable");
    RTW_LOG("probe done, chip %s, cv %lu", ctx->ChipAlive ? "alive" : "not readable", ctx->ChipCv);

    /* A probe never fails the device: the values above are the result. */
    return STATUS_SUCCESS;
}

static NTSTATUS
RtwEvtReleaseHardware(_In_ WDFDEVICE Device, _In_ WDFCMRESLIST Translated)
{
    PRTW_DEVICE_CONTEXT ctx = RtwGetContext(Device);

    UNREFERENCED_PARAMETER(Translated);
    PAGED_CODE();

    RtwFreeDma(ctx);
    if (ctx->Mmio != NULL) {
        MmUnmapIoSpace(ctx->Mmio, ctx->MmioLength);
        ctx->Mmio = NULL;
        ctx->MmioLength = 0;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS
RtwEvtDeviceAdd(_In_ WDFDRIVER Driver, _Inout_ PWDFDEVICE_INIT DeviceInit)
{
    WDF_PNPPOWER_EVENT_CALLBACKS pnp;
    WDF_OBJECT_ATTRIBUTES attrs;
    WDFDEVICE device;
    PRTW_DEVICE_CONTEXT ctx;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(Driver);
    PAGED_CODE();

    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnp);
    pnp.EvtDevicePrepareHardware = RtwEvtPrepareHardware;
    pnp.EvtDeviceReleaseHardware = RtwEvtReleaseHardware;
    WdfDeviceInitSetPnpPowerEventCallbacks(DeviceInit, &pnp);

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attrs, RTW_DEVICE_CONTEXT);
    status = WdfDeviceCreate(&DeviceInit, &attrs, &device);
    if (!NT_SUCCESS(status)) {
        RTW_LOG("WdfDeviceCreate failed 0x%08X", status);
        return status;
    }
    ctx = RtwGetContext(device);
    ctx->Device = device;
    ctx->DmaStatus = STATUS_PENDING;
    return STATUS_SUCCESS;
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    WDF_DRIVER_CONFIG config;
    NTSTATUS status;

    WDF_DRIVER_CONFIG_INIT(&config, RtwEvtDeviceAdd);
    status = WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &config, WDF_NO_HANDLE);
    if (!NT_SUCCESS(status)) {
        RTW_LOG("WdfDriverCreate failed 0x%08X", status);
    }
    return status;
}
