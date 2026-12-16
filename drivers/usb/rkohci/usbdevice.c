/*
 * usbdevice.c - UCX USB device and endpoint callbacks
 *
 * UCX's device model is xHCI's: the controller enables a device slot, then
 * addresses the device itself. Here "enable" puts the default pipe (an ED
 * at address 0) on the control list, and "address" sends SET_ADDRESS on it
 * and moves the ED to the new address. Endpoints are pipes (hc.c) that
 * EVT_UCX_USBDEVICE_ENDPOINTS_CONFIGURE puts on, or takes off, the control,
 * bulk or periodic list. Isochronous endpoints are accepted and never
 * scheduled; their transfers fail (transfer.c).
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "rkohci.h"

static EVT_UCX_USBDEVICE_ENDPOINTS_CONFIGURE OhciEvtEndpointsConfigure;
static EVT_UCX_USBDEVICE_ENABLE OhciEvtUsbDeviceEnable;
static EVT_UCX_USBDEVICE_DISABLE OhciEvtUsbDeviceDisable;
static EVT_UCX_USBDEVICE_RESET OhciEvtUsbDeviceReset;
static EVT_UCX_USBDEVICE_ADDRESS OhciEvtUsbDeviceAddress;
static EVT_UCX_USBDEVICE_UPDATE OhciEvtUsbDeviceUpdate;
static EVT_UCX_USBDEVICE_HUB_INFO OhciEvtUsbDeviceHubInfo;
static EVT_UCX_USBDEVICE_DEFAULT_ENDPOINT_ADD OhciEvtDefaultEndpointAdd;
static EVT_UCX_USBDEVICE_ENDPOINT_ADD OhciEvtEndpointAdd;
static EVT_UCX_ENDPOINT_PURGE OhciEvtEndpointPurge;
static EVT_UCX_ENDPOINT_START OhciEvtEndpointStart;
static EVT_UCX_ENDPOINT_ABORT OhciEvtEndpointAbort;
static EVT_UCX_ENDPOINT_RESET OhciEvtEndpointReset;
static EVT_UCX_DEFAULT_ENDPOINT_UPDATE OhciEvtDefaultEndpointUpdate;
static EVT_WDF_OBJECT_CONTEXT_CLEANUP OhciEvtEndpointCleanup;
static EVT_WDF_IO_QUEUE_STATE OhciEvtPurgeDone;
static EVT_WDF_IO_QUEUE_STATE OhciEvtAbortDone;

static PVOID
OhciPayload(WDFREQUEST Request)
{
    WDF_REQUEST_PARAMETERS params;

    WDF_REQUEST_PARAMETERS_INIT(&params);
    WdfRequestGetParameters(Request, &params);
    return params.Parameters.Others.Arg1;
}

/* In C the management header is a nameless first member of every payload. */
#define OHCI_MGMT(p) ((PUSBDEVICE_MGMT_HEADER)(p))

static POHCI_CONTROLLER
OhciHcFromUcx(UCXCONTROLLER Ucx)
{
    return OhciUcxContext(Ucx)->Hc;
}

static USHORT
OhciPipeOf(UCXENDPOINT Endpoint)
{
    return Endpoint != NULL ? OhciEndpointContext(Endpoint)->Pipe : OHCI_NONE;
}

/* ---- Device ---- */

NTSTATUS
OhciEvtUsbDeviceAdd(UCXCONTROLLER UcxController, PUCXUSBDEVICE_INFO Info, PUCXUSBDEVICE_INIT Init)
{
    UCX_USBDEVICE_EVENT_CALLBACKS callbacks;
    WDF_OBJECT_ATTRIBUTES attributes;
    POHCI_USBDEVICE_CONTEXT dev;
    UCXUSBDEVICE usbDevice;
    NTSTATUS status;

    /* Nothing faster than full speed can be on an OHCI port. */
    if (Info->DeviceSpeed != UsbLowSpeed && Info->DeviceSpeed != UsbFullSpeed)
        return STATUS_NOT_SUPPORTED;

    UCX_USBDEVICE_EVENT_CALLBACKS_INIT(&callbacks,
                                       OhciEvtEndpointsConfigure,
                                       OhciEvtUsbDeviceEnable,
                                       OhciEvtUsbDeviceDisable,
                                       OhciEvtUsbDeviceReset,
                                       OhciEvtUsbDeviceAddress,
                                       OhciEvtUsbDeviceUpdate,
                                       OhciEvtUsbDeviceHubInfo,
                                       OhciEvtDefaultEndpointAdd,
                                       OhciEvtEndpointAdd);
    UcxUsbDeviceInitSetEventCallbacks(Init, &callbacks);

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attributes, OHCI_USBDEVICE_CONTEXT);
    status = UcxUsbDeviceCreate(UcxController, &Init, &attributes, &usbDevice);
    if (!NT_SUCCESS(status))
        return status;

    dev = OhciUsbDeviceContext(usbDevice);
    dev->Hc = OhciHcFromUcx(UcxController);
    dev->Speed = Info->DeviceSpeed;
    dev->Address = 0;
    dev->DefaultPipe = OHCI_NONE;
    return STATUS_SUCCESS;
}

static VOID
OhciEvtUsbDeviceEnable(UCXCONTROLLER UcxController, WDFREQUEST Request)
{
    POHCI_CONTROLLER Hc = OhciHcFromUcx(UcxController);
    PUSBDEVICE_ENABLE payload = (PUSBDEVICE_ENABLE)OhciPayload(Request);
    POHCI_USBDEVICE_CONTEXT dev = OhciUsbDeviceContext(OHCI_MGMT(payload)->UsbDevice);
    USHORT pipe = OhciPipeOf(payload->DefaultEndpoint);

    if (pipe == OHCI_NONE) {
        WdfRequestComplete(Request, STATUS_INVALID_PARAMETER);
        return;
    }
    WdfSpinLockAcquire(Hc->Lock);
    dev->DefaultPipe = pipe;
    dev->Address = 0;
    OhciWriteEdControl(Hc, &Hc->Pipes[pipe], 0);
    OhciSchedulePipe(Hc, pipe, 0);
    WdfSpinLockRelease(Hc->Lock);
    WdfRequestComplete(Request, STATUS_SUCCESS);
}

static VOID
OhciEvtUsbDeviceDisable(UCXCONTROLLER UcxController, WDFREQUEST Request)
{
    POHCI_CONTROLLER Hc = OhciHcFromUcx(UcxController);
    PUSBDEVICE_DISABLE payload = (PUSBDEVICE_DISABLE)OhciPayload(Request);
    POHCI_USBDEVICE_CONTEXT dev = OhciUsbDeviceContext(OHCI_MGMT(payload)->UsbDevice);
    USHORT pipe = OhciPipeOf(payload->DefaultEndpoint);

    WdfSpinLockAcquire(Hc->Lock);
    if (pipe != OHCI_NONE)
        OhciDeschedulePipe(Hc, pipe);
    OhciFreeAddress(Hc, dev->Address);
    dev->Address = 0;
    WdfSpinLockRelease(Hc->Lock);
    WdfRequestComplete(Request, STATUS_SUCCESS);
}

/* The hub reset the port: the device is back at address 0. */
static VOID
OhciEvtUsbDeviceReset(UCXCONTROLLER UcxController, WDFREQUEST Request)
{
    POHCI_CONTROLLER Hc = OhciHcFromUcx(UcxController);
    PUSBDEVICE_RESET payload = (PUSBDEVICE_RESET)OhciPayload(Request);
    POHCI_USBDEVICE_CONTEXT dev = OhciUsbDeviceContext(OHCI_MGMT(payload)->UsbDevice);
    USHORT pipe = OhciPipeOf(payload->DefaultEndpoint);
    ULONG i;

    WdfSpinLockAcquire(Hc->Lock);
    for (i = 0; i < payload->EndpointsToDisableCount; i++) {
        USHORT p = OhciPipeOf(payload->EndpointsToDisable[i]);
        if (p != OHCI_NONE)
            OhciDeschedulePipe(Hc, p);
    }
    OhciFreeAddress(Hc, dev->Address);
    dev->Address = 0;
    if (pipe != OHCI_NONE) {
        POHCI_PIPE P = &Hc->Pipes[pipe];

        dev->DefaultPipe = pipe;
        OhciWriteEdControl(Hc, P, 0);
        if (P->State == XferIdle)
            OhciEmptyEd(Hc, P, TRUE, TRUE);
        OhciSchedulePipe(Hc, pipe, 0);
    }
    WdfSpinLockRelease(Hc->Lock);
    WdfRequestComplete(Request, STATUS_SUCCESS);
}

static VOID
OhciEvtUsbDeviceAddress(UCXCONTROLLER UcxController, WDFREQUEST Request)
{
    POHCI_CONTROLLER Hc = OhciHcFromUcx(UcxController);
    PUSBDEVICE_ADDRESS payload = (PUSBDEVICE_ADDRESS)OhciPayload(Request);
    POHCI_USBDEVICE_CONTEXT dev = OhciUsbDeviceContext(OHCI_MGMT(payload)->UsbDevice);
    NTSTATUS status;
    UCHAR address;

    WdfSpinLockAcquire(Hc->Lock);
    if (dev->DefaultPipe == OHCI_NONE || !Hc->Started) {
        WdfSpinLockRelease(Hc->Lock);
        WdfRequestComplete(Request, STATUS_INVALID_DEVICE_STATE);
        return;
    }
    address = OhciAllocAddress(Hc);
    if (address == 0) {
        WdfSpinLockRelease(Hc->Lock);
        WdfRequestComplete(Request, STATUS_INSUFFICIENT_RESOURCES);
        return;
    }
    Hc->Pipes[dev->DefaultPipe].AddressDevice = dev;
    status = OhciStartSetAddress(Hc, dev->DefaultPipe, Request, payload, address);
    if (!NT_SUCCESS(status))
        OhciFreeAddress(Hc, address);
    WdfSpinLockRelease(Hc->Lock);
    if (!NT_SUCCESS(status))
        WdfRequestComplete(Request, status);
    /* else completed by transfer.c once the status stage is done */
}

static VOID
OhciEvtUsbDeviceUpdate(UCXCONTROLLER UcxController, WDFREQUEST Request)
{
    POHCI_CONTROLLER Hc = OhciHcFromUcx(UcxController);
    PUSBDEVICE_UPDATE payload = (PUSBDEVICE_UPDATE)OhciPayload(Request);
    POHCI_USBDEVICE_CONTEXT dev = OhciUsbDeviceContext(OHCI_MGMT(payload)->UsbDevice);

    if (payload->Flags.UpdateDeviceDescriptor && payload->DeviceDescriptor != NULL &&
        dev->DefaultPipe != OHCI_NONE) {
        WdfSpinLockAcquire(Hc->Lock);
        Hc->Pipes[dev->DefaultPipe].MaxPacket = payload->DeviceDescriptor->bMaxPacketSize0;
        OhciWriteEdControl(Hc, &Hc->Pipes[dev->DefaultPipe], dev->Address);
        WdfSpinLockRelease(Hc->Lock);
    }
    /* LPM, exit latency, BOS: nothing on USB 1.1. */
    WdfRequestComplete(Request, STATUS_SUCCESS);
}

static VOID
OhciEvtUsbDeviceHubInfo(UCXCONTROLLER UcxController, WDFREQUEST Request)
{
    /* A full speed hub has no TT: there is nothing to program. */
    UNREFERENCED_PARAMETER(UcxController);
    WdfRequestComplete(Request, STATUS_SUCCESS);
}

/* ---- Endpoints ---- */

static NTSTATUS
OhciCreateEndpoint(POHCI_CONTROLLER Hc, UCXUSBDEVICE UsbDevice, PUCXENDPOINT_INIT Init,
                   UCHAR Type, UCHAR EndpointAddress, USHORT MaxPacket, UCHAR Interval,
                   BOOLEAN IsDefault)
{
    POHCI_USBDEVICE_CONTEXT dev = OhciUsbDeviceContext(UsbDevice);
    WDF_OBJECT_ATTRIBUTES attributes;
    POHCI_ENDPOINT_CONTEXT ctx;
    UCXENDPOINT endpoint;
    POHCI_PIPE P;
    USHORT pipe;
    NTSTATUS status;

    if (IsDefault) {
        UCX_DEFAULT_ENDPOINT_EVENT_CALLBACKS callbacks;

        UCX_DEFAULT_ENDPOINT_EVENT_CALLBACKS_INIT(&callbacks, OhciEvtEndpointPurge,
                                                  OhciEvtEndpointStart, OhciEvtEndpointAbort,
                                                  NULL, OhciEvtDefaultEndpointUpdate);
        UcxDefaultEndpointInitSetEventCallbacks(Init, &callbacks);
    } else {
        UCX_ENDPOINT_EVENT_CALLBACKS callbacks;

        UCX_ENDPOINT_EVENT_CALLBACKS_INIT(&callbacks, OhciEvtEndpointPurge,
                                          OhciEvtEndpointStart, OhciEvtEndpointAbort,
                                          OhciEvtEndpointReset, NULL, NULL, NULL, NULL);
        UcxEndpointInitSetEventCallbacks(Init, &callbacks);
    }

    WdfSpinLockAcquire(Hc->Lock);
    pipe = OhciAllocPipe(Hc, Type, Type != USB_ENDPOINT_TYPE_ISOCHRONOUS);
    if (pipe != OHCI_NONE) {
        P = &Hc->Pipes[pipe];
        P->EndpointNumber = (UCHAR)(EndpointAddress & 0x0F);
        P->In = (EndpointAddress & 0x80) != 0;
        P->MaxPacket = (USHORT)(MaxPacket & 0x7FF);
        P->LowSpeed = dev->Speed == UsbLowSpeed;
        P->Interval = (UCHAR)(Interval ? Interval : 1);
        OhciWriteEdControl(Hc, P, IsDefault ? 0 : dev->Address);
    }
    WdfSpinLockRelease(Hc->Lock);
    if (pipe == OHCI_NONE)
        return STATUS_INSUFFICIENT_RESOURCES;

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attributes, OHCI_ENDPOINT_CONTEXT);
    attributes.EvtCleanupCallback = OhciEvtEndpointCleanup;
    status = UcxEndpointCreate(UsbDevice, &Init, &attributes, &endpoint);
    if (!NT_SUCCESS(status)) {
        WdfSpinLockAcquire(Hc->Lock);
        OhciReleasePipe(Hc, pipe);
        WdfSpinLockRelease(Hc->Lock);
        return status;
    }
    ctx = OhciEndpointContext(endpoint);
    ctx->Hc = Hc;
    ctx->Pipe = pipe;
    Hc->Pipes[pipe].Ucx = endpoint;

    /* On failure UCX deletes the endpoint and the cleanup gives the pipe back. */
    return OhciCreatePipeQueue(Hc, pipe, endpoint);
}

static NTSTATUS
OhciEvtDefaultEndpointAdd(UCXCONTROLLER UcxController, UCXUSBDEVICE UsbDevice,
                          ULONG MaxPacketSize, PUCXENDPOINT_INIT Init)
{
    return OhciCreateEndpoint(OhciHcFromUcx(UcxController), UsbDevice, Init,
                              USB_ENDPOINT_TYPE_CONTROL, 0, (USHORT)MaxPacketSize, 0, TRUE);
}

static NTSTATUS
OhciEvtEndpointAdd(UCXCONTROLLER UcxController, UCXUSBDEVICE UsbDevice,
                   PUSB_ENDPOINT_DESCRIPTOR Descriptor, ULONG DescriptorLength,
                   PUSB_SUPERSPEED_ENDPOINT_COMPANION_DESCRIPTOR Companion,
                   PUCXENDPOINT_INIT Init)
{
    UNREFERENCED_PARAMETER(Companion);
    if (Descriptor == NULL || DescriptorLength < sizeof(USB_ENDPOINT_DESCRIPTOR))
        return STATUS_INVALID_PARAMETER;

    return OhciCreateEndpoint(OhciHcFromUcx(UcxController), UsbDevice, Init,
                              (UCHAR)(Descriptor->bmAttributes & USB_ENDPOINT_TYPE_MASK),
                              Descriptor->bEndpointAddress,
                              (USHORT)(Descriptor->wMaxPacketSize & 0x7FF),
                              Descriptor->bInterval, FALSE);
}

static VOID
OhciEvtEndpointCleanup(WDFOBJECT Object)
{
    POHCI_ENDPOINT_CONTEXT ctx = OhciEndpointContext((UCXENDPOINT)Object);
    POHCI_CONTROLLER Hc = ctx->Hc;
    POHCI_PIPE P;

    if (Hc == NULL || ctx->Pipe == OHCI_NONE)
        return;
    WdfSpinLockAcquire(Hc->Lock);
    P = &Hc->Pipes[ctx->Pipe];
    if (P->InUse && P->Ucx == (UCXENDPOINT)Object) {
        P->Ucx = NULL;
        P->Queue = NULL;
        if (P->Scheduled)
            OhciDeschedulePipe(Hc, ctx->Pipe);
        if (P->EdReclaim || P->AbortReclaim || P->State != XferIdle)
            P->FreeAfterReclaim = TRUE;
        else
            OhciReleasePipe(Hc, ctx->Pipe);
    }
    WdfSpinLockRelease(Hc->Lock);
}

static VOID
OhciEvtEndpointsConfigure(UCXCONTROLLER UcxController, WDFREQUEST Request)
{
    POHCI_CONTROLLER Hc = OhciHcFromUcx(UcxController);
    PENDPOINTS_CONFIGURE payload = (PENDPOINTS_CONFIGURE)OhciPayload(Request);
    POHCI_USBDEVICE_CONTEXT dev = OhciUsbDeviceContext(OHCI_MGMT(payload)->UsbDevice);
    ULONG i;

    WdfSpinLockAcquire(Hc->Lock);
    for (i = 0; i < payload->EndpointsToDisableCount; i++) {
        USHORT p = OhciPipeOf(payload->EndpointsToDisable[i]);
        if (p != OHCI_NONE)
            OhciDeschedulePipe(Hc, p);
    }
    for (i = 0; i < payload->EndpointsToEnableCount; i++) {
        USHORT p = OhciPipeOf(payload->EndpointsToEnable[i]);
        POHCI_PIPE P;
        ULONG interval;

        if (p == OHCI_NONE)
            continue;
        P = &Hc->Pipes[p];
        interval = P->Interval;
        OhciWriteEdControl(Hc, P, dev->Address);
        OhciEmptyEd(Hc, P, TRUE, TRUE);     /* a fresh endpoint starts at DATA0 */
        OhciSchedulePipe(Hc, p, interval);
    }
    WdfSpinLockRelease(Hc->Lock);
    WdfRequestComplete(Request, STATUS_SUCCESS);
}

static VOID
OhciEvtEndpointReset(UCXCONTROLLER UcxController, UCXENDPOINT Endpoint, WDFREQUEST Request)
{
    POHCI_CONTROLLER Hc = OhciHcFromUcx(UcxController);
    PENDPOINT_RESET payload = (PENDPOINT_RESET)OhciPayload(Request);
    USHORT pipe = OhciPipeOf(Endpoint);

    if (pipe != OHCI_NONE) {
        BOOLEAN keepToggle = (payload->Flags & FlagEndpointResetPreserveTransferState) != 0;
        POHCI_PIPE P = &Hc->Pipes[pipe];

        WdfSpinLockAcquire(Hc->Lock);
        if (P->State == XferIdle) {
            OhciEmptyEd(Hc, P, TRUE, !keepToggle);
        } else {
            /*
             * A transfer queued behind the halt: keep its TDs, clear the
             * halt (and the toggle) in place. The ED is halted, so the
             * controller is not using HeadP.
             */
            volatile ULONG *headp = OhciEd(Hc, pipe, OHCI_ED_HEADP);
            ULONG head = RkDevRead32(headp) & ~OHCI_ED_HEADP_H;

            if (!keepToggle)
                head &= ~OHCI_ED_HEADP_C;
            RkDevWrite32(headp, head);
            OhciBarrier();
            if (P->Type == USB_ENDPOINT_TYPE_BULK)
                OhciWrite(Hc, OHCI_COMMAND_STATUS, OHCI_CS_BLF);
        }
        WdfSpinLockRelease(Hc->Lock);
    }
    WdfRequestComplete(Request, STATUS_SUCCESS);
}

static VOID
OhciEvtDefaultEndpointUpdate(UCXCONTROLLER UcxController, WDFREQUEST Request)
{
    POHCI_CONTROLLER Hc = OhciHcFromUcx(UcxController);
    PDEFAULT_ENDPOINT_UPDATE payload = (PDEFAULT_ENDPOINT_UPDATE)OhciPayload(Request);
    POHCI_USBDEVICE_CONTEXT dev = OhciUsbDeviceContext(OHCI_MGMT(payload)->UsbDevice);
    USHORT pipe = OhciPipeOf(payload->DefaultEndpoint);

    if (pipe != OHCI_NONE) {
        WdfSpinLockAcquire(Hc->Lock);
        Hc->Pipes[pipe].MaxPacket = (USHORT)(payload->MaxPacketSize & 0x7FF);
        OhciWriteEdControl(Hc, &Hc->Pipes[pipe], dev->Address);
        WdfSpinLockRelease(Hc->Lock);
    }
    WdfRequestComplete(Request, STATUS_SUCCESS);
}

/*
 * Purge and abort go through the queue: requests waiting in it are
 * cancelled, and the one in flight is cancelable, so its cancel routine
 * runs and finishes it a frame later (transfer.c). The queue reports done
 * once it holds no request and the driver owns none.
 */
static VOID
OhciEvtPurgeDone(WDFQUEUE Queue, WDFCONTEXT Context)
{
    UNREFERENCED_PARAMETER(Queue);
    UcxEndpointPurgeComplete((UCXENDPOINT)Context);
}

static VOID
OhciEvtAbortDone(WDFQUEUE Queue, WDFCONTEXT Context)
{
    UNREFERENCED_PARAMETER(Queue);
    UcxEndpointAbortComplete((UCXENDPOINT)Context);
}

static VOID
OhciEvtEndpointPurge(UCXCONTROLLER UcxController, UCXENDPOINT Endpoint)
{
    POHCI_CONTROLLER Hc = OhciHcFromUcx(UcxController);
    USHORT pipe = OhciPipeOf(Endpoint);
    WDFQUEUE queue = pipe != OHCI_NONE ? Hc->Pipes[pipe].Queue : NULL;

    if (queue == NULL) {
        UcxEndpointPurgeComplete(Endpoint);
        return;
    }
    WdfIoQueuePurge(queue, OhciEvtPurgeDone, Endpoint);
}

static VOID
OhciEvtEndpointAbort(UCXCONTROLLER UcxController, UCXENDPOINT Endpoint)
{
    POHCI_CONTROLLER Hc = OhciHcFromUcx(UcxController);
    USHORT pipe = OhciPipeOf(Endpoint);
    WDFQUEUE queue = pipe != OHCI_NONE ? Hc->Pipes[pipe].Queue : NULL;

    if (queue == NULL) {
        UcxEndpointAbortComplete(Endpoint);
        return;
    }
    WdfIoQueueStopAndPurge(queue, OhciEvtAbortDone, Endpoint);
}

static VOID
OhciEvtEndpointStart(UCXCONTROLLER UcxController, UCXENDPOINT Endpoint)
{
    POHCI_CONTROLLER Hc = OhciHcFromUcx(UcxController);
    USHORT pipe = OhciPipeOf(Endpoint);

    if (pipe != OHCI_NONE && Hc->Pipes[pipe].Queue != NULL)
        WdfIoQueueStart(Hc->Pipes[pipe].Queue);
}
