/*
 * rtwnet.c - the station's network adapter (W4): a NetAdapterCx adapter
 * that WiFiCx creates (EvtWifiDeviceCreateAdapter), with the chip's MAC
 * address from the efuse, carrying native 802.11 data frames, shaped like
 * bcmwlsdio's netadapter.c.
 *
 * TX: EvtPacketQueueAdvance gathers each packet into one frame and puts
 * it in the TX FIFO (DataLock); the worker thread hands the FIFO to ACH0
 * (RtwNetTxPump, rtwsta.c's sequence number and CCMP header). Until the
 * association is up packets are completed unsent.
 *
 * RX: the DPC copies the AP's data frames into the RX FIFO under the
 * interrupt lock (w4.c); EvtPacketQueueAdvance takes them under the same
 * lock and turns each into what Windows expects (rtw_rx_data_native: no
 * FCS, no QoS control, the security header and MIC gone after hardware
 * decryption).
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "rtw8852be.h"

/* the most the chip does here: two streams, VHT MCS 9, 80 MHz, short GI (ChannelWidth 80); the
 * link state carries the real rate */
#define RTW_LINK_SPEED      (144ull * 1000 * 1000)
#define RTW_LINK_SPEED_WIDE (867ull * 1000 * 1000)

typedef struct _RTW_ADAPTER_CONTEXT {
    PRTW_DEVICE_CONTEXT Device;
} RTW_ADAPTER_CONTEXT, *PRTW_ADAPTER_CONTEXT;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(RTW_ADAPTER_CONTEXT, RtwAdapterGetContext)

typedef struct _RTW_QUEUE_CONTEXT {
    PRTW_DEVICE_CONTEXT Device;
    NET_RING *Packets;
    NET_RING *Fragments;
    NET_EXTENSION VirtualAddress;
} RTW_QUEUE_CONTEXT, *PRTW_QUEUE_CONTEXT;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(RTW_QUEUE_CONTEXT, RtwQueueGetContext)

static EVT_NET_ADAPTER_CREATE_TXQUEUE RtwEvtCreateTxQueue;
static EVT_NET_ADAPTER_CREATE_RXQUEUE RtwEvtCreateRxQueue;
static EVT_NET_ADAPTER_SET_RECEIVE_FILTER RtwEvtSetReceiveFilter;
static EVT_PACKET_QUEUE_ADVANCE RtwEvtTxAdvance;
static EVT_PACKET_QUEUE_SET_NOTIFICATION_ENABLED RtwEvtTxNotify;
static EVT_PACKET_QUEUE_CANCEL RtwEvtTxCancel;
static EVT_PACKET_QUEUE_ADVANCE RtwEvtRxAdvance;
static EVT_PACKET_QUEUE_SET_NOTIFICATION_ENABLED RtwEvtRxNotify;
static EVT_PACKET_QUEUE_CANCEL RtwEvtRxCancel;

/* ------------------------------------------------------------------ TX */

static VOID
RtwEvtTxAdvance(_In_ NETPACKETQUEUE Queue)
{
    PRTW_QUEUE_CONTEXT q = RtwQueueGetContext(Queue);
    PRTW_DEVICE_CONTEXT ctx = q->Device;
    NET_RING *pr = q->Packets, *fr = q->Fragments;
    UINT32 i = pr->BeginIndex;
    BOOLEAN queued = FALSE;
    KIRQL irql;

    while (i != pr->EndIndex) {
        NET_PACKET *pkt = NetRingGetPacketAtIndex(pr, i);

        if (!pkt->Ignore && ctx->Linked) {
            ULONG len = 0, k;
            UINT32 f = pkt->FragmentIndex;
            BOOLEAN fits = TRUE, ok;

            for (k = 0; k < pkt->FragmentCount; k++) {
                NET_FRAGMENT *frag = NetRingGetFragmentAtIndex(fr, f);
                const UCHAR *va = (const UCHAR *)NetExtensionGetFragmentVirtualAddress(&q->VirtualAddress, f)
                                      ->VirtualAddress + frag->Offset;

                if (len + frag->ValidLength > sizeof(ctx->TxGather) - 8) {
                    fits = FALSE;
                    break;
                }
                RtlCopyMemory(ctx->TxGather + len, va, (SIZE_T)frag->ValidLength);
                len += (ULONG)frag->ValidLength;
                f = NetRingIncrementIndex(fr, f);
            }
            KeAcquireSpinLock(&ctx->DataLock, &irql);
            ok = fits && rtw_fq_count(&ctx->TxData) < ctx->TxData.slots &&
                 rtw_fq_push(&ctx->TxData, ctx->TxGather, len, 0);
            if (!ok && fits && ctx->TxData.slots != 0 && rtw_fq_count(&ctx->TxData) >= ctx->TxData.slots) {
                /* full: this packet stays, the worker asks for more */
                ctx->TxNotify = TRUE;
                KeReleaseSpinLock(&ctx->DataLock, irql);
                break;
            }
            KeReleaseSpinLock(&ctx->DataLock, irql);
            if (ok) {
                queued = TRUE;
            } else {
                InterlockedIncrement((volatile LONG *)&ctx->TxDrops);
                InterlockedIncrement((volatile LONG *)&ctx->TxDropsTooBig);
            }
        } else if (!pkt->Ignore) {
            InterlockedIncrement((volatile LONG *)&ctx->TxDrops);    /* not associated */
            InterlockedIncrement((volatile LONG *)&ctx->TxDropsNotLinked);
        }
        fr->BeginIndex = NetRingAdvanceIndex(fr, pkt->FragmentIndex, pkt->FragmentCount);
        i = NetRingIncrementIndex(pr, i);
    }
    pr->BeginIndex = i;
    pr->NextIndex = i;
    fr->NextIndex = fr->BeginIndex;
    if (queued) {
        KeSetEvent(&ctx->WakeEvent, IO_NO_INCREMENT, FALSE);
    }
}

static VOID
RtwEvtTxNotify(_In_ NETPACKETQUEUE Queue, _In_ BOOLEAN Enabled)
{
    PRTW_DEVICE_CONTEXT ctx = RtwQueueGetContext(Queue)->Device;
    BOOLEAN now = FALSE;
    KIRQL irql;

    KeAcquireSpinLock(&ctx->DataLock, &irql);
    ctx->TxNotify = Enabled;
    if (Enabled && rtw_fq_count(&ctx->TxData) < ctx->TxData.slots / 2) {
        ctx->TxNotify = FALSE;
        now = TRUE;
    }
    KeReleaseSpinLock(&ctx->DataLock, irql);
    if (now) {
        NetTxQueueNotifyMoreCompletedPacketsAvailable(Queue);
    }
}

static VOID
RtwEvtTxCancel(_In_ NETPACKETQUEUE Queue)
{
    PRTW_QUEUE_CONTEXT q = RtwQueueGetContext(Queue);

    q->Packets->BeginIndex = q->Packets->NextIndex = q->Packets->EndIndex;
    q->Fragments->BeginIndex = q->Fragments->NextIndex = q->Fragments->EndIndex;
}

/*
 * Worker thread: the TX FIFO to ACH0 while there are pages. Data at the
 * band's lowest OFDM rate for now (no rate adaptation table in the
 * firmware yet), encrypted by the hardware once the pairwise key is in.
 */
BOOLEAN
RtwNetTxPump(_In_ PRTW_DEVICE_CONTEXT Ctx)
{
    NETPACKETQUEUE notify = NULL;
    BOOLEAN sent = FALSE, armed = FALSE;
    KIRQL irql;

    ULONG budget = 64, t0 = (ULONG)(KeQueryInterruptTime() / 10000), took;

    Ctx->TxPumps++;
    InterlockedExchange(&Ctx->TxWaitingPages, 0);
    if (Ctx->Core.wd[RTW89_TXCH_ACH0].busy > Ctx->TxBusyMax) {
        Ctx->TxBusyMax = Ctx->Core.wd[RTW89_TXCH_ACH0].busy;
    }
    /* at most Budget frames per call: under a steady stream (TCP ACKs while
     * receiving fast, now that pages come back at once) the loop would
     * otherwise never return, and the worker would leave WiFiCx's
     * requests waiting until WiFiCx reset the device */
    while (Ctx->Linked && Ctx->RadioReady && budget-- != 0) {
        const u8 *frame;
        rtw_tx_desc t;
        u32 len = 0, n;
        u16 seq = 0;
        int ret;

        KeAcquireSpinLock(&Ctx->DataLock, &irql);
        frame = rtw_fq_peek(&Ctx->TxData, &len, NULL);
        /* only this thread pops, and a push never touches the oldest slot */
        KeReleaseSpinLock(&Ctx->DataLock, irql);
        if (frame == NULL) {
            break;
        }
        n = rtw_tx_data_prepare(&Ctx->Sta, frame, len, Ctx->TxFrame, sizeof(Ctx->TxFrame), &seq,
                                Ctx->TxQos ? 0 : -1);
        if (n != 0) {
            BOOLEAN eapol = rtw_is_eapol(frame, len) != 0;
            u8 band = Ctx->Core.phy.chan.channel > 14 ? RTW89_BAND_5G : RTW89_BAND_2G;

            rtw_tx_desc_data(&t, (u16)n, (Ctx->TxFrame[4] & 1u) != 0, 0, band, 0, seq);
            if (!Ctx->RaOn || eapol) {
                /* no rate adaptation, and EAPOL: a fixed low rate */
                t.use_rate = 1;
                t.dis_data_fb = 1;
                t.data_rate = RTW89_HW_RATE_OFDM6;
            } else {
                /* rtw89_core_tx_update_data_info: the coding the RA table assumes */
                t.ldpc = Ctx->TxLdpc;
                t.stbc = Ctx->TxStbc;
            }
            /* else the firmware's rate adaptation picks the rate (use_rate 0) */
            if (eapol) {
                t.bk = 1;           /* rtw89: EAPOL breaks an aggregate */
            } else if (Ctx->BaTxState == 2) {
                /* rtw89_core_tx_update_ampdu_info */
                t.agg_en = 1;
                t.ampdu_num = (u8)(Ctx->BaTxAggNum - 1u);
                t.ampdu_density = Ctx->BaTxDensity;
                Ctx->TxAggFrames++;
            }
            if (Ctx->Sta.ptk_valid) {
                t.sec_en = 1;
                t.sec_type = 6;     /* RTW89_SEC_KEY_TYPE_CCMP128 */
                t.sec_cam_idx = 0;
            }
            ret = RtwTxSubmit(Ctx, &t, Ctx->TxFrame, (USHORT)n);
            if (ret == RTW_ENOSPC) {
                /* no page or BD free: the DPC wakes the worker when the
                 * release reports come back (before, it slept up to 1 s,
                 * which stalled sustained TX). They may have come back just
                 * before the DPC could see that we wait: one more try */
                Ctx->Sta.tx_seq = seq;          /* the same frame again */
                if (Ctx->Sta.ptk_valid) {
                    Ctx->Sta.tx_pn--;
                }
                if (!armed) {
                    InterlockedExchange(&Ctx->TxWaitingPages, 1);
                    armed = TRUE;
                    continue;
                }
                Ctx->TxPoolFull++;
                break;
            }
            if (armed) {
                InterlockedExchange(&Ctx->TxWaitingPages, 0);
                armed = FALSE;
            }
            if (ret == RTW_OK) {
                Ctx->TxDataFrames++;
                Ctx->TxBytes += n;
                Ctx->TxQueued += Ctx->Core.wd[RTW89_TXCH_ACH0].busy;
                Ctx->TxEapol += eapol ? 1u : 0u;
                Ctx->TxEapolKeys += rtw_is_eapol_key(frame, len) ? 1u : 0u;
                sent = TRUE;
            } else {
                Ctx->TxDataErrors++;
            }
        } else {
            Ctx->TxDataErrors++;
        }
        KeAcquireSpinLock(&Ctx->DataLock, &irql);
        rtw_fq_pop(&Ctx->TxData);
        KeReleaseSpinLock(&Ctx->DataLock, irql);
    }
    took = (ULONG)(KeQueryInterruptTime() / 10000) - t0;
    if (took > Ctx->TxPumpMaxMs) {
        Ctx->TxPumpMaxMs = took;
    }
    KeAcquireSpinLock(&Ctx->DataLock, &irql);
    if (Ctx->TxNotify && Ctx->TxQueue != NULL && rtw_fq_count(&Ctx->TxData) < Ctx->TxData.slots / 2) {
        Ctx->TxNotify = FALSE;
        notify = Ctx->TxQueue;
        WdfObjectReference(notify);
    }
    KeReleaseSpinLock(&Ctx->DataLock, irql);
    if (notify != NULL) {
        NetTxQueueNotifyMoreCompletedPacketsAvailable(notify);
        WdfObjectDereference(notify);
    }
    return sent;
}

/* leaving a network: both FIFOs emptied */
VOID
RtwNetFlush(_In_ PRTW_DEVICE_CONTEXT Ctx)
{
    KIRQL irql;

    KeAcquireSpinLock(&Ctx->DataLock, &irql);
    Ctx->TxData.head = Ctx->TxData.tail;
    KeReleaseSpinLock(&Ctx->DataLock, irql);
    if (RtwInterruptConnected(Ctx)) {
        WdfInterruptAcquireLock(Ctx->Interrupt);
        Ctx->RxData.head = Ctx->RxData.tail;
        WdfInterruptReleaseLock(Ctx->Interrupt);
    } else {
        Ctx->RxData.head = Ctx->RxData.tail;
    }
}

static VOID
QueueCleanup(_In_ WDFOBJECT Object)
{
    PRTW_QUEUE_CONTEXT q = RtwQueueGetContext((NETPACKETQUEUE)Object);
    KIRQL irql;

    KeAcquireSpinLock(&q->Device->DataLock, &irql);
    if (q->Device->TxQueue == (NETPACKETQUEUE)Object) {
        q->Device->TxQueue = NULL;
    }
    if (q->Device->RxQueue == (NETPACKETQUEUE)Object) {
        q->Device->RxQueue = NULL;
    }
    KeReleaseSpinLock(&q->Device->DataLock, irql);
}

static NTSTATUS
CreateQueue(_In_ PRTW_DEVICE_CONTEXT Ctx, _In_ BOOLEAN Tx, _Inout_ PVOID Init)
{
    NET_PACKET_QUEUE_CONFIG cfg;
    WDF_OBJECT_ATTRIBUTES attr;
    NET_EXTENSION_QUERY query;
    const NET_RING_COLLECTION *rings;
    NETPACKETQUEUE queue;
    PRTW_QUEUE_CONTEXT q;
    NTSTATUS status;
    KIRQL irql;

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attr, RTW_QUEUE_CONTEXT);
    attr.EvtCleanupCallback = QueueCleanup;
    if (Tx) {
        NET_PACKET_QUEUE_CONFIG_INIT(&cfg, RtwEvtTxAdvance, RtwEvtTxNotify, RtwEvtTxCancel);
        status = NetTxQueueCreate((NETTXQUEUE_INIT *)Init, &attr, &cfg, &queue);
    } else {
        NET_PACKET_QUEUE_CONFIG_INIT(&cfg, RtwEvtRxAdvance, RtwEvtRxNotify, RtwEvtRxCancel);
        status = NetRxQueueCreate((NETRXQUEUE_INIT *)Init, &attr, &cfg, &queue);
    }
    if (!NT_SUCCESS(status)) {
        return status;
    }
    q = RtwQueueGetContext(queue);
    q->Device = Ctx;
    rings = Tx ? NetTxQueueGetRingCollection(queue) : NetRxQueueGetRingCollection(queue);
    q->Packets = NetRingCollectionGetPacketRing(rings);
    q->Fragments = NetRingCollectionGetFragmentRing(rings);
    NET_EXTENSION_QUERY_INIT(&query, NET_FRAGMENT_EXTENSION_VIRTUAL_ADDRESS_NAME,
                             NET_FRAGMENT_EXTENSION_VIRTUAL_ADDRESS_VERSION_1, NetExtensionTypeFragment);
    if (Tx) {
        NetTxQueueGetExtension(queue, &query, &q->VirtualAddress);
    } else {
        NetRxQueueGetExtension(queue, &query, &q->VirtualAddress);
    }
    KeAcquireSpinLock(&Ctx->DataLock, &irql);
    if (Tx) {
        Ctx->TxQueue = queue;
    } else {
        Ctx->RxQueue = queue;
    }
    KeReleaseSpinLock(&Ctx->DataLock, irql);
    return STATUS_SUCCESS;
}

static NTSTATUS
RtwEvtCreateTxQueue(_In_ NETADAPTER Adapter, _Inout_ NETTXQUEUE_INIT *Init)
{
    return CreateQueue(RtwAdapterGetContext(Adapter)->Device, TRUE, Init);
}

/* ------------------------------------------------------------------ RX */

/* the RX FIFO into NetAdapter's buffers, under the interrupt lock the DPC fills it under */
static VOID
RtwEvtRxAdvance(_In_ NETPACKETQUEUE Queue)
{
    PRTW_QUEUE_CONTEXT q = RtwQueueGetContext(Queue);
    PRTW_DEVICE_CONTEXT ctx = q->Device;
    NET_RING *pr = q->Packets, *fr = q->Fragments;
    UINT32 pi = pr->BeginIndex, fi = fr->BeginIndex;

    if (ctx->Interrupt == NULL) {
        return;
    }
    WdfInterruptAcquireLock(ctx->Interrupt);
    while (pi != pr->EndIndex && fi != fr->EndIndex) {
        NET_PACKET *pkt;
        NET_FRAGMENT *frag;
        const u8 *data;
        PUCHAR va;
        u32 len = 0, tag = 0, n;

        data = rtw_fq_peek(&ctx->RxData, &len, &tag);
        if (data == NULL) {
            break;
        }
        pkt = NetRingGetPacketAtIndex(pr, pi);
        frag = NetRingGetFragmentAtIndex(fr, fi);
        va = (PUCHAR)NetExtensionGetFragmentVirtualAddress(&q->VirtualAddress, fi)->VirtualAddress;
        n = rtw_rx_data_native(data, len, (int)tag, va, (u32)frag->Capacity);
        if (n != 0 && !rtw_rx_clear_ok(data, va, n, ctx->Sta.secured || ctx->Sta.ptk_valid)) {
            n = 0;
        }
        if (n != 0 && rtw_is_eapol(va, n)) {
            ctx->RxEapol++;
            ctx->RxEapolKeys += rtw_is_eapol_key(va, n) ? 1u : 0u;
        }
        rtw_fq_pop(&ctx->RxData);
        if (n == 0) {
            ctx->RxDataDrops++;
            continue;
        }
        frag->Offset = 0;
        frag->ValidLength = n;
        pkt->FragmentIndex = fi;
        pkt->FragmentCount = 1;
        RtlZeroMemory(&pkt->Layout, sizeof(pkt->Layout));
        pkt->Layout.Layer2Type = NetPacketLayer2TypeIeee80211;
        pkt->Layout.Layer2HeaderLength = 24;
        ctx->RxDelivered++;
        pi = NetRingIncrementIndex(pr, pi);
        fi = NetRingIncrementIndex(fr, fi);
    }
    WdfInterruptReleaseLock(ctx->Interrupt);
    pr->BeginIndex = pi;
    fr->BeginIndex = fi;
    pr->NextIndex = pi;
    fr->NextIndex = fi;
}

static VOID
RtwEvtRxNotify(_In_ NETPACKETQUEUE Queue, _In_ BOOLEAN Enabled)
{
    PRTW_DEVICE_CONTEXT ctx = RtwQueueGetContext(Queue)->Device;
    BOOLEAN now = FALSE;
    KIRQL irql;
    u32 pending = 0;

    if (Enabled && ctx->Interrupt != NULL) {
        WdfInterruptAcquireLock(ctx->Interrupt);
        pending = rtw_fq_count(&ctx->RxData);
        WdfInterruptReleaseLock(ctx->Interrupt);
    }
    KeAcquireSpinLock(&ctx->DataLock, &irql);
    ctx->RxNotify = Enabled;
    if (Enabled && pending != 0) {
        ctx->RxNotify = FALSE;
        now = TRUE;
    }
    KeReleaseSpinLock(&ctx->DataLock, irql);
    if (now) {
        NetRxQueueNotifyMoreReceivedPacketsAvailable(Queue);
    }
}

static VOID
RtwEvtRxCancel(_In_ NETPACKETQUEUE Queue)
{
    PRTW_QUEUE_CONTEXT q = RtwQueueGetContext(Queue);
    NET_RING *pr = q->Packets;
    UINT32 i;

    for (i = pr->BeginIndex; i != pr->EndIndex; i = NetRingIncrementIndex(pr, i)) {
        NetRingGetPacketAtIndex(pr, i)->Ignore = 1;
    }
    pr->BeginIndex = pr->NextIndex = pr->EndIndex;
    q->Fragments->BeginIndex = q->Fragments->NextIndex = q->Fragments->EndIndex;
}

static NTSTATUS
RtwEvtCreateRxQueue(_In_ NETADAPTER Adapter, _Inout_ NETRXQUEUE_INIT *Init)
{
    return CreateQueue(RtwAdapterGetContext(Adapter)->Device, FALSE, Init);
}

static VOID
RtwEvtSetReceiveFilter(_In_ NETADAPTER Adapter, _In_ NETRECEIVEFILTER Filter)
{
    UNREFERENCED_PARAMETER(Adapter);
    UNREFERENCED_PARAMETER(Filter);
}

/* -------------------------------------------------------------- adapter */

NTSTATUS
RtwNetCreateAdapter(_In_ PRTW_DEVICE_CONTEXT Ctx, _Inout_ NETADAPTER_INIT *Init)
{
    NET_ADAPTER_DATAPATH_CALLBACKS cb;
    WDF_OBJECT_ATTRIBUTES attr;
    NETADAPTER adapter;
    NTSTATUS status;

    NET_ADAPTER_DATAPATH_CALLBACKS_INIT(&cb, RtwEvtCreateTxQueue, RtwEvtCreateRxQueue);
    NetAdapterInitSetDatapathCallbacks(Init, &cb);
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attr, RTW_ADAPTER_CONTEXT);
    status = NetAdapterCreate(Init, &attr, &adapter);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    RtwAdapterGetContext(adapter)->Device = Ctx;
    Ctx->Adapter = adapter;
    return STATUS_SUCCESS;
}

/* The chip's address and the queues; WiFiCx reports the link itself. */
NTSTATUS
RtwNetStart(_In_ PRTW_DEVICE_CONTEXT Ctx)
{
    NET_ADAPTER_LINK_LAYER_ADDRESS addr;
    NET_ADAPTER_LINK_LAYER_CAPABILITIES link;
    NET_ADAPTER_TX_CAPABILITIES tx;
    NET_ADAPTER_RX_CAPABILITIES rx;
    NET_ADAPTER_RECEIVE_FILTER_CAPABILITIES filter;
    ULONG64 speed;
    ULONG width = 0;

    NET_ADAPTER_LINK_LAYER_ADDRESS_INIT(&addr, 6, Ctx->Core.mac_addr);
    NetAdapterSetPermanentLinkLayerAddress(Ctx->Adapter, &addr);
    NetAdapterSetCurrentLinkLayerAddress(Ctx->Adapter, &addr);

    speed = NT_SUCCESS(RtwRegQueryULong(Ctx, L"ChannelWidth", &width)) && width >= 40 ? RTW_LINK_SPEED_WIDE
                                                                                       : RTW_LINK_SPEED;
    NET_ADAPTER_LINK_LAYER_CAPABILITIES_INIT(&link, speed, speed);
    NetAdapterSetLinkLayerCapabilities(Ctx->Adapter, &link);
    NetAdapterSetLinkLayerMtuSize(Ctx->Adapter, 1500);

    NET_ADAPTER_TX_CAPABILITIES_INIT(&tx, 1);
    /* an 802.11 frame is up to 18 bytes longer than its Ethernet frame */
    NET_ADAPTER_RX_CAPABILITIES_INIT_SYSTEM_MANAGED(&rx, 2048, 1);
    NetAdapterSetDataPathCapabilities(Ctx->Adapter, &tx, &rx);

    /* as dwc_eqos notes, tcpip does not reliably bind unless everything is claimed */
    NET_ADAPTER_RECEIVE_FILTER_CAPABILITIES_INIT(&filter, RtwEvtSetReceiveFilter);
    filter.MaximumMulticastAddresses = 0;
    filter.SupportedPacketFilters = NetPacketFilterFlagDirected | NetPacketFilterFlagAllMulticast |
                                    NetPacketFilterFlagBroadcast | NetPacketFilterFlagPromiscuous;
    NetAdapterSetReceiveFilterCapabilities(Ctx->Adapter, &filter);
    return NetAdapterStart(Ctx->Adapter);
}
