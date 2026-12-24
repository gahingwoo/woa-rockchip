/*
 * transfer.c - control, interrupt and bulk transfers on the endpoint queues
 *
 * Each UCX endpoint has a sequential WDF queue, so a pipe has at most one
 * URB in flight. A transfer goes through the pipe's bounce page (common
 * buffer, below 4 GiB, uncached): control transfers in one piece of at
 * most 4096 data bytes (setup, one data TD, status), interrupt and bulk
 * transfers in chunks of one page, one TD each. The ED's dummy TD becomes
 * the first TD of the transfer and a new dummy is appended (OHCI 5.2.8).
 *
 * Retired TDs come back in the done queue (hc.c). A transfer that is
 * cancelled or times out gets its ED skipped and is finished one frame
 * later, when the controller can no longer be on that ED (OHCI 5.2.7.1.2):
 * the TDs still between HeadP and TailP are taken back, and any TD of it
 * the controller had already retired but not yet written to the done queue
 * is marked an orphan and freed when it arrives.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "rkohci.h"

static EVT_WDF_IO_QUEUE_IO_DEFAULT OhciEvtIoDefault;
static EVT_WDF_IO_QUEUE_IO_CANCELED_ON_QUEUE OhciEvtIoCanceledOnQueue;
static EVT_WDF_REQUEST_CANCEL OhciEvtRequestCancel;

#define OHCI_SET_ADDRESS_TIMEOUT_MS 5000
#define OHCI_SET_ADDRESS_RECOVERY_MS 10

static USBD_STATUS
OhciCcToUsbd(ULONG Cc)
{
    switch (Cc) {
    case OHCI_CC_NO_ERROR:          return USBD_STATUS_SUCCESS;
    case OHCI_CC_CRC:               return USBD_STATUS_CRC;
    case OHCI_CC_BIT_STUFFING:      return USBD_STATUS_BTSTUFF;
    case OHCI_CC_TOGGLE_MISMATCH:   return USBD_STATUS_DATA_TOGGLE_MISMATCH;
    case OHCI_CC_STALL:             return USBD_STATUS_STALL_PID;
    case OHCI_CC_NOT_RESPONDING:    return USBD_STATUS_DEV_NOT_RESPONDING;
    case OHCI_CC_PID_CHECK:         return USBD_STATUS_PID_CHECK_FAILURE;
    case OHCI_CC_UNEXPECTED_PID:    return USBD_STATUS_UNEXPECTED_PID;
    case OHCI_CC_DATA_OVERRUN:      return USBD_STATUS_DATA_OVERRUN;
    case OHCI_CC_DATA_UNDERRUN:     return USBD_STATUS_DATA_UNDERRUN;
    case OHCI_CC_BUFFER_OVERRUN:    return USBD_STATUS_BUFFER_OVERRUN;
    case OHCI_CC_BUFFER_UNDERRUN:   return USBD_STATUS_BUFFER_UNDERRUN;
    default:                        return USBD_STATUS_NOT_ACCESSED;
    }
}

static NTSTATUS
OhciUsbdToNt(USBD_STATUS Usbd)
{
    if (USBD_SUCCESS(Usbd))
        return STATUS_SUCCESS;
    if (Usbd == USBD_STATUS_CANCELED)
        return STATUS_CANCELLED;
    if (Usbd == USBD_STATUS_TIMEOUT)
        return STATUS_IO_TIMEOUT;
    if (Usbd == USBD_STATUS_DEVICE_GONE)
        return STATUS_NO_SUCH_DEVICE;
    return STATUS_UNSUCCESSFUL;
}

/* ---- Queue ---- */

NTSTATUS
OhciCreatePipeQueue(POHCI_CONTROLLER Hc, USHORT Pipe, UCXENDPOINT Endpoint)
{
    WDF_IO_QUEUE_CONFIG config;
    WDF_OBJECT_ATTRIBUTES attributes;
    POHCI_QUEUE_CONTEXT ctx;
    WDFQUEUE queue;
    NTSTATUS status;

    WDF_IO_QUEUE_CONFIG_INIT(&config, WdfIoQueueDispatchSequential);
    config.EvtIoDefault = OhciEvtIoDefault;
    config.EvtIoCanceledOnQueue = OhciEvtIoCanceledOnQueue;

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attributes, OHCI_QUEUE_CONTEXT);
    attributes.ParentObject = Endpoint;

    status = WdfIoQueueCreate(Hc->Device, &config, &attributes, &queue);
    if (!NT_SUCCESS(status))
        return status;

    ctx = OhciQueueContext(queue);
    ctx->Hc = Hc;
    ctx->Pipe = Pipe;
    Hc->Pipes[Pipe].Queue = queue;
    UcxEndpointSetWdfIoQueue(Endpoint, queue);
    return STATUS_SUCCESS;
}

/* ---- Building transfers (Hc->Lock held) ---- */

static VOID
OhciKick(POHCI_CONTROLLER Hc, POHCI_PIPE P, USHORT NewDummy)
{
    ULONG ed = (ULONG)(P - Hc->Pipes);

    P->DummyTd = NewDummy;
    OhciBarrier();
    RkDevWrite32(OhciEd(Hc, ed, OHCI_ED_TAILP), OhciTdPa(Hc, NewDummy));
    OhciBarrier();
    if (P->Type == USB_ENDPOINT_TYPE_CONTROL)
        OhciWrite(Hc, OHCI_COMMAND_STATUS, OHCI_CS_CLF);
    else if (P->Type == USB_ENDPOINT_TYPE_BULK)
        OhciWrite(Hc, OHCI_COMMAND_STATUS, OHCI_CS_BLF);
}

static VOID
OhciFillTd(POHCI_CONTROLLER Hc, ULONG Td, ULONG Dw0, ULONG Pa, ULONG Length, ULONG NextTd)
{
    RkDevWrite32(OhciTd(Hc, Td, OHCI_TD_DW0), Dw0 | OHCI_TD_CC_NOT_ACCESSED);
    RkDevWrite32(OhciTd(Hc, Td, OHCI_TD_CBP), Length ? Pa : 0);
    RkDevWrite32(OhciTd(Hc, Td, OHCI_TD_BE), Length ? Pa + Length - 1 : 0);
    RkDevWrite32(OhciTd(Hc, Td, OHCI_TD_NEXT), OhciTdPa(Hc, NextTd));
    Hc->TdSw[Td].StartPa = Length ? Pa : 0;
    Hc->TdSw[Td].Length = Length;
}

/* SETUP, an optional DATA stage of at most one page, STATUS. */
static NTSTATUS
OhciQueueControl(POHCI_CONTROLLER Hc, POHCI_PIPE P, const UCHAR *Setup, ULONG Length, BOOLEAN In)
{
    USHORT pipe = (USHORT)(P - Hc->Pipes);
    USHORT setupTd = P->DummyTd, dataTd = OHCI_NONE, statusTd, dummy;

    if (Length > OHCI_BOUNCE_SIZE || (Length && P->Bounce == OHCI_NONE))
        return STATUS_INVALID_PARAMETER;

    statusTd = OhciAllocTd(Hc, pipe);
    dummy = OhciAllocTd(Hc, pipe);
    if (Length)
        dataTd = OhciAllocTd(Hc, pipe);
    if (statusTd == OHCI_NONE || dummy == OHCI_NONE || (Length && dataTd == OHCI_NONE)) {
        OhciFreeTd(Hc, statusTd);
        OhciFreeTd(Hc, dummy);
        OhciFreeTd(Hc, dataTd);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    RkDevCopy(OhciSetupVa(Hc, pipe), Setup, OHCI_SETUP_SIZE, FALSE);
    if (Length && !In)
        RkDevCopy(OhciBounceVa(Hc, P->Bounce), P->Buffer, Length, FALSE);

    P->Actual = 0;
    P->Chunk = Length;

    Hc->TdSw[setupTd].Flags = 0;
    OhciFillTd(Hc, setupTd, OHCI_TD_DP_SETUP | OHCI_TD_T_DATA0 | OHCI_TD_DI(0),
               OhciSetupPa(Hc, pipe), OHCI_SETUP_SIZE, Length ? dataTd : statusTd);
    if (Length) {
        Hc->TdSw[dataTd].Flags = TD_SW_DATA;
        OhciFillTd(Hc, dataTd, OHCI_TD_R | (In ? OHCI_TD_DP_IN : OHCI_TD_DP_OUT) |
                   OHCI_TD_T_DATA1 | OHCI_TD_DI(0),
                   OhciBouncePa(Hc, P->Bounce), Length, statusTd);
    }
    Hc->TdSw[statusTd].Flags = TD_SW_LAST;
    OhciFillTd(Hc, statusTd, ((In && Length) ? OHCI_TD_DP_OUT : OHCI_TD_DP_IN) |
               OHCI_TD_T_DATA1 | OHCI_TD_DI(0), 0, 0, dummy);
    Hc->TdSw[dummy].Flags = TD_SW_DUMMY;
    OhciKick(Hc, P, dummy);
    return STATUS_SUCCESS;
}

/* The next chunk of an interrupt or bulk transfer: one TD, one page. */
static NTSTATUS
OhciQueueChunk(POHCI_CONTROLLER Hc, POHCI_PIPE P)
{
    USHORT pipe = (USHORT)(P - Hc->Pipes);
    USHORT td = P->DummyTd, dummy;
    ULONG chunk = min(P->Length - P->Offset, (ULONG)OHCI_BOUNCE_SIZE);

    if (P->Bounce == OHCI_NONE)
        return STATUS_INVALID_PARAMETER;
    dummy = OhciAllocTd(Hc, pipe);
    if (dummy == OHCI_NONE)
        return STATUS_INSUFFICIENT_RESOURCES;

    if (chunk && !P->XferIn)
        RkDevCopy(OhciBounceVa(Hc, P->Bounce), P->Buffer + P->Offset, chunk, FALSE);

    P->Actual = 0;
    P->Chunk = chunk;
    Hc->TdSw[td].Flags = TD_SW_DATA | TD_SW_LAST;
    OhciFillTd(Hc, td, (P->XferIn ? (OHCI_TD_DP_IN | OHCI_TD_R) : OHCI_TD_DP_OUT) |
               OHCI_TD_T_CARRY | OHCI_TD_DI(0),
               OhciBouncePa(Hc, P->Bounce), chunk, dummy);
    Hc->TdSw[dummy].Flags = TD_SW_DUMMY;
    OhciKick(Hc, P, dummy);
    return STATUS_SUCCESS;
}

/* Take every TD between HeadP and TailP back. The ED is skipped or halted. */
VOID
OhciEmptyEd(POHCI_CONTROLLER Hc, POHCI_PIPE P, BOOLEAN ClearHalt, BOOLEAN ClearToggle)
{
    ULONG ed = (ULONG)(P - Hc->Pipes);
    ULONG head = RkDevRead32(OhciEd(Hc, ed, OHCI_ED_HEADP));
    ULONG tail = RkDevRead32(OhciEd(Hc, ed, OHCI_ED_TAILP)) & OHCI_ED_PTR_MASK;
    ULONG cur = head & OHCI_ED_PTR_MASK, keep, guard = 0;

    while (cur != tail && guard++ < OHCI_TD_COUNT) {
        ULONG td = OhciTdFromPa(Hc, cur), next;

        if (td == OHCI_NONE)
            break;
        next = RkDevRead32(OhciTd(Hc, td, OHCI_TD_NEXT)) & OHCI_ED_PTR_MASK;
        OhciFreeTd(Hc, td);
        cur = next;
    }

    keep = head & (OHCI_ED_HEADP_C | OHCI_ED_HEADP_H);
    if (ClearHalt)
        keep &= ~OHCI_ED_HEADP_H;
    if (ClearToggle)
        keep &= ~OHCI_ED_HEADP_C;
    RkDevWrite32(OhciEd(Hc, ed, OHCI_ED_HEADP), tail | keep);
    OhciBarrier();
}

/* ---- Submission ---- */

static VOID
OhciFailUrb(WDFREQUEST Request, PURB Urb, USBD_STATUS Usbd)
{
    if (Urb != NULL)
        Urb->UrbHeader.Status = Usbd;
    WdfRequestComplete(Request, OhciUsbdToNt(Usbd));
}

static VOID
OhciEvtIoDefault(WDFQUEUE Queue, WDFREQUEST Request)
{
    POHCI_QUEUE_CONTEXT ctx = OhciQueueContext(Queue);
    POHCI_CONTROLLER Hc = ctx->Hc;
    WDF_REQUEST_PARAMETERS params;
    POHCI_PIPE P;
    PURB urb;
    PMDL mdl = NULL;
    PVOID buffer = NULL;
    ULONG length = 0, timeout = 0;
    BOOLEAN control = FALSE;
    UCHAR setup[OHCI_SETUP_SIZE] = { 0 };
    NTSTATUS status;

    WDF_REQUEST_PARAMETERS_INIT(&params);
    WdfRequestGetParameters(Request, &params);
    urb = (PURB)params.Parameters.Others.Arg1;
    if (params.Type != WdfRequestTypeDeviceControlInternal || urb == NULL) {
        WdfRequestComplete(Request, STATUS_INVALID_DEVICE_REQUEST);
        return;
    }

    switch (urb->UrbHeader.Function) {
    case URB_FUNCTION_CONTROL_TRANSFER_EX:
        timeout = urb->UrbControlTransferEx.Timeout;
        /* and on as a plain control transfer */
    case URB_FUNCTION_CONTROL_TRANSFER:
        /* The plain and _EX layouts agree up to the setup packet. */
        control = TRUE;
        length = urb->UrbControlTransfer.TransferBufferLength;
        buffer = urb->UrbControlTransfer.TransferBuffer;
        mdl = urb->UrbControlTransfer.TransferBufferMDL;
        RtlCopyMemory(setup, urb->UrbControlTransfer.SetupPacket, OHCI_SETUP_SIZE);
        break;
    case URB_FUNCTION_BULK_OR_INTERRUPT_TRANSFER:
        control = FALSE;
        length = urb->UrbBulkOrInterruptTransfer.TransferBufferLength;
        buffer = urb->UrbBulkOrInterruptTransfer.TransferBuffer;
        mdl = urb->UrbBulkOrInterruptTransfer.TransferBufferMDL;
        break;
    case URB_FUNCTION_ISOCH_TRANSFER:
        OhciFailUrb(Request, urb, USBD_STATUS_NOT_SUPPORTED);
        return;
    default:
        OhciFailUrb(Request, urb, USBD_STATUS_INVALID_URB_FUNCTION);
        return;
    }

    if (length && buffer == NULL) {
        if (mdl == NULL) {
            OhciFailUrb(Request, urb, USBD_STATUS_INVALID_PARAMETER);
            return;
        }
        /* One MDL: the chained-MDL capability is not offered. */
        buffer = MmGetSystemAddressForMdlSafe(mdl, NormalPagePriority | MdlMappingNoExecute);
        if (buffer == NULL) {
            OhciFailUrb(Request, urb, USBD_STATUS_INSUFFICIENT_RESOURCES);
            return;
        }
    }

    WdfSpinLockAcquire(Hc->Lock);
    P = &Hc->Pipes[ctx->Pipe];
    if (!Hc->Started || !P->InUse) {
        WdfSpinLockRelease(Hc->Lock);
        OhciFailUrb(Request, urb, USBD_STATUS_DEVICE_GONE);
        return;
    }
    if (control != (P->Type == USB_ENDPOINT_TYPE_CONTROL) || P->Bounce == OHCI_NONE) {
        WdfSpinLockRelease(Hc->Lock);
        OhciFailUrb(Request, urb, USBD_STATUS_INVALID_PARAMETER);
        return;
    }
    if (!P->Scheduled || P->State != XferIdle) {
        WdfSpinLockRelease(Hc->Lock);
        OhciFailUrb(Request, urb, USBD_STATUS_INVALID_PIPE_HANDLE);
        return;
    }
    if (control && length > OHCI_BOUNCE_SIZE) {
        WdfSpinLockRelease(Hc->Lock);
        OhciFailUrb(Request, urb, USBD_STATUS_INVALID_PARAMETER);
        return;
    }

    status = WdfRequestMarkCancelableEx(Request, OhciEvtRequestCancel);
    if (!NT_SUCCESS(status)) {
        WdfSpinLockRelease(Hc->Lock);
        OhciFailUrb(Request, urb, USBD_STATUS_CANCELED);
        return;
    }

    P->Kind = XferKindUrb;
    P->Request = Request;
    P->Urb = urb;
    P->Cancelable = TRUE;
    P->Buffer = (PUCHAR)buffer;
    P->Length = length;
    P->Offset = 0;
    P->Finished = FALSE;
    P->Result = USBD_STATUS_SUCCESS;
    P->XferIn = control ? ((setup[0] & 0x80) != 0) : P->In;
    P->Deadline = timeout ? KeQueryInterruptTime() + (ULONGLONG)timeout * 10000 : 0;

    status = control ? OhciQueueControl(Hc, P, setup, length, P->XferIn) : OhciQueueChunk(Hc, P);
    if (!NT_SUCCESS(status)) {
        P->Request = NULL;
        P->Cancelable = FALSE;
        P->Deadline = 0;
        WdfSpinLockRelease(Hc->Lock);
        if (WdfRequestUnmarkCancelable(Request) != STATUS_CANCELLED)
            OhciFailUrb(Request, urb, status == STATUS_INSUFFICIENT_RESOURCES ?
                        USBD_STATUS_INSUFFICIENT_RESOURCES : USBD_STATUS_INVALID_PARAMETER);
        /* else the cancel routine finds no transfer and completes it */
        return;
    }
    P->State = XferActive;
    WdfSpinLockRelease(Hc->Lock);
}

/* SET_ADDRESS on the default pipe, still at address 0. Hc->Lock held. */
NTSTATUS
OhciStartSetAddress(POHCI_CONTROLLER Hc, USHORT Pipe, WDFREQUEST Request,
                    PUSBDEVICE_ADDRESS Payload, UCHAR Address)
{
    POHCI_PIPE P = &Hc->Pipes[Pipe];
    UCHAR setup[OHCI_SETUP_SIZE] = { 0x00, USB_REQUEST_SET_ADDRESS, 0, 0, 0, 0, 0, 0 };
    NTSTATUS status;

    if (!P->InUse || !P->Scheduled || P->State != XferIdle)
        return STATUS_DEVICE_BUSY;

    setup[2] = Address;
    P->Kind = XferKindSetAddress;
    P->Request = Request;
    P->Urb = NULL;
    P->Cancelable = FALSE;
    P->Buffer = NULL;
    P->Length = 0;
    P->Offset = 0;
    P->Finished = FALSE;
    P->Result = USBD_STATUS_SUCCESS;
    P->XferIn = FALSE;
    P->NewAddress = Address;
    P->AddressPayload = Payload;
    P->Deadline = KeQueryInterruptTime() + OHCI_SET_ADDRESS_TIMEOUT_MS * 10000ULL;

    status = OhciQueueControl(Hc, P, setup, 0, FALSE);
    if (!NT_SUCCESS(status)) {
        P->Request = NULL;
        P->Deadline = 0;
        return status;
    }
    P->State = XferActive;
    return STATUS_SUCCESS;
}

/* ---- Completion (Hc->Lock held) ---- */

VOID
OhciRetireTd(POHCI_CONTROLLER Hc, ULONG Td, USHORT *Finished, ULONG *FinishedCount)
{
    OHCI_TD_SW sw = Hc->TdSw[Td];
    ULONG dw0, cbp, cc;
    POHCI_PIPE P;

    if (!sw.InUse || (sw.Flags & TD_SW_DUMMY))
        return;     /* not ours to retire: leave it */

    dw0 = RkDevRead32(OhciTd(Hc, Td, OHCI_TD_DW0));
    cbp = RkDevRead32(OhciTd(Hc, Td, OHCI_TD_CBP));
    OhciFreeTd(Hc, Td);
    if (sw.Flags & TD_SW_ORPHAN)
        return;

    P = &Hc->Pipes[sw.Pipe];
    if (!P->InUse)
        return;

    if (sw.Flags & TD_SW_DATA)
        P->Actual = cbp ? cbp - sw.StartPa : sw.Length;

    if (P->State != XferActive)
        return;     /* aborting: the reclaim finishes it */

    cc = OHCI_TD_CC(dw0);
    if (cc != OHCI_CC_NO_ERROR) {
        /*
         * The controller halted the ED. Drop the rest of this transfer
         * (the pipe has no other). A control pipe is ready again at once,
         * since its next SETUP clears a protocol stall; any other waits
         * for EVT_UCX_ENDPOINT_RESET.
         */
        BOOLEAN ctl = P->Type == USB_ENDPOINT_TYPE_CONTROL;

        P->Result = OhciCcToUsbd(cc);
        OhciEmptyEd(Hc, P, ctl, ctl);
    } else if (!(sw.Flags & TD_SW_LAST)) {
        return;
    }

    if (!P->Finished) {
        P->Finished = TRUE;
        Finished[(*FinishedCount)++] = sw.Pipe;
    }
}

/* The transfer, or this chunk of it, is off the ED. */
VOID
OhciFinishPipe(POHCI_CONTROLLER Hc, USHORT Pipe)
{
    POHCI_PIPE P = &Hc->Pipes[Pipe];
    WDFREQUEST request;
    USBD_STATUS usbd;

    P->Finished = FALSE;
    if (P->State != XferActive)
        return;

    usbd = P->Result;
    if (P->Kind == XferKindUrb) {
        ULONG actual = min(P->Actual, P->Chunk);

        if (P->XferIn && actual)
            RkDevCopy(P->Buffer + P->Offset, OhciBounceVa(Hc, P->Bounce), actual, TRUE);
        P->Offset += actual;

        if (USBD_SUCCESS(usbd) && P->Type != USB_ENDPOINT_TYPE_CONTROL &&
            actual == P->Chunk && P->Offset < P->Length) {
            if (NT_SUCCESS(OhciQueueChunk(Hc, P)))
                return;
            usbd = USBD_STATUS_INSUFFICIENT_RESOURCES;
        }

        if (P->Type == USB_ENDPOINT_TYPE_CONTROL)
            P->Urb->UrbControlTransfer.TransferBufferLength = P->Offset;
        else
            P->Urb->UrbBulkOrInterruptTransfer.TransferBufferLength = P->Offset;
    }

    request = P->Request;
    P->Deadline = 0;

    if (P->Kind == XferKindSetAddress) {
        POHCI_USBDEVICE_CONTEXT dev = (POHCI_USBDEVICE_CONTEXT)P->AddressDevice;

        P->State = XferIdle;
        P->Request = NULL;
        if (USBD_SUCCESS(usbd)) {
            OhciWriteEdControl(Hc, P, P->NewAddress);
            P->AddressPayload->Address = P->NewAddress;
            if (dev != NULL)
                dev->Address = P->NewAddress;
            /* The device gets its 2 ms (USB 2.0 9.2.6.3), and some more. */
            Hc->AddressRequest = request;
            WdfTimerStart(Hc->AddressTimer, WDF_REL_TIMEOUT_IN_MS(OHCI_SET_ADDRESS_RECOVERY_MS));
        } else {
            OhciFreeAddress(Hc, P->NewAddress);
            OhciDefer(Hc, request, NULL, STATUS_UNSUCCESSFUL, usbd);
        }
        return;
    }

    if (P->Cancelable) {
        P->Cancelable = FALSE;
        if (WdfRequestUnmarkCancelable(request) == STATUS_CANCELLED) {
            /* The cancel routine is on its way and completes it with this. */
            P->State = XferRetiredAwaitCancel;
            P->AbortStatus = usbd;
            return;
        }
    }
    P->State = XferIdle;
    P->Request = NULL;
    OhciDefer(Hc, request, P->Urb, OhciUsbdToNt(usbd), usbd);
}

VOID
OhciEvtAddressTimer(WDFTIMER Timer)
{
    POHCI_CONTROLLER Hc = OhciFdoContext(WdfTimerGetParentObject(Timer))->Hc;

    WdfSpinLockAcquire(Hc->Lock);
    if (Hc->AddressRequest != NULL) {
        OhciDefer(Hc, Hc->AddressRequest, NULL, STATUS_SUCCESS, USBD_STATUS_SUCCESS);
        Hc->AddressRequest = NULL;
    }
    WdfSpinLockRelease(Hc->Lock);
}

/* ---- Cancel, timeout, abort (Hc->Lock held unless said otherwise) ---- */

VOID
OhciBeginAbort(POHCI_CONTROLLER Hc, POHCI_PIPE P, USBD_STATUS Usbd, NTSTATUS Nt)
{
    ULONG ed = (ULONG)(P - Hc->Pipes);
    ULONG dw0 = RkDevRead32(OhciEd(Hc, ed, OHCI_ED_DW0));

    RkDevWrite32(OhciEd(Hc, ed, OHCI_ED_DW0), dw0 | OHCI_ED_K);
    OhciBarrier();
    P->State = XferAborting;
    P->AbortStatus = Usbd;
    P->AbortNt = Nt;
    P->Deadline = 0;
    P->AbortStamp = OhciRead(Hc, OHCI_FM_NUMBER) & 0xFFFF;
    P->AbortReclaim = TRUE;
    if (!Hc->Started) {
        OhciReclaimAbort(Hc, (USHORT)ed);   /* a stopped controller reads no ED */
        return;
    }
    OhciArmFrameWait(Hc);
}

/* A frame has passed since the skip: the controller is off this ED. */
VOID
OhciReclaimAbort(POHCI_CONTROLLER Hc, USHORT Pipe)
{
    POHCI_PIPE P = &Hc->Pipes[Pipe];
    WDFREQUEST request = P->Request;
    ULONG i, dw0;

    P->AbortReclaim = FALSE;
    if (P->State != XferAborting)
        return;

    OhciEmptyEd(Hc, P, P->Type == USB_ENDPOINT_TYPE_CONTROL, FALSE);
    for (i = 0; i < OHCI_TD_COUNT; i++) {
        if (Hc->TdSw[i].InUse && Hc->TdSw[i].Pipe == Pipe && i != P->DummyTd)
            Hc->TdSw[i].Flags |= TD_SW_ORPHAN;  /* on its way to the done queue */
    }
    if (P->Scheduled) {
        dw0 = RkDevRead32(OhciEd(Hc, Pipe, OHCI_ED_DW0));
        RkDevWrite32(OhciEd(Hc, Pipe, OHCI_ED_DW0), dw0 & ~OHCI_ED_K);
    }

    P->State = XferIdle;
    P->Request = NULL;
    if (P->Kind == XferKindSetAddress) {
        OhciFreeAddress(Hc, P->NewAddress);
        OhciDefer(Hc, request, NULL, P->AbortNt, P->AbortStatus);
        return;
    }
    if (P->Type == USB_ENDPOINT_TYPE_CONTROL)
        P->Urb->UrbControlTransfer.TransferBufferLength = P->Offset;
    else
        P->Urb->UrbBulkOrInterruptTransfer.TransferBufferLength = P->Offset;
    OhciDefer(Hc, request, P->Urb, P->AbortNt, P->AbortStatus);
}

static VOID
OhciEvtRequestCancel(WDFREQUEST Request)
{
    WDFQUEUE queue = WdfRequestGetIoQueue(Request);
    POHCI_QUEUE_CONTEXT ctx = OhciQueueContext(queue);
    POHCI_CONTROLLER Hc = ctx->Hc;
    POHCI_PIPE P;
    WDF_REQUEST_PARAMETERS params;

    WdfSpinLockAcquire(Hc->Lock);
    P = &Hc->Pipes[ctx->Pipe];
    if (!P->InUse || P->Request != Request) {
        /* Its submission failed after marking it: finish it here. */
        WDF_REQUEST_PARAMETERS_INIT(&params);
        WdfRequestGetParameters(Request, &params);
        OhciDefer(Hc, Request, (PURB)params.Parameters.Others.Arg1,
                  STATUS_CANCELLED, USBD_STATUS_CANCELED);
        WdfSpinLockRelease(Hc->Lock);
        return;
    }

    P->Cancelable = FALSE;
    switch (P->State) {
    case XferRetiredAwaitCancel:
        P->State = XferIdle;
        P->Request = NULL;
        OhciDefer(Hc, Request, P->Urb, OhciUsbdToNt(P->AbortStatus), P->AbortStatus);
        break;
    case XferActive:
        OhciBeginAbort(Hc, P, USBD_STATUS_CANCELED, STATUS_CANCELLED);
        break;
    default:
        break;
    }
    WdfSpinLockRelease(Hc->Lock);
}

static VOID
OhciEvtIoCanceledOnQueue(WDFQUEUE Queue, WDFREQUEST Request)
{
    POHCI_CONTROLLER Hc = OhciQueueContext(Queue)->Hc;
    WDF_REQUEST_PARAMETERS params;
    BOOLEAN deferred = FALSE;

    /*
     * Completed from a DPC, not on the thread that cancelled it. A program
     * may have queued any number on one pipe, and they are all cancelled at
     * once: with no room left they are completed here, never dropped.
     */
    WDF_REQUEST_PARAMETERS_INIT(&params);
    WdfRequestGetParameters(Request, &params);
    WdfSpinLockAcquire(Hc->Lock);
    if (Hc->DeferredCount < OHCI_DEFERRED_COUNT - OHCI_DEFERRED_ACTIVE) {
        OhciDefer(Hc, Request, (PURB)params.Parameters.Others.Arg1,
                  STATUS_CANCELLED, USBD_STATUS_CANCELED);
        deferred = TRUE;
    }
    WdfSpinLockRelease(Hc->Lock);
    if (!deferred)
        OhciFailUrb(Request, (PURB)params.Parameters.Others.Arg1, USBD_STATUS_CANCELED);
}

VOID
OhciCheckTimeouts(POHCI_CONTROLLER Hc)
{
    ULONGLONG now = KeQueryInterruptTime();
    ULONG i;

    for (i = OHCI_ED_FIRST_PIPE; i < OHCI_ED_COUNT; i++) {
        POHCI_PIPE P = &Hc->Pipes[i];

        if (!P->InUse || P->State != XferActive || P->Deadline == 0 || now < P->Deadline)
            continue;
        P->Deadline = 0;
        if (P->Cancelable) {
            P->Cancelable = FALSE;
            if (WdfRequestUnmarkCancelable(P->Request) == STATUS_CANCELLED)
                continue;   /* the cancel routine aborts it */
        }
        OhciBeginAbort(Hc, P, USBD_STATUS_TIMEOUT, STATUS_IO_TIMEOUT);
    }
}

/*
 * The controller is stopped and has forgotten what it had retired: end every
 * transfer. A stopped controller reads no ED, so nothing waits for a frame.
 */
VOID
OhciFailAll(POHCI_CONTROLLER Hc)
{
    ULONG i;

    for (i = OHCI_ED_FIRST_PIPE; i < OHCI_ED_COUNT; i++) {
        POHCI_PIPE P = &Hc->Pipes[i];

        if (!P->InUse)
            continue;
        if (P->AbortReclaim) {
            OhciReclaimAbort(Hc, (USHORT)i);
        } else if (P->State == XferActive) {
            if (P->Cancelable) {
                P->Cancelable = FALSE;
                if (WdfRequestUnmarkCancelable(P->Request) == STATUS_CANCELLED)
                    continue;   /* the cancel routine aborts it */
            }
            OhciBeginAbort(Hc, P, USBD_STATUS_DEVICE_GONE, STATUS_NO_SUCH_DEVICE);
        }
    }
    /* Its done queue went with the reset: no orphan comes back on its own. */
    for (i = 0; i < OHCI_TD_COUNT; i++)
        if (Hc->TdSw[i].InUse && (Hc->TdSw[i].Flags & TD_SW_ORPHAN))
            OhciFreeTd(Hc, i);
}
