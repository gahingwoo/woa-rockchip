/*
 * isoch.c - isochronous requests: webcams and USB sound
 *
 * A stream only runs on if its next request is there before the last one is
 * over, so an isochronous endpoint has a parallel queue and every request
 * goes to the core at once (ehci_iso.c), which gives the frames out as their
 * time comes. The packets' places are read from the URB, their results are
 * written into it as they come in.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "rkehci.h"

typedef struct _RKEHCI_ISO_REQUEST {
    EHCI_ISO_REQ Core;
    LIST_ENTRY  Done;           /* in Hc->IsoDone */
    WDFREQUEST  Request;
    PURB        Urb;
    PUCHAR      Buffer;
    BOOLEAN     Cancelable;
    BOOLEAN     AwaitCancel;    /* over, its cancel routine completes it */
} RKEHCI_ISO_REQUEST, *PRKEHCI_ISO_REQUEST;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(RKEHCI_ISO_REQUEST, RkEhciIsoRequest)

static EVT_WDF_REQUEST_CANCEL RkEhciEvtIsoCancel;

static USBD_STATUS
RkEhciPacketStatus(EHCI_RESULT Result)
{
    switch (Result) {
    case EhciOk:          return USBD_STATUS_SUCCESS;
    case EhciBabble:      return USBD_STATUS_BABBLE_DETECTED;
    case EhciBufferError: return USBD_STATUS_DATA_BUFFER_ERROR;
    case EhciNotAccessed:
    case EhciMissedFrame: return USBD_STATUS_ISO_NOT_ACCESSED_BY_HW;
    case EhciLate:        return USBD_STATUS_ISO_NOT_ACCESSED_LATE;
    default:              return USBD_STATUS_XACT_ERROR;
    }
}

/* ---- From the core, lock held ---- */

EU32
EhciOsIsoPacket(void *Os, EHCI_ISO_REQ *R, EU32 Packet, EU32 *Offset)
{
    struct _URB_ISOCH_TRANSFER *t = &CONTAINING_RECORD(R, RKEHCI_ISO_REQUEST, Core)->Urb->UrbIsochronousTransfer;
    ULONG end = Packet + 1 < R->Packets ? t->IsoPacket[Packet + 1].Offset : t->TransferBufferLength;

    UNREFERENCED_PARAMETER(Os);
    *Offset = t->IsoPacket[Packet].Offset;
    return end - *Offset;       /* RkEhciEvtIsoDefault checked their order */
}

void
EhciOsIsoCopy(void *Os, EHCI_ISO_REQ *R, EU8 *Dev, EU32 Offset, EU32 Length, int ToDevice)
{
    PUCHAR buffer = CONTAINING_RECORD(R, RKEHCI_ISO_REQUEST, Core)->Buffer;

    UNREFERENCED_PARAMETER(Os);
    if (ToDevice)
        RkDevCopy(Dev, buffer + Offset, Length, FALSE);
    else
        RkDevCopy(buffer + Offset, Dev, Length, TRUE);
}

void
EhciOsIsoPacketDone(void *Os, EHCI_ISO_REQ *R, EU32 Packet, EHCI_RESULT Result, EU32 Length)
{
    PURB urb = CONTAINING_RECORD(R, RKEHCI_ISO_REQUEST, Core)->Urb;

    UNREFERENCED_PARAMETER(Os);
    urb->UrbIsochronousTransfer.IsoPacket[Packet].Length = Length;
    urb->UrbIsochronousTransfer.IsoPacket[Packet].Status = RkEhciPacketStatus(Result);
}

/* Lock held. RkEhciComplete completes it. */
static VOID
RkEhciIsoFinish(PRKEHCI Hc, PRKEHCI_ISO_REQUEST Q)
{
    struct _URB_ISOCH_TRANSFER *t = &Q->Urb->UrbIsochronousTransfer;
    EHCI_ISO_REQ *R = &Q->Core;

    t->ErrorCount = R->Errors + (R->Packets - R->Completed);
    if (Hc->Core.Pipes[R->Pipe].In)
        t->TransferBufferLength = R->Bytes;
    if (R->Result == EhciCancelled)
        t->Hdr.Status = USBD_STATUS_CANCELED;
    else if (R->Result != EhciOk)
        t->Hdr.Status = USBD_STATUS_DEVICE_GONE;
    else
        t->Hdr.Status = R->Errors == R->Packets ? USBD_STATUS_ISOCH_REQUEST_FAILED : USBD_STATUS_SUCCESS;
    InsertTailList(&Hc->IsoDone, &Q->Done);
    WdfDpcEnqueue(Hc->CompletionDpc);
}

void
EhciOsIsoDone(void *Os, EHCI_ISO_REQ *R)
{
    PRKEHCI_ISO_REQUEST Q = CONTAINING_RECORD(R, RKEHCI_ISO_REQUEST, Core);

    if (Q->Cancelable) {
        Q->Cancelable = FALSE;
        if (WdfRequestUnmarkCancelable(Q->Request) == STATUS_CANCELLED) {
            Q->AwaitCancel = TRUE;
            return;
        }
    }
    RkEhciIsoFinish((PRKEHCI)Os, Q);
}

/* ---- Requests ---- */

/* No lock. Every finished isochronous request, in order. */
VOID
RkEhciIsoComplete(PRKEHCI Hc)
{
    for (;;) {
        PRKEHCI_ISO_REQUEST Q = NULL;
        USBD_STATUS usbd;

        WdfSpinLockAcquire(Hc->Lock);
        if (!IsListEmpty(&Hc->IsoDone))
            Q = CONTAINING_RECORD(RemoveHeadList(&Hc->IsoDone), RKEHCI_ISO_REQUEST, Done);
        WdfSpinLockRelease(Hc->Lock);
        if (Q == NULL)
            return;
        usbd = Q->Urb->UrbHeader.Status;
        WdfRequestComplete(Q->Request, USBD_SUCCESS(usbd) ? STATUS_SUCCESS :
                           usbd == USBD_STATUS_CANCELED ? STATUS_CANCELLED :
                           usbd == USBD_STATUS_DEVICE_GONE ? STATUS_NO_SUCH_DEVICE : STATUS_UNSUCCESSFUL);
    }
}

static VOID
RkEhciEvtIsoCancel(WDFREQUEST Request)
{
    PRKEHCI Hc = RkEhciQueueContext(WdfRequestGetIoQueue(Request))->Hc;
    PRKEHCI_ISO_REQUEST Q = RkEhciIsoRequest(Request);

    WdfSpinLockAcquire(Hc->Lock);
    Q->Cancelable = FALSE;
    if (Q->AwaitCancel) {
        Q->AwaitCancel = FALSE;
        RkEhciIsoFinish(Hc, Q);
    } else {
        EhciIsoCancel(&Hc->Core, &Q->Core, EhciCancelled);  /* calls EhciOsIsoDone */
    }
    WdfSpinLockRelease(Hc->Lock);
}

static USBD_STATUS
RkEhciIsoCheck(struct _URB_ISOCH_TRANSFER *T)
{
    ULONG i, at = 0;

    if (T->NumberOfPackets == 0 || T->NumberOfPackets > EHCI_ISO_MAX_PACKETS)
        return USBD_STATUS_INVALID_PARAMETER;
    for (i = 0; i < T->NumberOfPackets; i++) {
        if (T->IsoPacket[i].Offset < at || T->IsoPacket[i].Offset > T->TransferBufferLength)
            return USBD_STATUS_INVALID_PARAMETER;
        at = T->IsoPacket[i].Offset;
    }
    return USBD_STATUS_SUCCESS;
}

VOID
RkEhciEvtIsoDefault(WDFQUEUE Queue, WDFREQUEST Request)
{
    PRKEHCI_QUEUE_CONTEXT ctx = RkEhciQueueContext(Queue);
    PRKEHCI Hc = ctx->Hc;
    WDF_REQUEST_PARAMETERS params;
    WDF_OBJECT_ATTRIBUTES attributes;
    struct _URB_ISOCH_TRANSFER *t;
    PRKEHCI_ISO_REQUEST Q = NULL;
    USBD_STATUS usbd;
    PVOID buffer;
    ULONG i;
    PURB urb;

    WDF_REQUEST_PARAMETERS_INIT(&params);
    WdfRequestGetParameters(Request, &params);
    urb = (PURB)params.Parameters.Others.Arg1;
    if (params.Type != WdfRequestTypeDeviceControlInternal || urb == NULL) {
        WdfRequestComplete(Request, STATUS_INVALID_DEVICE_REQUEST);
        return;
    }
    if (urb->UrbHeader.Function != URB_FUNCTION_ISOCH_TRANSFER) {
        RkEhciFailUrb(Request, urb, USBD_STATUS_INVALID_URB_FUNCTION);
        return;
    }
    t = &urb->UrbIsochronousTransfer;
    usbd = RkEhciIsoCheck(t);
    if (!USBD_SUCCESS(usbd)) {
        RkEhciFailUrb(Request, urb, usbd);
        return;
    }
    buffer = t->TransferBuffer;
    if (buffer == NULL && t->TransferBufferMDL != NULL)
        buffer = MmGetSystemAddressForMdlSafe(t->TransferBufferMDL, NormalPagePriority | MdlMappingNoExecute);
    if (buffer == NULL && t->TransferBufferLength != 0) {
        RkEhciFailUrb(Request, urb, t->TransferBufferMDL != NULL ? USBD_STATUS_INSUFFICIENT_RESOURCES :
                      USBD_STATUS_INVALID_PARAMETER);
        return;
    }
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attributes, RKEHCI_ISO_REQUEST);
    if (!NT_SUCCESS(WdfObjectAllocateContext(Request, &attributes, (PVOID *)&Q)) || Q == NULL) {
        RkEhciFailUrb(Request, urb, USBD_STATUS_INSUFFICIENT_RESOURCES);
        return;
    }
    RtlZeroMemory(Q, sizeof(*Q));
    Q->Request = Request;
    Q->Urb = urb;
    Q->Buffer = (PUCHAR)buffer;

    /* What the controller never gets to is reported as that. */
    for (i = 0; i < t->NumberOfPackets; i++) {
        t->IsoPacket[i].Length = 0;
        t->IsoPacket[i].Status = USBD_STATUS_ISO_NOT_ACCESSED_BY_HW;
    }

    WdfSpinLockAcquire(Hc->Lock);
    if (!Hc->Core.Running) {
        usbd = USBD_STATUS_DEVICE_GONE;
    } else if (!NT_SUCCESS(WdfRequestMarkCancelableEx(Request, RkEhciEvtIsoCancel))) {
        usbd = USBD_STATUS_CANCELED;
    } else {
        Q->Cancelable = TRUE;
        switch (EhciIsoSubmit(&Hc->Core, ctx->Pipe, &Q->Core, t->NumberOfPackets,
                              (t->TransferFlags & USBD_START_ISO_TRANSFER_ASAP) != 0, t->StartFrame)) {
        case EhciIsoStarted:
            t->StartFrame = Q->Core.StartFrame;
            WdfSpinLockRelease(Hc->Lock);
            return;
        case EhciIsoBadStart: usbd = USBD_STATUS_BAD_START_FRAME; break;
        case EhciIsoBadCount: usbd = USBD_STATUS_INVALID_PARAMETER; break;
        default:              usbd = USBD_STATUS_INVALID_PIPE_HANDLE; break;
        }
        Q->Cancelable = FALSE;
        if (WdfRequestUnmarkCancelable(Request) == STATUS_CANCELLED) {
            /* Its cancel routine waits for the lock and completes it. */
            Q->Core.Packets = t->NumberOfPackets;
            Q->Core.Pipe = ctx->Pipe;
            Q->Core.Result = EhciCancelled;
            Q->AwaitCancel = TRUE;
            WdfSpinLockRelease(Hc->Lock);
            return;
        }
    }
    WdfSpinLockRelease(Hc->Lock);
    RkEhciFailUrb(Request, urb, usbd);
}
