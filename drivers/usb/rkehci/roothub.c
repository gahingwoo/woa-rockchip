/*
 * roothub.c - the EHCI root hub as a UCX root hub with USB 2.0 ports only
 *
 * UCX answers the descriptor requests itself from ROOTHUB_INFO and passes
 * the hub class requests (USB 2.0 11.24.2) down here. The ports are the
 * core's work (EhciPort* in ehci_core.c), including the hand-over of full
 * and low speed devices to the OHCI companion (rkohci): such a port then
 * reads as empty until its device is unplugged.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "rkehci.h"

static EVT_UCX_ROOTHUB_CONTROL_URB RkEhciEvtClearHubFeature;
static EVT_UCX_ROOTHUB_CONTROL_URB RkEhciEvtClearPortFeature;
static EVT_UCX_ROOTHUB_CONTROL_URB RkEhciEvtGetHubStatus;
static EVT_UCX_ROOTHUB_CONTROL_URB RkEhciEvtGetPortStatus;
static EVT_UCX_ROOTHUB_CONTROL_URB RkEhciEvtSetHubFeature;
static EVT_UCX_ROOTHUB_CONTROL_URB RkEhciEvtSetPortFeature;
static EVT_UCX_ROOTHUB_CONTROL_URB RkEhciEvtGetPortErrorCount;
static EVT_UCX_ROOTHUB_INTERRUPT_TX RkEhciEvtInterruptTx;
static EVT_UCX_ROOTHUB_GET_INFO RkEhciEvtGetInfo;
static EVT_UCX_ROOTHUB_GET_20PORT_INFO RkEhciEvtGet20PortInfo;
static EVT_UCX_ROOTHUB_GET_30PORT_INFO RkEhciEvtGet30PortInfo;

static PVOID
RkEhciHubBuffer(PVOID Buffer, PMDL Mdl)
{
    if (Buffer != NULL)
        return Buffer;
    if (Mdl != NULL)
        return MmGetSystemAddressForMdlSafe(Mdl, NormalPagePriority | MdlMappingNoExecute);
    return NULL;
}

static VOID
RkEhciHubComplete(WDFREQUEST Request, PURB Urb, USBD_STATUS Usbd)
{
    Urb->UrbHeader.Status = Usbd;
    WdfRequestComplete(Request, USBD_SUCCESS(Usbd) ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL);
}

/* The setup packet is at the same offset in the plain and the _EX URB. */
static PUSB_DEFAULT_PIPE_SETUP_PACKET
RkEhciHubSetup(PURB Urb)
{
    return (PUSB_DEFAULT_PIPE_SETUP_PACKET)Urb->UrbControlTransfer.SetupPacket;
}

/* Set or clear a port feature; Set: which of the two. */
static VOID
RkEhciPortFeature(UCXROOTHUB RootHub, WDFREQUEST Request, BOOLEAN Set)
{
    PRKEHCI Hc = RkEhciUcxContext(RootHub)->Hc;
    PURB urb = (PURB)RkEhciArg1(Request);
    PUSB_DEFAULT_PIPE_SETUP_PACKET s = RkEhciHubSetup(urb);
    ULONG port = s->wIndex.W & 0xFF;
    USBD_STATUS usbd = USBD_STATUS_STALL_PID;
    BOOLEAN news = FALSE;

    WdfSpinLockAcquire(Hc->Lock);
    if (!Hc->Core.Running) {
        usbd = USBD_STATUS_DEVICE_GONE;
    } else if (port >= 1 && port <= Hc->Core.NumPorts) {
        if (Set ? EhciPortSet(&Hc->Core, port, s->wValue.W) : EhciPortClear(&Hc->Core, port, s->wValue.W))
            usbd = USBD_STATUS_SUCCESS;
        /* A low speed device is handed over at once, without a reset to wait for. */
        news = Set && EhciPortNews(&Hc->Core);
    }
    WdfSpinLockRelease(Hc->Lock);
    RkEhciHubComplete(Request, urb, usbd);
    if (news)
        UcxRootHubPortChanged(RootHub);
}

static VOID
RkEhciEvtSetPortFeature(UCXROOTHUB RootHub, WDFREQUEST Request)
{
    RkEhciPortFeature(RootHub, Request, TRUE);
}

static VOID
RkEhciEvtClearPortFeature(UCXROOTHUB RootHub, WDFREQUEST Request)
{
    RkEhciPortFeature(RootHub, Request, FALSE);
}

static VOID
RkEhciEvtGetPortStatus(UCXROOTHUB RootHub, WDFREQUEST Request)
{
    PRKEHCI Hc = RkEhciUcxContext(RootHub)->Hc;
    PURB urb = (PURB)RkEhciArg1(Request);
    PUSB_DEFAULT_PIPE_SETUP_PACKET s = RkEhciHubSetup(urb);
    struct _URB_CONTROL_TRANSFER *t = &urb->UrbControlTransfer;
    ULONG port = s->wIndex.W & 0xFF, status = 0;
    PULONG out = t->TransferBufferLength >= sizeof(ULONG) ?
                 (PULONG)RkEhciHubBuffer(t->TransferBuffer, t->TransferBufferMDL) : NULL;
    BOOLEAN running;

    if (out == NULL || s->wValue.W != 0 || port < 1 || port > Hc->Core.NumPorts) {
        RkEhciHubComplete(Request, urb, USBD_STATUS_STALL_PID);
        return;
    }
    WdfSpinLockAcquire(Hc->Lock);
    running = Hc->Core.Running != 0;
    if (running)
        status = EhciPortStatus(&Hc->Core, port);
    WdfSpinLockRelease(Hc->Lock);
    if (!running) {
        RkEhciHubComplete(Request, urb, USBD_STATUS_DEVICE_GONE);
        return;
    }
    RtlCopyMemory(out, &status, sizeof(status));
    t->TransferBufferLength = sizeof(ULONG);
    RkEhciHubComplete(Request, urb, USBD_STATUS_SUCCESS);
}

/* Over-current is reported per port; the hub as a whole has nothing to say. */
static VOID
RkEhciEvtGetHubStatus(UCXROOTHUB RootHub, WDFREQUEST Request)
{
    PURB urb = (PURB)RkEhciArg1(Request);
    struct _URB_CONTROL_TRANSFER *t = &urb->UrbControlTransfer;
    PVOID out = t->TransferBufferLength >= sizeof(ULONG) ?
                RkEhciHubBuffer(t->TransferBuffer, t->TransferBufferMDL) : NULL;

    UNREFERENCED_PARAMETER(RootHub);
    if (out == NULL) {
        RkEhciHubComplete(Request, urb, USBD_STATUS_STALL_PID);
        return;
    }
    RtlZeroMemory(out, sizeof(ULONG));
    t->TransferBufferLength = sizeof(ULONG);
    RkEhciHubComplete(Request, urb, USBD_STATUS_SUCCESS);
}

/* C_HUB_LOCAL_POWER and C_HUB_OVER_CURRENT: never set, so clearing them is done. */
static VOID
RkEhciEvtClearHubFeature(UCXROOTHUB RootHub, WDFREQUEST Request)
{
    PURB urb = (PURB)RkEhciArg1(Request);

    UNREFERENCED_PARAMETER(RootHub);
    RkEhciHubComplete(Request, urb, RkEhciHubSetup(urb)->wValue.W <= 1 ?
                      USBD_STATUS_SUCCESS : USBD_STATUS_STALL_PID);
}

static VOID
RkEhciEvtSetHubFeature(UCXROOTHUB RootHub, WDFREQUEST Request)
{
    UNREFERENCED_PARAMETER(RootHub);
    RkEhciHubComplete(Request, (PURB)RkEhciArg1(Request), USBD_STATUS_STALL_PID);
}

static VOID
RkEhciEvtGetPortErrorCount(UCXROOTHUB RootHub, WDFREQUEST Request)
{
    /* A USB 3 request; there are no USB 3 ports. */
    UNREFERENCED_PARAMETER(RootHub);
    RkEhciHubComplete(Request, (PURB)RkEhciArg1(Request), USBD_STATUS_STALL_PID);
}

/*
 * UCX holds the hub's status change request and calls this after
 * UcxRootHubPortChanged. Bit n is port n, bit 0 the hub.
 */
static VOID
RkEhciEvtInterruptTx(UCXROOTHUB RootHub, WDFREQUEST Request)
{
    PRKEHCI Hc = RkEhciUcxContext(RootHub)->Hc;
    PURB urb = (PURB)RkEhciArg1(Request);
    struct _URB_BULK_OR_INTERRUPT_TRANSFER *t = &urb->UrbBulkOrInterruptTransfer;
    ULONG len = t->TransferBufferLength, i;
    PUCHAR map;

    if (len == 0) {
        RkEhciHubComplete(Request, urb, USBD_STATUS_SUCCESS);
        return;
    }
    map = (PUCHAR)RkEhciHubBuffer(t->TransferBuffer, t->TransferBufferMDL);
    if (map == NULL) {
        RkEhciHubComplete(Request, urb, USBD_STATUS_STALL_PID);
        return;
    }
    RtlZeroMemory(map, len);
    WdfSpinLockAcquire(Hc->Lock);
    for (i = 1; Hc->Core.Running && i <= Hc->Core.NumPorts && i / 8 < len; i++)
        if (EhciPortStatus(&Hc->Core, i) & HUB_CHANGE_MASK)
            map[i / 8] |= (UCHAR)(1 << (i % 8));
    WdfSpinLockRelease(Hc->Lock);
    RkEhciHubComplete(Request, urb, USBD_STATUS_SUCCESS);
}

static VOID
RkEhciEvtGetInfo(UCXROOTHUB RootHub, WDFREQUEST Request)
{
    PRKEHCI Hc = RkEhciUcxContext(RootHub)->Hc;
    PROOTHUB_INFO info = (PROOTHUB_INFO)RkEhciArg1(Request);

    if (info == NULL || info->Size < sizeof(*info)) {
        WdfRequestComplete(Request, STATUS_INVALID_PARAMETER);
        return;
    }
    /* The enumeration has only xHCI and software xHCI; rkohci runs with the first. */
    info->ControllerType = ControllerTypeXhci;
    info->NumberOf20Ports = (USHORT)Hc->Core.NumPorts;
    info->NumberOf30Ports = 0;
    info->MaxU1ExitLatency = 0;
    info->MaxU2ExitLatency = 0;
    WdfRequestComplete(Request, STATUS_SUCCESS);
}

static VOID
RkEhciEvtGet20PortInfo(UCXROOTHUB RootHub, WDFREQUEST Request)
{
    PRKEHCI Hc = RkEhciUcxContext(RootHub)->Hc;
    PROOTHUB_20PORTS_INFO info = (PROOTHUB_20PORTS_INFO)RkEhciArg1(Request);
    ULONG i;

    if (info == NULL || info->Size < sizeof(*info) || info->NumberOfPorts != Hc->Core.NumPorts ||
        info->PortInfoSize < sizeof(ROOTHUB_20PORT_INFO)) {
        WdfRequestComplete(Request, STATUS_INVALID_PARAMETER);
        return;
    }
    for (i = 0; i < Hc->Core.NumPorts; i++) {
        PROOTHUB_20PORT_INFO e = info->PortInfoArray[i];

        e->PortNumber = (USHORT)(i + 1);
        e->MinorRevision = 0;
        e->HubDepth = 0;
        e->Removable = TriStateTrue;
        e->IntegratedHubImplemented = TriStateFalse;
        e->DebugCapable = TriStateFalse;
        e->ControllerUsb20HardwareLpmFlags.AsUchar = 0;     /* EHCI 1.0 has no LPM */
    }
    WdfRequestComplete(Request, STATUS_SUCCESS);
}

static VOID
RkEhciEvtGet30PortInfo(UCXROOTHUB RootHub, WDFREQUEST Request)
{
    PROOTHUB_30PORTS_INFO info = (PROOTHUB_30PORTS_INFO)RkEhciArg1(Request);

    UNREFERENCED_PARAMETER(RootHub);
    WdfRequestComplete(Request, info == NULL || info->Size < sizeof(*info) || info->NumberOfPorts != 0 ?
                       STATUS_INVALID_PARAMETER : STATUS_SUCCESS);
}

NTSTATUS
RkEhciRootHubCreate(PRKEHCI Hc)
{
    UCX_ROOTHUB_CONFIG config;
    WDF_OBJECT_ATTRIBUTES attributes;
    UCXROOTHUB rootHub;
    NTSTATUS status;

    UCX_ROOTHUB_CONFIG_INIT(&config,
                            RkEhciEvtClearHubFeature,
                            RkEhciEvtClearPortFeature,
                            RkEhciEvtGetHubStatus,
                            RkEhciEvtGetPortStatus,
                            RkEhciEvtSetHubFeature,
                            RkEhciEvtSetPortFeature,
                            RkEhciEvtGetPortErrorCount,
                            RkEhciEvtInterruptTx,
                            RkEhciEvtGetInfo,
                            RkEhciEvtGet20PortInfo,
                            RkEhciEvtGet30PortInfo);

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attributes, RKEHCI_UCX_CONTEXT);
    status = UcxRootHubCreate(Hc->Ucx, &config, &attributes, &rootHub);
    if (!NT_SUCCESS(status))
        return status;
    RkEhciUcxContext(rootHub)->Hc = Hc;
    Hc->RootHub = rootHub;
    return STATUS_SUCCESS;
}
