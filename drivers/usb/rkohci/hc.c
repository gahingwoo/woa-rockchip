/*
 * hc.c - OHCI controller bring-up, the schedule and the interrupt work
 *
 * Start: USB reset, software reset (HcCommandStatus.HCR), HCCA, the list
 * heads, frame interval, then Operational and port power (OHCI 5.1.1).
 * The schedule is one skip-flagged dummy ED at the head of the control
 * list, one at the head of the bulk list and a 63-node tree of dummies for
 * the periodic list, so a head register never changes after start and an
 * ED is always unlinked from a predecessor in memory. An unlinked ED and
 * the TDs of a cancelled transfer are only reused once the frame number
 * has moved on (OHCI 5.2.7.1.2), seen from the SOF interrupt.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "rkohci.h"

/* ---- DMA memory ---- */

NTSTATUS
OhciAllocateDma(POHCI_CONTROLLER Hc)
{
    WDF_DMA_ENABLER_CONFIG dmaConfig;
    PHYSICAL_ADDRESS pa;
    NTSTATUS status;

    if (Hc->CommonBuffer != NULL)
        return STATUS_SUCCESS;

    /* OHCI is a 32-bit bus master: the packet profile keeps it below 4 GiB. */
    WDF_DMA_ENABLER_CONFIG_INIT(&dmaConfig, WdfDmaProfilePacket, OHCI_BOUNCE_SIZE);
    status = WdfDmaEnablerCreate(Hc->Device, &dmaConfig, WDF_NO_OBJECT_ATTRIBUTES,
                                 &Hc->DmaEnabler);
    if (!NT_SUCCESS(status))
        return status;

    status = WdfCommonBufferCreate(Hc->DmaEnabler, OHCI_DMA_BYTES,
                                   WDF_NO_OBJECT_ATTRIBUTES, &Hc->CommonBuffer);
    if (!NT_SUCCESS(status))
        return status;

    Hc->Dma = (PUCHAR)WdfCommonBufferGetAlignedVirtualAddress(Hc->CommonBuffer);
    pa = WdfCommonBufferGetAlignedLogicalAddress(Hc->CommonBuffer);
    if (pa.HighPart != 0 || (pa.LowPart & (PAGE_SIZE - 1)) != 0)
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    Hc->DmaPa = pa.LowPart;
    return STATUS_SUCCESS;
}

/* ---- Pools (callers hold Hc->Lock, except at start) ---- */

USHORT
OhciAllocTd(POHCI_CONTROLLER Hc, USHORT Pipe)
{
    USHORT td;

    if (Hc->TdFreeCount == 0)
        return OHCI_NONE;
    td = Hc->TdFree[--Hc->TdFreeCount];
    Hc->TdSw[td].InUse = TRUE;
    Hc->TdSw[td].Flags = 0;
    Hc->TdSw[td].Pipe = Pipe;
    Hc->TdSw[td].StartPa = 0;
    Hc->TdSw[td].Length = 0;
    RkDevWrite32(OhciTd(Hc, td, OHCI_TD_DW0), 0);
    RkDevWrite32(OhciTd(Hc, td, OHCI_TD_CBP), 0);
    RkDevWrite32(OhciTd(Hc, td, OHCI_TD_NEXT), 0);
    RkDevWrite32(OhciTd(Hc, td, OHCI_TD_BE), 0);
    return td;
}

VOID
OhciFreeTd(POHCI_CONTROLLER Hc, ULONG Td)
{
    if (Td >= OHCI_TD_COUNT || !Hc->TdSw[Td].InUse)
        return;
    Hc->TdSw[Td].InUse = FALSE;
    Hc->TdSw[Td].Flags = 0;
    Hc->TdFree[Hc->TdFreeCount++] = (USHORT)Td;
}

USHORT
OhciAllocPipe(POHCI_CONTROLLER Hc, UCHAR Type, BOOLEAN NeedBounce)
{
    ULONG i, b = OHCI_NONE;
    POHCI_PIPE p;
    USHORT dummy;

    for (i = OHCI_ED_FIRST_PIPE; i < OHCI_ED_COUNT; i++)
        if (!Hc->Pipes[i].InUse)
            break;
    if (i == OHCI_ED_COUNT)
        return OHCI_NONE;

    if (NeedBounce) {
        for (b = 0; b < OHCI_BOUNCE_COUNT; b++)
            if (!Hc->BounceUsed[b])
                break;
        if (b == OHCI_BOUNCE_COUNT)
            return OHCI_NONE;
    }

    dummy = OhciAllocTd(Hc, (USHORT)i);
    if (dummy == OHCI_NONE)
        return OHCI_NONE;
    Hc->TdSw[dummy].Flags = TD_SW_DUMMY;

    p = &Hc->Pipes[i];
    RtlZeroMemory(p, sizeof(*p));
    p->InUse = TRUE;
    p->Type = Type;
    p->DummyTd = dummy;
    p->Bounce = (USHORT)b;
    p->Node = OHCI_NONE;
    p->SwPrev = OHCI_NONE;
    p->SwNext = OHCI_NONE;
    if (b != OHCI_NONE)
        Hc->BounceUsed[b] = TRUE;

    /* Skipped and empty until it is scheduled: HeadP == TailP. */
    RkDevWrite32(OhciEd(Hc, i, OHCI_ED_DW0), OHCI_ED_K);
    RkDevWrite32(OhciEd(Hc, i, OHCI_ED_TAILP), OhciTdPa(Hc, dummy));
    RkDevWrite32(OhciEd(Hc, i, OHCI_ED_HEADP), OhciTdPa(Hc, dummy));
    RkDevWrite32(OhciEd(Hc, i, OHCI_ED_NEXT), 0);
    return (USHORT)i;
}

/* The ED is unlinked and the controller is done with it. */
VOID
OhciReleasePipe(POHCI_CONTROLLER Hc, USHORT Pipe)
{
    POHCI_PIPE p = &Hc->Pipes[Pipe];
    ULONG i;

    /* Any TD still owned by this pipe (the dummy, an orphan) goes back. */
    for (i = 0; i < OHCI_TD_COUNT; i++) {
        if (Hc->TdSw[i].InUse && Hc->TdSw[i].Pipe == Pipe) {
            if (Hc->TdSw[i].Flags & TD_SW_ORPHAN)
                continue;   /* still in the controller's done queue */
            OhciFreeTd(Hc, i);
        }
    }
    if (p->Bounce != OHCI_NONE && p->Bounce < OHCI_BOUNCE_COUNT)
        Hc->BounceUsed[p->Bounce] = FALSE;
    RtlZeroMemory(p, sizeof(*p));
}

VOID
OhciWriteEdControl(POHCI_CONTROLLER Hc, POHCI_PIPE P, UCHAR Address)
{
    ULONG ed = (ULONG)(P - Hc->Pipes);
    ULONG dw0 = OHCI_ED_FA(Address) | OHCI_ED_EN(P->EndpointNumber) |
                OHCI_ED_MPS(P->MaxPacket);
    ULONG old = RkDevRead32(OhciEd(Hc, ed, OHCI_ED_DW0));

    if (P->Type != USB_ENDPOINT_TYPE_CONTROL)
        dw0 |= P->In ? OHCI_ED_D_IN : OHCI_ED_D_OUT;
    if (P->LowSpeed)
        dw0 |= OHCI_ED_S;
    dw0 |= old & OHCI_ED_K;
    RkDevWrite32(OhciEd(Hc, ed, OHCI_ED_DW0), dw0);
}

/* ---- Schedule (callers hold Hc->Lock) ---- */

static ULONG
OhciNodeIndex(ULONG Interval, ULONG Branch)
{
    return Interval - 1 + Branch;
}

static VOID
OhciLinkAfter(POHCI_CONTROLLER Hc, USHORT Head, USHORT Pipe)
{
    POHCI_PIPE p = &Hc->Pipes[Pipe];
    USHORT next;

    /* Software list: the head's successor among this list's pipes. */
    next = OHCI_NONE;
    {
        ULONG i;
        for (i = OHCI_ED_FIRST_PIPE; i < OHCI_ED_COUNT; i++) {
            if (Hc->Pipes[i].InUse && Hc->Pipes[i].Scheduled && Hc->Pipes[i].SwPrev == Head) {
                next = (USHORT)i;
                break;
            }
        }
    }

    RkDevWrite32(OhciEd(Hc, Pipe, OHCI_ED_NEXT), RkDevRead32(OhciEd(Hc, Head, OHCI_ED_NEXT)));
    OhciBarrier();
    RkDevWrite32(OhciEd(Hc, Head, OHCI_ED_NEXT), OhciEdPa(Hc, Pipe));
    OhciBarrier();

    p->SwPrev = Head;
    p->SwNext = next;
    if (next != OHCI_NONE)
        Hc->Pipes[next].SwPrev = Pipe;
}

VOID
OhciSchedulePipe(POHCI_CONTROLLER Hc, USHORT Pipe, ULONG Interval)
{
    POHCI_PIPE p = &Hc->Pipes[Pipe];
    ULONG dw0;

    if (p->Scheduled)
        return;

    /* Rescheduled before its unlink frame passed: take it back as it is. */
    p->EdReclaim = FALSE;

    switch (p->Type) {
    case USB_ENDPOINT_TYPE_CONTROL:
        p->List = OHCI_LIST_CONTROL;
        OhciLinkAfter(Hc, OHCI_ED_CONTROL_HEAD, Pipe);
        break;
    case USB_ENDPOINT_TYPE_BULK:
        p->List = OHCI_LIST_BULK;
        OhciLinkAfter(Hc, OHCI_ED_BULK_HEAD, Pipe);
        break;
    case USB_ENDPOINT_TYPE_INTERRUPT: {
        ULONG i, best = 0, iv = 32;

        /* The largest power of two not above bInterval (ms), 1 to 32. */
        while (iv > 1 && iv > Interval)
            iv >>= 1;
        for (i = 1; i < iv; i++)
            if (Hc->NodeLoad[OhciNodeIndex(iv, i)] < Hc->NodeLoad[OhciNodeIndex(iv, best)])
                best = i;
        p->List = OHCI_LIST_PERIODIC;
        p->Node = (USHORT)OhciNodeIndex(iv, best);
        Hc->NodeLoad[p->Node]++;
        OhciLinkAfter(Hc, p->Node, Pipe);
        break;
    }
    default:
        return;     /* isochronous: never scheduled in this version */
    }

    p->Scheduled = TRUE;
    dw0 = RkDevRead32(OhciEd(Hc, Pipe, OHCI_ED_DW0));
    RkDevWrite32(OhciEd(Hc, Pipe, OHCI_ED_DW0), dw0 & ~OHCI_ED_K);
}

VOID
OhciDeschedulePipe(POHCI_CONTROLLER Hc, USHORT Pipe)
{
    POHCI_PIPE p = &Hc->Pipes[Pipe];
    ULONG dw0;

    if (!p->Scheduled)
        return;

    dw0 = RkDevRead32(OhciEd(Hc, Pipe, OHCI_ED_DW0));
    RkDevWrite32(OhciEd(Hc, Pipe, OHCI_ED_DW0), dw0 | OHCI_ED_K);

    /*
     * Unlink from the predecessor. This ED keeps its own NextED, so a
     * controller that is on it now still walks on to valid EDs.
     */
    RkDevWrite32(OhciEd(Hc, p->SwPrev, OHCI_ED_NEXT), RkDevRead32(OhciEd(Hc, Pipe, OHCI_ED_NEXT)));
    OhciBarrier();
    if (p->SwNext != OHCI_NONE)
        Hc->Pipes[p->SwNext].SwPrev = p->SwPrev;
    if (p->SwPrev >= OHCI_ED_FIRST_PIPE)
        Hc->Pipes[p->SwPrev].SwNext = p->SwNext;

    if (p->List == OHCI_LIST_PERIODIC && p->Node != OHCI_NONE && Hc->NodeLoad[p->Node])
        Hc->NodeLoad[p->Node]--;
    p->Scheduled = FALSE;
    p->SwPrev = OHCI_NONE;
    p->SwNext = OHCI_NONE;
    p->Node = OHCI_NONE;
    p->List = OHCI_LIST_NONE;
    /* A stopped controller reads no ED: nothing to wait for then. */
    p->EdReclaim = Hc->Started;
    p->EdStamp = OhciRead(Hc, OHCI_FM_NUMBER) & 0xFFFF;
    OhciArmFrameWait(Hc);
}

/* Ask for SOF interrupts until the waits are over. */
VOID
OhciArmFrameWait(POHCI_CONTROLLER Hc)
{
    if (!Hc->Started || Hc->Storm)
        return;
    OhciWrite(Hc, OHCI_INTERRUPT_STATUS, OHCI_INT_SF);
    OhciWrite(Hc, OHCI_INTERRUPT_ENABLE, OHCI_INT_SF);
}

/* ---- Addresses ---- */

UCHAR
OhciAllocAddress(POHCI_CONTROLLER Hc)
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
OhciFreeAddress(POHCI_CONTROLLER Hc, UCHAR Address)
{
    if (Address > 0 && Address < 128)
        Hc->AddressMap[Address / 32] &= ~(1u << (Address % 32));
}

/* ---- Deferred completion ---- */

/* Hc->Lock held. Completed by OhciEvtCompletionDpc, never on the caller's thread. */
VOID
OhciDefer(POHCI_CONTROLLER Hc, WDFREQUEST Request, PURB Urb, NTSTATUS Status, USBD_STATUS UsbdStatus)
{
    OHCI_DEFERRED *d;

    /*
     * A transfer in flight has one entry, and there are fewer of them than
     * entries. Requests cancelled in a queue can be any number, and leave
     * room for these (OhciEvtIoCanceledOnQueue).
     */
    NT_ASSERT(Hc->DeferredCount < OHCI_DEFERRED_COUNT);
    if (Hc->DeferredCount >= OHCI_DEFERRED_COUNT)
        return;
    d = &Hc->Deferred[Hc->DeferredCount++];
    d->Request = Request;
    d->Urb = Urb;
    d->Status = Status;
    d->UsbdStatus = UsbdStatus;
    WdfDpcEnqueue(Hc->CompletionDpc);
}

VOID
OhciEvtCompletionDpc(WDFDPC Dpc)
{
    POHCI_CONTROLLER Hc = OhciFdoContext(WdfDpcGetParentObject(Dpc))->Hc;
    OHCI_DEFERRED local[OHCI_DEFERRED_COUNT];
    ULONG n, i;

    WdfSpinLockAcquire(Hc->Lock);
    n = Hc->DeferredCount;
    RtlCopyMemory(local, Hc->Deferred, n * sizeof(local[0]));
    Hc->DeferredCount = 0;
    WdfSpinLockRelease(Hc->Lock);

    for (i = 0; i < n; i++) {
        if (local[i].Urb != NULL)
            local[i].Urb->UrbHeader.Status = local[i].UsbdStatus;
        WdfRequestComplete(local[i].Request, local[i].Status);
    }
}

/* ---- Start and stop (PASSIVE_LEVEL, D0 entry and exit) ---- */

static VOID
OhciBuildSkeleton(POHCI_CONTROLLER Hc)
{
    ULONG i, iv, b;

    RkDevZero(Hc->Dma, OHCI_OFF_BOUNCE);

    for (iv = 1; iv <= 32; iv <<= 1) {
        for (b = 0; b < iv; b++) {
            ULONG n = OhciNodeIndex(iv, b);
            ULONG next = iv == 1 ? 0 : OhciEdPa(Hc, OhciNodeIndex(iv / 2, b % (iv / 2)));

            RkDevWrite32(OhciEd(Hc, n, OHCI_ED_DW0), OHCI_ED_K);
            RkDevWrite32(OhciEd(Hc, n, OHCI_ED_NEXT), next);
        }
    }
    for (i = 0; i < OHCI_NUM_INTERRUPTS; i++)
        RkDevWrite32((volatile ULONG *)(Hc->Dma + OHCI_HCCA_INTERRUPT(i)),
                     OhciEdPa(Hc, OhciNodeIndex(32, i)));

    RkDevWrite32(OhciEd(Hc, OHCI_ED_CONTROL_HEAD, OHCI_ED_DW0), OHCI_ED_K);
    RkDevWrite32(OhciEd(Hc, OHCI_ED_BULK_HEAD, OHCI_ED_DW0), OHCI_ED_K);

    RtlZeroMemory(Hc->Pipes, sizeof(Hc->Pipes));
    RtlZeroMemory(Hc->TdSw, sizeof(Hc->TdSw));
    RtlZeroMemory(Hc->BounceUsed, sizeof(Hc->BounceUsed));
    RtlZeroMemory(Hc->NodeLoad, sizeof(Hc->NodeLoad));
    RtlZeroMemory(Hc->AddressMap, sizeof(Hc->AddressMap));
    Hc->TdFreeCount = 0;
    for (i = OHCI_TD_COUNT; i > 0; i--)
        Hc->TdFree[Hc->TdFreeCount++] = (USHORT)(i - 1);
    OhciBarrier();
}

static VOID
OhciSleepMs(ULONG Ms)
{
    LARGE_INTEGER t;

    t.QuadPart = -10000LL * Ms;
    KeDelayExecutionThread(KernelMode, FALSE, &t);
}

NTSTATUS
OhciStart(POHCI_CONTROLLER Hc)
{
    ULONG ctrl, fi, i, rha;

    /*
     * The skeleton and the pools are built once: across a D3 and back the
     * memory is kept along with UCX's devices (D0 exit takes the controller
     * down, not the schedule).
     */
    if (!Hc->SkeletonBuilt) {
        OhciBuildSkeleton(Hc);
        Hc->SkeletonBuilt = TRUE;
    }

    if ((OhciRead(Hc, OHCI_REVISION) & 0xFF) != 0x10)
        return STATUS_DEVICE_CONFIGURATION_ERROR;

    /*
     * Firmware or a previous owner may have it running, or (UEFI OhciDxe)
     * leave UsbReset with PLE, CLE and BLE still set (HcControl 0x37): a
     * USB reset with every list off, every interrupt off and acked.
     */
    ctrl = OhciRead(Hc, OHCI_CONTROL);
    OhciWrite(Hc, OHCI_INTERRUPT_DISABLE, 0xFFFFFFFF);
    OhciWrite(Hc, OHCI_INTERRUPT_STATUS, 0xFFFFFFFF);
    OhciWrite(Hc, OHCI_CONTROL, (ctrl & OHCI_CTRL_RWC) | OHCI_CTRL_HCFS_RESET);
    if ((ctrl & OHCI_CTRL_HCFS_MASK) != OHCI_CTRL_HCFS_RESET)
        OhciSleepMs(50);
    Hc->Storm = FALSE;
    Hc->IsrWindowCount = 0;
    OhciStage(Hc, OHCI_STAGE_USB_RESET);

    fi = OhciRead(Hc, OHCI_FM_INTERVAL) & OHCI_FI_MASK;
    if (fi == 0)
        fi = OHCI_FI_DEFAULT;
    Hc->FmInterval = fi;

    OhciWrite(Hc, OHCI_COMMAND_STATUS, OHCI_CS_HCR);
    for (i = 0; i < 100; i++) {
        if (!(OhciRead(Hc, OHCI_COMMAND_STATUS) & OHCI_CS_HCR))
            break;
        KeStallExecutionProcessor(1);
    }
    if (i == 100)
        return STATUS_IO_TIMEOUT;
    OhciMark(Hc, OHCI_STAGE_HCR_DONE);

    /* The controller is in UsbSuspend now and must go Operational within 2 ms. */
    OhciWrite(Hc, OHCI_HCCA, Hc->DmaPa + OHCI_OFF_HCCA);
    OhciWrite(Hc, OHCI_CONTROL_HEAD_ED, OhciEdPa(Hc, OHCI_ED_CONTROL_HEAD));
    OhciWrite(Hc, OHCI_BULK_HEAD_ED, OhciEdPa(Hc, OHCI_ED_BULK_HEAD));
    OhciWrite(Hc, OHCI_CONTROL_CURRENT_ED, 0);
    OhciWrite(Hc, OHCI_BULK_CURRENT_ED, 0);
    OhciWrite(Hc, OHCI_FM_INTERVAL, (OHCI_FSMPS(fi) << 16) | fi |
              ((OhciRead(Hc, OHCI_FM_INTERVAL) & OHCI_FIT) ^ OHCI_FIT));
    OhciWrite(Hc, OHCI_PERIODIC_START, fi * 9 / 10);
    OhciWrite(Hc, OHCI_LS_THRESHOLD, OHCI_LS_THRESHOLD_VALUE);
    OhciWrite(Hc, OHCI_INTERRUPT_STATUS, 0xFFFFFFFF);
    OhciMark(Hc, OHCI_STAGE_REGS_SET);
    Hc->FrameHigh = 0;
    Hc->RhscMasked = FALSE;
    Hc->Started = TRUE;
    /*
     * SF too: waits left from before a stop finish, then it turns itself off.
     * MIE stays off: SF comes within 1 ms, and until IoConnectInterruptEx has
     * returned KMDF answers an interrupt without calling the ISR. Taken by the
     * CPU that is connecting it, the level line then never lets that CPU go
     * (bugcheck 0x133). OhciInterruptsOn sets MIE.
     */
    OhciWrite(Hc, OHCI_INTERRUPT_ENABLE, OHCI_INT_WDH | OHCI_INT_UE |
              OHCI_INT_FNO | OHCI_INT_RHSC | OHCI_INT_SO | OHCI_INT_SF);
    OhciMark(Hc, OHCI_STAGE_INT_ENABLED);
    OhciWrite(Hc, OHCI_CONTROL, (ctrl & OHCI_CTRL_RWC) | OHCI_CTRL_CBSR_4_1 |
              OHCI_CTRL_PLE | OHCI_CTRL_CLE | OHCI_CTRL_BLE | OHCI_CTRL_HCFS_OPER);
    (VOID)OhciRead(Hc, OHCI_CONTROL);
    OhciStage(Hc, OHCI_STAGE_OPERATIONAL);

    /* Some controllers take the frame interval only once operational. */
    if ((OhciRead(Hc, OHCI_FM_INTERVAL) & OHCI_FI_MASK) != fi)
        OhciWrite(Hc, OHCI_FM_INTERVAL, (OHCI_FSMPS(fi) << 16) | fi);

    /* Root hub power. */
    rha = OhciRead(Hc, OHCI_RH_DESCRIPTOR_A);
    Hc->RhDescA = rha;
    Hc->NumPorts = rha & OHCI_RHA_NDP_MASK;
    if (Hc->NumPorts > OHCI_MAX_PORTS)
        Hc->NumPorts = OHCI_MAX_PORTS;
    if (!(rha & OHCI_RHA_NPS)) {
        OhciWrite(Hc, OHCI_RH_STATUS, OHCI_RHS_LPSC);
        if (rha & OHCI_RHA_PSM)
            for (i = 1; i <= Hc->NumPorts; i++)
                OhciWrite(Hc, OHCI_RH_PORT_STATUS(i), OHCI_PS_PPS);
        OhciSleepMs(max(2 * OHCI_RHA_POTPGT(rha), 20u));
    }
    return STATUS_SUCCESS;
}

/* MIE on, if the interrupt is connected. The caller holds the interrupt lock. */
VOID
OhciInterruptsOn(POHCI_CONTROLLER Hc)
{
    if (Hc->IrqConnected && Hc->Started && !Hc->Storm)
        OhciWrite(Hc, OHCI_INTERRUPT_ENABLE, OHCI_INT_MIE);
}

VOID
OhciStop(POHCI_CONTROLLER Hc)
{
    ULONG ctrl;

    if (Hc->Regs == NULL)
        return;
    WdfInterruptAcquireLock(Hc->Interrupt);
    Hc->Started = FALSE;
    OhciWrite(Hc, OHCI_INTERRUPT_DISABLE, 0xFFFFFFFF);
    WdfInterruptReleaseLock(Hc->Interrupt);
    ctrl = OhciRead(Hc, OHCI_CONTROL);
    OhciWrite(Hc, OHCI_CONTROL, (ctrl & OHCI_CTRL_RWC) | OHCI_CTRL_HCFS_RESET);
    OhciWrite(Hc, OHCI_INTERRUPT_STATUS, 0xFFFFFFFF);
}

/*
 * 32-bit frame number from the 16-bit HcFmNumber and the high part kept up
 * by the FrameNumberOverflow interrupt (raised when bit 15 changes).
 */
ULONG
OhciFrameNumber(POHCI_CONTROLLER Hc)
{
    ULONG fm = OhciRead(Hc, OHCI_FM_NUMBER) & 0xFFFF;
    ULONG hi = Hc->FrameHigh;

    return ((fm & 0x7FFF) | hi) + ((fm ^ hi) & 0x8000);
}

/* ---- Interrupt work, from the interrupt DPC ---- */

static VOID
OhciProcessDoneQueue(POHCI_CONTROLLER Hc, USHORT *Finished, ULONG *FinishedCount)
{
    ULONG pa, td, guard = 0;

    OhciBarrier();
    pa = RkDevRead32((volatile ULONG *)(Hc->Dma + OHCI_HCCA_DONE_HEAD)) & OHCI_ED_PTR_MASK;
    RkDevWrite32((volatile ULONG *)(Hc->Dma + OHCI_HCCA_DONE_HEAD), 0);

    while (pa != 0 && guard++ < OHCI_TD_COUNT) {
        ULONG next;

        td = OhciTdFromPa(Hc, pa);
        if (td == OHCI_NONE)
            break;      /* not ours: the list is corrupt, stop walking it */
        next = RkDevRead32(OhciTd(Hc, td, OHCI_TD_NEXT)) & OHCI_ED_PTR_MASK;
        OhciRetireTd(Hc, td, Finished, FinishedCount);
        pa = next;
    }
}

static BOOLEAN
OhciProcessFrameWaits(POHCI_CONTROLLER Hc)
{
    ULONG now = OhciRead(Hc, OHCI_FM_NUMBER) & 0xFFFF;
    BOOLEAN pending = FALSE;
    ULONG i;

    for (i = OHCI_ED_FIRST_PIPE; i < OHCI_ED_COUNT; i++) {
        POHCI_PIPE p = &Hc->Pipes[i];

        if (!p->InUse)
            continue;
        if (p->AbortReclaim) {
            if (((now - p->AbortStamp) & 0xFFFF) >= 1)
                OhciReclaimAbort(Hc, (USHORT)i);
            else
                pending = TRUE;
        }
        if (p->EdReclaim) {
            if (((now - p->EdStamp) & 0xFFFF) >= 1)
                p->EdReclaim = FALSE;
            else
                pending = TRUE;
        }
        if (p->FreeAfterReclaim && !p->Scheduled && !p->EdReclaim &&
            !p->AbortReclaim && p->State == XferIdle)
            OhciReleasePipe(Hc, (USHORT)i);
    }
    return pending;
}

VOID
OhciInterruptDpcWork(POHCI_CONTROLLER Hc)
{
    USHORT finished[OHCI_ED_COUNT];
    ULONG nFinished = 0, status, i;
    BOOLEAN portChanged = FALSE, needReset = FALSE;

    if (Hc->DpcCount++ == 0)
        OhciMark(Hc, OHCI_STAGE_FIRST_DPC);
    WdfSpinLockAcquire(Hc->Lock);
    if (!Hc->Started) {
        WdfSpinLockRelease(Hc->Lock);
        return;
    }

    status = OhciRead(Hc, OHCI_INTERRUPT_STATUS);
    if (status == 0xFFFFFFFF) {
        WdfSpinLockRelease(Hc->Lock);
        return;
    }

    if (status & OHCI_INT_WDH) {
        OhciProcessDoneQueue(Hc, finished, &nFinished);
        OhciWrite(Hc, OHCI_INTERRUPT_STATUS, OHCI_INT_WDH);
    }
    for (i = 0; i < nFinished; i++)
        OhciFinishPipe(Hc, finished[i]);

    if (status & OHCI_INT_FNO) {
        ULONG fm = RkDevRead32((volatile ULONG *)(Hc->Dma + OHCI_HCCA_FRAME_NUMBER)) & 0xFFFF;
        Hc->FrameHigh += 0x10000 - ((fm ^ Hc->FrameHigh) & 0x8000);
        OhciWrite(Hc, OHCI_INTERRUPT_STATUS, OHCI_INT_FNO);
    }

    if (status & OHCI_INT_SF) {
        OhciWrite(Hc, OHCI_INTERRUPT_STATUS, OHCI_INT_SF);
        if (!OhciProcessFrameWaits(Hc))
            OhciWrite(Hc, OHCI_INTERRUPT_DISABLE, OHCI_INT_SF);
    }

    if (status & OHCI_INT_RHSC) {
        /*
         * The port change bits stay set until the hub driver clears them;
         * RHSC stays off until then (roothub.c turns it back on), or it
         * fires again at once.
         */
        OhciWrite(Hc, OHCI_INTERRUPT_STATUS, OHCI_INT_RHSC);
        OhciWrite(Hc, OHCI_INTERRUPT_DISABLE, OHCI_INT_RHSC);
        Hc->RhscMasked = TRUE;
        portChanged = TRUE;
        (VOID)OhciRootHubNewChanges(Hc);
        OhciHist(Hc, OHCI_HIST_RHSC, 0, OhciRead(Hc, OHCI_RH_PORT_STATUS(1)));
        if (Hc->Stage < OHCI_STAGE_RHSC)
            OhciMark(Hc, OHCI_STAGE_RHSC);
    }

    if (status & OHCI_INT_SO)
        OhciWrite(Hc, OHCI_INTERRUPT_STATUS, OHCI_INT_SO);
    if (status & OHCI_INT_RD)
        OhciWrite(Hc, OHCI_INTERRUPT_STATUS, OHCI_INT_RD);
    if (status & OHCI_INT_UE) {
        OhciWrite(Hc, OHCI_INTERRUPT_STATUS, OHCI_INT_UE);
        needReset = TRUE;
    }

    /* The ISR masked MIE; every source above has been handled. */
    WdfInterruptAcquireLock(Hc->Interrupt);
    OhciInterruptsOn(Hc);
    WdfInterruptReleaseLock(Hc->Interrupt);
    WdfSpinLockRelease(Hc->Lock);

    if (portChanged && Hc->RootHub != NULL) {
        Hc->PortNotifies++;
        UcxRootHubPortChanged(Hc->RootHub);
    }
    if (needReset)
        UcxControllerNeedsReset(Hc->Ucx);
}

/* Every 100 ms: transfer timeouts, the RHSC mask and missed port changes. */
VOID
OhciEvtWatchdog(WDFTIMER Timer)
{
    POHCI_CONTROLLER Hc = OhciFdoContext(WdfTimerGetParentObject(Timer))->Hc;
    BOOLEAN notify = FALSE;

    WdfSpinLockAcquire(Hc->Lock);
    if (Hc->Started) {
        OhciCheckTimeouts(Hc);
        if (!Hc->Storm && OhciRootHubNewChanges(Hc)) {
            notify = TRUE;
            OhciHist(Hc, OHCI_HIST_POLL_NOTIFY, 0, OhciRead(Hc, OHCI_RH_PORT_STATUS(1)));
        }
        OhciRootHubRecheckRhsc(Hc);
    }
    WdfSpinLockRelease(Hc->Lock);

    if (notify && Hc->RootHub != NULL) {
        Hc->PortNotifies++;
        UcxRootHubPortChanged(Hc->RootHub);
    }

    if (Hc->CfgDiagRegistry && ++Hc->ReportTicks >= 10) {
        Hc->ReportTicks = 0;
        WdfWorkItemEnqueue(Hc->ReportWork);
    }
}
