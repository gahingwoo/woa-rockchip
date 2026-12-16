/*
 * rtwwifi.cpp - the WiFiCx 1.0 front end of rtw8852bewifi.sys (W4,
 * Mode = wificx): Windows' own Wi-Fi on the RTL8852BE. The request ring,
 * the worker loop and the WDI message handling are bcmwlsdio's
 * (wdicore.cpp, wificx.cpp; see rtwwifi.h); the station below is this
 * driver's.
 *
 * Each command is a WDI_MESSAGE_HEADER and TLVs, which Microsoft's TLV
 * library (WificxTLVGenParse.lib) parses and generates at the version the
 * OS speaks. A property message is done with its completion (M3); a task
 * gets its M3 when accepted and later its completion indication (M4) with
 * the same transaction ID, the M3 always first.
 *
 * Threads: EvtWifiDeviceSendCommand (IRQL <= DISPATCH_LEVEL) only queues
 * the request and wakes the worker thread (w4.c), which runs RtwWifiRun:
 * one request at a time, each completed exactly once, and in between the
 * scan's channel steps and the task timeouts.
 *
 * What W4a does:
 *   - TASK_SCAN: a passive scan. The radio visits every channel the
 *     capabilities list (2.4 GHz 1..13, 5 GHz 36..165) for ScanDwellMs
 *     each; the DPC keeps each BSS's latest beacon or probe response body
 *     with its RSSI; at the end every entry goes up (BSS_ENTRY_LIST), then
 *     SCAN_COMPLETE. Windows keeps the network list. The scan request's
 *     own parameters (channels, SSIDs, dwell) are not used yet; hidden
 *     networks need active scanning, which needs TX (W4b).
 *   - TASK_CONNECT: refused (STATUS_NOT_SUPPORTED) until W4b.
 *   - Radio state, reset, abort, disconnect: as bcmwlsdio.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "rtwwifi.h"

static EVT_WIFI_DEVICE_SEND_COMMAND RtwEvtWifiSendCommand;
static EVT_WIFI_DEVICE_CREATE_ADAPTER RtwEvtWifiCreateAdapter;
static EVT_WIFI_DEVICE_CREATE_WIFIDIRECTDEVICE RtwEvtWifiCreateWifiDirectDevice;

/* ------------------------------------------- the TLV library's memory */

/* The TLV library allocates through these (arrayofelements.hpp);
 * AllocationContext is TLV_CONTEXT.AllocationContext, always 0 here. */
void * __cdecl
operator new(size_t Size, ULONG_PTR AllocationContext) throw()
{
    UNREFERENCED_PARAMETER(AllocationContext);
    return ExAllocatePool2(POOL_FLAG_NON_PAGED, Size != 0 ? Size : 1, RTW_WIFI_TAG);
}

void __cdecl
operator delete(void *P) noexcept
{
    if (P != NULL) {
        ExFreePoolWithTag(P, RTW_WIFI_TAG);
    }
}

void __cdecl
operator delete[](void *P) noexcept
{
    if (P != NULL) {
        ExFreePoolWithTag(P, RTW_WIFI_TAG);
    }
}

void __cdecl
operator delete(void *P, size_t Size) noexcept
{
    UNREFERENCED_PARAMETER(Size);
    if (P != NULL) {
        ExFreePoolWithTag(P, RTW_WIFI_TAG);
    }
}

void __cdecl
operator delete[](void *P, size_t Size) noexcept
{
    UNREFERENCED_PARAMETER(Size);
    if (P != NULL) {
        ExFreePoolWithTag(P, RTW_WIFI_TAG);
    }
}

/* ------------------------------------------------------------ helpers */

static ULONG
NowMs(VOID)
{
    return (ULONG)(KeQueryInterruptTime() / 10000);
}

static WDI_BAND_ID
WdiBand(UCHAR Channel)
{
    return Channel > 14 ? WDI_BAND_ID_5000 : WDI_BAND_ID_2400;
}

/* RSSI to WDI's link quality, 0..100 over -100..-50 dBm */
static UINT32
LinkQuality(LONG Rssi)
{
    LONG q = 2 * (Rssi + 100);

    return (UINT32)(q < 0 ? 0 : q > 100 ? 100 : q);
}

static NTSTATUS
NdisToNt(NDIS_STATUS Status)
{
    if (Status == NDIS_STATUS_SUCCESS) {
        return STATUS_SUCCESS;
    }
    if (Status == NDIS_STATUS_RESOURCES) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    return STATUS_INVALID_PARAMETER;
}

static ULONG
Knob(_In_ PRTW_DEVICE_CONTEXT Ctx, _In_ PCWSTR Name, _In_ ULONG Default, _In_ ULONG Min, _In_ ULONG Max)
{
    ULONG v;

    if (!NT_SUCCESS(RtwRegQueryULong(Ctx, Name, &v)) || v < Min || v > Max) {
        return Default;
    }
    return v;
}

/* An indication: the header and the TLVs in a WDFMEMORY, which WiFiCx copies during the call. */
static VOID
Indicate(_In_ PRTW_WIFI W, _In_ UINT16 MessageId, _In_ UINT16 PortId, _In_ UINT32 Tid, _In_ UINT32 Ihv,
         _In_ NDIS_STATUS Status, _In_reads_bytes_opt_(TlvLen) const UINT8 *Tlv, _In_ ULONG TlvLen)
{
    WDF_OBJECT_ATTRIBUTES attr;
    WDFMEMORY mem;
    PWDI_MESSAGE_HEADER h;

    if (Tlv == NULL) {
        TlvLen = 0;
    }
    WDF_OBJECT_ATTRIBUTES_INIT(&attr);
    attr.ParentObject = W->Ctx->Device;
    if (!NT_SUCCESS(WdfMemoryCreate(&attr, NonPagedPoolNx, RTW_WIFI_TAG, sizeof(*h) + TlvLen, &mem, (PVOID *)&h))) {
        W->IndicationErrors++;
        return;
    }
    RtlZeroMemory(h, sizeof(*h));
    h->PortId = PortId;
    h->Status = Status;
    h->TransactionId = Tid;
    h->IhvSpecificId = Ihv;
    if (TlvLen != 0) {
        RtlCopyMemory(h + 1, Tlv, TlvLen);
    }
    WifiDeviceReceiveIndication(W->Ctx->Device, MessageId, mem);
    WdfObjectDelete(mem);
    W->Indications++;
}

/* M3 of a message: just the header. */
static VOID
Complete(_In_ WIFIREQUEST Request, _In_ NTSTATUS Status)
{
    WifiRequestComplete(Request, Status, sizeof(WDI_MESSAGE_HEADER));
}

/* A task's completion indication, header only. */
static VOID
TaskDone(_In_ PRTW_WIFI W, _Inout_ RTW_WIFI_TASK *T, _In_ UINT16 MessageId, _In_ NDIS_STATUS Status)
{
    if (!T->Active) {
        return;
    }
    T->Active = FALSE;
    Indicate(W, MessageId, T->PortId, T->Tid, T->Ihv, Status, NULL, 0);
}

static VOID
TaskStart(_Out_ RTW_WIFI_TASK *T, _In_ const WDI_MESSAGE_HEADER *H)
{
    T->Active = TRUE;
    T->Aborted = FALSE;
    T->PortId = H->PortId;
    T->Tid = H->TransactionId;
    T->Ihv = H->IhvSpecificId;
    T->StartMs = NowMs();
}

/* ------------------------------------------------------------- records */

static VOID
PutRecords(_In_ PRTW_WIFI W)
{
    PRTW_DEVICE_CONTEXT ctx = W->Ctx;
    WCHAR text[RTW_WIFI_TRACE * 5 + 1];
    PWCHAR p = text;
    size_t left = RTL_NUMBER_OF(text);
    ULONG i, n = W->TraceCount < RTW_WIFI_TRACE ? W->TraceCount : RTW_WIFI_TRACE;

    text[0] = 0;
    for (i = 0; i < n; i++) {
        (VOID)RtlStringCchPrintfExW(p, left, &p, &left, 0, L"%u ", (unsigned)W->Trace[i]);
    }
    RtwRegString(ctx, L"WdiTrace", L"%s", text);
    RtwRegULong(ctx, L"WdiMessages", W->Msgs);
    RtwRegULong(ctx, L"WdiUnsupported", W->Unsupported);
    RtwRegULong(ctx, L"WdiRefused", W->Refused);
    RtwRegULong(ctx, L"WdiIndications", W->Indications);
    RtwRegULong(ctx, L"WdiIndicationErrors", W->IndicationErrors);
    RtwRegULong(ctx, L"WdiRadioOn", W->RadioOn);
    RtwRegULong(ctx, L"WdiConnectTasks", W->ConnectTasks);
    RtwRegString(ctx, L"W4Scan", L"tasks %u (done %u, aborted %u), last: %u BSS indicated in %u ms, %u dropped, "
                                 L"channel errors %u, dwell %u ms; BSS indicated in all %u",
                 W->ScanTasks, W->ScanDone, W->ScanAborted, W->LastScanBss, W->LastScanMs, W->LastScanDropped,
                 W->ScanChErrors, W->ScanDwellMs, W->BssIndicated);
    RtwRegULong(ctx, L"NetTxDrops", ctx->TxDrops);
    if (W->ScanProbe) {
        const rtw_wd_pool *pool = &ctx->Core.wd[RTW89_TXCH_CH8];
        const rtw_scan_store *s = ctx->ScanStore;
        ULONG k, probeResp = 0;

        for (k = 0; k < s->count && !W->ScanRadio; k++) {
            probeResp += s->e[k].probe_resp;
        }
        RtwRegString(ctx, L"W4Tx", L"probe requests %u (errors %u), CH8 sent %u released %u busy %u full %u "
                                   L"bad %u; status done %u, retry limit %u, lifetime %u, MAC ID drop %u; "
                                   L"last scan: %u BSS from probe responses",
                     ctx->ProbesSent, ctx->ProbeErrors, pool->sent, pool->released, pool->busy, pool->full,
                     pool->bad_release,
                     ctx->TxStatus[0], ctx->TxStatus[1], ctx->TxStatus[2], ctx->TxStatus[3], probeResp);
    }
}

/* ---------------------------------------------------------------- scan */

/* What the store holds, RTW_WIFI_BSS_PER_IND entries per indication
 * (unsolicited: TransactionId 0; the bodies from the Timestamp on). */
static VOID
IndicateBss(_In_ PRTW_WIFI W)
{
    const rtw_scan_store *s = W->Ctx->ScanStore;
    ULONG sent = 0;

    while (sent < s->count) {
        WDI_INDICATION_BSS_ENTRY_LIST_PARAMETERS P;
        ULONG n = s->count - sent, i;
        UINT8 *tlv = NULL;
        ULONG tlvLen = 0;

        if (n > RTW_WIFI_BSS_PER_IND) {
            n = RTW_WIFI_BSS_PER_IND;
        }
        if (P.DeviceDescriptor.AllocateElements(n, 0) != NDIS_STATUS_SUCCESS) {
            W->IndicationErrors++;
            return;
        }
        P.Optional.DeviceDescriptor_IsPresent = 1;
        for (i = 0; i < n; i++) {
            const rtw_scan_entry *b = &s->e[sent + i];
            WDI_BSS_ENTRY_CONTAINER *e = &P.DeviceDescriptor.pElements[i];
            LONG rssi = b->rssi == -128 ? -90 : b->rssi;     /* no PPDU status matched: weak */

            RtlCopyMemory(e->BSSID.Address, b->bssid, 6);
            if (b->probe_resp) {
                e->ProbeResponseFrame.SimpleAssign((UINT8 *)s->body + b->off, b->len);
                e->Optional.ProbeResponseFrame_IsPresent = 1;
            } else {
                e->BeaconFrame.SimpleAssign((UINT8 *)s->body + b->off, b->len);
                e->Optional.BeaconFrame_IsPresent = 1;
            }
            e->SignalInfo.RSSI = rssi;
            e->SignalInfo.LinkQuality = LinkQuality(rssi);
            e->ChannelInfo.ChannelNumber = b->channel;
            e->ChannelInfo.BandId = WdiBand(b->channel);
        }
        if (GenerateWdiIndicationBssEntryListFromIhv(&P, 0, &W->Tlv, &tlvLen, &tlv) != NDIS_STATUS_SUCCESS) {
            W->IndicationErrors++;
            return;
        }
        Indicate(W, WDI_INDICATION_BSS_ENTRY_LIST, W->Scan.PortId, WDI_TRANSACTION_ID_UNSOLICIT, W->Scan.Ihv,
                 NDIS_STATUS_SUCCESS, tlv, tlvLen);
        FreeGenerated(tlv);
        sent += n;
        W->BssIndicated += n;
    }   /* P frees its entry array; the bodies are not its own (SimpleAssign) */
    W->LastScanBss = sent;
}

/* The end of the scan task: the radio back to normal filtering, what was
 * heard, then SCAN_COMPLETE (also when aborted, with NDIS_STATUS_REQUEST_ABORTED). */
static VOID
ScanFinish(_In_ PRTW_WIFI W, _In_ NDIS_STATUS Status)
{
    if (!W->Scan.Active) {
        return;
    }
    if (W->ScanRadio) {
        RtwScanEnd(W->Ctx);
        W->ScanRadio = FALSE;
    }
    W->LastScanMs = NowMs() - W->Scan.StartMs;
    W->LastScanDropped = W->Ctx->ScanStore->dropped + W->Ctx->ScanStore->too_long;
    IndicateBss(W);
    if (Status == NDIS_STATUS_SUCCESS) {
        W->ScanDone++;
    } else {
        W->ScanAborted++;
    }
    TaskDone(W, &W->Scan, WDI_INDICATION_SCAN_COMPLETE, Status);
    PutRecords(W);
}

/* The next channel, or the end. On the worker, between requests. */
static VOID
ScanStep(_In_ PRTW_WIFI W)
{
    if (!W->Scan.Active || !W->ScanRadio) {
        return;
    }
    if (NowMs() - W->Scan.StartMs > RTW_WIFI_SCAN_MS || !W->Ctx->RadioReady) {
        W->Scan.Aborted = TRUE;
        ScanFinish(W, NDIS_STATUS_REQUEST_ABORTED);
        return;
    }
    if (W->ScanIdx != MAXULONG && NowMs() - W->ScanChanMs < W->ScanDwellMs) {
        return;
    }
    for (;;) {
        W->ScanIdx = W->ScanIdx == MAXULONG ? 0 : W->ScanIdx + 1;
        if (W->ScanIdx >= W->ScanChCount) {
            ScanFinish(W, NDIS_STATUS_SUCCESS);
            return;
        }
        if (RtwScanChannel(W->Ctx, W->ScanCh[W->ScanIdx]) == RTW_OK) {
            UCHAR ch = W->ScanCh[W->ScanIdx];

            /* the TX test: never on the 5 GHz DFS channels (52..144) */
            if (W->ScanProbe && !(ch >= 52 && ch <= 144)) {
                (VOID)RtwScanProbe(W->Ctx, ch);
            }
            break;
        }
        W->ScanChErrors++;      /* skip it; the rest of the scan goes on */
    }
    W->ScanChanMs = NowMs();
}

/* How long the worker may sleep before the scan needs it. */
static ULONG
ScanWaitMs(_In_ PRTW_WIFI W, _In_ ULONG Idle)
{
    ULONG spent;

    if (!W->Scan.Active || !W->ScanRadio) {
        return Idle;
    }
    spent = NowMs() - W->ScanChanMs;
    return spent >= W->ScanDwellMs ? 1 : W->ScanDwellMs - spent;
}

static VOID
TaskScan(_In_ PRTW_WIFI W, _In_ WIFIREQUEST Request, _In_ const WDI_MESSAGE_HEADER *H)
{
    ULONG i, n = 0;

    if (!W->HwReady || !W->RadioOn || W->Scan.Active) {
        Complete(Request, W->Scan.Active ? STATUS_DEVICE_BUSY : STATUS_DEVICE_NOT_READY);
        return;
    }
    if (!RtwWaitRadio(W->Ctx, RTW_WIFI_RADIO_WAIT_MS)) {
        Complete(Request, STATUS_DEVICE_NOT_READY);
        return;
    }
    for (i = 0; i < rtw_scan_channel_count && n < RTW_WIFI_SCAN_CH_MAX; i++) {
        UCHAR ch = rtw_scan_channels[i];

        if ((ch <= 14 && (W->ScanBands & 1)) || (ch > 14 && (W->ScanBands & 2))) {
            W->ScanCh[n++] = ch;
        }
    }
    W->ScanChCount = n;
    W->ScanIdx = MAXULONG;
    W->ScanTasks++;
    TaskStart(&W->Scan, H);
    RtwScanBegin(W->Ctx);
    W->ScanRadio = TRUE;
    Complete(Request, STATUS_SUCCESS);      /* M3; M4 after the last channel */
    ScanStep(W);                            /* the first channel now */
}

/* ------------------------------------------------------------- connect */

static VOID
TaskConnect(_In_ PRTW_WIFI W, _In_ WIFIREQUEST Request)
{
    /* W4b: host-built authentication and association, TX */
    W->ConnectTasks++;
    Complete(Request, STATUS_NOT_SUPPORTED);
}

static VOID
TaskDisconnect(_In_ PRTW_WIFI W, _In_ WIFIREQUEST Request, _In_ const WDI_MESSAGE_HEADER *H)
{
    WDI_MESSAGE_HEADER h = *H;

    Complete(Request, STATUS_SUCCESS);      /* M3; never connected */
    Indicate(W, WDI_INDICATION_DISCONNECT_COMPLETE, h.PortId, h.TransactionId, h.IhvSpecificId,
             NDIS_STATUS_SUCCESS, NULL, 0); /* M4 */
}

/* ------------------------------------------------- radio, reset, abort */

static VOID
AbortScan(_In_ PRTW_WIFI W)
{
    if (W->Scan.Active) {
        W->Scan.Aborted = TRUE;
        ScanFinish(W, NDIS_STATUS_REQUEST_ABORTED);
    }
}

static VOID
TaskSetRadioState(_In_ PRTW_WIFI W, _In_ WIFIREQUEST Request, _In_ const WDI_MESSAGE_HEADER *H, _In_ UINT InLen)
{
    WDI_SET_RADIO_STATE_PARAMETERS P;
    WDI_INDICATION_RADIO_STATUS_PARAMETERS R;
    WDI_MESSAGE_HEADER h = *H;
    NDIS_STATUS parsed;
    BOOLEAN on;
    UINT8 *tlv = NULL;
    ULONG tlvLen = 0;

    parsed = ParseWdiTaskSetRadioStateToIhv((ULONG)(InLen - sizeof(*H)), (const UINT8 *)(H + 1), &W->Tlv, &P);
    on = parsed == NDIS_STATUS_SUCCESS && P.SoftwareRadioState != 0;
    CleanupParsedWdiTaskSetRadioStateToIhv(&P);
    if (parsed != NDIS_STATUS_SUCCESS) {
        WifiRequestComplete(Request, NdisToNt(parsed), 0);
        return;
    }
    Complete(Request, STATUS_SUCCESS);      /* M3 */
    if (!on) {
        /* the radio stays up: off means no scans and no connection */
        AbortScan(W);
    }
    if (on != W->RadioOn) {
        W->RadioOn = on;
        R.RadioState.HardwareState = TRUE;
        R.RadioState.SoftwareState = on;
        if (GenerateWdiIndicationRadioStatusFromIhv(&R, 0, &W->Tlv, &tlvLen, &tlv) == NDIS_STATUS_SUCCESS) {
            Indicate(W, WDI_INDICATION_RADIO_STATUS, h.PortId, WDI_TRANSACTION_ID_UNSOLICIT, h.IhvSpecificId,
                     NDIS_STATUS_SUCCESS, tlv, tlvLen);
            FreeGenerated(tlv);
        } else {
            W->IndicationErrors++;
        }
    }
    Indicate(W, WDI_INDICATION_SET_RADIO_STATE_COMPLETE, h.PortId, h.TransactionId, h.IhvSpecificId,
             NDIS_STATUS_SUCCESS, NULL, 0); /* M4 */
}

static VOID
TaskDot11Reset(_In_ PRTW_WIFI W, _In_ WIFIREQUEST Request, _In_ const WDI_MESSAGE_HEADER *H)
{
    WDI_MESSAGE_HEADER h = *H;

    /* The parameters (default MIB, a MAC address) change nothing here: the
     * address stays the chip's. */
    if (!W->HwReady) {
        Complete(Request, STATUS_DEVICE_NOT_READY);
        return;
    }
    Complete(Request, STATUS_SUCCESS);      /* M3 */
    AbortScan(W);
    Indicate(W, WDI_INDICATION_DOT11_RESET_COMPLETE, h.PortId, h.TransactionId, h.IhvSpecificId,
             NDIS_STATUS_SUCCESS, NULL, 0); /* M4 */
}

static VOID
AbortTask(_In_ PRTW_WIFI W, _In_ WIFIREQUEST Request, _In_ const WDI_MESSAGE_HEADER *H, _In_ UINT InLen)
{
    WDI_TASK_ABORT_PARAMETERS P;
    NDIS_STATUS parsed;
    NDIS_OID oid;
    UINT32 tid;

    parsed = ParseWdiAbortTaskToIhv((ULONG)(InLen - sizeof(*H)), (const UINT8 *)(H + 1), &W->Tlv, &P);
    oid = P.CancelParameters.OriginalTaskOID;
    tid = P.CancelParameters.OriginalTransactionId;
    CleanupParsedWdiAbortTaskToIhv(&P);
    if (parsed != NDIS_STATUS_SUCCESS) {
        Complete(Request, STATUS_INVALID_PARAMETER);
        return;
    }
    Complete(Request, STATUS_SUCCESS);
    /* the bare message ID, or the OID form */
    if (W->Scan.Active && tid == W->Scan.Tid && (oid == WDI_TASK_SCAN || oid == WDI_DEFINE_OID(WDI_TASK_SCAN))) {
        AbortScan(W);
    }
}

/* ------------------------------------------------------------ dispatch */

static VOID
Dispatch(_In_ PRTW_WIFI W, _In_ WIFIREQUEST Request)
{
    UINT inLen = 0, outLen = 0;
    PWDI_MESSAGE_HEADER h = (PWDI_MESSAGE_HEADER)WifiRequestGetInOutBuffer(Request, &inLen, &outLen);
    UINT16 id = WifiRequestGetMessageId(Request);

    W->Msgs++;
    if (W->TraceCount < RTW_WIFI_TRACE) {
        W->Trace[W->TraceCount] = id;
    }
    W->TraceCount++;
    if (h == NULL || inLen < sizeof(WDI_MESSAGE_HEADER)) {
        WifiRequestComplete(Request, STATUS_INVALID_PARAMETER, 0);
        return;
    }
    switch (id) {
    case WDI_TASK_SET_RADIO_STATE:
        TaskSetRadioState(W, Request, h, inLen);
        break;
    case WDI_TASK_DOT11_RESET:
        TaskDot11Reset(W, Request, h);
        break;
    case WDI_TASK_SCAN:
        TaskScan(W, Request, h);
        break;
    case WDI_ABORT_TASK:
        AbortTask(W, Request, h, inLen);
        break;
    case WDI_TASK_CONNECT:
        TaskConnect(W, Request);
        break;
    case WDI_TASK_DISCONNECT:
        TaskDisconnect(W, Request, h);
        break;
    case WDI_SET_ADAPTER_CONFIGURATION:
    case WDI_SET_PRIVACY_EXEMPTION_LIST:
    case WDI_SET_DELETE_CIPHER_KEYS:
    case WDI_SET_DEFAULT_KEY_ID:
    case WDI_SET_CONNECTION_QUALITY:
    case WDI_SET_RECEIVE_PACKET_FILTER:
    case WDI_SET_MULTICAST_LIST:
    case WDI_SET_FLUSH_BSS_ENTRY:
        /* accepted, nothing to do before W4b: the address stays the
         * chip's, there are no keys, Windows keeps the network list */
        Complete(Request, STATUS_SUCCESS);
        break;
    default:
        /* SET_ADD_CIPHER_KEYS (W4b), GET_STATISTICS, SET_LOCATION_PRIVACY
         * and the rest */
        W->Unsupported++;
        Complete(Request, STATUS_NOT_SUPPORTED);
        break;
    }
}

/* Any IRQL <= DISPATCH_LEVEL: queue a request for the worker and wake it. */
static BOOLEAN
Queue(_In_ PRTW_WIFI W, _In_ WIFIREQUEST Request, _Out_ NTSTATUS *Fail)
{
    NTSTATUS fail = STATUS_SUCCESS;
    KIRQL irql;

    KeAcquireSpinLock(&W->Lock, &irql);
    if (!W->Accepting) {
        fail = STATUS_DEVICE_NOT_READY;
    } else if (W->RingCount == RTW_WIFI_RING) {
        fail = STATUS_INSUFFICIENT_RESOURCES;
    } else {
        W->Ring[(W->RingHead + W->RingCount) % RTW_WIFI_RING] = Request;
        W->RingCount++;
    }
    KeReleaseSpinLock(&W->Lock, irql);
    *Fail = fail;
    if (!NT_SUCCESS(fail)) {
        InterlockedIncrement((volatile LONG *)&W->Refused);
        return FALSE;
    }
    KeSetEvent(&W->Ctx->WakeEvent, IO_NO_INCREMENT, FALSE);
    return TRUE;
}

static WIFIREQUEST
Pop(_In_ PRTW_WIFI W)
{
    WIFIREQUEST r = NULL;
    KIRQL irql;

    KeAcquireSpinLock(&W->Lock, &irql);
    if (W->RingCount != 0) {
        r = W->Ring[W->RingHead];
        W->RingHead = (W->RingHead + 1) % RTW_WIFI_RING;
        W->RingCount--;
    }
    KeReleaseSpinLock(&W->Lock, irql);
    return r;
}

static VOID
SetAccepting(_In_ PRTW_WIFI W, _In_ BOOLEAN On)
{
    KIRQL irql;

    KeAcquireSpinLock(&W->Lock, &irql);
    W->Accepting = On;
    KeReleaseSpinLock(&W->Lock, irql);
}

/* The worker thread (w4.c), until the device stops. */
extern "C" VOID
RtwWifiRun(_In_ PRTW_DEVICE_CONTEXT Ctx)
{
    PRTW_WIFI W = Ctx->Wifi;

    if (W == NULL) {
        return;
    }
    W->ScanDwellMs = Knob(Ctx, L"ScanDwellMs", 120, 20, 1000);
    W->ScanBands = Knob(Ctx, L"ScanBands", 3, 1, 3);
    W->ScanProbe = Knob(Ctx, L"ScanProbe", 0, 0, 1);
    RtwRegString(Ctx, L"W4Worker", L"running");
    while (!Ctx->WorkerStop) {
        WIFIREQUEST r = Pop(W);

        if (r != NULL) {
            Dispatch(W, r);
        } else {
            LARGE_INTEGER t;

            t.QuadPart = -10000LL * (LONGLONG)ScanWaitMs(W, 1000);
            (VOID)KeWaitForSingleObject(&Ctx->WakeEvent, Executive, KernelMode, FALSE, &t);
        }
        ScanStep(W);
        if (NowMs() - W->LastRecordMs > 5000) {
            W->LastRecordMs = NowMs();
            PutRecords(W);
        }
    }
    /* stopping (suspend, removal): a running scan ends; queued requests
     * are failed by RtwWifiPause (suspend) or ReleaseHardware */
    AbortScan(W);
    PutRecords(W);
    RtwRegString(Ctx, L"W4Worker", L"stopped");
}

/* The worker has stopped: nothing more is taken, and what waits is failed. */
extern "C" VOID
RtwWifiPause(_In_ PRTW_DEVICE_CONTEXT Ctx)
{
    PRTW_WIFI W = Ctx->Wifi;
    WIFIREQUEST r;

    if (W == NULL) {
        return;
    }
    SetAccepting(W, FALSE);
    while ((r = Pop(W)) != NULL) {
        Complete(r, STATUS_DEVICE_NOT_READY);
    }
}

/* SelfManagedIoRestart, before the worker starts again. */
extern "C" VOID
RtwWifiResume(_In_ PRTW_DEVICE_CONTEXT Ctx)
{
    if (Ctx->Wifi != NULL) {
        SetAccepting(Ctx->Wifi, TRUE);
    }
}

/* ReleaseHardware (the worker has stopped). */
extern "C" VOID
RtwWifiReleaseHardware(_In_ PRTW_DEVICE_CONTEXT Ctx)
{
    if (Ctx->Wifi == NULL) {
        return;
    }
    RtwWifiPause(Ctx);
    Ctx->Wifi->HwReady = FALSE;
}

extern "C" VOID
RtwWifiCleanup(_In_ PRTW_DEVICE_CONTEXT Ctx)
{
    PRTW_WIFI W = Ctx->Wifi;

    if (W == NULL) {
        return;
    }
    RtwWifiReleaseHardware(Ctx);
    Ctx->Wifi = NULL;
    ExFreePoolWithTag(W, RTW_WIFI_TAG);
}

/* ------------------------------------------------- WiFiCx: the device */

/* IRQL <= DISPATCH_LEVEL: queue it and wake the worker, nothing else. */
static VOID
RtwEvtWifiSendCommand(_In_ WDFDEVICE Device, _In_ WIFIREQUEST SendRequest)
{
    PRTW_WIFI W = RtwGetContext(Device)->Wifi;
    NTSTATUS fail;

    if (W == NULL) {
        WifiRequestComplete(SendRequest, STATUS_DEVICE_NOT_READY, sizeof(WDI_MESSAGE_HEADER));
        return;
    }
    if (!Queue(W, SendRequest, &fail)) {
        WifiRequestComplete(SendRequest, fail, sizeof(WDI_MESSAGE_HEADER));
    }
}

extern "C" NTSTATUS
RtwWifiPreDeviceCreate(_Inout_ PWDFDEVICE_INIT DeviceInit)
{
    return WifiDeviceInitConfig(DeviceInit);
}

extern "C" NTSTATUS
RtwWifiPostDeviceCreate(_In_ PRTW_DEVICE_CONTEXT Ctx)
{
    WIFI_DEVICE_CONFIG cfg;
    PRTW_WIFI W;
    ULONG wdi = 0;
    NTSTATUS status;

    W = (PRTW_WIFI)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(RTW_WIFI), RTW_WIFI_TAG);
    if (W == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    W->Ctx = Ctx;
    KeInitializeSpinLock(&W->Lock);
    W->RadioOn = TRUE;
    Ctx->Wifi = W;

    /* the WDI version this driver was built for; WdiVersion overrides it */
    (VOID)RtwRegQueryULong(Ctx, L"WdiVersion", &wdi);
    WIFI_DEVICE_CONFIG_INIT(&cfg, wdi != 0 ? wdi : WDI_VERSION_LATEST, RtwEvtWifiSendCommand,
                            RtwEvtWifiCreateAdapter, RtwEvtWifiCreateWifiDirectDevice);
    status = WifiDeviceInitialize(Ctx->Device, &cfg);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    W->Tlv.AllocationContext = 0;
    W->Tlv.PeerVersion = WifiDeviceGetOsWdiVersion(Ctx->Device);
    RtwRegULong(Ctx, L"OsWdiVersion", W->Tlv.PeerVersion);
    RtwRegULong(Ctx, L"DriverWdiVersion", wdi != 0 ? wdi : WDI_VERSION_LATEST);
    return STATUS_SUCCESS;
}

/* Legacy rates in 500 kbit/s units. */
static VOID
FillPhy(_Out_ WIFI_PHY_INFO *Info, _In_ WDI_PHY_TYPE Type, _In_reads_(Count) const UINT16 *Rates, _In_ ULONG Count)
{
    ULONG i;

    Info->PhyType = Type;
    Info->NumberDataRateEntries = Count;
    for (i = 0; i < Count; i++) {
        Info->DataRateList[i].DataRateFlag = WDI_DATA_RATE_RX_RATE | WDI_DATA_RATE_TX_RATE;
        Info->DataRateList[i].DataRateValue = Rates[i];
    }
}

/* PrepareHardware, after W1: the MAC address is known, the radio comes at D0 entry. */
extern "C" NTSTATUS
RtwWifiReportCapabilities(_In_ PRTW_DEVICE_CONTEXT Ctx)
{
    static const UINT16 cck[] = { 2, 4, 11, 22 };
    static const UINT16 erp[] = { 2, 4, 11, 22, 12, 18, 24, 36, 48, 72, 96, 108 };
    static const UINT16 ofdm[] = { 12, 18, 24, 36, 48, 72, 96, 108 };
    static UINT32 width20 = 20;
    static WDI_PHY_TYPE phys24[] = { WDI_PHY_TYPE_HRDSSS, WDI_PHY_TYPE_ERP, WDI_PHY_TYPE_HT };
    static WDI_PHY_TYPE phys5[] = { WDI_PHY_TYPE_OFDM, WDI_PHY_TYPE_HT };
    PRTW_WIFI W = Ctx->Wifi;
    WIFI_DEVICE_CAPABILITIES dev;
    WIFI_STATION_CAPABILITIES sta;
    WIFI_BAND_CAPABILITIES bandCaps;
    WIFI_PHY_CAPABILITIES phyCaps;
    WIFI_BAND_INFO bands[2];
    WDI_CHANNEL_MAPPING_ENTRY chans24[14], chans5[RTW_WIFI_SCAN_CH_MAX];
    DOT11_AUTH_CIPHER_PAIR unicast[1], mgmt[1];
    WIFI_PHY_INFO *phys;
    ULONG i, n24 = 0, n5 = 0;
    NTSTATUS status;

    if (W == NULL) {
        return STATUS_INVALID_DEVICE_STATE;
    }
    SetAccepting(W, TRUE);
    W->HwReady = FALSE;

    RtlZeroMemory(&dev, sizeof(dev));
    dev.Size = sizeof(dev);
    dev.HardwareRadioState = TRUE;
    dev.SoftwareRadioState = W->RadioOn;
    for (i = 0; i < sizeof(dev.FirmwareVersion) - 1 && i < sizeof(Ctx->FwVer) && Ctx->FwVer[i]; i++) {
        dev.FirmwareVersion[i] = (UCHAR)Ctx->FwVer[i];
    }
    dev.NumRxStreams = 2;
    dev.NumTxStreams = 2;
    dev.BluetoothCoexistenceSupport = WDI_BLUETOOTH_COEXISTENCE_PERFORMANCE_MAINTAINED;
    status = WifiDeviceSetDeviceCapabilities(Ctx->Device, &dev);
    RtwRegULong(Ctx, L"WifiDeviceCapsStatus", (ULONG)status);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    /* open only until W4b brings connections and keys */
    unicast[0].AuthAlgoId = DOT11_AUTH_ALGO_80211_OPEN;
    unicast[0].CipherAlgoId = DOT11_CIPHER_ALGO_NONE;
    mgmt[0] = unicast[0];
    RtlZeroMemory(&sta, sizeof(sta));
    sta.Size = sizeof(sta);
    sta.ScanSSIDListSize = 1;
    sta.DesiredSSIDListSize = 1;
    sta.PrivacyExemptionListSize = 8;
    sta.KeyMappingTableSize = 4;
    sta.DefaultKeyTableSize = 4;
    sta.WEPKeyValueMaxLength = 0;           /* no WEP */
    sta.MaxNumPerSTA = 4;
    sta.SupportedQOSFlags = 0;
    sta.HostFIPSModeImplemented = 0;
    sta.MFPCapable = 0;
    sta.AutoPowerSaveMode = FALSE;
    sta.BSSListCachemanagement = FALSE;     /* Windows keeps the network list */
    sta.ConnectBSSSelectionOverride = FALSE;
    sta.NumSupportedUnicastAlgorithms = 1;
    sta.UnicastAlgorithmsList = unicast;
    sta.NumSupportedMulticastDataAlgorithms = 1;
    sta.MulticastDataAlgorithmsList = unicast;
    sta.NumSupportedMulticastMgmtAlgorithms = 1;
    sta.MulticastMgmtAlgorithmsList = mgmt;
    status = WifiDeviceSetStationCapabilities(Ctx->Device, &sta);
    RtwRegULong(Ctx, L"WifiStationCapsStatus", (ULONG)status);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    /* the channels the scan visits (rtw_scan_channels) */
    for (i = 0; i < rtw_scan_channel_count; i++) {
        UCHAR ch = rtw_scan_channels[i];

        if (ch <= 14 && n24 < RTL_NUMBER_OF(chans24)) {
            chans24[n24].ChannelNumber = ch;
            chans24[n24].ChannelCenterFrequency = 2407 + 5u * ch;
            n24++;
        } else if (ch > 14 && n5 < RTL_NUMBER_OF(chans5)) {
            chans5[n5].ChannelNumber = ch;
            chans5[n5].ChannelCenterFrequency = 5000 + 5u * ch;
            n5++;
        }
    }
    RtlZeroMemory(bands, sizeof(bands));
    bands[0].BandID = WDI_BAND_ID_2400;
    bands[0].BandState = TRUE;
    bands[0].NumValidPhyTypes = (ULONG)RTL_NUMBER_OF(phys24);
    bands[0].ValidPhyTypeList = phys24;
    bands[0].NumValidChannelTypes = n24;
    bands[0].ValidChannelTypes = chans24;
    bands[0].NumChannelWidths = 1;
    bands[0].ChannelWidthList = &width20;
    bands[1].BandID = WDI_BAND_ID_5000;
    bands[1].BandState = TRUE;
    bands[1].NumValidPhyTypes = (ULONG)RTL_NUMBER_OF(phys5);
    bands[1].ValidPhyTypeList = phys5;
    bands[1].NumValidChannelTypes = n5;
    bands[1].ValidChannelTypes = chans5;
    bands[1].NumChannelWidths = 1;
    bands[1].ChannelWidthList = &width20;
    RtlZeroMemory(&bandCaps, sizeof(bandCaps));
    bandCaps.Size = sizeof(bandCaps);
    bandCaps.NumBands = 2;
    bandCaps.BandInfoList = bands;
    status = WifiDeviceSetBandCapabilities(Ctx->Device, &bandCaps);
    RtwRegULong(Ctx, L"WifiBandCapsStatus", (ULONG)status);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    /* WIFI_PHY_INFO holds 126 rates each: too big for the stack */
    phys = (WIFI_PHY_INFO *)ExAllocatePool2(POOL_FLAG_NON_PAGED, 4 * sizeof(WIFI_PHY_INFO), RTW_WIFI_TAG);
    if (phys == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    FillPhy(&phys[0], WDI_PHY_TYPE_HRDSSS, cck, (ULONG)RTL_NUMBER_OF(cck));
    FillPhy(&phys[1], WDI_PHY_TYPE_ERP, erp, (ULONG)RTL_NUMBER_OF(erp));
    FillPhy(&phys[2], WDI_PHY_TYPE_HT, erp, (ULONG)RTL_NUMBER_OF(erp));
    FillPhy(&phys[3], WDI_PHY_TYPE_OFDM, ofdm, (ULONG)RTL_NUMBER_OF(ofdm));
    RtlZeroMemory(&phyCaps, sizeof(phyCaps));
    phyCaps.Size = sizeof(phyCaps);
    phyCaps.NumPhyTypes = 4;
    phyCaps.PhyInfoList = phys;
    status = WifiDeviceSetPhyCapabilities(Ctx->Device, &phyCaps);
    ExFreePoolWithTag(phys, RTW_WIFI_TAG);  /* WiFiCx keeps its own copy */
    RtwRegULong(Ctx, L"WifiPhyCapsStatus", (ULONG)status);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    W->HwReady = TRUE;
    return STATUS_SUCCESS;
}

/* WiFiCx asks for the station port after PrepareHardware. PASSIVE_LEVEL. */
static NTSTATUS
RtwEvtWifiCreateAdapter(_In_ WDFDEVICE Device, _Inout_ NETADAPTER_INIT *AdapterInit)
{
    PRTW_DEVICE_CONTEXT ctx = RtwGetContext(Device);
    PRTW_WIFI W = ctx->Wifi;
    NTSTATUS status;

    if (W == NULL || WifiAdapterInitGetType(AdapterInit) != WIFI_ADAPTER_EXTENSIBLE_STATION) {
        return STATUS_NOT_SUPPORTED;        /* no Wi-Fi Direct roles */
    }
    if (!W->HwReady) {
        return STATUS_DEVICE_NOT_READY;
    }
    status = RtwNetCreateAdapter(ctx, AdapterInit);
    if (NT_SUCCESS(status)) {
        status = WifiAdapterInitialize(ctx->Adapter);
    }
    if (NT_SUCCESS(status)) {
        status = RtwNetStart(ctx);
    }
    RtwRegULong(ctx, L"AdapterStartStatus", (ULONG)status);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    W->PortId = (UINT16)WifiAdapterGetPortId(ctx->Adapter);
    W->AdapterUp = TRUE;
    RtwRegULong(ctx, L"WdiPortId", W->PortId);
    return STATUS_SUCCESS;
}

static NTSTATUS
RtwEvtWifiCreateWifiDirectDevice(_In_ WDFDEVICE Device, _Inout_ WIFIDIRECT_DEVICE_INIT *WifiDirectDeviceInit)
{
    UNREFERENCED_PARAMETER(Device);
    UNREFERENCED_PARAMETER(WifiDirectDeviceInit);
    return STATUS_NOT_SUPPORTED;
}
