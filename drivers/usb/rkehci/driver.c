/*
 * driver.c - rkehci: EHCI host controller driver on UCX for the USB 2.0
 * hosts of the RK3566 and RK3588
 *
 * A KMDF client of the USB host controller extension (ucx01000) for
 * ACPI\RKCP0D20, the pair of rkohci. It exists for the Windows builds whose
 * inbox usbehci cannot run on these SoCs (before 24H2: exclusive accesses to
 * uncached descriptors, WHEA 0x124).
 *
 * This file: the WDF device, its resources, power, the interrupt and the
 * timers. ehci_core.c: the controller itself, without Windows. platform.c:
 * settings, clock checks, the start guard. roothub.c, usbdevice.c: the UCX
 * callbacks. isoch.c: isochronous requests. transfer.c: the other requests,
 * bounce memory, completion. DESIGN.md has
 * the design and what is not tested.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include <initguid.h>     /* GUID_USB_CAPABILITY_* get their storage here */
#include "rkehci.h"

DRIVER_INITIALIZE DriverEntry;
static EVT_WDF_DRIVER_DEVICE_ADD RkEhciEvtDeviceAdd;
static EVT_WDF_DEVICE_PREPARE_HARDWARE RkEhciEvtPrepareHardware;
static EVT_WDF_DEVICE_RELEASE_HARDWARE RkEhciEvtReleaseHardware;
static EVT_WDF_DEVICE_D0_ENTRY RkEhciEvtD0Entry;
static EVT_WDF_DEVICE_D0_EXIT RkEhciEvtD0Exit;
static EVT_WDF_INTERRUPT_ISR RkEhciEvtIsr;
static EVT_WDF_INTERRUPT_DPC RkEhciEvtDpc;
static EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL RkEhciEvtIoDeviceControl;
static EVT_UCX_CONTROLLER_QUERY_USB_CAPABILITY RkEhciEvtQueryUsbCapability;
static EVT_UCX_CONTROLLER_GET_CURRENT_FRAMENUMBER RkEhciEvtGetCurrentFrameNumber;
static EVT_UCX_CONTROLLER_RESET RkEhciEvtControllerReset;

/* ---- What the core asks for (ehci_core.h) ---- */

EU32 EhciOsRead(void *Os, EU32 Reg)
{
    return READ_REGISTER_ULONG((volatile ULONG *)(((PRKEHCI)Os)->Regs + Reg));
}

void EhciOsWrite(void *Os, EU32 Reg, EU32 Value)
{
    WRITE_REGISTER_ULONG((volatile ULONG *)(((PRKEHCI)Os)->Regs + Reg), Value);
}

/*
 * Descriptor stores must reach memory before the store that hands them over
 * and before a register write, and loads after a token must not pass it: a
 * full-system DSB, since the controller is outside the CPUs' shareable domain.
 */
void EhciOsBarrier(void)
{
#if defined(_M_ARM64)
    __dsb(_ARM64_BARRIER_SY);
#else
    KeMemoryBarrier();
#endif
}

void EhciOsSleepMs(void *Os, EU32 Ms)
{
    LARGE_INTEGER t;

    UNREFERENCED_PARAMETER(Os);
    t.QuadPart = -10000LL * Ms;
    KeDelayExecutionThread(KernelMode, FALSE, &t);
}

EU32 EhciOsNowMs(void *Os)
{
    UNREFERENCED_PARAMETER(Os);
    return (EU32)(KeQueryInterruptTime() / 10000);
}

/* Hc->Lock held. An earlier tick wins; EhciCoreTick says when it wants the next. */
void EhciOsArmTick(void *Os, EU32 Ms)
{
    PRKEHCI Hc = (PRKEHCI)Os;
    ULONG due = EhciOsNowMs(Os) + Ms;

    if (Hc->TickArmed && (LONG)(due - Hc->TickDue) >= 0)
        return;
    Hc->TickArmed = TRUE;
    Hc->TickDue = due;
    WdfTimerStart(Hc->TickTimer, WDF_REL_TIMEOUT_IN_MS(Ms));
}

/* ---- Device ---- */

NTSTATUS
DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    WDF_DRIVER_CONFIG config;

    WDF_DRIVER_CONFIG_INIT(&config, RkEhciEvtDeviceAdd);
    config.DriverPoolTag = RKEHCI_TAG;
    return WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES,
                           &config, WDF_NO_HANDLE);
}

static NTSTATUS
RkEhciCreateTimer(PRKEHCI Hc, PFN_WDF_TIMER Evt, ULONG Period, WDFTIMER *Timer)
{
    WDF_TIMER_CONFIG config;
    WDF_OBJECT_ATTRIBUTES attributes;

    WDF_TIMER_CONFIG_INIT_PERIODIC(&config, Evt, Period);
    WDF_OBJECT_ATTRIBUTES_INIT(&attributes);
    attributes.ParentObject = Hc->Device;
    return WdfTimerCreate(&config, &attributes, Timer);
}

static NTSTATUS
RkEhciEvtDeviceAdd(WDFDRIVER Driver, PWDFDEVICE_INIT DeviceInit)
{
    WDF_PNPPOWER_EVENT_CALLBACKS pnp;
    WDF_OBJECT_ATTRIBUTES attributes;
    WDF_IO_QUEUE_CONFIG queueConfig;
    WDF_INTERRUPT_CONFIG interruptConfig;
    WDF_DPC_CONFIG dpcConfig;
    WDF_WORKITEM_CONFIG workConfig;
    UCX_CONTROLLER_CONFIG ucxConfig;
    PRKEHCI Hc;
    WDFDEVICE device;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(Driver);

    status = UcxInitializeDeviceInit(DeviceInit);
    if (!NT_SUCCESS(status))
        return status;

    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnp);
    pnp.EvtDevicePrepareHardware = RkEhciEvtPrepareHardware;
    pnp.EvtDeviceReleaseHardware = RkEhciEvtReleaseHardware;
    pnp.EvtDeviceD0Entry = RkEhciEvtD0Entry;
    pnp.EvtDeviceD0Exit = RkEhciEvtD0Exit;
    WdfDeviceInitSetPnpPowerEventCallbacks(DeviceInit, &pnp);

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attributes, RKEHCI_FDO_CONTEXT);
    status = WdfDeviceCreate(&DeviceInit, &attributes, &device);
    if (!NT_SUCCESS(status))
        return status;

    Hc = &RkEhciFdoContext(device)->Controller;
    RkEhciFdoContext(device)->Hc = Hc;
    Hc->Device = device;
    InitializeListHead(&Hc->IsoDone);

    status = WdfSpinLockCreate(WDF_NO_OBJECT_ATTRIBUTES, &Hc->Lock);
    if (!NT_SUCCESS(status))
        return status;

    WDF_INTERRUPT_CONFIG_INIT(&interruptConfig, RkEhciEvtIsr, RkEhciEvtDpc);
    status = WdfInterruptCreate(device, &interruptConfig, WDF_NO_OBJECT_ATTRIBUTES, &Hc->Interrupt);
    if (!NT_SUCCESS(status))
        return status;

    WDF_DPC_CONFIG_INIT(&dpcConfig, RkEhciEvtCompletionDpc);
    WDF_OBJECT_ATTRIBUTES_INIT(&attributes);
    attributes.ParentObject = device;
    status = WdfDpcCreate(&dpcConfig, &attributes, &Hc->CompletionDpc);
    if (!NT_SUCCESS(status))
        return status;

    status = RkEhciCreateTimer(Hc, RkEhciEvtWatchdog, RKEHCI_WATCHDOG_MS, &Hc->Watchdog);
    if (NT_SUCCESS(status))
        status = RkEhciCreateTimer(Hc, RkEhciEvtTick, 0, &Hc->TickTimer);
    if (NT_SUCCESS(status))
        status = RkEhciCreateTimer(Hc, RkEhciEvtAddressTimer, 0, &Hc->AddressTimer);
    if (!NT_SUCCESS(status))
        return status;

    WDF_WORKITEM_CONFIG_INIT(&workConfig, RkEhciEvtReportWork);
    WDF_OBJECT_ATTRIBUTES_INIT(&attributes);
    attributes.ParentObject = device;
    status = WdfWorkItemCreate(&workConfig, &attributes, &Hc->ReportWork);
    if (!NT_SUCCESS(status))
        return status;

    /* IOCTLs to the controller: UCX's (USB_GET_ROOT_HUB_NAME and the like). */
    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&queueConfig, WdfIoQueueDispatchParallel);
    queueConfig.EvtIoDeviceControl = RkEhciEvtIoDeviceControl;
    status = WdfIoQueueCreate(device, &queueConfig, WDF_NO_OBJECT_ATTRIBUTES, WDF_NO_HANDLE);
    if (!NT_SUCCESS(status))
        return status;

    UCX_CONTROLLER_CONFIG_INIT(&ucxConfig, "Rockchip EHCI (RKCP0D20)");
    UCX_CONTROLLER_CONFIG_SET_ACPI_INFO(&ucxConfig, "RKCP", "0D20", "0");
    ucxConfig.EvtControllerQueryUsbCapability = RkEhciEvtQueryUsbCapability;
    ucxConfig.EvtControllerGetCurrentFrameNumber = RkEhciEvtGetCurrentFrameNumber;
    ucxConfig.EvtControllerUsbDeviceAdd = RkEhciEvtUsbDeviceAdd;
    ucxConfig.EvtControllerReset = RkEhciEvtControllerReset;

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attributes, RKEHCI_UCX_CONTEXT);
    status = UcxControllerCreate(device, &ucxConfig, &attributes, &Hc->Ucx);
    if (!NT_SUCCESS(status))
        return status;
    RkEhciUcxContext(Hc->Ucx)->Hc = Hc;

    return RkEhciRootHubCreate(Hc);
}

static NTSTATUS
RkEhciEvtPrepareHardware(WDFDEVICE Device, WDFCMRESLIST Raw, WDFCMRESLIST Translated)
{
    PRKEHCI Hc = RkEhciFdoContext(Device)->Hc;
    ULONG i, n = WdfCmResourceListGetCount(Translated);
    PCM_PARTIAL_RESOURCE_DESCRIPTOR mem = NULL;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(Raw);

    /*
     * Nothing is mapped or read before the switches and the clock checks: a
     * register access without its clock stalls the SoC for good.
     */
    RkEhciReadConfig(Hc);
    if (Hc->CfgDisable)
        return STATUS_NOT_SUPPORTED;

    for (i = 0; i < n; i++) {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR d = WdfCmResourceListGetDescriptor(Translated, i);
        if (d != NULL && d->Type == CmResourceTypeMemory && mem == NULL)
            mem = d;
    }
    if (mem == NULL || mem->u.Memory.Length < EHCI_REG_SPAN)
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    Hc->RegsPa = (ULONGLONG)mem->u.Memory.Start.QuadPart;

    status = RkEhciStartGuard(Hc);
    if (!NT_SUCCESS(status))
        return status;
    if (!Hc->CfgSkipPlatformCheck) {
        status = RkEhciPlatformCheck(Hc);
        if (!NT_SUCCESS(status)) {
            RkEhciClearGuard(Hc);
            return status;
        }
    }
    if (Hc->CfgProbeOnly) {
        RkEhciClearGuard(Hc);
        return STATUS_DEVICE_NOT_READY;
    }

    Hc->Regs = (PUCHAR)MmMapIoSpaceEx(mem->u.Memory.Start, EHCI_REG_SPAN,
                                      PAGE_READWRITE | PAGE_NOCACHE);
    if (Hc->Regs == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;
    if (!EhciCoreInit(&Hc->Core, Hc))
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    RkEhciReport(Hc, L"ProbeHcsParams", Hc->Core.Hcs, FALSE);
    RkEhciReport(Hc, L"ProbeHccParams", Hc->Core.Hcc, FALSE);
    return RkEhciAllocateDma(Hc);
}

static NTSTATUS
RkEhciEvtReleaseHardware(WDFDEVICE Device, WDFCMRESLIST Translated)
{
    PRKEHCI Hc = RkEhciFdoContext(Device)->Hc;

    UNREFERENCED_PARAMETER(Translated);
    /* Removed or stopped cleanly: not one of the starts the guard counts. */
    RkEhciClearGuard(Hc);
    if (Hc->Regs != NULL) {
        MmUnmapIoSpace(Hc->Regs, EHCI_REG_SPAN);
        Hc->Regs = NULL;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS
RkEhciEvtD0Entry(WDFDEVICE Device, WDF_POWER_DEVICE_STATE PreviousState)
{
    PRKEHCI Hc = RkEhciFdoContext(Device)->Hc;

    Hc->TickArmed = FALSE;
    Hc->Storm = FALSE;
    Hc->IsrWindow = 0;
    Hc->ErrorTold = FALSE;
    (VOID)InterlockedExchange(&Hc->Pending, 0);
    /*
     * After a sleep the controller goes on where it stopped. If its state is
     * gone it is set up again; the ports then report their devices as newly
     * connected and the hub driver enumerates them again.
     */
    if (PreviousState == WdfPowerDeviceD3Final || !EhciCoreResume(&Hc->Core)) {
        if (!EhciCoreStart(&Hc->Core))
            return STATUS_IO_DEVICE_ERROR;
    }
    WdfTimerStart(Hc->Watchdog, WDF_REL_TIMEOUT_IN_MS(RKEHCI_WATCHDOG_MS));
    return STATUS_SUCCESS;
}

static NTSTATUS
RkEhciEvtD0Exit(WDFDEVICE Device, WDF_POWER_DEVICE_STATE TargetState)
{
    PRKEHCI Hc = RkEhciFdoContext(Device)->Hc;

    /* The interrupt is off already; nothing may run while the core stops. */
    WdfTimerStop(Hc->Watchdog, TRUE);
    WdfTimerStop(Hc->TickTimer, TRUE);
    KeFlushQueuedDpcs();
    if (TargetState == WdfPowerDeviceD3Final)
        EhciCoreStop(&Hc->Core);        /* the companion gets the ports */
    else
        EhciCoreSuspend(&Hc->Core);
    WdfSpinLockAcquire(Hc->Lock);
    if (TargetState == WdfPowerDeviceD3Final)
        EhciCoreFailAll(&Hc->Core);
    else
        EhciCoreEndWaits(&Hc->Core);
    WdfSpinLockRelease(Hc->Lock);
    RkEhciComplete(Hc);
    return STATUS_SUCCESS;
}

/* ---- Interrupt ---- */

/*
 * Status bits are acknowledged here and collected for the DPC. The DPC looks
 * at the descriptors after it has taken the bits, so a transfer that ends
 * later raises the line again and nothing is missed.
 */
static BOOLEAN
RkEhciEvtIsr(WDFINTERRUPT Interrupt, ULONG MessageId)
{
    PRKEHCI Hc = RkEhciFdoContext(WdfInterruptGetDevice(Interrupt))->Hc;
    ULONG op = Hc->Core.OpBase, status, enable;
    ULONGLONG now;

    UNREFERENCED_PARAMETER(MessageId);
    if (Hc->Regs == NULL)
        return FALSE;

    now = KeQueryInterruptTime();
    if (now - Hc->IsrWindowStart >= 10000000ULL) {
        Hc->IsrWindowStart = now;
        Hc->IsrWindow = 0;
    }
    Hc->IsrCount++;
    if (++Hc->IsrWindow > Hc->IsrMaxPerSecond)
        Hc->IsrMaxPerSecond = Hc->IsrWindow;
    if (Hc->IsrWindow > RKEHCI_ISR_STORM_PER_SECOND) {
        /* A stuck line: give up the controller, not the system. The watchdog still polls. */
        Hc->Storm = TRUE;
        EhciOsWrite(Hc, op + EHCI_USBINTR, 0);
        (VOID)EhciOsRead(Hc, op + EHCI_USBINTR);
        return TRUE;
    }

    enable = EhciOsRead(Hc, op + EHCI_USBINTR);
    status = EhciOsRead(Hc, op + EHCI_USBSTS);
    if (status == 0xFFFFFFFF || !(status & enable & EHCI_STS_ACK))
        return FALSE;
    status &= enable & EHCI_STS_ACK;
    EhciOsWrite(Hc, op + EHCI_USBSTS, status);
    (VOID)EhciOsRead(Hc, op + EHCI_USBSTS);     /* the write reaches it before EOI */
    Hc->IsrLastStatus = status;
    (VOID)InterlockedOr(&Hc->Pending, (LONG)status);
    WdfInterruptQueueDpcForIsr(Interrupt);
    return TRUE;
}

/* The core's interrupt work, then what it found, off the lock. */
static VOID
RkEhciService(PRKEHCI Hc, ULONG Status)
{
    ULONG events;
    BOOLEAN reset = FALSE;

    WdfSpinLockAcquire(Hc->Lock);
    events = EhciCoreInterrupt(&Hc->Core, Status);
    RkEhciCheckTimeouts(Hc);
    if ((events & (EHCI_EVENT_HOST_ERROR | EHCI_EVENT_GONE)) && !Hc->ErrorTold) {
        Hc->ErrorTold = TRUE;
        reset = TRUE;
    }
    WdfSpinLockRelease(Hc->Lock);

    RkEhciComplete(Hc);
    if ((events & EHCI_EVENT_PORTS) && Hc->RootHub != NULL)
        UcxRootHubPortChanged(Hc->RootHub);
    if (reset)
        (VOID)UcxControllerNeedsReset(Hc->Ucx);
}

static VOID
RkEhciEvtDpc(WDFINTERRUPT Interrupt, WDFOBJECT AssociatedObject)
{
    PRKEHCI Hc = RkEhciFdoContext(WdfInterruptGetDevice(Interrupt))->Hc;

    UNREFERENCED_PARAMETER(AssociatedObject);
    RkEhciService(Hc, (ULONG)InterlockedExchange(&Hc->Pending, 0));
}

/* Every 100 ms: timeouts, and whatever an interrupt did not report. */
VOID
RkEhciEvtWatchdog(WDFTIMER Timer)
{
    PRKEHCI Hc = RkEhciFdoContext(WdfTimerGetParentObject(Timer))->Hc;
    BOOLEAN work = FALSE;

    RkEhciService(Hc, 0);
    if (Hc->GuardSet && (Hc->RunningMs += RKEHCI_WATCHDOG_MS) >= RKEHCI_SAFE_MS)
        work = TRUE;
    if (Hc->CfgDiagRegistry && ++Hc->ReportTicks >= 10) {
        Hc->ReportTicks = 0;
        work = TRUE;
    }
    if (work)
        WdfWorkItemEnqueue(Hc->ReportWork);
}

/* Port resets, resumes and QHs the controller has to let go of. */
VOID
RkEhciEvtTick(WDFTIMER Timer)
{
    PRKEHCI Hc = RkEhciFdoContext(WdfTimerGetParentObject(Timer))->Hc;
    ULONG next;
    BOOLEAN news;

    WdfSpinLockAcquire(Hc->Lock);
    Hc->TickArmed = FALSE;
    next = EhciCoreTick(&Hc->Core);
    if (next)
        EhciOsArmTick(Hc, next);
    news = Hc->Core.Running && EhciPortNews(&Hc->Core);
    WdfSpinLockRelease(Hc->Lock);

    RkEhciComplete(Hc);
    if (news && Hc->RootHub != NULL)
        UcxRootHubPortChanged(Hc->RootHub);
}

/* ---- Controller callbacks ---- */

static VOID
RkEhciEvtIoDeviceControl(WDFQUEUE Queue, WDFREQUEST Request, size_t OutputBufferLength,
                         size_t InputBufferLength, ULONG IoControlCode)
{
    if (UcxIoDeviceControl(WdfIoQueueGetDevice(Queue), Request, OutputBufferLength,
                           InputBufferLength, IoControlCode))
        return;
    WdfRequestComplete(Request, STATUS_INVALID_DEVICE_REQUEST);
}

/*
 * One thing is asked for: when a control or bulk transfer to a full or low
 * speed device is cancelled in the middle, the hub's transaction translator
 * may keep its buffer busy, and the hub driver has to clear it (USB 2.0
 * 11.17.5). transfer.c waits for that before it completes the request.
 */
static NTSTATUS
RkEhciEvtQueryUsbCapability(UCXCONTROLLER UcxController, PGUID CapabilityType,
                            ULONG OutputBufferLength, PVOID OutputBuffer, PULONG ResultLength)
{
    UNREFERENCED_PARAMETER(UcxController);
    UNREFERENCED_PARAMETER(OutputBufferLength);
    UNREFERENCED_PARAMETER(OutputBuffer);
    *ResultLength = 0;
    if (RtlEqualMemory(CapabilityType, &GUID_USB_CAPABILITY_CLEAR_TT_BUFFER_ON_ASYNC_TRANSFER_CANCEL,
                       sizeof(GUID)))
        return STATUS_SUCCESS;
    return STATUS_NOT_SUPPORTED;
}

static NTSTATUS
RkEhciEvtGetCurrentFrameNumber(UCXCONTROLLER UcxController, PULONG FrameNumber)
{
    PRKEHCI Hc = RkEhciUcxContext(UcxController)->Hc;

    WdfSpinLockAcquire(Hc->Lock);
    *FrameNumber = Hc->Core.Running ? EhciCoreFrame(&Hc->Core) : 0;
    WdfSpinLockRelease(Hc->Lock);
    return STATUS_SUCCESS;
}

/*
 * UCX asks for a reset after UcxControllerNeedsReset (host system error).
 * The devices lose their addresses with it, so UCX is told the state is gone.
 */
static VOID
RkEhciEvtControllerReset(UCXCONTROLLER UcxController)
{
    PRKEHCI Hc = RkEhciUcxContext(UcxController)->Hc;
    UCX_CONTROLLER_RESET_COMPLETE_INFO info;
    int ok;

    WdfTimerStop(Hc->Watchdog, TRUE);
    WdfTimerStop(Hc->TickTimer, TRUE);
    WdfSpinLockAcquire(Hc->Lock);
    Hc->Core.Running = 0;               /* the DPC and requests keep out */
    Hc->TickArmed = FALSE;
    WdfSpinLockRelease(Hc->Lock);
    EhciCoreStop(&Hc->Core);
    WdfSpinLockAcquire(Hc->Lock);
    EhciCoreFailAll(&Hc->Core);
    WdfSpinLockRelease(Hc->Lock);
    RkEhciComplete(Hc);
    ok = EhciCoreStart(&Hc->Core);
    Hc->ErrorTold = FALSE;
    if (!ok) {
        UcxControllerSetFailed(UcxController);
        return;
    }
    WdfTimerStart(Hc->Watchdog, WDF_REL_TIMEOUT_IN_MS(RKEHCI_WATCHDOG_MS));
    UCX_CONTROLLER_RESET_COMPLETE_INFO_INIT(&info, UcxControllerStateLost, TRUE);
    UcxControllerResetComplete(UcxController, &info);
}
