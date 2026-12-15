/*
 * w2.c - milestone W2 on Windows, first half: the INTx interrupt and the
 * RX rings. The ISR claims the line only when one of the chip's sources
 * is pending, masks HIMR (the line is level-triggered and would storm
 * otherwise) and queues the DPC; the DPC clears HISR, walks RPQ and RXQ,
 * gives the BDs back and unmasks (rtw89_pci_interrupt_handler,
 * rtw89_pci_interrupt_threadfn, rtw89_pci_napi_poll).
 *
 * The check at D0 entry: the firmware answers an H2C that asks for a done
 * ACK with a C2H in RXQ, so a done ACK in the registry proves RX DMA into
 * the common buffers, the interrupt and the DPC, without the radio.
 * Beacons from a channel scan need BB/RF init, channel setting and RF
 * calibration first: not ported yet (W2State says so).
 *
 * The interrupt object exists only with StopAfter W2 or later, so the
 * probe and W1 never connect the line.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "rtw8852be.h"

static EVT_WDF_INTERRUPT_ISR RtwEvtIsr;
static EVT_WDF_INTERRUPT_DPC RtwEvtDpc;
static EVT_WDF_INTERRUPT_ENABLE RtwEvtIntEnable;
static EVT_WDF_INTERRUPT_DISABLE RtwEvtIntDisable;

#pragma alloc_text(PAGE, RtwW2CreateInterrupt)
#pragma alloc_text(PAGE, RtwW2Run)

/* --------------------------------------------------------- interrupt */

static BOOLEAN
RtwEvtIsr(_In_ WDFINTERRUPT Interrupt, _In_ ULONG MessageId)
{
    PRTW_DEVICE_CONTEXT ctx = RtwGetContext(WdfInterruptGetDevice(Interrupt));

    UNREFERENCED_PARAMETER(MessageId);
    if (!ctx->Core.powered) {
        return FALSE;
    }
    if (!rtw_pci_isr(&ctx->Core)) {
        return FALSE;
    }
    WdfInterruptQueueDpcForIsr(Interrupt);
    return TRUE;
}

/* RX buffers (DISPATCH_LEVEL): count, parse C2H, collect beacons */
static void
RtwOnRx(void *c, u32 ch, const u8 *buf, u32 size)
{
    PRTW_DEVICE_CONTEXT ctx = (PRTW_DEVICE_CONTEXT)c;
    PRTW_W2_STATS w = &ctx->W2;
    rtw_rx_pkt p;
    rtw_c2h h;
    rtw_bss b;

    if (ch != RTW89_RXCH_RXQ) {
        return;     /* RPQ: TX release reports, none expected before TX */
    }
    if (rtw_rx_parse(buf, size, &p) != RTW_OK) {
        w->RxBad++;
        return;
    }
    switch (p.pkt_type) {
    case RTW89_CORE_RX_TYPE_C2H:
        if (rtw_c2h_parse(p.data, p.len, &h) == RTW_OK) {
            w->C2h++;
            w->LastC2h = h;
            if (h.is_done_ack) {
                w->C2hDoneAck++;
            }
        }
        break;
    case RTW89_CORE_RX_TYPE_WIFI:
        w->RxWifi++;
        if (!p.crc32_err && rtw_beacon_parse(p.data, p.len, w->Channel, &b) == RTW_OK) {
            rtw_bss_list_add(&w->Bss, &b, -128);
        }
        break;
    case RTW89_CORE_RX_TYPE_PPDU_STAT:
        w->RxPpdu++;
        break;
    default:
        w->RxOther++;
        break;
    }
}

static VOID
RtwEvtDpc(_In_ WDFINTERRUPT Interrupt, _In_ WDFOBJECT Device)
{
    PRTW_DEVICE_CONTEXT ctx = RtwGetContext((WDFDEVICE)Device);

    /*
     * Under the interrupt lock: the service routine ends by unmasking, which
     * must not race EvtInterruptDisable. RX volume before W3 is small.
     */
    WdfInterruptAcquireLock(Interrupt);
    (VOID)rtw_pci_service(&ctx->Core, RtwOnRx, ctx, 256);
    WdfInterruptReleaseLock(Interrupt);
}

static NTSTATUS
RtwEvtIntEnable(_In_ WDFINTERRUPT Interrupt, _In_ WDFDEVICE Device)
{
    PRTW_DEVICE_CONTEXT ctx = RtwGetContext(Device);

    UNREFERENCED_PARAMETER(Interrupt);
    if (ctx->Core.powered) {
        rtw_pci_enable_intr(&ctx->Core);
    }
    return STATUS_SUCCESS;
}

static NTSTATUS
RtwEvtIntDisable(_In_ WDFINTERRUPT Interrupt, _In_ WDFDEVICE Device)
{
    PRTW_DEVICE_CONTEXT ctx = RtwGetContext(Device);

    UNREFERENCED_PARAMETER(Interrupt);
    if (ctx->Core.powered) {
        rtw_pci_disable_intr(&ctx->Core);
    }
    return STATUS_SUCCESS;
}

NTSTATUS
RtwW2CreateInterrupt(_In_ PRTW_DEVICE_CONTEXT Ctx)
{
    WDF_INTERRUPT_CONFIG cfg;
    NTSTATUS status;

    PAGED_CODE();

    WDF_INTERRUPT_CONFIG_INIT(&cfg, RtwEvtIsr, RtwEvtDpc);
    cfg.EvtInterruptEnable = RtwEvtIntEnable;
    cfg.EvtInterruptDisable = RtwEvtIntDisable;
    status = WdfInterruptCreate(Ctx->Device, &cfg, WDF_NO_OBJECT_ATTRIBUTES, &Ctx->Interrupt);
    if (!NT_SUCCESS(status)) {
        Ctx->Interrupt = NULL;
    }
    return status;
}

/* --------------------------------------------------------------- W2 */

static VOID
RecordW2(_In_ PRTW_DEVICE_CONTEXT Ctx)
{
    const rtw_irq_stats *q = &Ctx->Core.irq;
    PRTW_W2_STATS w = &Ctx->W2;

    RtwRegString(Ctx, L"W2Irq", L"claimed %u, passed on %u, DPCs %u, RXQ %u, RPQ %u, RDU %u, halt C2H %u, "
                                L"TX/RX DMA stuck %u/%u, last HISR00 %08X HISR10 %08X HISR0 %08X",
                 q->isr_ours, q->isr_not_ours, q->dpc, q->rxq_pkts, q->rpq_pkts, q->rdu, q->halt_c2h,
                 q->txdma_stuck, q->rxdma_stuck, q->last_isr0, q->last_isr10, q->last_hisr0);
    RtwRegULong(Ctx, L"IsrClaimed", q->isr_ours);
    RtwRegULong(Ctx, L"RxqPackets", q->rxq_pkts);
    RtwRegULong(Ctx, L"C2hCount", w->C2h);
    RtwRegULong(Ctx, L"C2hDoneAck", w->C2hDoneAck);
    RtwRegString(Ctx, L"LastC2h", L"cat %u class %u func %u len %u; for H2C class %u func %u seq %u return %u",
                 w->LastC2h.cat, w->LastC2h.cls, w->LastC2h.func, w->LastC2h.len, w->LastC2h.h2c_cls,
                 w->LastC2h.h2c_func, w->LastC2h.h2c_seq, w->LastC2h.h2c_return);
    RtwRegString(Ctx, L"W2Rx", L"wifi %u, PPDU status %u, other %u, unparsable %u, BSS %u (dropped %u)", w->RxWifi,
                 w->RxPpdu, w->RxOther, w->RxBad, w->Bss.count, w->Bss.dropped);
}

/* at PASSIVE_LEVEL, after the interrupt is connected and enabled */
VOID
RtwW2Run(_In_ PRTW_DEVICE_CONTEXT Ctx)
{
    static const u8 ofld_cfg[8] = { 0x09, 0x00, 0x00, 0x00, 0x5e, 0x00, 0x00, 0x00 };
    LARGE_INTEGER t;
    ULONG before, i;
    int ret;

    PAGED_CODE();

    if (Ctx->Stage < RTW_STAGE_W2) {
        return;
    }
    if (Ctx->Interrupt == NULL || !Ctx->Core.powered || !Ctx->Core.fw_ready) {
        RtwRegString(Ctx, L"W2State", L"skipped: %s", Ctx->Interrupt == NULL ? L"no interrupt object"
                                                                            : L"W1 did not finish");
        return;
    }
    RtwRegString(Ctx, L"W2State", L"running");

    /*
     * MAC init's OFLD_CFG already asked for a done ACK; it is serviced as
     * soon as the interrupt is enabled. Send one more and wait for its ACK.
     */
    t.QuadPart = -10 * 1000 * 50;       /* 50 ms */
    (VOID)KeDelayExecutionThread(KernelMode, FALSE, &t);
    before = Ctx->W2.C2hDoneAck;
    ret = rtw_fw_h2c(&Ctx->Core, RTW_H2C_CAT_MAC, RTW_H2C_CL_MAC_FW_OFLD, RTW_H2C_FUNC_OFLD_CFG, 0, 1, ofld_cfg,
                     sizeof(ofld_cfg));
    RtwRegULong(Ctx, L"W2H2cStatus", (ULONG)ret);
    t.QuadPart = -10 * 1000 * 10;       /* 10 ms steps, 500 ms */
    for (i = 0; ret == RTW_OK && i < 50 && Ctx->W2.C2hDoneAck == before; i++) {
        (VOID)KeDelayExecutionThread(KernelMode, FALSE, &t);
    }
    RecordW2(Ctx);

    if (ret != RTW_OK) {
        RtwRegString(Ctx, L"W2State", L"failed: H2C %d", ret);
    } else if (Ctx->W2.C2hDoneAck == before) {
        RtwRegString(Ctx, L"W2State", L"failed: no done ACK in 500 ms (interrupts %u)", Ctx->Core.irq.isr_ours);
    } else {
        RtwRegString(Ctx, L"W2State", L"rx path ok (%u done ACKs); radio scan not ported yet", Ctx->W2.C2hDoneAck);
    }

    /* The radio half is not there yet: W2 ends like W1, interrupts masked, MAC off. */
    WdfInterruptAcquireLock(Ctx->Interrupt);
    rtw_pci_disable_intr(&Ctx->Core);
    WdfInterruptReleaseLock(Ctx->Interrupt);
    KeFlushQueuedDpcs();    /* no DPC may still be walking the rings */
    rtw_core_stop(&Ctx->Core);
    RtwRegString(Ctx, L"PowerState", L"%s", Ctx->Core.powered ? L"on" : L"off");
}
