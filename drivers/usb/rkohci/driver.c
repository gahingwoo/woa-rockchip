/*
 * driver.c - rkohci: OHCI host controller driver on UCX for the RK3588 USB
 * 2.0 hosts' full and low speed companions
 *
 * A KMDF client of the USB host controller extension (ucx01000) for
 * ACPI\RKCP0D21 (\_SB.OHC0, OHC1 in edk2-rk3588 Usb2Host.asl). Windows on
 * ARM64 ships no OHCI driver, so a USB 1.1 keyboard or mouse that the EHCI
 * partner hands over (or that sits behind a full speed hub) had nothing to
 * drive it. UCX enumerates a root hub with USB 2.0 ports and usbhub3 runs
 * on it as on any xHCI root hub.
 *
 * This file: the WDF device, its resources, power and the interrupt.
 * platform.c: clock, reset and PHY checks before the first register
 * access, and the Disable and ProbeOnly switches. hc.c: controller start and the schedule. roothub.c: the root hub.
 * usbdevice.c: devices and endpoints. transfer.c: transfers.
 * DESIGN.md says what is untested.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "rkohci.h"

DRIVER_INITIALIZE DriverEntry;
static EVT_WDF_DRIVER_DEVICE_ADD OhciEvtDeviceAdd;
static EVT_WDF_DEVICE_PREPARE_HARDWARE OhciEvtPrepareHardware;
static EVT_WDF_DEVICE_RELEASE_HARDWARE OhciEvtReleaseHardware;
static EVT_WDF_DEVICE_D0_ENTRY OhciEvtD0Entry;
static EVT_WDF_DEVICE_D0_EXIT OhciEvtD0Exit;
static EVT_WDF_DEVICE_D0_ENTRY_POST_INTERRUPTS_ENABLED OhciEvtD0EntryPostInterruptsEnabled;
static EVT_WDF_INTERRUPT_ENABLE OhciEvtInterruptEnable;
static EVT_WDF_INTERRUPT_DISABLE OhciEvtInterruptDisable;
static EVT_WDF_INTERRUPT_ISR OhciEvtIsr;
static EVT_WDF_INTERRUPT_DPC OhciEvtDpc;
static EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL OhciEvtIoDeviceControl;
static EVT_UCX_CONTROLLER_QUERY_USB_CAPABILITY OhciEvtQueryUsbCapability;
static EVT_UCX_CONTROLLER_GET_CURRENT_FRAMENUMBER OhciEvtGetCurrentFrameNumber;
static EVT_UCX_CONTROLLER_RESET OhciEvtControllerReset;

NTSTATUS
DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    WDF_DRIVER_CONFIG config;

    WDF_DRIVER_CONFIG_INIT(&config, OhciEvtDeviceAdd);
    config.DriverPoolTag = RKOHCI_TAG;
    return WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES,
                           &config, WDF_NO_HANDLE);
}

static NTSTATUS
OhciEvtDeviceAdd(WDFDRIVER Driver, PWDFDEVICE_INIT DeviceInit)
{
    WDF_PNPPOWER_EVENT_CALLBACKS pnp;
    WDF_OBJECT_ATTRIBUTES attributes;
    WDF_IO_QUEUE_CONFIG queueConfig;
    WDF_INTERRUPT_CONFIG interruptConfig;
    WDF_DPC_CONFIG dpcConfig;
    WDF_TIMER_CONFIG timerConfig;
    WDF_WORKITEM_CONFIG workConfig;
    UCX_CONTROLLER_CONFIG ucxConfig;
    POHCI_CONTROLLER Hc;
    WDFDEVICE device;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(Driver);

    status = UcxInitializeDeviceInit(DeviceInit);
    if (!NT_SUCCESS(status))
        return status;

    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnp);
    pnp.EvtDevicePrepareHardware = OhciEvtPrepareHardware;
    pnp.EvtDeviceReleaseHardware = OhciEvtReleaseHardware;
    pnp.EvtDeviceD0Entry = OhciEvtD0Entry;
    pnp.EvtDeviceD0Exit = OhciEvtD0Exit;
    pnp.EvtDeviceD0EntryPostInterruptsEnabled = OhciEvtD0EntryPostInterruptsEnabled;
    WdfDeviceInitSetPnpPowerEventCallbacks(DeviceInit, &pnp);

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attributes, OHCI_FDO_CONTEXT);
    status = WdfDeviceCreate(&DeviceInit, &attributes, &device);
    if (!NT_SUCCESS(status))
        return status;

    Hc = &OhciFdoContext(device)->Controller;
    OhciFdoContext(device)->Hc = Hc;
    Hc->Device = device;

    status = WdfSpinLockCreate(WDF_NO_OBJECT_ATTRIBUTES, &Hc->Lock);
    if (!NT_SUCCESS(status))
        return status;

    WDF_INTERRUPT_CONFIG_INIT(&interruptConfig, OhciEvtIsr, OhciEvtDpc);
    interruptConfig.EvtInterruptEnable = OhciEvtInterruptEnable;
    interruptConfig.EvtInterruptDisable = OhciEvtInterruptDisable;
    status = WdfInterruptCreate(device, &interruptConfig, WDF_NO_OBJECT_ATTRIBUTES, &Hc->Interrupt);
    if (!NT_SUCCESS(status))
        return status;

    WDF_DPC_CONFIG_INIT(&dpcConfig, OhciEvtCompletionDpc);
    WDF_OBJECT_ATTRIBUTES_INIT(&attributes);
    attributes.ParentObject = device;
    status = WdfDpcCreate(&dpcConfig, &attributes, &Hc->CompletionDpc);
    if (!NT_SUCCESS(status))
        return status;

    WDF_TIMER_CONFIG_INIT_PERIODIC(&timerConfig, OhciEvtWatchdog, 100);
    WDF_OBJECT_ATTRIBUTES_INIT(&attributes);
    attributes.ParentObject = device;
    status = WdfTimerCreate(&timerConfig, &attributes, &Hc->Watchdog);
    if (!NT_SUCCESS(status))
        return status;

    WDF_WORKITEM_CONFIG_INIT(&workConfig, OhciEvtReportWork);
    WDF_OBJECT_ATTRIBUTES_INIT(&attributes);
    attributes.ParentObject = device;
    status = WdfWorkItemCreate(&workConfig, &attributes, &Hc->ReportWork);
    if (!NT_SUCCESS(status))
        return status;

    WDF_TIMER_CONFIG_INIT(&timerConfig, OhciEvtResetTimer);
    WDF_OBJECT_ATTRIBUTES_INIT(&attributes);
    attributes.ParentObject = device;
    status = WdfTimerCreate(&timerConfig, &attributes, &Hc->ResetTimer);
    if (!NT_SUCCESS(status))
        return status;

    WDF_TIMER_CONFIG_INIT(&timerConfig, OhciEvtAddressTimer);
    WDF_OBJECT_ATTRIBUTES_INIT(&attributes);
    attributes.ParentObject = device;
    status = WdfTimerCreate(&timerConfig, &attributes, &Hc->AddressTimer);
    if (!NT_SUCCESS(status))
        return status;

    /* IOCTLs to the controller: UCX's (USB_GET_ROOT_HUB_NAME and the like). */
    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&queueConfig, WdfIoQueueDispatchParallel);
    queueConfig.EvtIoDeviceControl = OhciEvtIoDeviceControl;
    status = WdfIoQueueCreate(device, &queueConfig, WDF_NO_OBJECT_ATTRIBUTES, WDF_NO_HANDLE);
    if (!NT_SUCCESS(status))
        return status;

    UCX_CONTROLLER_CONFIG_INIT(&ucxConfig, "Rockchip OHCI (RKCP0D21)");
    UCX_CONTROLLER_CONFIG_SET_ACPI_INFO(&ucxConfig, "RKCP", "0D21", "0");
    ucxConfig.EvtControllerQueryUsbCapability = OhciEvtQueryUsbCapability;
    ucxConfig.EvtControllerGetCurrentFrameNumber = OhciEvtGetCurrentFrameNumber;
    ucxConfig.EvtControllerUsbDeviceAdd = OhciEvtUsbDeviceAdd;
    ucxConfig.EvtControllerReset = OhciEvtControllerReset;

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attributes, OHCI_UCX_CONTEXT);
    status = UcxControllerCreate(device, &ucxConfig, &attributes, &Hc->Ucx);
    if (!NT_SUCCESS(status))
        return status;
    OhciUcxContext(Hc->Ucx)->Hc = Hc;

    return OhciRootHubCreate(Hc);
}

static NTSTATUS
OhciEvtPrepareHardware(WDFDEVICE Device, WDFCMRESLIST Raw, WDFCMRESLIST Translated)
{
    POHCI_CONTROLLER Hc = OhciFdoContext(Device)->Hc;
    ULONG i, n = WdfCmResourceListGetCount(Translated);
    PCM_PARTIAL_RESOURCE_DESCRIPTOR mem = NULL;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(Raw);

    /*
     * Nothing is mapped or read before the switches and the platform
     * checks (platform.c): an OHCI access without its clock stalls the
     * SoC, which no status code can report.
     */
    OhciReadConfig(Hc);
    if (Hc->CfgDisable) {
        DbgPrintEx(DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL,
                   "rkohci: Disable is set, not starting\n");
        return STATUS_NOT_SUPPORTED;
    }

    for (i = 0; i < n; i++) {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR d = WdfCmResourceListGetDescriptor(Translated, i);
        if (d != NULL && d->Type == CmResourceTypeMemory && mem == NULL)
            mem = d;
    }
    if (mem == NULL || mem->u.Memory.Length < OHCI_REG_SPAN)
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    Hc->RegsPa = (ULONGLONG)mem->u.Memory.Start.QuadPart;

    if (!Hc->CfgSkipPlatformCheck) {
        status = OhciPlatformCheck(Hc);
        if (!NT_SUCCESS(status))
            return status;
    }
    if (Hc->CfgProbeOnly == 1)
        return STATUS_DEVICE_NOT_READY;

    Hc->RegsLength = OHCI_REG_SPAN;
    Hc->Regs = (PUCHAR)MmMapIoSpaceEx(mem->u.Memory.Start, Hc->RegsLength,
                                      PAGE_READWRITE | PAGE_NOCACHE);
    if (Hc->Regs == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    if (Hc->CfgProbeOnly != 0) {
        OhciProbeRegisters(Hc);
        return STATUS_DEVICE_NOT_READY;
    }

    OhciStage(Hc, OHCI_STAGE_START);
    if ((OhciRead(Hc, OHCI_REVISION) & 0xFF) != 0x10)
        return STATUS_DEVICE_CONFIGURATION_ERROR;

    /* The port count is wanted by UCX before the first port request. */
    Hc->RhDescA = OhciRead(Hc, OHCI_RH_DESCRIPTOR_A);
    Hc->NumPorts = min(Hc->RhDescA & OHCI_RHA_NDP_MASK, (ULONG)OHCI_MAX_PORTS);
    if (Hc->NumPorts == 0)
        return STATUS_DEVICE_CONFIGURATION_ERROR;

    status = OhciAllocateDma(Hc);
    if (NT_SUCCESS(status))
        OhciReport(Hc, L"ProbeStage", OHCI_STAGE_STARTED, FALSE);
    return status;
}

static NTSTATUS
OhciEvtReleaseHardware(WDFDEVICE Device, WDFCMRESLIST Translated)
{
    POHCI_CONTROLLER Hc = OhciFdoContext(Device)->Hc;
    PUCHAR regs;

    UNREFERENCED_PARAMETER(Translated);
    /* under the lock: whoever holds it may be between two register accesses */
    WdfSpinLockAcquire(Hc->Lock);
    regs = Hc->Regs;
    Hc->Regs = NULL;
    WdfSpinLockRelease(Hc->Lock);
    if (regs != NULL)
        MmUnmapIoSpace(regs, Hc->RegsLength);
    return STATUS_SUCCESS;
}

static NTSTATUS
OhciEvtD0Entry(WDFDEVICE Device, WDF_POWER_DEVICE_STATE PreviousState)
{
    POHCI_CONTROLLER Hc = OhciFdoContext(Device)->Hc;
    NTSTATUS status;

    OhciStage(Hc, OHCI_STAGE_D0_ENTRY);
    /*
     * Back from hibernation the board was off: clocks and PHY are as the
     * firmware left them, and PrepareHardware, which checks and mends that
     * before the first register access, does not run again.
     */
    if (PreviousState != WdfPowerDeviceD3Final && !Hc->CfgSkipPlatformCheck) {
        status = OhciPlatformCheck(Hc);
        if (!NT_SUCCESS(status))
            return status;
    }
    status = OhciStart(Hc);
    if (!NT_SUCCESS(status))
        return status;
    OhciStage(Hc, OHCI_STAGE_START_DONE);
    WdfTimerStart(Hc->Watchdog, WDF_REL_TIMEOUT_IN_MS(100));
    /* KMDF connects and enables the interrupt after this returns. */
    OhciStage(Hc, OHCI_STAGE_D0_DONE);
    return STATUS_SUCCESS;
}

/* The interrupt is connected; KMDF holds its lock here and in the disable. */
static NTSTATUS
OhciEvtInterruptEnable(WDFINTERRUPT Interrupt, WDFDEVICE Device)
{
    POHCI_CONTROLLER Hc = OhciFdoContext(Device)->Hc;

    UNREFERENCED_PARAMETER(Interrupt);
    Hc->IrqConnected = TRUE;
    OhciInterruptsOn(Hc);
    return STATUS_SUCCESS;
}

static NTSTATUS
OhciEvtInterruptDisable(WDFINTERRUPT Interrupt, WDFDEVICE Device)
{
    POHCI_CONTROLLER Hc = OhciFdoContext(Device)->Hc;

    UNREFERENCED_PARAMETER(Interrupt);
    Hc->IrqConnected = FALSE;
    if (Hc->Regs != NULL) {
        OhciWrite(Hc, OHCI_INTERRUPT_DISABLE, OHCI_INT_MIE);
        (VOID)OhciRead(Hc, OHCI_INTERRUPT_ENABLE);  /* the write arrives before the disconnect */
    }
    return STATUS_SUCCESS;
}

static NTSTATUS
OhciEvtD0EntryPostInterruptsEnabled(WDFDEVICE Device, WDF_POWER_DEVICE_STATE PreviousState)
{
    POHCI_CONTROLLER Hc = OhciFdoContext(Device)->Hc;

    UNREFERENCED_PARAMETER(PreviousState);
    OhciStage(Hc, OHCI_STAGE_INT_CONNECTED);
    return STATUS_SUCCESS;
}

static NTSTATUS
OhciEvtD0Exit(WDFDEVICE Device, WDF_POWER_DEVICE_STATE TargetState)
{
    POHCI_CONTROLLER Hc = OhciFdoContext(Device)->Hc;

    UNREFERENCED_PARAMETER(TargetState);
    WdfTimerStop(Hc->Watchdog, TRUE);
    WdfTimerStop(Hc->ResetTimer, TRUE);
    OhciStop(Hc);
    return STATUS_SUCCESS;
}

/*
 * The ISR masks MIE and leaves every status bit to the DPC: WDH must stay
 * set until the done head has been read (the controller does not write the
 * HCCA done head while it is set), and RHSC needs the hub driver.
 *
 * MIE lives in HcInterruptEnable only: HcInterruptStatus bit 31 is
 * reserved and reads 0. The first version tested MIE in status & enable,
 * so it never claimed an interrupt; the level line stayed high and the
 * CPU it was routed to took it forever at DIRQL (2026-12-16 board hang,
 * right after D0Entry, when the SF interrupt enabled by OhciStart fired).
 *
 * The line is exclusive, so an unclaimed interrupt comes straight back.
 * More than OHCI_ISR_STORM_PER_SECOND entries in a second, claimed or not,
 * and every source is disabled and the ISR claims: the device dies, the
 * system lives, and the report work item writes what was pending.
 */
static BOOLEAN
OhciEvtIsr(WDFINTERRUPT Interrupt, ULONG MessageId)
{
    POHCI_CONTROLLER Hc = OhciFdoContext(WdfInterruptGetDevice(Interrupt))->Hc;
    ULONG status, enable;
    ULONGLONG now;

    UNREFERENCED_PARAMETER(MessageId);

    if (Hc->IsrCount++ == 0)
        OhciMark(Hc, OHCI_STAGE_FIRST_ISR);
    now = KeQueryInterruptTime();
    if (now - Hc->IsrWindowStart >= 10000000ULL) {
        Hc->IsrWindowStart = now;
        Hc->IsrWindowCount = 0;
    }
    if (++Hc->IsrWindowCount > Hc->IsrMaxPerSecond)
        Hc->IsrMaxPerSecond = Hc->IsrWindowCount;

    if (Hc->Regs == NULL) {
        Hc->IsrUnclaimed++;
        return FALSE;
    }

    if (Hc->IsrWindowCount > OHCI_ISR_STORM_PER_SECOND) {
        if (!Hc->Storm) {
            Hc->StormEnable = OhciRead(Hc, OHCI_INTERRUPT_ENABLE);
            Hc->StormStatus = OhciRead(Hc, OHCI_INTERRUPT_STATUS);
            Hc->Storm = TRUE;
            OhciMark(Hc, OHCI_STAGE_STORM);
        }
        OhciWrite(Hc, OHCI_INTERRUPT_DISABLE, 0xFFFFFFFF);
        (VOID)OhciRead(Hc, OHCI_INTERRUPT_ENABLE);
        return TRUE;
    }

    if (!Hc->Started) {
        Hc->IsrUnclaimed++;
        return FALSE;
    }
    enable = OhciRead(Hc, OHCI_INTERRUPT_ENABLE);
    status = OhciRead(Hc, OHCI_INTERRUPT_STATUS);
    if (status == 0xFFFFFFFF || !(enable & OHCI_INT_MIE) ||
        !(status & enable & ~OHCI_INT_MIE)) {
        Hc->IsrUnclaimed++;
        return FALSE;
    }
    Hc->IsrLastStatus = status & enable;
    OhciWrite(Hc, OHCI_INTERRUPT_DISABLE, OHCI_INT_MIE);
    (VOID)OhciRead(Hc, OHCI_INTERRUPT_ENABLE);  /* the write reaches it before EOI */
    WdfInterruptQueueDpcForIsr(Interrupt);
    return TRUE;
}

static VOID
OhciEvtDpc(WDFINTERRUPT Interrupt, WDFOBJECT AssociatedObject)
{
    POHCI_CONTROLLER Hc = OhciFdoContext(WdfInterruptGetDevice(Interrupt))->Hc;

    UNREFERENCED_PARAMETER(AssociatedObject);
    OhciInterruptDpcWork(Hc);
    /* What the work deferred is completed here, off the submitting thread. */
    OhciEvtCompletionDpc(Hc->CompletionDpc);
}

static VOID
OhciEvtIoDeviceControl(WDFQUEUE Queue, WDFREQUEST Request, size_t OutputBufferLength,
                       size_t InputBufferLength, ULONG IoControlCode)
{
    if (UcxIoDeviceControl(WdfIoQueueGetDevice(Queue), Request, OutputBufferLength,
                           InputBufferLength, IoControlCode))
        return;
    WdfRequestComplete(Request, STATUS_INVALID_DEVICE_REQUEST);
}

/* No chained MDLs, streams, selective or function suspend, TT handling. */
static NTSTATUS
OhciEvtQueryUsbCapability(UCXCONTROLLER UcxController, PGUID CapabilityType,
                          ULONG OutputBufferLength, PVOID OutputBuffer, PULONG ResultLength)
{
    UNREFERENCED_PARAMETER(UcxController);
    UNREFERENCED_PARAMETER(CapabilityType);
    UNREFERENCED_PARAMETER(OutputBufferLength);
    UNREFERENCED_PARAMETER(OutputBuffer);
    *ResultLength = 0;
    return STATUS_NOT_SUPPORTED;
}

static NTSTATUS
OhciEvtGetCurrentFrameNumber(UCXCONTROLLER UcxController, PULONG FrameNumber)
{
    POHCI_CONTROLLER Hc = OhciUcxContext(UcxController)->Hc;

    *FrameNumber = (Hc->Started && Hc->Regs != NULL) ? OhciFrameNumber(Hc) : 0;
    return STATUS_SUCCESS;
}

/*
 * UCX asks for a reset after UcxControllerNeedsReset (an unrecoverable
 * error). OhciStart resets the bus, so every device is back at address 0:
 * the transfers end, and UCX is told that the state is gone, for the hub
 * driver to enumerate the devices again. The schedule memory is kept.
 */
static VOID
OhciEvtControllerReset(UCXCONTROLLER UcxController)
{
    POHCI_CONTROLLER Hc = OhciUcxContext(UcxController)->Hc;
    UCX_CONTROLLER_RESET_COMPLETE_INFO info;
    NTSTATUS status;

    OhciStop(Hc);
    WdfSpinLockAcquire(Hc->Lock);
    OhciFailAll(Hc);
    WdfSpinLockRelease(Hc->Lock);
    status = OhciStart(Hc);
    if (!NT_SUCCESS(status)) {
        UcxControllerSetFailed(UcxController);
        return;
    }
    WdfInterruptAcquireLock(Hc->Interrupt);
    OhciInterruptsOn(Hc);
    WdfInterruptReleaseLock(Hc->Interrupt);
    UCX_CONTROLLER_RESET_COMPLETE_INFO_INIT(&info, UcxControllerStateLost, TRUE);
    UcxControllerResetComplete(UcxController, &info);
}
