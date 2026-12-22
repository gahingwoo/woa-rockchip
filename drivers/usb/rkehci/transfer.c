/*
 * transfer.c - requests on the endpoint queues, bounce memory, completion
 *
 * Isochronous endpoints: isoch.c. Every other one has a sequential WDF
 * queue, so a pipe has at most one request. Its data goes through bounce memory: uncached common buffers
 * below 4 GiB, so no cache maintenance is needed and a client buffer at any
 * address and alignment works. A bulk pipe has four slots of 16 KiB that
 * the core keeps filled, so the controller runs on while the CPU copies.
 *
 * Every request ends once, by one of: the core reports it done
 * (EhciOsTransferDone), its cancel routine, or its timeout. Which of them
 * completes it is decided under the lock by WdfRequestUnmarkCancelable, as
 * in rkohci. A cancelled control or bulk transfer to a device behind a
 * transaction translator is completed after UCX had the hub's buffer
 * cleared (UcxEndpointNeedToCancelTransfers).
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "rkehci.h"

static EVT_WDF_IO_QUEUE_IO_DEFAULT RkEhciEvtIoDefault;
static EVT_WDF_IO_QUEUE_IO_CANCELED_ON_QUEUE RkEhciEvtIoCanceledOnQueue;
static EVT_WDF_REQUEST_CANCEL RkEhciEvtRequestCancel;

/* Requests cancelled in their queue leave this much room to the pipes. */
#define RKEHCI_QUEUE_CANCEL_LIMIT (RKEHCI_DEFERRED_COUNT - 2 * EHCI_PIPES)

static USBD_STATUS
RkEhciToUsbd(EHCI_RESULT Result)
{
    switch (Result) {
    case EhciOk:          return USBD_STATUS_SUCCESS;
    case EhciStall:       return USBD_STATUS_STALL_PID;
    case EhciBabble:      return USBD_STATUS_BABBLE_DETECTED;
    case EhciBufferError: return USBD_STATUS_DATA_BUFFER_ERROR;
    case EhciCancelled:   return USBD_STATUS_CANCELED;
    case EhciTimedOut:    return USBD_STATUS_TIMEOUT;
    case EhciGone:        return USBD_STATUS_DEVICE_GONE;
    default:              return USBD_STATUS_XACT_ERROR;
    }
}

static NTSTATUS
RkEhciUsbdToNt(USBD_STATUS Usbd)
{
    if (USBD_SUCCESS(Usbd))
        return STATUS_SUCCESS;
    switch (Usbd) {
    case USBD_STATUS_CANCELED:               return STATUS_CANCELLED;
    case USBD_STATUS_TIMEOUT:                return STATUS_IO_TIMEOUT;
    case USBD_STATUS_DEVICE_GONE:            return STATUS_NO_SUCH_DEVICE;
    case USBD_STATUS_INSUFFICIENT_RESOURCES: return STATUS_INSUFFICIENT_RESOURCES;
    case USBD_STATUS_NOT_SUPPORTED:          return STATUS_NOT_SUPPORTED;
    default:                                 return STATUS_UNSUCCESSFUL;
    }
}

/* ---- DMA memory ---- */

/* PASSIVE_LEVEL, no lock. One more slab of bounce memory. */
static NTSTATUS
RkEhciAddSlab(PRKEHCI Hc)
{
    WDFCOMMONBUFFER buffer;
    PHYSICAL_ADDRESS pa;
    NTSTATUS status;
    ULONG i;

    status = WdfCommonBufferCreate(Hc->DmaEnabler, RKEHCI_SLAB_BYTES, WDF_NO_OBJECT_ATTRIBUTES, &buffer);
    if (!NT_SUCCESS(status))
        return status;
    pa = WdfCommonBufferGetAlignedLogicalAddress(buffer);
    if (pa.HighPart == 0 && (pa.LowPart & (PAGE_SIZE - 1)) == 0) {
        WdfSpinLockAcquire(Hc->Lock);
        for (i = 0; i < RKEHCI_SLABS; i++) {
            RKEHCI_SLAB *s = &Hc->Slabs[i];

            if (s->Buffer != NULL)
                continue;
            s->Va = (PUCHAR)WdfCommonBufferGetAlignedVirtualAddress(buffer);
            s->Pa = pa.LowPart;
            s->Used = 0;
            s->Buffer = buffer;
            WdfSpinLockRelease(Hc->Lock);
            return STATUS_SUCCESS;
        }
        WdfSpinLockRelease(Hc->Lock);
    }
    WdfObjectDelete(buffer);
    return STATUS_INSUFFICIENT_RESOURCES;
}

NTSTATUS
RkEhciAllocateDma(PRKEHCI Hc)
{
    WDF_DMA_ENABLER_CONFIG config;
    PHYSICAL_ADDRESS pa;
    NTSTATUS status;
    ULONG i;

    if (Hc->DescBuffer != NULL)
        return STATUS_SUCCESS;      /* a restart keeps it */

    /* The packet profile is a 32-bit bus master: every buffer is below 4 GiB. */
    WDF_DMA_ENABLER_CONFIG_INIT(&config, WdfDmaProfilePacket, RKEHCI_SLAB_BYTES);
    if (Hc->DmaEnabler == NULL) {
        status = WdfDmaEnablerCreate(Hc->Device, &config, WDF_NO_OBJECT_ATTRIBUTES, &Hc->DmaEnabler);
        if (!NT_SUCCESS(status))
            return status;
    }
    for (i = 0; i < RKEHCI_FIRST_SLABS && Hc->Slabs[i].Buffer == NULL; i++) {
        status = RkEhciAddSlab(Hc);
        if (!NT_SUCCESS(status))
            return status;
    }
    status = WdfCommonBufferCreate(Hc->DmaEnabler, EHCI_DESC_BYTES, WDF_NO_OBJECT_ATTRIBUTES, &Hc->DescBuffer);
    if (!NT_SUCCESS(status))
        return status;
    pa = WdfCommonBufferGetAlignedLogicalAddress(Hc->DescBuffer);
    if (pa.HighPart != 0 || (pa.LowPart & (PAGE_SIZE - 1)) != 0) {
        WdfObjectDelete(Hc->DescBuffer);
        Hc->DescBuffer = NULL;
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }
    EhciCoreSetMemory(&Hc->Core, (EU8 *)WdfCommonBufferGetAlignedVirtualAddress(Hc->DescBuffer), pa.LowPart);
    return STATUS_SUCCESS;
}

/*
 * Lock held. Slots of pipes the core has let go of come back here and not
 * when the endpoint is deleted: until then the controller may write to them.
 */
static VOID
RkEhciReclaimSlots(PRKEHCI Hc)
{
    ULONG i;

    for (i = 0; i < EHCI_PIPES; i++) {
        PRKEHCI_PIPE S = &Hc->Pipes[i];

        if (Hc->Core.Pipes[i].InUse)
            continue;
        while (S->IsoSlots) {
            UCHAR at = Hc->IsoSlot[S->Iso][--S->IsoSlots];

            Hc->Slabs[at / RKEHCI_SLAB_SLOTS].Used &= (UCHAR)~(1u << (at % RKEHCI_SLAB_SLOTS));
        }
        if (S->Slots == 0)
            continue;
        Hc->Slabs[S->Slab].Used &= (UCHAR)~(((1u << S->Slots) - 1) << S->FirstSlot);
        S->Slots = 0;
    }
}

/* Lock held. Fullest slab first, so that whole ones stay for bulk pipes. */
static BOOLEAN
RkEhciFindSlots(PRKEHCI Hc, ULONG Slots, ULONG *Slab, ULONG *First)
{
    ULONG i, f, bestUsed = 0;
    BOOLEAN found = FALSE;

    for (i = 0; i < RKEHCI_SLABS && Hc->Slabs[i].Buffer != NULL; i++) {
        for (f = 0; f + Slots <= RKEHCI_SLAB_SLOTS; f += Slots) {
            if (Hc->Slabs[i].Used & (((1u << Slots) - 1) << f))
                continue;
            if (!found || Hc->Slabs[i].Used > bestUsed) {
                found = TRUE;
                bestUsed = Hc->Slabs[i].Used;
                *Slab = i;
                *First = f;
            }
            break;
        }
    }
    return found;
}

/*
 * Lock held. Bounce memory for a stream, from any slots. FALSE: not enough
 * yet. Without a free stream in the core the pipe stays without one, and
 * using the endpoint fails for want of bandwidth, not adding it.
 */
static BOOLEAN
RkEhciAttachIso(PRKEHCI Hc, ULONG Pipe, ULONG Slots)
{
    PRKEHCI_PIPE S = &Hc->Pipes[Pipe];
    ULONG i, f, n = 0;

    if (Slots > EHCI_ISO_SLOTS)
        return TRUE;
    RkEhciReclaimSlots(Hc);     /* also the row of a stream that has just ended */
    for (i = 0; i < RKEHCI_SLABS && Hc->Slabs[i].Buffer != NULL; i++) {
        for (f = 0; f < RKEHCI_SLAB_SLOTS && n < Slots; f++) {
            if (Hc->Slabs[i].Used & (1u << f))
                continue;
            Hc->IsoScratch[n].Va = Hc->Slabs[i].Va + f * EHCI_SLOT_BYTES;
            Hc->IsoScratch[n].Pa = Hc->Slabs[i].Pa + f * EHCI_SLOT_BYTES;
            n++;
        }
    }
    if (n < Slots)
        return FALSE;
    if (!EhciIsoAttach(&Hc->Core, Pipe, Hc->IsoScratch, Slots))
        return TRUE;
    S->Iso = Hc->Core.Pipes[Pipe].Iso;
    n = 0;
    for (i = 0; i < RKEHCI_SLABS && n < Slots; i++) {
        for (f = 0; f < RKEHCI_SLAB_SLOTS && n < Slots; f++) {
            if (Hc->Slabs[i].Used & (1u << f))
                continue;
            Hc->Slabs[i].Used |= (UCHAR)(1u << f);
            Hc->IsoSlot[S->Iso][n++] = (UCHAR)(i * RKEHCI_SLAB_SLOTS + f);
        }
    }
    S->IsoSlots = (UCHAR)n;
    return TRUE;
}

USHORT
RkEhciAllocPipe(PRKEHCI Hc, UCHAR Type, ULONG IsoSlots)
{
    ULONG slots = Type == USB_ENDPOINT_TYPE_BULK ? EHCI_BULK_SLOTS :
                  Type == USB_ENDPOINT_TYPE_ISOCHRONOUS ? 0 : 1;
    ULONG slab = 0, first = 0, pipe = EHCI_NONE, tries;

    C_ASSERT(EHCI_BULK_SLOTS == RKEHCI_SLAB_SLOTS);
    for (tries = 0; tries < 4; tries++) {
        WdfSpinLockAcquire(Hc->Lock);
        RkEhciReclaimSlots(Hc);
        if (slots == 0 || RkEhciFindSlots(Hc, slots, &slab, &first)) {
            pipe = EhciPipeAlloc(&Hc->Core, Type,
                                 slots ? Hc->Slabs[slab].Va + first * EHCI_SLOT_BYTES : NULL,
                                 slots ? Hc->Slabs[slab].Pa + first * EHCI_SLOT_BYTES : 0, (EU8)slots);
            if (pipe != EHCI_NONE && Hc->Pipes[pipe].State != ReqNone) {
                NT_ASSERT(FALSE);   /* an endpoint outlives its requests */
                EhciPipeRelease(&Hc->Core, pipe);
                pipe = EHCI_NONE;
            }
            if (pipe != EHCI_NONE) {
                PRKEHCI_PIPE S = &Hc->Pipes[pipe];

                RtlZeroMemory(S, sizeof(*S));
                S->Slab = (SHORT)slab;
                S->FirstSlot = (UCHAR)first;
                S->Slots = (UCHAR)slots;
                if (slots)
                    Hc->Slabs[slab].Used |= (UCHAR)(((1u << slots) - 1) << first);
            }
            WdfSpinLockRelease(Hc->Lock);
            break;
        }
        WdfSpinLockRelease(Hc->Lock);
        if (!NT_SUCCESS(RkEhciAddSlab(Hc)))
            break;
    }
    while (pipe != EHCI_NONE && IsoSlots) {
        BOOLEAN ready;

        WdfSpinLockAcquire(Hc->Lock);
        ready = RkEhciAttachIso(Hc, pipe, IsoSlots);
        WdfSpinLockRelease(Hc->Lock);
        if (ready || !NT_SUCCESS(RkEhciAddSlab(Hc)))
            break;
    }
    return (USHORT)pipe;
}

/* Lock held, from the core. */
void
EhciOsCopy(void *Os, EU32 Pipe, EU8 *Dev, EU32 Offset, EU32 Length, int ToDevice)
{
    PRKEHCI_PIPE S = &((PRKEHCI)Os)->Pipes[Pipe];

    if (S->Buffer == NULL)
        return;
    if (ToDevice)
        RkDevCopy(Dev, S->Buffer + Offset, Length, FALSE);
    else
        RkDevCopy(S->Buffer + Offset, Dev, Length, TRUE);
}

/* ---- Addresses (lock held) ---- */

static UCHAR
RkEhciAllocAddress(PRKEHCI Hc)
{
    ULONG a;

    for (a = 1; a < 128; a++) {
        if (!(Hc->AddressMap[a / 32] & (1u << (a % 32)))) {
            Hc->AddressMap[a / 32] |= 1u << (a % 32);
            return (UCHAR)a;
        }
    }
    return 0;
}

VOID
RkEhciFreeAddress(PRKEHCI Hc, UCHAR Address)
{
    if (Address > 0 && Address < 128)
        Hc->AddressMap[Address / 32] &= ~(1u << (Address % 32));
}

/* ---- Deferred completion ---- */

/* Lock held. Requests are completed without it, by RkEhciComplete. */
static VOID
RkEhciDefer(PRKEHCI Hc, WDFREQUEST Request, PURB Urb, UCXENDPOINT Endpoint, USBD_STATUS Usbd)
{
    RKEHCI_DEFERRED *d;

    /* A pipe has one request and at most one note to UCX in here. */
    NT_ASSERT(Hc->DeferredCount < RKEHCI_DEFERRED_COUNT);
    if (Hc->DeferredCount >= RKEHCI_DEFERRED_COUNT)
        return;
    d = &Hc->Deferred[Hc->DeferredCount++];
    d->Request = Request;
    d->Urb = Urb;
    d->Endpoint = Endpoint;
    d->Usbd = Usbd;
    d->Status = RkEhciUsbdToNt(Usbd);
    WdfDpcEnqueue(Hc->CompletionDpc);
}

VOID
RkEhciComplete(PRKEHCI Hc)
{
    RKEHCI_DEFERRED local[16];
    ULONG n, i;

    RkEhciIsoComplete(Hc);
    for (;;) {
        WdfSpinLockAcquire(Hc->Lock);
        n = min(Hc->DeferredCount, (ULONG)RTL_NUMBER_OF(local));
        RtlCopyMemory(local, Hc->Deferred, n * sizeof(local[0]));
        Hc->DeferredCount -= n;
        RtlMoveMemory(Hc->Deferred, Hc->Deferred + n, Hc->DeferredCount * sizeof(local[0]));
        WdfSpinLockRelease(Hc->Lock);
        if (n == 0)
            return;
        for (i = 0; i < n; i++) {
            if (local[i].Request == NULL) {
                UcxEndpointNeedToCancelTransfers(local[i].Endpoint);
                continue;
            }
            if (local[i].Urb != NULL)
                local[i].Urb->UrbHeader.Status = local[i].Usbd;
            WdfRequestComplete(local[i].Request, local[i].Status);
        }
    }
}

VOID
RkEhciEvtCompletionDpc(WDFDPC Dpc)
{
    RkEhciComplete(RkEhciFdoContext(WdfDpcGetParentObject(Dpc))->Hc);
}

/* ---- The end of a request (lock held) ---- */

static VOID
RkEhciFinishNow(PRKEHCI Hc, PRKEHCI_PIPE S)
{
    WDFREQUEST request = S->Request;

    if (S->Urb != NULL) {
        if (S->Urb->UrbHeader.Function == URB_FUNCTION_BULK_OR_INTERRUPT_TRANSFER)
            S->Urb->UrbBulkOrInterruptTransfer.TransferBufferLength = S->Done;
        else
            S->Urb->UrbControlTransfer.TransferBufferLength = S->Done;
    }
    S->State = ReqNone;
    S->Request = NULL;
    S->Buffer = NULL;
    S->Deadline = 0;
    RkEhciDefer(Hc, request, S->Urb, NULL, RkEhciToUsbd(S->Result));
}

static VOID
RkEhciFinish(PRKEHCI Hc, PRKEHCI_PIPE S)
{
    EHCI_PIPE *P = &Hc->Core.Pipes[S - Hc->Pipes];

    /* Taken off a transaction translator in the middle: its buffer first. */
    if (S->Cancelled && S->Result != EhciOk && P->HubAddress != 0 &&
        P->Type != EHCI_TYPE_INTERRUPT && S->Ucx != NULL && Hc->Core.Running) {
        S->State = ReqAwaitTtClear;
        S->Deadline = KeQueryInterruptTime() + RKEHCI_TT_CLEAR_MS * 10000ULL;
        RkEhciDefer(Hc, NULL, NULL, S->Ucx, USBD_STATUS_SUCCESS);
        return;
    }
    RkEhciFinishNow(Hc, S);
}

void
EhciOsTransferDone(void *Os, EU32 Pipe)
{
    PRKEHCI Hc = (PRKEHCI)Os;
    PRKEHCI_PIPE S = &Hc->Pipes[Pipe];
    EHCI_PIPE *P = &Hc->Core.Pipes[Pipe];

    if (S->State != ReqActive)
        return;
    S->Result = P->Result;
    S->Done = P->Done;
    S->Deadline = 0;

    if (S->Urb == NULL) {
        if (S->Result != EhciOk) {
            RkEhciFreeAddress(Hc, S->NewAddress);
            RkEhciFinishNow(Hc, S);
            return;
        }
        P->Address = S->NewAddress;
        EhciPipeSetup(&Hc->Core, Pipe);
        S->AddressPayload->Address = S->NewAddress;
        S->AddressDevice->Address = S->NewAddress;
        S->State = ReqAwaitAddress;
        S->Deadline = KeQueryInterruptTime() + RKEHCI_ADDRESS_SETTLE_MS * 10000ULL;
        WdfTimerStart(Hc->AddressTimer, WDF_REL_TIMEOUT_IN_MS(RKEHCI_ADDRESS_SETTLE_MS));
        return;
    }
    if (S->Cancelable) {
        S->Cancelable = FALSE;
        if (WdfRequestUnmarkCancelable(S->Request) == STATUS_CANCELLED) {
            /* The cancel routine is on its way and ends it with this result. */
            S->State = ReqAwaitCancel;
            return;
        }
    }
    RkEhciFinish(Hc, S);
}

/* UCX: the hub's transaction translator is clean, or never needed it. */
VOID
RkEhciEvtOkToCancel(UCXENDPOINT Endpoint)
{
    PRKEHCI_ENDPOINT_CONTEXT ctx = RkEhciEndpointContext(Endpoint);
    PRKEHCI Hc = ctx->Hc;

    WdfSpinLockAcquire(Hc->Lock);
    if (Hc->Pipes[ctx->Pipe].State == ReqAwaitTtClear)
        RkEhciFinishNow(Hc, &Hc->Pipes[ctx->Pipe]);
    WdfSpinLockRelease(Hc->Lock);
}

static VOID
RkEhciEvtRequestCancel(WDFREQUEST Request)
{
    PRKEHCI_QUEUE_CONTEXT ctx = RkEhciQueueContext(WdfRequestGetIoQueue(Request));
    PRKEHCI Hc = ctx->Hc;
    PRKEHCI_PIPE S = &Hc->Pipes[ctx->Pipe];

    WdfSpinLockAcquire(Hc->Lock);
    if (S->Request != Request) {
        /* Its submission failed after it was marked: end it here. */
        RkEhciDefer(Hc, Request, (PURB)RkEhciArg1(Request), NULL, USBD_STATUS_CANCELED);
    } else {
        S->Cancelable = FALSE;
        if (S->State == ReqAwaitCancel) {
            RkEhciFinish(Hc, S);
        } else if (S->State == ReqActive) {
            if (!Hc->Core.Pipes[ctx->Pipe].Aborting)
                S->Cancelled = TRUE;
            EhciPipeAbort(&Hc->Core, ctx->Pipe, EhciCancelled);
        }
    }
    WdfSpinLockRelease(Hc->Lock);
}

/* Every deadline that has passed. Lock held. */
VOID
RkEhciCheckTimeouts(PRKEHCI Hc)
{
    ULONGLONG now = KeQueryInterruptTime();
    ULONG i;

    for (i = 0; i < EHCI_PIPES; i++) {
        PRKEHCI_PIPE S = &Hc->Pipes[i];

        if (S->Deadline == 0 || now < S->Deadline)
            continue;
        S->Deadline = 0;
        if (S->State == ReqAwaitAddress || S->State == ReqAwaitTtClear) {
            RkEhciFinishNow(Hc, S);
        } else if (S->State == ReqActive) {
            if (S->Cancelable) {
                S->Cancelable = FALSE;
                if (WdfRequestUnmarkCancelable(S->Request) == STATUS_CANCELLED)
                    continue;       /* its cancel routine takes it off */
            }
            if (!Hc->Core.Pipes[i].Aborting)
                S->Cancelled = TRUE;
            EhciPipeAbort(&Hc->Core, i, EhciTimedOut);
        }
    }
}

VOID
RkEhciEvtAddressTimer(WDFTIMER Timer)
{
    PRKEHCI Hc = RkEhciFdoContext(WdfTimerGetParentObject(Timer))->Hc;
    BOOLEAN more = FALSE;
    ULONG i;

    WdfSpinLockAcquire(Hc->Lock);
    RkEhciCheckTimeouts(Hc);
    for (i = 0; i < EHCI_PIPES; i++)
        if (Hc->Pipes[i].State == ReqAwaitAddress)
            more = TRUE;
    if (more)
        WdfTimerStart(Hc->AddressTimer, WDF_REL_TIMEOUT_IN_MS(RKEHCI_ADDRESS_SETTLE_MS));
    WdfSpinLockRelease(Hc->Lock);
    RkEhciComplete(Hc);
}

/* ---- Submission ---- */

VOID
RkEhciFailUrb(WDFREQUEST Request, PURB Urb, USBD_STATUS Usbd)
{
    Urb->UrbHeader.Status = Usbd;
    WdfRequestComplete(Request, RkEhciUsbdToNt(Usbd));
}

static VOID
RkEhciEvtIoDefault(WDFQUEUE Queue, WDFREQUEST Request)
{
    PRKEHCI_QUEUE_CONTEXT ctx = RkEhciQueueContext(Queue);
    PRKEHCI Hc = ctx->Hc;
    PRKEHCI_PIPE S = &Hc->Pipes[ctx->Pipe];
    EHCI_PIPE *P = &Hc->Core.Pipes[ctx->Pipe];
    WDF_REQUEST_PARAMETERS params;
    USBD_STATUS usbd = USBD_STATUS_SUCCESS;
    UCHAR setup[8] = { 0 };
    BOOLEAN control = FALSE;
    ULONG length, timeout = 0;
    PVOID buffer;
    PMDL mdl;
    PURB urb;

    WDF_REQUEST_PARAMETERS_INIT(&params);
    WdfRequestGetParameters(Request, &params);
    urb = (PURB)params.Parameters.Others.Arg1;
    if (params.Type != WdfRequestTypeDeviceControlInternal || urb == NULL) {
        WdfRequestComplete(Request, STATUS_INVALID_DEVICE_REQUEST);
        return;
    }

    switch (urb->UrbHeader.Function) {
    case URB_FUNCTION_CONTROL_TRANSFER_EX:
    case URB_FUNCTION_CONTROL_TRANSFER:
        /* The two layouts differ in the timeout only. */
        control = TRUE;
        if (urb->UrbHeader.Function == URB_FUNCTION_CONTROL_TRANSFER_EX)
            timeout = urb->UrbControlTransferEx.Timeout;
        length = urb->UrbControlTransfer.TransferBufferLength;
        buffer = urb->UrbControlTransfer.TransferBuffer;
        mdl = urb->UrbControlTransfer.TransferBufferMDL;
        RtlCopyMemory(setup, urb->UrbControlTransfer.SetupPacket, sizeof(setup));
        break;
    case URB_FUNCTION_BULK_OR_INTERRUPT_TRANSFER:
        length = urb->UrbBulkOrInterruptTransfer.TransferBufferLength;
        buffer = urb->UrbBulkOrInterruptTransfer.TransferBuffer;
        mdl = urb->UrbBulkOrInterruptTransfer.TransferBufferMDL;
        break;
    default:
        RkEhciFailUrb(Request, urb, USBD_STATUS_INVALID_URB_FUNCTION);
        return;
    }
    if (length && buffer == NULL) {
        /* One MDL: the chained MDL capability is not offered. */
        if (mdl != NULL)
            buffer = MmGetSystemAddressForMdlSafe(mdl, NormalPagePriority | MdlMappingNoExecute);
        if (buffer == NULL) {
            RkEhciFailUrb(Request, urb, mdl != NULL ? USBD_STATUS_INSUFFICIENT_RESOURCES :
                          USBD_STATUS_INVALID_PARAMETER);
            return;
        }
    }

    WdfSpinLockAcquire(Hc->Lock);
    if (!Hc->Core.Running || !P->InUse)
        usbd = USBD_STATUS_DEVICE_GONE;
    else if (S->State != ReqNone || !P->WantLinked)
        usbd = USBD_STATUS_INVALID_PIPE_HANDLE;
    else if (control != (P->Type == EHCI_TYPE_CONTROL) || (control && length > EHCI_MAX_CONTROL))
        usbd = USBD_STATUS_INVALID_PARAMETER;
    else if (!NT_SUCCESS(WdfRequestMarkCancelableEx(Request, RkEhciEvtRequestCancel)))
        usbd = USBD_STATUS_CANCELED;
    if (!USBD_SUCCESS(usbd)) {
        WdfSpinLockRelease(Hc->Lock);
        RkEhciFailUrb(Request, urb, usbd);
        return;
    }

    S->Request = Request;
    S->Urb = urb;
    S->Buffer = (PUCHAR)buffer;
    S->Cancelable = TRUE;
    S->Cancelled = FALSE;
    S->Deadline = timeout ? KeQueryInterruptTime() + (ULONGLONG)timeout * 10000 : 0;
    S->State = ReqActive;
    if (!EhciPipeSubmit(&Hc->Core, ctx->Pipe, control ? setup : NULL, length,
                        control ? (setup[0] & 0x80) != 0 : P->In)) {
        S->State = ReqNone;
        S->Request = NULL;
        S->Cancelable = FALSE;
        S->Deadline = 0;
        WdfSpinLockRelease(Hc->Lock);
        if (WdfRequestUnmarkCancelable(Request) != STATUS_CANCELLED)
            RkEhciFailUrb(Request, urb, USBD_STATUS_INVALID_PARAMETER);
        /* else the cancel routine finds no transfer and completes it */
        return;
    }
    WdfSpinLockRelease(Hc->Lock);
}

/* SET_ADDRESS on the default pipe, which is still at address 0. Lock held. */
NTSTATUS
RkEhciSetAddress(PRKEHCI Hc, PRKEHCI_USBDEVICE_CONTEXT Device, WDFREQUEST Request,
                 PUSBDEVICE_ADDRESS Payload)
{
    UCHAR setup[8] = { 0x00, USB_REQUEST_SET_ADDRESS, 0, 0, 0, 0, 0, 0 };
    USHORT pipe = Device->DefaultPipe;
    PRKEHCI_PIPE S;

    if (pipe == EHCI_NONE || !Hc->Core.Running)
        return STATUS_INVALID_DEVICE_STATE;
    S = &Hc->Pipes[pipe];
    if (S->State != ReqNone)
        return STATUS_DEVICE_BUSY;
    setup[2] = RkEhciAllocAddress(Hc);
    if (setup[2] == 0)
        return STATUS_INSUFFICIENT_RESOURCES;
    if (!EhciPipeSubmit(&Hc->Core, pipe, setup, 0, 0)) {
        RkEhciFreeAddress(Hc, setup[2]);
        return STATUS_INVALID_DEVICE_STATE;
    }
    S->State = ReqActive;
    S->Request = Request;
    S->Urb = NULL;
    S->Buffer = NULL;
    S->Cancelable = FALSE;
    S->Cancelled = FALSE;
    S->NewAddress = setup[2];
    S->AddressPayload = Payload;
    S->AddressDevice = Device;
    S->Deadline = KeQueryInterruptTime() + RKEHCI_ADDRESS_TIMEOUT_MS * 10000ULL;
    return STATUS_SUCCESS;
}

/* ---- Queue ---- */

/* Requests that never reached the pipe. Completed off the cancelling thread while there is room. */
static VOID
RkEhciEvtIoCanceledOnQueue(WDFQUEUE Queue, WDFREQUEST Request)
{
    PRKEHCI Hc = RkEhciQueueContext(Queue)->Hc;
    PURB urb = (PURB)RkEhciArg1(Request);
    BOOLEAN deferred = FALSE;

    WdfSpinLockAcquire(Hc->Lock);
    if (Hc->DeferredCount < RKEHCI_QUEUE_CANCEL_LIMIT) {
        RkEhciDefer(Hc, Request, urb, NULL, USBD_STATUS_CANCELED);
        deferred = TRUE;
    }
    WdfSpinLockRelease(Hc->Lock);
    if (deferred)
        return;
    if (urb != NULL)
        urb->UrbHeader.Status = USBD_STATUS_CANCELED;
    WdfRequestComplete(Request, STATUS_CANCELLED);
}

NTSTATUS
RkEhciCreateQueue(PRKEHCI Hc, USHORT Pipe, UCXENDPOINT Endpoint)
{
    WDF_IO_QUEUE_CONFIG config;
    WDF_OBJECT_ATTRIBUTES attributes;
    WDFQUEUE queue;
    NTSTATUS status;

    if (Hc->Core.Pipes[Pipe].Type == EHCI_TYPE_ISO) {
        WDF_IO_QUEUE_CONFIG_INIT(&config, WdfIoQueueDispatchParallel);
        config.EvtIoDefault = RkEhciEvtIsoDefault;
    } else {
        WDF_IO_QUEUE_CONFIG_INIT(&config, WdfIoQueueDispatchSequential);
        config.EvtIoDefault = RkEhciEvtIoDefault;
    }
    config.EvtIoCanceledOnQueue = RkEhciEvtIoCanceledOnQueue;

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attributes, RKEHCI_QUEUE_CONTEXT);
    attributes.ParentObject = Endpoint;
    status = WdfIoQueueCreate(Hc->Device, &config, &attributes, &queue);
    if (!NT_SUCCESS(status))
        return status;
    RkEhciQueueContext(queue)->Hc = Hc;
    RkEhciQueueContext(queue)->Pipe = Pipe;
    Hc->Pipes[Pipe].Queue = queue;
    UcxEndpointSetWdfIoQueue(Endpoint, queue);
    return STATUS_SUCCESS;
}
