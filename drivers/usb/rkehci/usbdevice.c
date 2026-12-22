/*
 * usbdevice.c - UCX USB device and endpoint callbacks
 *
 * UCX's device model is xHCI's: the controller enables a device, then gives
 * it its address itself. Here "enable" puts the default pipe at address 0 on
 * the async ring and "address" sends SET_ADDRESS on it (transfer.c). A full
 * or low speed device is only ever seen behind a high speed hub, whose
 * transaction translator the pipe's split transactions name by hub address
 * and port. On a root port such a device belongs to the companion.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "rkehci.h"

static EVT_UCX_USBDEVICE_ENDPOINTS_CONFIGURE RkEhciEvtEndpointsConfigure;
static EVT_UCX_USBDEVICE_ENABLE RkEhciEvtUsbDeviceEnable;
static EVT_UCX_USBDEVICE_DISABLE RkEhciEvtUsbDeviceDisable;
static EVT_UCX_USBDEVICE_RESET RkEhciEvtUsbDeviceReset;
static EVT_UCX_USBDEVICE_ADDRESS RkEhciEvtUsbDeviceAddress;
static EVT_UCX_USBDEVICE_UPDATE RkEhciEvtUsbDeviceUpdate;
static EVT_UCX_USBDEVICE_HUB_INFO RkEhciEvtUsbDeviceHubInfo;
static EVT_UCX_USBDEVICE_DEFAULT_ENDPOINT_ADD RkEhciEvtDefaultEndpointAdd;
static EVT_UCX_USBDEVICE_ENDPOINT_ADD RkEhciEvtEndpointAdd;
static EVT_UCX_ENDPOINT_PURGE RkEhciEvtEndpointPurge;
static EVT_UCX_ENDPOINT_START RkEhciEvtEndpointStart;
static EVT_UCX_ENDPOINT_ABORT RkEhciEvtEndpointAbort;
static EVT_UCX_ENDPOINT_RESET RkEhciEvtEndpointReset;
static EVT_UCX_DEFAULT_ENDPOINT_UPDATE RkEhciEvtDefaultEndpointUpdate;
static EVT_WDF_OBJECT_CONTEXT_CLEANUP RkEhciEvtEndpointCleanup;
static EVT_WDF_IO_QUEUE_STATE RkEhciEvtPurgeDone;
static EVT_WDF_IO_QUEUE_STATE RkEhciEvtAbortDone;

/* In C the management header is a nameless first member of every payload. */
#define RKEHCI_DEVICE_OF(p) RkEhciUsbDeviceContext(((PUSBDEVICE_MGMT_HEADER)(p))->UsbDevice)

static USHORT
RkEhciPipeOf(UCXENDPOINT Endpoint)
{
    return Endpoint != NULL ? RkEhciEndpointContext(Endpoint)->Pipe : EHCI_NONE;
}

/* Hc->Lock held: where the pipe's packets go now. */
static VOID
RkEhciAim(PRKEHCI Hc, USHORT Pipe, PRKEHCI_USBDEVICE_CONTEXT Dev, UCHAR Address)
{
    EHCI_PIPE *P = &Hc->Core.Pipes[Pipe];

    P->Address = Address;
    P->HubAddress = Dev->TtHub != NULL ? Dev->TtHub->Address : 0;
    P->HubPort = Dev->TtHub != NULL ? Dev->TtPort : 0;
    EhciPipeSetup(&Hc->Core, Pipe);
}

/* ---- Device ---- */

NTSTATUS
RkEhciEvtUsbDeviceAdd(UCXCONTROLLER UcxController, PUCXUSBDEVICE_INFO Info, PUCXUSBDEVICE_INIT Init)
{
    UCX_USBDEVICE_EVENT_CALLBACKS callbacks;
    WDF_OBJECT_ATTRIBUTES attributes;
    PRKEHCI_USBDEVICE_CONTEXT dev;
    UCXUSBDEVICE usbDevice;
    UCHAR speed, ttPort = 0;
    NTSTATUS status;

    switch (Info->DeviceSpeed) {
    case UsbHighSpeed: speed = EHCI_SPEED_HIGH; break;
    case UsbFullSpeed: speed = EHCI_SPEED_FULL; break;
    case UsbLowSpeed:  speed = EHCI_SPEED_LOW; break;
    default:           return STATUS_NOT_SUPPORTED;
    }
    if (speed != EHCI_SPEED_HIGH) {
        /*
         * PortPath lists the ports from the root hub down, and TTHubDepth is
         * the hub's own depth, so its entry is the port of the TT hub.
         */
        ULONG depth = Info->PortPath.TTHubDepth;

        if (Info->TtHub == NULL || depth >= Info->PortPath.PortPathDepth ||
            depth >= RTL_NUMBER_OF(Info->PortPath.PortPath))
            return STATUS_NOT_SUPPORTED;
        ttPort = (UCHAR)Info->PortPath.PortPath[depth];
    }

    UCX_USBDEVICE_EVENT_CALLBACKS_INIT(&callbacks,
                                       RkEhciEvtEndpointsConfigure,
                                       RkEhciEvtUsbDeviceEnable,
                                       RkEhciEvtUsbDeviceDisable,
                                       RkEhciEvtUsbDeviceReset,
                                       RkEhciEvtUsbDeviceAddress,
                                       RkEhciEvtUsbDeviceUpdate,
                                       RkEhciEvtUsbDeviceHubInfo,
                                       RkEhciEvtDefaultEndpointAdd,
                                       RkEhciEvtEndpointAdd);
    UcxUsbDeviceInitSetEventCallbacks(Init, &callbacks);

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attributes, RKEHCI_USBDEVICE_CONTEXT);
    status = UcxUsbDeviceCreate(UcxController, &Init, &attributes, &usbDevice);
    if (!NT_SUCCESS(status))
        return status;

    dev = RkEhciUsbDeviceContext(usbDevice);
    dev->Hc = RkEhciUcxContext(UcxController)->Hc;
    dev->Speed = speed;
    dev->Address = 0;
    dev->DefaultPipe = EHCI_NONE;
    dev->TtHub = speed != EHCI_SPEED_HIGH ? RkEhciUsbDeviceContext(Info->TtHub) : NULL;
    dev->TtPort = ttPort;
    return STATUS_SUCCESS;
}

/* Hc->Lock held: the device is at address 0 and listens on its default pipe. */
static VOID
RkEhciStartDefaultPipe(PRKEHCI Hc, PRKEHCI_USBDEVICE_CONTEXT Dev, USHORT Pipe)
{
    RkEhciFreeAddress(Hc, Dev->Address);
    Dev->Address = 0;
    if (Pipe == EHCI_NONE)
        return;
    Dev->DefaultPipe = Pipe;
    RkEhciAim(Hc, Pipe, Dev, 0);
    (VOID)EhciPipeSchedule(&Hc->Core, Pipe);
}

static VOID
RkEhciEvtUsbDeviceEnable(UCXCONTROLLER UcxController, WDFREQUEST Request)
{
    PRKEHCI Hc = RkEhciUcxContext(UcxController)->Hc;
    PUSBDEVICE_ENABLE payload = (PUSBDEVICE_ENABLE)RkEhciArg1(Request);
    USHORT pipe = RkEhciPipeOf(payload->DefaultEndpoint);

    if (pipe == EHCI_NONE) {
        WdfRequestComplete(Request, STATUS_INVALID_PARAMETER);
        return;
    }
    WdfSpinLockAcquire(Hc->Lock);
    RkEhciStartDefaultPipe(Hc, RKEHCI_DEVICE_OF(payload), pipe);
    WdfSpinLockRelease(Hc->Lock);
    WdfRequestComplete(Request, STATUS_SUCCESS);
}

static VOID
RkEhciEvtUsbDeviceDisable(UCXCONTROLLER UcxController, WDFREQUEST Request)
{
    PRKEHCI Hc = RkEhciUcxContext(UcxController)->Hc;
    PUSBDEVICE_DISABLE payload = (PUSBDEVICE_DISABLE)RkEhciArg1(Request);
    PRKEHCI_USBDEVICE_CONTEXT dev = RKEHCI_DEVICE_OF(payload);
    USHORT pipe = RkEhciPipeOf(payload->DefaultEndpoint);

    WdfSpinLockAcquire(Hc->Lock);
    if (pipe != EHCI_NONE)
        EhciPipeDeschedule(&Hc->Core, pipe);
    RkEhciFreeAddress(Hc, dev->Address);
    dev->Address = 0;
    WdfSpinLockRelease(Hc->Lock);
    WdfRequestComplete(Request, STATUS_SUCCESS);
}

/* The hub reset the port: the device is back at address 0. */
static VOID
RkEhciEvtUsbDeviceReset(UCXCONTROLLER UcxController, WDFREQUEST Request)
{
    PRKEHCI Hc = RkEhciUcxContext(UcxController)->Hc;
    PUSBDEVICE_RESET payload = (PUSBDEVICE_RESET)RkEhciArg1(Request);
    ULONG i;

    WdfSpinLockAcquire(Hc->Lock);
    for (i = 0; i < payload->EndpointsToDisableCount; i++) {
        USHORT p = RkEhciPipeOf(payload->EndpointsToDisable[i]);
        if (p != EHCI_NONE)
            EhciPipeDeschedule(&Hc->Core, p);
    }
    RkEhciStartDefaultPipe(Hc, RKEHCI_DEVICE_OF(payload), RkEhciPipeOf(payload->DefaultEndpoint));
    WdfSpinLockRelease(Hc->Lock);
    WdfRequestComplete(Request, STATUS_SUCCESS);
}

static VOID
RkEhciEvtUsbDeviceAddress(UCXCONTROLLER UcxController, WDFREQUEST Request)
{
    PRKEHCI Hc = RkEhciUcxContext(UcxController)->Hc;
    PUSBDEVICE_ADDRESS payload = (PUSBDEVICE_ADDRESS)RkEhciArg1(Request);
    NTSTATUS status;

    WdfSpinLockAcquire(Hc->Lock);
    status = RkEhciSetAddress(Hc, RKEHCI_DEVICE_OF(payload), Request, payload);
    WdfSpinLockRelease(Hc->Lock);
    /* On success transfer.c completes it, after the device's recovery time. */
    if (!NT_SUCCESS(status))
        WdfRequestComplete(Request, status);
}

static VOID
RkEhciSetMaxPacket0(PRKEHCI Hc, USHORT Pipe, ULONG MaxPacket)
{
    if (Pipe == EHCI_NONE || MaxPacket == 0)
        return;
    WdfSpinLockAcquire(Hc->Lock);
    Hc->Core.Pipes[Pipe].MaxPacket = (USHORT)(MaxPacket & 0x7F);
    EhciPipeSetup(&Hc->Core, Pipe);
    WdfSpinLockRelease(Hc->Lock);
}

static VOID
RkEhciEvtUsbDeviceUpdate(UCXCONTROLLER UcxController, WDFREQUEST Request)
{
    PRKEHCI Hc = RkEhciUcxContext(UcxController)->Hc;
    PUSBDEVICE_UPDATE payload = (PUSBDEVICE_UPDATE)RkEhciArg1(Request);

    if (payload->Flags.UpdateDeviceDescriptor && payload->DeviceDescriptor != NULL)
        RkEhciSetMaxPacket0(Hc, RKEHCI_DEVICE_OF(payload)->DefaultPipe,
                            payload->DeviceDescriptor->bMaxPacketSize0);
    /* LPM, exit latency, BOS: nothing on EHCI. */
    WdfRequestComplete(Request, STATUS_SUCCESS);
}

static VOID
RkEhciEvtUsbDeviceHubInfo(UCXCONTROLLER UcxController, WDFREQUEST Request)
{
    /*
     * Nothing to program: a split transaction names hub and port in the QH.
     * One translator per hub is assumed for the periodic placement, which is
     * also right, only careful, for a hub with one per port.
     */
    UNREFERENCED_PARAMETER(UcxController);
    WdfRequestComplete(Request, STATUS_SUCCESS);
}

/* ---- Endpoints ---- */

static NTSTATUS
RkEhciCreateEndpoint(PRKEHCI Hc, UCXUSBDEVICE UsbDevice, PUCXENDPOINT_INIT Init, UCHAR Type,
                     UCHAR EndpointAddress, USHORT MaxPacket, UCHAR Interval, BOOLEAN IsDefault)
{
    PRKEHCI_USBDEVICE_CONTEXT dev = RkEhciUsbDeviceContext(UsbDevice);
    WDF_OBJECT_ATTRIBUTES attributes;
    PRKEHCI_ENDPOINT_CONTEXT ctx;
    UCXENDPOINT endpoint;
    EHCI_PIPE *P;
    USHORT pipe;
    /* Bits 12:11, more transactions a micro-frame: high speed periodic only. */
    UCHAR mult = (UCHAR)(dev->Speed == EHCI_SPEED_HIGH &&
                         (Type == USB_ENDPOINT_TYPE_INTERRUPT || Type == USB_ENDPOINT_TYPE_ISOCHRONOUS) &&
                         ((MaxPacket >> 11) & 3) < 3 ? ((MaxPacket >> 11) & 3) + 1 : 1);
    NTSTATUS status;

    if (IsDefault) {
        UCX_DEFAULT_ENDPOINT_EVENT_CALLBACKS callbacks;

        UCX_DEFAULT_ENDPOINT_EVENT_CALLBACKS_INIT(&callbacks, RkEhciEvtEndpointPurge,
                                                  RkEhciEvtEndpointStart, RkEhciEvtEndpointAbort,
                                                  RkEhciEvtOkToCancel, RkEhciEvtDefaultEndpointUpdate);
        UcxDefaultEndpointInitSetEventCallbacks(Init, &callbacks);
    } else {
        UCX_ENDPOINT_EVENT_CALLBACKS callbacks;

        UCX_ENDPOINT_EVENT_CALLBACKS_INIT(&callbacks, RkEhciEvtEndpointPurge,
                                          RkEhciEvtEndpointStart, RkEhciEvtEndpointAbort,
                                          RkEhciEvtEndpointReset, RkEhciEvtOkToCancel,
                                          NULL, NULL, NULL);
        UcxEndpointInitSetEventCallbacks(Init, &callbacks);
    }

    pipe = RkEhciAllocPipe(Hc, Type, Type == USB_ENDPOINT_TYPE_ISOCHRONOUS ?
                           EhciIsoSlots(dev->Speed, MaxPacket & 0x7FFu, mult, Interval) : 0);
    if (pipe == EHCI_NONE)
        return STATUS_INSUFFICIENT_RESOURCES;

    WdfSpinLockAcquire(Hc->Lock);
    P = &Hc->Core.Pipes[pipe];
    P->Endpoint = (UCHAR)(EndpointAddress & 0x0F);
    P->In = (EndpointAddress & 0x80) != 0;
    P->Speed = dev->Speed;
    P->MaxPacket = (USHORT)(MaxPacket & 0x7FF);
    P->Mult = mult;
    P->Interval = Interval;
    RkEhciAim(Hc, pipe, dev, IsDefault ? 0 : dev->Address);
    WdfSpinLockRelease(Hc->Lock);

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attributes, RKEHCI_ENDPOINT_CONTEXT);
    attributes.EvtCleanupCallback = RkEhciEvtEndpointCleanup;
    status = UcxEndpointCreate(UsbDevice, &Init, &attributes, &endpoint);
    if (!NT_SUCCESS(status)) {
        WdfSpinLockAcquire(Hc->Lock);
        EhciPipeRelease(&Hc->Core, pipe);
        WdfSpinLockRelease(Hc->Lock);
        return status;
    }
    ctx = RkEhciEndpointContext(endpoint);
    ctx->Pipe = pipe;
    ctx->Hc = Hc;
    Hc->Pipes[pipe].Ucx = endpoint;

    /* On failure UCX deletes the endpoint and the cleanup gives the pipe back. */
    return RkEhciCreateQueue(Hc, pipe, endpoint);
}

static NTSTATUS
RkEhciEvtDefaultEndpointAdd(UCXCONTROLLER UcxController, UCXUSBDEVICE UsbDevice,
                            ULONG MaxPacketSize, PUCXENDPOINT_INIT Init)
{
    return RkEhciCreateEndpoint(RkEhciUcxContext(UcxController)->Hc, UsbDevice, Init,
                                USB_ENDPOINT_TYPE_CONTROL, 0, (USHORT)MaxPacketSize, 0, TRUE);
}

static NTSTATUS
RkEhciEvtEndpointAdd(UCXCONTROLLER UcxController, UCXUSBDEVICE UsbDevice,
                     PUSB_ENDPOINT_DESCRIPTOR Descriptor, ULONG DescriptorLength,
                     PUSB_SUPERSPEED_ENDPOINT_COMPANION_DESCRIPTOR Companion, PUCXENDPOINT_INIT Init)
{
    UNREFERENCED_PARAMETER(Companion);
    if (Descriptor == NULL || DescriptorLength < sizeof(USB_ENDPOINT_DESCRIPTOR))
        return STATUS_INVALID_PARAMETER;
    /* An isochronous one without bandwidth fails when it is configured, not here. */
    return RkEhciCreateEndpoint(RkEhciUcxContext(UcxController)->Hc, UsbDevice, Init,
                                (UCHAR)(Descriptor->bmAttributes & USB_ENDPOINT_TYPE_MASK),
                                Descriptor->bEndpointAddress, Descriptor->wMaxPacketSize,
                                Descriptor->bInterval, FALSE);
}

static VOID
RkEhciEvtEndpointCleanup(WDFOBJECT Object)
{
    PRKEHCI_ENDPOINT_CONTEXT ctx = RkEhciEndpointContext((UCXENDPOINT)Object);
    PRKEHCI Hc = ctx->Hc;
    PRKEHCI_PIPE S;

    if (Hc == NULL)
        return;
    WdfSpinLockAcquire(Hc->Lock);
    S = &Hc->Pipes[ctx->Pipe];
    if (S->Ucx == (UCXENDPOINT)Object) {
        S->Ucx = NULL;
        S->Queue = NULL;
        EhciPipeRelease(&Hc->Core, ctx->Pipe);
    }
    WdfSpinLockRelease(Hc->Lock);
}

static VOID
RkEhciEvtEndpointsConfigure(UCXCONTROLLER UcxController, WDFREQUEST Request)
{
    PRKEHCI Hc = RkEhciUcxContext(UcxController)->Hc;
    PENDPOINTS_CONFIGURE payload = (PENDPOINTS_CONFIGURE)RkEhciArg1(Request);
    PRKEHCI_USBDEVICE_CONTEXT dev = RKEHCI_DEVICE_OF(payload);
    BOOLEAN fits = TRUE;
    ULONG i, n;

    WdfSpinLockAcquire(Hc->Lock);
    for (i = 0; i < payload->EndpointsToDisableCount; i++) {
        USHORT p = RkEhciPipeOf(payload->EndpointsToDisable[i]);
        if (p != EHCI_NONE)
            EhciPipeDeschedule(&Hc->Core, p);
    }
    for (n = 0; n < payload->EndpointsToEnableCount; n++) {
        USHORT p = RkEhciPipeOf(payload->EndpointsToEnable[n]);
        if (p == EHCI_NONE)
            continue;
        RkEhciAim(Hc, p, dev, dev->Address);
        if (!EhciPipeSchedule(&Hc->Core, p)) {
            fits = FALSE;       /* no periodic bandwidth left: all or nothing */
            break;
        }
    }
    for (i = 0; !fits && i < n; i++) {
        USHORT p = RkEhciPipeOf(payload->EndpointsToEnable[i]);
        if (p != EHCI_NONE)
            EhciPipeDeschedule(&Hc->Core, p);
    }
    WdfSpinLockRelease(Hc->Lock);
    if (!fits)
        payload->FailureFlags.InsufficientBandwidth = 1;
    WdfRequestComplete(Request, fits ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES);
}

static VOID
RkEhciEvtEndpointReset(UCXCONTROLLER UcxController, UCXENDPOINT Endpoint, WDFREQUEST Request)
{
    PRKEHCI Hc = RkEhciUcxContext(UcxController)->Hc;
    PENDPOINT_RESET payload = (PENDPOINT_RESET)RkEhciArg1(Request);
    USHORT pipe = RkEhciPipeOf(Endpoint);

    if (pipe != EHCI_NONE) {
        WdfSpinLockAcquire(Hc->Lock);
        EhciPipeReset(&Hc->Core, pipe, (payload->Flags & FlagEndpointResetPreserveTransferState) != 0);
        WdfSpinLockRelease(Hc->Lock);
    }
    WdfRequestComplete(Request, STATUS_SUCCESS);
}

static VOID
RkEhciEvtDefaultEndpointUpdate(UCXCONTROLLER UcxController, WDFREQUEST Request)
{
    PDEFAULT_ENDPOINT_UPDATE payload = (PDEFAULT_ENDPOINT_UPDATE)RkEhciArg1(Request);

    RkEhciSetMaxPacket0(RkEhciUcxContext(UcxController)->Hc, RkEhciPipeOf(payload->DefaultEndpoint),
                        payload->MaxPacketSize);
    WdfRequestComplete(Request, STATUS_SUCCESS);
}

/*
 * Purge and abort go through the queue: requests waiting in it are cancelled,
 * and the one on the pipe is cancelable, so its cancel routine takes it off
 * the controller. The queue reports done once the driver owns none of them.
 * UCX may call these at DISPATCH_LEVEL, so nothing here waits.
 */
static VOID
RkEhciEvtPurgeDone(WDFQUEUE Queue, WDFCONTEXT Context)
{
    UNREFERENCED_PARAMETER(Queue);
    UcxEndpointPurgeComplete((UCXENDPOINT)Context);
}

static VOID
RkEhciEvtAbortDone(WDFQUEUE Queue, WDFCONTEXT Context)
{
    UNREFERENCED_PARAMETER(Queue);
    UcxEndpointAbortComplete((UCXENDPOINT)Context);
}

static VOID
RkEhciEvtEndpointPurge(UCXCONTROLLER UcxController, UCXENDPOINT Endpoint)
{
    USHORT pipe = RkEhciPipeOf(Endpoint);
    WDFQUEUE queue = pipe != EHCI_NONE ? RkEhciUcxContext(UcxController)->Hc->Pipes[pipe].Queue : NULL;

    if (queue == NULL)
        UcxEndpointPurgeComplete(Endpoint);
    else
        WdfIoQueuePurge(queue, RkEhciEvtPurgeDone, Endpoint);
}

static VOID
RkEhciEvtEndpointAbort(UCXCONTROLLER UcxController, UCXENDPOINT Endpoint)
{
    USHORT pipe = RkEhciPipeOf(Endpoint);
    WDFQUEUE queue = pipe != EHCI_NONE ? RkEhciUcxContext(UcxController)->Hc->Pipes[pipe].Queue : NULL;

    if (queue == NULL)
        UcxEndpointAbortComplete(Endpoint);
    else
        WdfIoQueueStopAndPurge(queue, RkEhciEvtAbortDone, Endpoint);
}

static VOID
RkEhciEvtEndpointStart(UCXCONTROLLER UcxController, UCXENDPOINT Endpoint)
{
    USHORT pipe = RkEhciPipeOf(Endpoint);

    if (pipe != EHCI_NONE && RkEhciUcxContext(UcxController)->Hc->Pipes[pipe].Queue != NULL)
        WdfIoQueueStart(RkEhciUcxContext(UcxController)->Hc->Pipes[pipe].Queue);
}
