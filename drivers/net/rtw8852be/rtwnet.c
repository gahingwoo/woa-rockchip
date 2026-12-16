/*
 * rtwnet.c - the station's network adapter (W4): a NetAdapterCx adapter
 * that WiFiCx creates (EvtWifiDeviceCreateAdapter), with the chip's MAC
 * address from the efuse. Shaped like bcmwlsdio's netadapter.c, without
 * a data path yet: until W4b (TX rings, association) every packet Windows
 * sends is completed unsent and nothing is received, which is all a
 * station that is never associated sees.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "rtw8852be.h"

/* 2x2 HT20 with short GI, what W4a reports; the link state carries the real rate */
#define RTW_LINK_SPEED (144ull * 1000 * 1000)

typedef struct _RTW_ADAPTER_CONTEXT {
    PRTW_DEVICE_CONTEXT Device;
} RTW_ADAPTER_CONTEXT, *PRTW_ADAPTER_CONTEXT;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(RTW_ADAPTER_CONTEXT, RtwAdapterGetContext)

typedef struct _RTW_QUEUE_CONTEXT {
    PRTW_DEVICE_CONTEXT Device;
    NET_RING *Packets;
    NET_RING *Fragments;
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

/* Not associated before W4b: every packet is done (dropped) at once. */
static VOID
RtwEvtTxAdvance(_In_ NETPACKETQUEUE Queue)
{
    PRTW_QUEUE_CONTEXT q = RtwQueueGetContext(Queue);
    NET_RING *pr = q->Packets, *fr = q->Fragments;
    UINT32 i = pr->BeginIndex;

    while (i != pr->EndIndex) {
        NET_PACKET *pkt = NetRingGetPacketAtIndex(pr, i);

        if (!pkt->Ignore) {
            InterlockedIncrement((volatile LONG *)&q->Device->TxDrops);
        }
        fr->BeginIndex = NetRingAdvanceIndex(fr, pkt->FragmentIndex, pkt->FragmentCount);
        i = NetRingIncrementIndex(pr, i);
    }
    pr->BeginIndex = i;
    pr->NextIndex = i;
    fr->NextIndex = fr->BeginIndex;
}

static VOID
RtwEvtTxNotify(_In_ NETPACKETQUEUE Queue, _In_ BOOLEAN Enabled)
{
    /* nothing is ever held back */
    UNREFERENCED_PARAMETER(Queue);
    UNREFERENCED_PARAMETER(Enabled);
}

static VOID
RtwEvtTxCancel(_In_ NETPACKETQUEUE Queue)
{
    PRTW_QUEUE_CONTEXT q = RtwQueueGetContext(Queue);

    q->Packets->BeginIndex = q->Packets->NextIndex = q->Packets->EndIndex;
    q->Fragments->BeginIndex = q->Fragments->NextIndex = q->Fragments->EndIndex;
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

/* Nothing to hand up before W4b: no buffer is ever filled. */
static VOID
RtwEvtRxAdvance(_In_ NETPACKETQUEUE Queue)
{
    UNREFERENCED_PARAMETER(Queue);
}

static VOID
RtwEvtRxNotify(_In_ NETPACKETQUEUE Queue, _In_ BOOLEAN Enabled)
{
    UNREFERENCED_PARAMETER(Queue);
    UNREFERENCED_PARAMETER(Enabled);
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

    NET_ADAPTER_LINK_LAYER_ADDRESS_INIT(&addr, 6, Ctx->Core.mac_addr);
    NetAdapterSetPermanentLinkLayerAddress(Ctx->Adapter, &addr);
    NetAdapterSetCurrentLinkLayerAddress(Ctx->Adapter, &addr);

    NET_ADAPTER_LINK_LAYER_CAPABILITIES_INIT(&link, RTW_LINK_SPEED, RTW_LINK_SPEED);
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
