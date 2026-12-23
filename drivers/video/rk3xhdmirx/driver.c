/*
 * driver.c - DriverEntry and the KS device for the RK3588 HDMI receiver
 *
 * AVStream owns the driver object (KsInitializeDriver) and the FDO. KMDF
 * runs in miniport mode beside it (WdfDriverInitNoDispatchOverride,
 * WdfDeviceMiniportCreate): KS keeps every IRP, WDF provides objects and an
 * I/O target to the ACPI PDO for _DSD.
 *
 * Written from the Microsoft AVStream and KMDF miniport documentation; no
 * code from the Windows-driver-samples AVStream samples.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "hdmirx.h"

DRIVER_INITIALIZE DriverEntry;
static DRIVER_UNLOAD HrxDriverUnload;
static PDRIVER_UNLOAD g_KsUnload;

static KSDEVICE_DISPATCH HrxDeviceDispatch;

static const KSFILTER_DESCRIPTOR *const HrxFilterDescriptors[] = {
    &HrxFilterDescriptor,
};

static const KSDEVICE_DESCRIPTOR HrxDeviceDescriptor = {
    &HrxDeviceDispatch,
    ARRAYSIZE(HrxFilterDescriptors),
    HrxFilterDescriptors,
    0,
    0,
};

/* ---- Device Parameters: the diagnostic snapshot ------------------------ */

VOID
HrxWriteDiagValue(_In_ PHRX_DEVICE Dev, _In_z_ PCWSTR Name, _In_ ULONG Type,
                  _In_reads_bytes_(Size) const VOID *Data, _In_ ULONG Size)
{
    HANDLE key;
    UNICODE_STRING name;
    NTSTATUS status;

    if (KeGetCurrentIrql() != PASSIVE_LEVEL) {
        return;
    }
    status = IoOpenDeviceRegistryKey(Dev->KsDevice->PhysicalDeviceObject, PLUGPLAY_REGKEY_DEVICE,
                                     KEY_SET_VALUE, &key);
    if (!NT_SUCCESS(status)) {
        return;
    }
    RtlInitUnicodeString(&name, Name);
    (VOID)ZwSetValueKey(key, &name, 0, Type, (PVOID)Data, Size);
    ZwClose(key);
}

VOID
HrxWriteDiagDword(_In_ PHRX_DEVICE Dev, _In_z_ PCWSTR Name, _In_ ULONG Value)
{
    HrxWriteDiagValue(Dev, Name, REG_DWORD, &Value, sizeof(Value));
}

/* A DWORD from Device Parameters (settings such as HpdLevelOverride). */
BOOLEAN
HrxReadParamDword(_In_ PHRX_DEVICE Dev, _In_z_ PCWSTR Name, _Out_ ULONG *Value)
{
    HANDLE key;
    UNICODE_STRING name;
    UCHAR buf[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + sizeof(ULONG)];
    PKEY_VALUE_PARTIAL_INFORMATION info = (PKEY_VALUE_PARTIAL_INFORMATION)buf;
    ULONG len = 0;
    NTSTATUS status;

    *Value = 0;
    status = IoOpenDeviceRegistryKey(Dev->KsDevice->PhysicalDeviceObject, PLUGPLAY_REGKEY_DEVICE,
                                     KEY_QUERY_VALUE, &key);
    if (!NT_SUCCESS(status)) {
        return FALSE;
    }
    RtlInitUnicodeString(&name, Name);
    status = ZwQueryValueKey(key, &name, KeyValuePartialInformation, info, sizeof(buf), &len);
    ZwClose(key);
    if (!NT_SUCCESS(status) || info->Type != REG_DWORD || info->DataLength != sizeof(ULONG)) {
        return FALSE;
    }
    RtlCopyMemory(Value, info->Data, sizeof(ULONG));
    return TRUE;
}

/* ---- 5V detect poll ------------------------------------------------------ */

static IO_WORKITEM_ROUTINE HrxDetWork;
static KDEFERRED_ROUTINE HrxDetDpc;

static VOID
HrxDetWork(_In_ PDEVICE_OBJECT DeviceObject, _In_opt_ PVOID Context)
{
    PHRX_DEVICE dev = (PHRX_DEVICE)Context;

    UNREFERENCED_PARAMETER(DeviceObject);
    if (dev == NULL) {
        return;
    }
    HrxWriteDiagDword(dev, L"Det5vLevel", (ULONG)dev->DetLevel);
    HrxWriteDiagDword(dev, L"Det5vChanges", (ULONG)dev->DetChanges);
    HrxWriteDiagDword(dev, L"Det5vPresent", HrxHwSourcePresent(dev));
    HRX_LOG("5V detect: level %ld, %ld changes", dev->DetLevel, dev->DetChanges);
    InterlockedExchange(&dev->DetWorkQueued, 0);
}

static VOID
HrxDetDpc(_In_ PKDPC Dpc, _In_opt_ PVOID Context, _In_opt_ PVOID A1, _In_opt_ PVOID A2)
{
    PHRX_DEVICE dev = (PHRX_DEVICE)Context;
    LONG level;

    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(A1);
    UNREFERENCED_PARAMETER(A2);
    if (dev == NULL || dev->Gpio2 == NULL) {
        return;
    }
    level = (LONG)((READ_REGISTER_ULONG((volatile ULONG *)(dev->Gpio2 + HRX_GPIO_EXT_PORT))
                    >> HRX_DET_PIN) & 1);
    if (level == dev->DetLevel) {
        return;
    }
    if (dev->DetLevel >= 0) {
        InterlockedIncrement(&dev->DetChanges);
    }
    dev->DetLevel = level;
    KeSetEvent(&dev->Rx.Wake, IO_NO_INCREMENT, FALSE);
    if (dev->DetWorkItem != NULL && InterlockedCompareExchange(&dev->DetWorkQueued, 1, 0) == 0) {
        IoQueueWorkItem(dev->DetWorkItem, HrxDetWork, DelayedWorkQueue, dev);
    }
}

static VOID
HrxDetStop(_In_ PHRX_DEVICE Dev)
{
    LARGE_INTEGER wait;

    if (Dev->DetTimerRunning) {
        KeCancelTimer(&Dev->DetTimer);
        KeFlushQueuedDpcs();
        Dev->DetTimerRunning = FALSE;
    }
    wait.QuadPart = -10 * 1000 * 10;   /* 10 ms */
    while (InterlockedCompareExchange(&Dev->DetWorkQueued, 0, 0) != 0) {
        KeDelayExecutionThread(KernelMode, FALSE, &wait);
    }
}

/* ---- Resources ----------------------------------------------------------- */

static volatile UCHAR *
HrxMap(_In_ ULONGLONG Phys, _In_ SIZE_T Size)
{
    PHYSICAL_ADDRESS pa;

    pa.QuadPart = (LONGLONG)Phys;
    return (volatile UCHAR *)MmMapIoSpaceEx(pa, Size, PAGE_READWRITE | PAGE_NOCACHE);
}

static VOID
HrxUnmap(_Inout_ volatile UCHAR **Va, _In_ SIZE_T Size)
{
    if (*Va != NULL) {
        MmUnmapIoSpace((PVOID)*Va, Size);
        *Va = NULL;
    }
}

static VOID
HrxUnmapAll(_In_ PHRX_DEVICE Dev)
{
    HrxUnmap(&Dev->Mmio, Dev->MmioLength);
    HrxUnmap(&Dev->SysGrf, HRX_MAP_SIZE);
    HrxUnmap(&Dev->Vo1Grf, HRX_MAP_SIZE);
    HrxUnmap(&Dev->Cru, HRX_MAP_SIZE);
    HrxUnmap(&Dev->PmuCru, HRX_MAP_SIZE);
    HrxUnmap(&Dev->Pmu, HRX_MAP_SIZE);
    HrxUnmap(&Dev->Gpio2, HRX_MAP_SIZE);
}

static VOID
HrxParseResources(_In_ PHRX_DEVICE Dev, _In_opt_ PCM_RESOURCE_LIST Translated,
                  _In_opt_ PCM_RESOURCE_LIST Raw)
{
    ULONG i, irq = 0;

    if (Translated != NULL && Translated->Count > 0) {
        PCM_PARTIAL_RESOURCE_LIST list = &Translated->List[0].PartialResourceList;

        ULONG n = 0;

        Dev->Stream.HaveDmaIrq = FALSE;
        for (i = 0; i < list->Count; i++) {
            PCM_PARTIAL_RESOURCE_DESCRIPTOR d = &list->PartialDescriptors[i];

            if (d->Type == CmResourceTypeMemory && Dev->MmioLength == 0) {
                Dev->MmioPhys = d->u.Memory.Start;
                Dev->MmioLength = d->u.Memory.Length;
            }
            if (d->Type == CmResourceTypeInterrupt) {
                if (n == HRX_IRQ_DMA) {
                    Dev->Stream.DmaIrq = *d;
                    Dev->Stream.HaveDmaIrq = TRUE;
                }
                n++;
            }
        }
    }

    /* The raw list carries the GSIVs (210, 211, 209) the firmware declared. */
    if (Raw != NULL && Raw->Count > 0) {
        PCM_PARTIAL_RESOURCE_LIST list = &Raw->List[0].PartialResourceList;

        for (i = 0; i < list->Count && irq < HRX_IRQ_COUNT; i++) {
            PCM_PARTIAL_RESOURCE_DESCRIPTOR d = &list->PartialDescriptors[i];

            if (d->Type == CmResourceTypeInterrupt) {
                Dev->IrqGsiv[irq] = d->u.Interrupt.Vector;
                Dev->IrqFlags[irq] = d->Flags;
                irq++;
            }
        }
    }
    Dev->IrqCount = irq;
}

/* ---- KS device dispatch -------------------------------------------------- */

static NTSTATUS
HrxDeviceAdd(_In_ PKSDEVICE Device)
{
    PHRX_DEVICE dev;
    NTSTATUS status;

    dev = (PHRX_DEVICE)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*dev), HRX_POOL_TAG);
    if (dev == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    status = KsAddItemToObjectBag(Device->Bag, dev, NULL);
    if (!NT_SUCCESS(status)) {
        ExFreePoolWithTag(dev, HRX_POOL_TAG);
        return status;
    }

    dev->KsDevice = Device;
    dev->HpdTriggerLevel = (ULONG)-1;
    dev->DetActiveLow = TRUE;
    dev->DetLevel = -1;
    KeInitializeSpinLock(&dev->Lock);
    KeInitializeTimerEx(&dev->DetTimer, NotificationTimer);
    KeInitializeDpc(&dev->DetDpc, HrxDetDpc, dev);
    KeInitializeEvent(&dev->Rx.Wake, SynchronizationEvent, FALSE);
    Device->Context = dev;

    dev->DetWorkItem = IoAllocateWorkItem(Device->FunctionalDeviceObject);
    HrxAudInit(dev);

    status = WdfDeviceMiniportCreate(WdfGetDriver(), WDF_NO_OBJECT_ATTRIBUTES,
                                     Device->FunctionalDeviceObject, Device->NextDeviceObject,
                                     Device->PhysicalDeviceObject, &dev->WdfDevice);
    if (!NT_SUCCESS(status)) {
        HRX_LOG("WdfDeviceMiniportCreate failed 0x%08x", status);
        dev->WdfDevice = NULL;
        /* KS still works without it; only _DSD is lost. */
    }
    return STATUS_SUCCESS;
}

static NTSTATUS
HrxDeviceStart(_In_ PKSDEVICE Device, _In_ PIRP Irp,
               _In_opt_ PCM_RESOURCE_LIST Translated, _In_opt_ PCM_RESOURCE_LIST Raw)
{
    PHRX_DEVICE dev = (PHRX_DEVICE)Device->Context;
    LARGE_INTEGER due;
    ULONG i;

    UNREFERENCED_PARAMETER(Irp);

    HrxParseResources(dev, Translated, Raw);
    HrxWriteDiagDword(dev, L"MmioBase", dev->MmioPhys.LowPart);
    HrxWriteDiagDword(dev, L"MmioLength", dev->MmioLength);
    HrxWriteDiagDword(dev, L"IrqCount", dev->IrqCount);
    for (i = 0; i < dev->IrqCount; i++) {
        WCHAR name[16];

        if (NT_SUCCESS(RtlStringCchPrintfW(name, ARRAYSIZE(name), L"Irq%u", i))) {
            HrxWriteDiagDword(dev, name, dev->IrqGsiv[i]);
        }
        if (NT_SUCCESS(RtlStringCchPrintfW(name, ARRAYSIZE(name), L"Irq%uFlags", i))) {
            HrxWriteDiagDword(dev, name, dev->IrqFlags[i]);
        }
    }

    if (dev->MmioLength == 0) {
        HRX_LOG("no memory resource (%u interrupts)", dev->IrqCount);
        HrxWriteDiagDword(dev, L"Stage", 0xBAD0);
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }

    if (dev->WdfDevice != NULL) {
        RK_DSD dsd;

        if (NT_SUCCESS(RkDsdRead(dev->WdfDevice, &dsd))) {
            (VOID)RkDsdGetU32(&dsd, "hpd-trigger-level", &dev->HpdTriggerLevel);
            dev->DetActiveLow = RkDsdGetBool(&dsd, "hdmirx-det-active-low");
            RkDsdFree(&dsd);
        }
    }
    HrxWriteDiagDword(dev, L"HpdTriggerLevel", dev->HpdTriggerLevel);
    HrxWriteDiagDword(dev, L"DetActiveLow", dev->DetActiveLow);

    dev->Mmio = (volatile UCHAR *)MmMapIoSpaceEx(dev->MmioPhys, dev->MmioLength,
                                                 PAGE_READWRITE | PAGE_NOCACHE);
    dev->SysGrf = HrxMap(HRX_SYS_GRF_BASE, HRX_MAP_SIZE);
    dev->Vo1Grf = HrxMap(HRX_VO1_GRF_BASE, HRX_MAP_SIZE);
    dev->Cru = HrxMap(HRX_CRU_BASE, HRX_MAP_SIZE);
    dev->PmuCru = HrxMap(HRX_PMU1CRU_BASE, HRX_MAP_SIZE);
    dev->Pmu = HrxMap(HRX_PMU1_BASE, HRX_MAP_SIZE);
    dev->Gpio2 = HrxMap(HRX_GPIO2_BASE, HRX_MAP_SIZE);
    if (dev->Mmio == NULL) {
        HrxUnmapAll(dev);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    HrxHwProbe(dev);

    if (dev->Gpio2 != NULL) {
        due.QuadPart = -10LL * 1000 * HRX_DET_POLL_MS;
        KeSetTimerEx(&dev->DetTimer, due, HRX_DET_POLL_MS, &dev->DetDpc);
        dev->DetTimerRunning = TRUE;
    }

    if (dev->ClocksOk) {
        NTSTATUS st;

        HrxAudEnable(dev);
        st = HrxHwStart(dev);

        if (!NT_SUCCESS(st)) {
            HRX_LOG("receiver thread failed 0x%08x", st);
        } else {
            HrxAudStart(dev);
        }
    }

    HrxWriteDiagDword(dev, L"Stage", 2);
    HRX_LOG("started: mmio 0x%08x+0x%x, %u interrupts", dev->MmioPhys.LowPart,
            dev->MmioLength, dev->IrqCount);
    return STATUS_SUCCESS;
}

static VOID
HrxDeviceStop(_In_ PKSDEVICE Device, _In_ PIRP Irp)
{
    PHRX_DEVICE dev = (PHRX_DEVICE)Device->Context;

    UNREFERENCED_PARAMETER(Irp);
    if (dev == NULL) {
        return;
    }
    HrxAudStop(dev);
    HrxHwStop(dev);
    HrxDetStop(dev);
    HrxUnmapAll(dev);
    dev->MmioLength = 0;
}

static VOID
HrxDeviceRemove(_In_ PKSDEVICE Device, _In_ PIRP Irp)
{
    PHRX_DEVICE dev = (PHRX_DEVICE)Device->Context;

    UNREFERENCED_PARAMETER(Irp);
    if (dev == NULL) {
        return;
    }
    HrxAudStop(dev);
    HrxHwStop(dev);
    HrxDetStop(dev);
    HrxUnmapAll(dev);
    if (dev->DetWorkItem != NULL) {
        IoFreeWorkItem(dev->DetWorkItem);
        dev->DetWorkItem = NULL;
    }
    if (dev->WdfDevice != NULL) {
        WdfObjectDelete(dev->WdfDevice);
        dev->WdfDevice = NULL;
    }
}

static KSDEVICE_DISPATCH HrxDeviceDispatch = {
    HrxDeviceAdd,       /* Add */
    HrxDeviceStart,     /* Start */
    NULL,               /* PostStart */
    NULL,               /* QueryStop */
    NULL,               /* CancelStop */
    HrxDeviceStop,      /* Stop */
    NULL,               /* QueryRemove */
    NULL,               /* CancelRemove */
    HrxDeviceRemove,    /* Remove */
    NULL,               /* QueryCapabilities */
    NULL,               /* SurpriseRemoval */
    NULL,               /* QueryPower */
    NULL,               /* SetPower */
    NULL,               /* QueryInterface */
};

/* ---- Driver -------------------------------------------------------------- */

static VOID
HrxDriverUnload(_In_ PDRIVER_OBJECT DriverObject)
{
    WdfDriverMiniportUnload(WdfGetDriver());
    if (g_KsUnload != NULL) {
        g_KsUnload(DriverObject);
    }
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    WDF_DRIVER_CONFIG config;
    NTSTATUS status;

    HrxInitFormats();

    WDF_DRIVER_CONFIG_INIT(&config, WDF_NO_EVENT_CALLBACK);
    config.DriverInitFlags |= WdfDriverInitNoDispatchOverride;
    status = WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &config,
                             WDF_NO_HANDLE);
    if (!NT_SUCCESS(status)) {
        HRX_LOG("WdfDriverCreate failed 0x%08x", status);
        return status;
    }

    status = KsInitializeDriver(DriverObject, RegistryPath, &HrxDeviceDescriptor);
    if (!NT_SUCCESS(status)) {
        HRX_LOG("KsInitializeDriver failed 0x%08x", status);
        WdfDriverMiniportUnload(WdfGetDriver());
        return status;
    }
    g_KsUnload = DriverObject->DriverUnload;
    DriverObject->DriverUnload = HrxDriverUnload;
    return STATUS_SUCCESS;
}
