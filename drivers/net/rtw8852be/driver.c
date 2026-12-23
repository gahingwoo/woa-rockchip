/*
 * driver.c - KMDF entry points of rtw8852be: bind the RTL8852BE, run the
 * read-only probe steps in probe.c at PrepareHardware, then the bring-up
 * milestones in w1.c up to the registry stop point (StopAfter), and record
 * each result under the device's Device Parameters key.
 *
 * The same file builds rtw8852bewifi.sys (RTW_WIFICX): under its Class Net
 * INF with Mode = wificx (the INF's default) the device is a WiFiCx Wi-Fi
 * adapter (W4: w4.c, rtwwifi.cpp, rtwnet.c). Any other Mode runs the
 * bring-up stages as rtw8852be.sys does, so the device still loads for
 * diagnostics when W4 is broken.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "rtw8852be.h"

DRIVER_INITIALIZE DriverEntry;
static EVT_WDF_DRIVER_DEVICE_ADD RtwEvtDeviceAdd;
static EVT_WDF_DEVICE_PREPARE_HARDWARE RtwEvtPrepareHardware;
static EVT_WDF_DEVICE_RELEASE_HARDWARE RtwEvtReleaseHardware;
static EVT_WDF_DEVICE_D0_ENTRY_POST_INTERRUPTS_ENABLED RtwEvtD0EntryPostInterruptsEnabled;
#ifdef RTW_WIFICX
static EVT_WDF_DEVICE_D0_ENTRY RtwEvtD0Entry;
static EVT_WDF_DEVICE_D0_EXIT_PRE_INTERRUPTS_DISABLED RtwEvtD0ExitPreInterruptsDisabled;
static EVT_WDF_DEVICE_SELF_MANAGED_IO_INIT RtwEvtSelfManagedIoInit;
static EVT_WDF_DEVICE_SELF_MANAGED_IO_SUSPEND RtwEvtSelfManagedIoSuspend;
static EVT_WDF_DEVICE_SELF_MANAGED_IO_RESTART RtwEvtSelfManagedIoRestart;
static EVT_WDF_OBJECT_CONTEXT_CLEANUP RtwEvtDeviceCleanup;
#endif

#pragma alloc_text(INIT, DriverEntry)
#pragma alloc_text(PAGE, RtwEvtDeviceAdd)
#pragma alloc_text(PAGE, RtwEvtPrepareHardware)
#pragma alloc_text(PAGE, RtwEvtReleaseHardware)
#pragma alloc_text(PAGE, RtwEvtD0EntryPostInterruptsEnabled)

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

#ifdef RTW_TRACE
    if (RtwTraceWants(Name)) {
        RtwTrace("%S = 0x%08X", Name, Value);
    }
#endif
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
#ifdef RTW_TRACE
    if (RtwTraceWants(Name)) {
        RtwTrace("%S = %S", Name, buf);
    }
#endif

    if (NT_SUCCESS(RtwOpenKey(Ctx, KEY_SET_VALUE, &key))) {
        RtlInitUnicodeString(&name, Name);
        (VOID)WdfRegistryAssignValue(key, &name, REG_SZ, (ULONG)((chars + 1) * sizeof(WCHAR)), buf);
        WdfRegistryClose(key);
    }
}

NTSTATUS
RtwRegQueryString(_In_ PRTW_DEVICE_CONTEXT Ctx, _In_ PCWSTR Name, _Out_writes_(Chars) PWCHAR Buf, _In_ ULONG Chars)
{
    WDFKEY key;
    UNICODE_STRING name, value;
    NTSTATUS status;

    Buf[0] = L'\0';
    value.Buffer = Buf;
    value.Length = 0;
    value.MaximumLength = (USHORT)((Chars - 1) * sizeof(WCHAR));
    status = RtwOpenKey(Ctx, KEY_READ, &key);
    if (NT_SUCCESS(status)) {
        RtlInitUnicodeString(&name, Name);
        status = WdfRegistryQueryUnicodeString(key, &name, NULL, &value);
        WdfRegistryClose(key);
    }
    if (NT_SUCCESS(status)) {
        Buf[value.Length / sizeof(WCHAR)] = L'\0';
    } else {
        Buf[0] = L'\0';
    }
    return status;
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
    ULONG disable = 0;

    PAGED_CODE();
    RTW_T("PrepareHardware: enter");

    /* Disable 1: bind and touch nothing (the safety switch for a bad build). */
    if (NT_SUCCESS(RtwRegQueryULong(ctx, L"Disable", &disable)) && disable) {
        RtwRegString(ctx, L"ProbeState", L"disabled (Disable = 1)");
        return STATUS_SUCCESS;
    }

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

#ifdef RTW_WIFICX
    if (ctx->WifiMode) {
        /*
         * W4: W1 now (the MAC address goes into the capabilities), the
         * radio at D0 entry. WiFiCx asks for the adapter after this
         * returns and may send requests before SelfManagedIoInit, so the
         * worker runs from here on. Without a working chip the start
         * fails (code 10, as bcmwlsdio does): the values stay readable,
         * and Mode = bringup runs the stages instead.
         */
        RtwEvent(ctx, L"prepare hardware (device start)");
        if (!RtwW4Prepare(ctx)) {
            return STATUS_DEVICE_NOT_READY;
        }
        RTW_T("PrepareHardware: before the WiFiCx capabilities");
        status = RtwWifiReportCapabilities(ctx);
        RtwRegULong(ctx, L"WifiCapsStatus", (ULONG)status);
        if (NT_SUCCESS(status)) {
            status = RtwStartWorker(ctx);
            RtwRegULong(ctx, L"WorkerStartStatus", (ULONG)status);
        }
        RTW_T("PrepareHardware: leave 0x%08X", (ULONG)status);
        return status;
    }
#endif

    /* W1 and later, up to StopAfter (w1.c records its own state). */
    RtwW1Run(ctx);

    /* Bring-up never fails the device: the values above are the result. */
    return STATUS_SUCCESS;
}

static NTSTATUS
RtwEvtReleaseHardware(_In_ WDFDEVICE Device, _In_ WDFCMRESLIST Translated)
{
    PRTW_DEVICE_CONTEXT ctx = RtwGetContext(Device);

    UNREFERENCED_PARAMETER(Translated);
    PAGED_CODE();
    RTW_T("ReleaseHardware: enter");

#ifdef RTW_WIFICX
    if (ctx->WifiMode) {
        RtwEvent(ctx, L"release hardware (device stop or restart)");
    }
    RtwStopWorker(ctx);
    RtwWifiReleaseHardware(ctx);
    InterlockedExchange(&ctx->RadioReady, 0);
#endif
    RtwW1Release(ctx);     /* powers the MAC off first, while BAR 2 is mapped */
#ifdef RTW_WIFICX
    RtwTxFree(ctx);
#endif
    RtwFreeDma(ctx);
    RtwFreeFirmware(ctx);
    if (ctx->Mmio != NULL) {
        MmUnmapIoSpace(ctx->Mmio, ctx->MmioLength);
        ctx->Mmio = NULL;
        ctx->MmioLength = 0;
    }
    return STATUS_SUCCESS;
}

/* W2 runs here (W4: the radio comes up here): the interrupt is connected and enabled by now */
static NTSTATUS
RtwEvtD0EntryPostInterruptsEnabled(_In_ WDFDEVICE Device, _In_ WDF_POWER_DEVICE_STATE PreviousState)
{
    PRTW_DEVICE_CONTEXT ctx = RtwGetContext(Device);

    UNREFERENCED_PARAMETER(PreviousState);
    PAGED_CODE();

#ifdef RTW_WIFICX
    if (ctx->WifiMode) {
        RTW_T("D0EntryPostInterruptsEnabled: enter (interrupt connected)");
        RtwW4D0EntryPost(ctx);
        RTW_T("D0EntryPostInterruptsEnabled: leave, interrupts %u, DPCs %u", ctx->Core.irq.isr_ours,
              ctx->Core.irq.dpc);
        return STATUS_SUCCESS;
    }
#endif
    RtwW2Run(ctx);
    return STATUS_SUCCESS;
}

#ifdef RTW_WIFICX
/* W4 only: after a low-power state the MAC is off and starts again here */
static NTSTATUS
RtwEvtD0Entry(_In_ WDFDEVICE Device, _In_ WDF_POWER_DEVICE_STATE PreviousState)
{
    UNREFERENCED_PARAMETER(PreviousState);
    RTW_T("D0Entry");
    return RtwW4D0Entry(RtwGetContext(Device));
}

static NTSTATUS
RtwEvtD0ExitPreInterruptsDisabled(_In_ WDFDEVICE Device, _In_ WDF_POWER_DEVICE_STATE TargetState)
{
    UNREFERENCED_PARAMETER(TargetState);
    RtwW4D0Exit(RtwGetContext(Device));
    return STATUS_SUCCESS;
}

/* the worker runs from PrepareHardware on; this only covers a start where it could not */
static NTSTATUS
RtwEvtSelfManagedIoInit(_In_ WDFDEVICE Device)
{
    RTW_T("SelfManagedIoInit");
    return RtwStartWorker(RtwGetContext(Device));
}

static NTSTATUS
RtwEvtSelfManagedIoSuspend(_In_ WDFDEVICE Device)
{
    PRTW_DEVICE_CONTEXT ctx = RtwGetContext(Device);

    /* before D0 exit: the worker stops touching the radio, and requests
     * until the restart are failed at once (WiFiCx may wait for one) */
    RtwEvent(ctx, L"self-managed I/O suspend (power down or restart)");
    RtwStopWorker(ctx);
    RtwWifiPause(ctx);
    return STATUS_SUCCESS;
}

static NTSTATUS
RtwEvtSelfManagedIoRestart(_In_ WDFDEVICE Device)
{
    PRTW_DEVICE_CONTEXT ctx = RtwGetContext(Device);

    RtwWifiResume(ctx);
    return RtwStartWorker(ctx);
}

static VOID
RtwEvtDeviceCleanup(_In_ WDFOBJECT Object)
{
    PRTW_DEVICE_CONTEXT ctx = RtwGetContext((WDFDEVICE)Object);

    RtwStopWorker(ctx);
    RtwWifiCleanup(ctx);
    if (ctx->ScanStore != NULL) {
        ExFreePoolWithTag(ctx->ScanStore, RTW_POOL_TAG);
        ctx->ScanStore = NULL;
    }
}

/* Mode (REG_SZ) and the setup class, before the device exists: wificx under Class Net is W4. */
static BOOLEAN
ReadWifiMode(_In_ PWDFDEVICE_INIT DeviceInit)
{
    DECLARE_CONST_UNICODE_STRING(modeName, L"Mode");
    DECLARE_CONST_UNICODE_STRING(wificx, L"wificx");
    DECLARE_CONST_UNICODE_STRING(netClass, L"{4d36e972-e325-11ce-bfc1-08002be10318}");
    WCHAR buf[64];
    UNICODE_STRING value, got;
    WDFKEY key;
    ULONG len = 0;
    BOOLEAN mode = FALSE;

    value.Buffer = buf;
    value.Length = 0;
    value.MaximumLength = (USHORT)sizeof(buf) - sizeof(WCHAR);
    if (NT_SUCCESS(WdfFdoInitOpenRegistryKey(DeviceInit, PLUGPLAY_REGKEY_DEVICE, KEY_READ,
                                             WDF_NO_OBJECT_ATTRIBUTES, &key))) {
        if (NT_SUCCESS(WdfRegistryQueryUnicodeString(key, &modeName, NULL, &value))) {
            mode = RtlEqualUnicodeString(&value, &wificx, TRUE);
        }
        WdfRegistryClose(key);
    }
    if (!mode) {
        return FALSE;
    }
    RtlZeroMemory(buf, sizeof(buf));
    if (!NT_SUCCESS(WdfFdoInitQueryProperty(DeviceInit, DevicePropertyClassGuid, sizeof(buf) - sizeof(WCHAR), buf,
                                            &len))) {
        return FALSE;
    }
    RtlInitUnicodeString(&got, buf);
    return RtlEqualUnicodeString(&got, &netClass, TRUE);
}
#endif

static NTSTATUS
RtwEvtDeviceAdd(_In_ WDFDRIVER Driver, _Inout_ PWDFDEVICE_INIT DeviceInit)
{
    WDF_PNPPOWER_EVENT_CALLBACKS pnp;
    WDF_OBJECT_ATTRIBUTES attrs;
    WDFDEVICE device;
    PRTW_DEVICE_CONTEXT ctx;
    NTSTATUS status;

    BOOLEAN wifi = FALSE;

    UNREFERENCED_PARAMETER(Driver);
    PAGED_CODE();

#ifdef RTW_WIFICX
    wifi = ReadWifiMode(DeviceInit);
    RTW_T("DeviceAdd: enter, wifi mode %u", wifi);
    if (wifi) {
        status = NetDeviceInitConfig(DeviceInit);
        RTW_T("DeviceAdd: NetDeviceInitConfig 0x%08X, next WifiDeviceInitConfig", (ULONG)status);
        if (NT_SUCCESS(status)) {
            status = RtwWifiPreDeviceCreate(DeviceInit);
        }
        RTW_T("DeviceAdd: WifiDeviceInitConfig 0x%08X, next WdfDeviceCreate", (ULONG)status);
        if (!NT_SUCCESS(status)) {
            RTW_LOG("WiFiCx init config failed 0x%08X", status);
            return status;
        }
    }
#endif

    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnp);
    pnp.EvtDevicePrepareHardware = RtwEvtPrepareHardware;
    pnp.EvtDeviceReleaseHardware = RtwEvtReleaseHardware;
    pnp.EvtDeviceD0EntryPostInterruptsEnabled = RtwEvtD0EntryPostInterruptsEnabled;
#ifdef RTW_WIFICX
    if (wifi) {
        pnp.EvtDeviceD0Entry = RtwEvtD0Entry;
        pnp.EvtDeviceD0ExitPreInterruptsDisabled = RtwEvtD0ExitPreInterruptsDisabled;
        pnp.EvtDeviceSelfManagedIoInit = RtwEvtSelfManagedIoInit;
        pnp.EvtDeviceSelfManagedIoSuspend = RtwEvtSelfManagedIoSuspend;
        pnp.EvtDeviceSelfManagedIoRestart = RtwEvtSelfManagedIoRestart;
    }
#endif
    WdfDeviceInitSetPnpPowerEventCallbacks(DeviceInit, &pnp);

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attrs, RTW_DEVICE_CONTEXT);
#ifdef RTW_WIFICX
    attrs.EvtCleanupCallback = RtwEvtDeviceCleanup;
#endif
    status = WdfDeviceCreate(&DeviceInit, &attrs, &device);
    if (!NT_SUCCESS(status)) {
        RTW_LOG("WdfDeviceCreate failed 0x%08X", status);
        return status;
    }
    RTW_T("DeviceAdd: device created");
    ctx = RtwGetContext(device);
    ctx->Device = device;
    ctx->DmaStatus = STATUS_PENDING;
    ctx->WifiMode = wifi;
    KeInitializeEvent(&ctx->WakeEvent, SynchronizationEvent, FALSE);
#ifdef RTW_WIFICX
    KeInitializeSpinLock(&ctx->DataLock);
    RtwRegString(ctx, L"ActiveMode", L"%s", wifi ? L"wificx (W4)" : L"bring-up (StopAfter)");
    if (wifi) {
        ctx->ScanStore = (rtw_scan_store *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(rtw_scan_store),
                                                            RTW_POOL_TAG);
        if (ctx->ScanStore == NULL) {
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        status = RtwWifiPostDeviceCreate(ctx);
        RtwRegULong(ctx, L"WifiInitStatus", (ULONG)status);
        if (!NT_SUCCESS(status)) {
            return status;
        }
        /* the interrupt always: the radio needs the RX path */
        status = RtwW2CreateInterrupt(ctx);
        RtwRegULong(ctx, L"InterruptCreateStatus", (ULONG)status);
        if (!NT_SUCCESS(status)) {
            return status;
        }
        RTW_T("DeviceAdd: leave");
        return STATUS_SUCCESS;
    }
#endif

    /*
     * The stop point decides whether the INTx line is connected at all: the
     * probe and W1 never connect it. Disable 1 implies no interrupt either.
     */
    {
        ULONG disable = 0;

        ctx->Stage = RtwReadStage(ctx);
        if (NT_SUCCESS(RtwRegQueryULong(ctx, L"Disable", &disable)) && disable) {
            ctx->Stage = RTW_STAGE_PROBE;
        }
    }
    if (ctx->Stage >= RTW_STAGE_W2) {
        status = RtwW2CreateInterrupt(ctx);
        RtwRegULong(ctx, L"InterruptCreateStatus", (ULONG)status);
    }
    return STATUS_SUCCESS;
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    WDF_DRIVER_CONFIG config;
    NTSTATUS status;

    RTW_T("DriverEntry: loaded, class extensions bound");
    WDF_DRIVER_CONFIG_INIT(&config, RtwEvtDeviceAdd);
    status = WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &config, WDF_NO_HANDLE);
    if (!NT_SUCCESS(status)) {
        RTW_LOG("WdfDriverCreate failed 0x%08X", status);
    }
    return status;
}
