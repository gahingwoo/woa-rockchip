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
#include "../../include/cx_padded.h"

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

/*
 * W4Speed, W4SpeedRx, W4SpeedTx: the data path since the last record that
 * had traffic (about 5 s), and what is set. Kept while the link is idle.
 */
static VOID
PutSpeed(_In_ PRTW_WIFI W)
{
    static const WCHAR *const modes[] = { L"legacy", L"HT", L"VHT", L"HE" };
    PRTW_DEVICE_CONTEXT ctx = W->Ctx;
    ULONG ms = NowMs() - W->SpeedMs, frames, ppdus, txf, dpcs, rxqs, nrpt, i, st[4];
    ULONG64 dpc, txb, rxb, us;
    LARGE_INTEGER freq;
    rtw_perf p;
    rtw_ro ro[2];
    rtw_ra_rpt r;
    u8 raw[16];

    if (!RtwInterruptConnected(ctx) || ms < 1000) {
        return;
    }
    WdfInterruptAcquireLock(ctx->Interrupt);
    p = ctx->Perf;
    frames = p.rx_frames - W->SpeedPerf.rx_frames;
    txf = ctx->TxDataFrames - W->SpeedTxFrames;
    if (frames + txf < 100) {
        W->SpeedPerf = p;               /* idle: the last busy record stays */
        ctx->Perf.rx_agg_max = 0;
        ctx->DpcMaxUs = 0;
        W->SpeedTxFrames = ctx->TxDataFrames;
        W->SpeedTxBytes = ctx->TxBytes;
        W->SpeedTxQueued = ctx->TxQueued;
        W->SpeedDpcQpc = ctx->DpcQpc;
        W->SpeedDpcs = ctx->Core.irq.dpc;
        W->SpeedRxq = ctx->Core.irq.rxq_pkts;
        RtlCopyMemory(W->SpeedStatus, ctx->TxStatus, sizeof(W->SpeedStatus));
        WdfInterruptReleaseLock(ctx->Interrupt);
        W->SpeedMs = NowMs();
        return;
    }
    ctx->Perf.rx_agg_max = 0;
    dpc = ctx->DpcQpc;
    dpcs = ctx->Core.irq.dpc;
    rxqs = ctx->Core.irq.rxq_pkts;
    i = ctx->DpcMaxUs;
    ctx->DpcMaxUs = 0;
    ro[0] = ctx->Ro[0];
    ro[1] = ctx->Ro[1];
    nrpt = ctx->W2.ra_rpts;
    RtlCopyMemory(raw, ctx->W2.ra_rpt, sizeof(raw));
    RtlCopyMemory(st, ctx->TxStatus, sizeof(st));
    WdfInterruptReleaseLock(ctx->Interrupt);

    txb = ctx->TxBytes - W->SpeedTxBytes;
    rxb = p.rx_bytes - W->SpeedPerf.rx_bytes;
    ppdus = p.rx_ppdus - W->SpeedPerf.rx_ppdus;
    (VOID)KeQueryPerformanceCounter(&freq);
    us = (dpc - W->SpeedDpcQpc) * 1000000 / (ULONG64)freq.QuadPart;
    RtwRegString(ctx, L"W4SpeedRx",
                 L"%u ms: %u frames, %u.%u Mbit/s; %s MCS %u x %u streams, %u MHz, SGI %u, average rate %u kb/s; "
                 L"%u.%u frames per PPDU (most %u); retried %u; reorder: gaps %u, given up %u, lost %u, late %u, "
                 L"resync %u",
                 ms, frames, (ULONG)(rxb * 8 / ms / 1000), (ULONG)(rxb * 8 / ms / 100 % 10), modes[p.rx_mode & 3],
                 p.rx_mcs, p.rx_nss, 20u << (p.rx_bw & 3), p.rx_sgi,
                 frames ? (ULONG)((p.rx_kbps_sum - W->SpeedPerf.rx_kbps_sum) / frames) : 0, ppdus ? frames / ppdus : 0,
                 ppdus ? frames * 10 / ppdus % 10 : 0, p.rx_agg_max, p.rx_retry - W->SpeedPerf.rx_retry,
                 ro[0].gaps + ro[1].gaps, ro[0].timeouts + ro[1].timeouts, ro[0].holes + ro[1].holes,
                 ro[0].old + ro[1].old, ro[0].resync + ro[1].resync);
    RtlZeroMemory(&r, sizeof(r));
    if (nrpt != 0) {
        (VOID)rtw_parse_ra_rpt(raw, sizeof(raw), &r);
    }
    RtwRegString(ctx, L"W4SpeedTx",
                 L"%u ms: %u frames, %u.%u Mbit/s; %s rate %u, %u MHz, GI %u, %u kb/s, retry ratio %u; "
                 L"queue %u frames on average (the most one aggregate can hold), block ack %u; given back: done %u, "
                 L"retry limit %u, lifetime %u, dropped %u",
                 ms, txf, (ULONG)(txb * 8 / ms / 1000), (ULONG)(txb * 8 / ms / 100 % 10), modes[r.mode & 3], r.rate,
                 20u << (r.bw & 3), r.giltf, r.kbps, r.retry,
                 txf ? (ctx->TxQueued - W->SpeedTxQueued) / txf : 0, ctx->BaTxState == 2, st[0] - W->SpeedStatus[0],
                 st[1] - W->SpeedStatus[1], st[2] - W->SpeedStatus[2], st[3] - W->SpeedStatus[3]);
    RtwRegString(ctx, L"W4Speed",
                 L"SpeedUp %u, RX buffers %u, reorder %u ms, LDPC %u STBC %u, association table %u, EDCA %08X; "
                 L"DPC %u us for %u buffers in %u runs (longest %u us)",
                 ctx->SpeedUp, (ULONG)ctx->Core.rx[RTW89_RXCH_RXQ].len, ctx->RxReorderMs, ctx->TxLdpc, ctx->TxStbc,
                 W->AssocTable, ctx->Sta.edca_be, (ULONG)us, rxqs - W->SpeedRxq, dpcs - W->SpeedDpcs, i);
    W->SpeedPerf = p;
    W->SpeedTxFrames += txf;
    W->SpeedTxBytes += txb;
    W->SpeedTxQueued = ctx->TxQueued;
    W->SpeedDpcQpc = dpc;
    W->SpeedDpcs = dpcs;
    W->SpeedRxq = rxqs;
    RtlCopyMemory(W->SpeedStatus, st, sizeof(st));
    W->SpeedMs = NowMs();
}

static VOID
PutRecords(_In_ PRTW_WIFI W)
{
    PRTW_DEVICE_CONTEXT ctx = W->Ctx;
    WCHAR text[RTW_WIFI_TRACE * 5 + 1];
    PWCHAR p = text;
    size_t left = RTL_NUMBER_OF(text);
    ULONG i, n = W->TraceCount < RTW_WIFI_TRACE ? W->TraceCount : RTW_WIFI_TRACE;
    ULONG first = W->TraceCount - n;

    text[0] = 0;
    for (i = 0; i < n; i++) {
        (VOID)RtlStringCchPrintfExW(p, left, &p, &left, 0, L"%u ", (unsigned)W->Trace[(first + i) % RTW_WIFI_TRACE]);
    }
    RtwRegString(ctx, L"WdiTrace", L"%s", text);
    RtwRegULong(ctx, L"WdiMessages", W->Msgs);
    RtwRegString(ctx, L"WdiSlowest", L"message %u took %u ms on the worker; the longest pump %u ms",
                 W->SlowestId, W->SlowestMs, ctx->TxPumpMaxMs);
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
    RtwRegULong(ctx, L"KeyEapolWaitMs", W->KeyEapolWaitMs);
    RtwRegULong(ctx, L"LinkRssi", ctx->Linked ? (ULONG)W->ConnRssi : 0);
    RtwRegString(ctx, L"W4Link", L"linked %u, connected %u, ch %u, AKM %u, step '%S'; joins %u (failed %u), auth tries %u "
                                 L"(last status %u), assoc tries %u (last status %u), H2C %u (errors %u)",
                 ctx->Linked, W->Connected, W->ConnChannel, W->ConnAkm, W->ConnStep, W->Joins, W->JoinFailures,
                 W->AuthTries, W->LastAuthStatus, W->AssocTries, W->LastAssocStatus, ctx->Sta.h2c_sent,
                 ctx->Sta.h2c_errors);
    RtwRegString(ctx, L"W4Rate", L"RA %u (status %d), mode %u, streams %u, SGI %u, STBC %u, LDPC %u, mask %08X%08X, "
                                 L"start level %u; ADDBA requests %u (accepted %u), DELBA %u, BA CAM TIDs %u %u, "
                                 L"action frames %u",
                 ctx->RaOn, (LONG)W->RaStatus, W->Ra.mode, W->Ra.ss_num + 1u, W->Ra.sgi, W->Ra.stbc, W->Ra.ldpc,
                 (ULONG)(W->Ra.mask >> 32), (ULONG)W->Ra.mask, W->Ra.init_lv, W->AddbaReqs, W->AddbaAccepted,
                 W->Delbas, (ULONG)W->BaTid[0], (ULONG)W->BaTid[1], W->ActionFrames);
    {
        const rtw_wd_pool *a0 = &ctx->Core.wd[RTW89_TXCH_ACH0];
        ULONG hw = ctx->RadioReady ? rtw_pci_txbd_hw_idx(&ctx->Core, RTW89_TXCH_ACH0) : 0;

        RtwRegString(ctx, L"W4TxRing", L"ACH0 BD wp %u hw %u, pages busy %u (max %u) of %u, sent %u released %u, "
                                       L"pool full %u, release wakes %u, pumps %u, FIFO %u, last release %u ms ago",
                     (ULONG)ctx->Core.tx[RTW89_TXCH_ACH0].wp, hw, a0->busy, ctx->TxBusyMax, (ULONG)a0->slots,
                     a0->sent, a0->released, ctx->TxPoolFull, ctx->TxReleaseWakes, ctx->TxPumps,
                     rtw_fq_count(&ctx->TxData), NowMs() - ctx->LastReleaseMs);
    }
    {
        rtw_ra_rpt r;
        u8 raw[16] = { 0 };
        ULONG nrpt = 0;

        /* the worker's first record is before D0 entry: no interrupt, no report yet */
        if (RtwInterruptConnected(ctx)) {
            WdfInterruptAcquireLock(ctx->Interrupt);
            nrpt = ctx->W2.ra_rpts;
            RtlCopyMemory(raw, ctx->W2.ra_rpt, sizeof(raw));
            WdfInterruptReleaseLock(ctx->Interrupt);
        }
        RtlZeroMemory(&r, sizeof(r));
        if (nrpt != 0) {
            (VOID)rtw_parse_ra_rpt(raw, sizeof(raw), &r);
        }
        RtwRegString(ctx, L"W4RateNow", L"firmware RA reports %u, last: MAC ID %u mode %u (0 legacy, 1 HT) rate %u "
                                        L"GI/LTF %u BW %u = %u kb/s; TX aggregation state %u (0 none, 1 asked, 2 on, "
                                        L"3 refused), size %u, density %u, ADDBA tries %u status %u, sessions %u, "
                                        L"DELBA %u, aggregated frames %u, QoS %u",
                     nrpt, r.macid, r.mode, r.rate, r.giltf, r.bw, r.kbps, ctx->BaTxState, ctx->BaTxAggNum,
                     ctx->BaTxDensity, W->BaTxTries, W->BaTxStatus, W->BaTxStarts, W->BaTxDelbas, ctx->TxAggFrames,
                     ctx->TxQos);
    }
    RtwRegString(ctx, L"W4Rx", L"retried frames %u, duplicates dropped %u, replays dropped %u; TX drops not linked %u, too big %u; "
                               L"last deauth/disassoc from the AP: subtype %u reason %u",
                 ctx->RxDup.retries, ctx->RxDup.dups, ctx->RxPn.replays, ctx->TxDropsNotLinked, ctx->TxDropsTooBig,
                 W->LastDeauthSubtype, W->LastDeauthReason);
    RtwRegString(ctx, L"W4Data", L"rx data %u (to Windows %u, dropped %u, EAPOL %u), tx data %u (errors %u, EAPOL %u), "
                                 L"tx mgmt %u; keys %u (errors %u, last 0x%08X), pairwise %u; disassociations %u, "
                                 L"peer deauth %u, beacon loss %u",
                 ctx->RxDataFrames, ctx->RxDelivered, ctx->RxDataDrops, ctx->RxEapol, ctx->TxDataFrames,
                 ctx->TxDataErrors, ctx->TxEapol, ctx->TxMgmtFrames, W->Keys, W->KeyErrors, W->LastKeyStatus,
                 ctx->Sta.ptk_valid, W->Disassociations, W->PeerDeauths, W->BeaconLosses);
    {
        const rtw_wd_pool *pool = &ctx->Core.wd[RTW89_TXCH_CH8];
        const rtw_scan_store *s = ctx->ScanStore;
        ULONG k, probeResp = 0;

        for (k = 0; k < s->count && !W->ScanRadio; k++) {
            probeResp += s->e[k].probe_resp;
        }
        RtwRegString(ctx, L"W4Tx", L"probe requests %u (errors %u), CH8 sent %u released %u busy %u full %u "
                                   L"bad %u; status done %u, retry limit %u, lifetime %u, MAC ID drop %u; "
                                   L"last scan: %u BSS from probe responses; probe rounds %u (DFS after a beacon %u, "
                                   L"DFS silent %u), SSIDs asked %u, channels %u",
                     ctx->ProbesSent, ctx->ProbeErrors, pool->sent, pool->released, pool->busy, pool->full,
                     pool->bad_release,
                     ctx->TxStatus[0], ctx->TxStatus[1], ctx->TxStatus[2], ctx->TxStatus[3], probeResp,
                     W->ProbeRounds, W->ProbeRoundsDfs, W->ProbeRoundsSkipped, W->ScanSsidCount,
                     W->ScanChannelsAsked);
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

static BOOLEAN
IsDfs(_In_ UCHAR Channel)
{
    return Channel >= 52 && Channel <= 144;
}

/* a wildcard probe request, then one per requested SSID, on the current channel */
static VOID
ProbeRound(_In_ PRTW_WIFI W, _In_ UCHAR Channel)
{
    PRTW_DEVICE_CONTEXT ctx = W->Ctx;
    UCHAR frame[96];
    u8 band = Channel > 14 ? RTW89_BAND_5G : RTW89_BAND_2G;
    ULONG i;
    u32 n;

    n = rtw_build_probe_req(frame, sizeof(frame), ctx->Core.mac_addr, (const u8 *)"", 0, band);
    if (n == 0 || RtwTxMgmt(ctx, frame, (USHORT)n) != RTW_OK) {
        ctx->ProbeErrors++;
    } else {
        ctx->ProbesSent++;
    }
    for (i = 0; i < W->ScanSsidCount; i++) {
        n = rtw_build_probe_req(frame, sizeof(frame), ctx->Core.mac_addr, W->ScanSsid[i], W->ScanSsidLen[i], band);
        if (n == 0 || RtwTxMgmt(ctx, frame, (USHORT)n) != RTW_OK) {
            ctx->ProbeErrors++;
        } else {
            ctx->ProbesSent++;
        }
    }
    W->ProbeRounds++;
}

static ULONG
BeaconsHeard(_In_ PRTW_DEVICE_CONTEXT Ctx)
{
    ULONG n;

    WdfInterruptAcquireLock(Ctx->Interrupt);
    n = Ctx->W2.beacons;
    WdfInterruptReleaseLock(Ctx->Interrupt);
    return n;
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
        /* a DFS channel: probe once something was heard on it */
        if (W->ScanProbePending && BeaconsHeard(W->Ctx) != W->ScanBeacons0) {
            W->ScanProbePending = FALSE;
            W->ProbeRoundsDfs++;
            ProbeRound(W, W->ScanCh[W->ScanIdx]);
        }
        return;
    }
    if (W->ScanProbePending) {
        W->ScanProbePending = FALSE;
        W->ProbeRoundsSkipped++;    /* a DFS channel that stayed silent: no TX there */
    }
    for (;;) {
        W->ScanIdx = W->ScanIdx == MAXULONG ? 0 : W->ScanIdx + 1;
        if (W->ScanIdx >= W->ScanChCount) {
            ScanFinish(W, NDIS_STATUS_SUCCESS);
            return;
        }
        if (RtwScanChannel(W->Ctx, W->ScanCh[W->ScanIdx]) == RTW_OK) {
            UCHAR ch = W->ScanCh[W->ScanIdx];

            /* active scanning: at once outside DFS, after a beacon on DFS channels */
            if ((W->ScanActive || W->ScanProbe) && !W->Ctx->Linked) {
                if (IsDfs(ch)) {
                    W->ScanBeacons0 = BeaconsHeard(W->Ctx);
                    W->ScanProbePending = TRUE;
                } else {
                    ProbeRound(W, ch);
                }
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
    if (spent >= W->ScanDwellMs) {
        return 1;
    }
    /* waiting to hear a DFS channel before probing: look every 10 ms */
    return W->ScanProbePending && W->ScanDwellMs - spent > 10 ? 10 : W->ScanDwellMs - spent;
}

/* in the requested channel list (none given: every channel) */
static BOOLEAN
Asked(_In_ const WDI_SCAN_PARAMETERS *P, _In_ UCHAR Channel)
{
    UINT32 b, c;
    BOOLEAN any = FALSE;

    if (!P->Optional.BandChannelList_IsPresent) {
        return TRUE;
    }
    for (b = 0; b < P->BandChannelList.ElementCount; b++) {
        const WDI_SCAN_BAND_CHANNEL_LIST_CONTAINER *e = &P->BandChannelList.pElements[b];

        for (c = 0; c < e->ChannelList.ElementCount; c++) {
            any = TRUE;
            if (e->ChannelList.pElements[c] == Channel) {
                return TRUE;
            }
        }
    }
    return !any;
}

static VOID
TaskScan(_In_ PRTW_WIFI W, _In_ WIFIREQUEST Request, _In_ const WDI_MESSAGE_HEADER *H, _In_ UINT InLen)
{
    WDI_SCAN_PARAMETERS P;
    NDIS_STATUS parsed;
    ULONG i, n = 0;

    if (!W->HwReady || !W->RadioOn || W->Scan.Active) {
        Complete(Request, W->Scan.Active ? STATUS_DEVICE_BUSY : STATUS_DEVICE_NOT_READY);
        return;
    }
    if (!RtwWaitRadio(W->Ctx, RTW_WIFI_RADIO_WAIT_MS)) {
        Complete(Request, STATUS_DEVICE_NOT_READY);
        return;
    }
    /* the SSIDs to probe for (a hidden network's profile) and the channels */
    parsed = ParseWdiTaskScanToIhv((ULONG)(InLen - sizeof(*H)), (const UINT8 *)(H + 1), &W->Tlv, &P);
    W->ScanSsidCount = 0;
    if (parsed == NDIS_STATUS_SUCCESS) {
        for (i = 0; i < P.SSIDList.ElementCount && W->ScanSsidCount < RTW_WIFI_SCAN_SSIDS; i++) {
            ULONG len = P.SSIDList.pElements[i].ElementCount;

            if (len == 0 || len > 32) {
                continue;
            }
            RtlCopyMemory(W->ScanSsid[W->ScanSsidCount], P.SSIDList.pElements[i].pElements, len);
            W->ScanSsidLen[W->ScanSsidCount] = (UCHAR)len;
            W->ScanSsidCount++;
        }
    }
    if (W->Ctx->Linked) {
        /* connected: listen on the link's channel only, the link stays up
         * (no off-channel scanning yet, so no roaming candidates) */
        W->ScanCh[n++] = W->ConnChannel;
    }
    for (i = 0; !W->Ctx->Linked && i < rtw_scan_channel_count && n < RTW_WIFI_SCAN_CH_MAX; i++) {
        UCHAR ch = rtw_scan_channels[i];

        if (((ch <= 14 && (W->ScanBands & 1)) || (ch > 14 && (W->ScanBands & 2))) &&
            (parsed != NDIS_STATUS_SUCCESS || Asked(&P, ch))) {
            W->ScanCh[n++] = ch;
        }
    }
    CleanupParsedWdiTaskScanToIhv(&P);
    W->ScanChannelsAsked = n;
    if (n == 0) {
        Complete(Request, STATUS_INVALID_PARAMETER);    /* none of the channels asked for */
        return;
    }
    W->ScanChCount = n;
    W->ScanIdx = MAXULONG;
    W->ScanProbePending = FALSE;
    W->ScanTasks++;
    TaskStart(&W->Scan, H);
    RtwScanBegin(W->Ctx);
    W->ScanRadio = TRUE;
    Complete(Request, STATUS_SUCCESS);      /* M3; M4 after the last channel */
    ScanStep(W);                            /* the first channel now */
}

/* ------------------------------------------------------------- connect */

static VOID AbortScan(_In_ PRTW_WIFI W);

/*
 * The AKM this driver uses for a network, from its RSN element: 2 (PSK)
 * or 1 (802.1X) when Windows allows it and the AP offers it with CCMP as
 * pairwise cipher; 0 for an open network (no RSN element, privacy bit
 * clear); MAXUINT32 when it cannot be joined (WEP, WPA1, TKIP, SAE...).
 */
static UINT32
BssAkm(_In_reads_(Len) const UCHAR *Body, _In_ ULONG Len, _In_ BOOLEAN Open, _In_ BOOLEAN Psk, _In_ BOOLEAN Eap)
{
    const u8 *ie = rtw_ie_find(Body, Len, 12, 48);
    ULONG n, i, pos, end;
    BOOLEAN ccmp = FALSE, a1 = FALSE, a2 = FALSE;

    if (ie == NULL) {
        return (Len >= 12 && (Body[10] & 0x10) == 0 && Open) ? 0 : MAXUINT32;
    }
    end = 2u + ie[1];
    if (end < 2 + 8 + 2) {
        return MAXUINT32;
    }
    pos = 2 + 2 + 4;                        /* version, group cipher */
    n = (ULONG)ie[pos] | (ULONG)ie[pos + 1] << 8;
    pos += 2;
    for (i = 0; i < n && pos + 4 <= end; i++, pos += 4) {
        ccmp = ccmp || (ie[pos] == 0x00 && ie[pos + 1] == 0x0F && ie[pos + 2] == 0xAC && ie[pos + 3] == 4);
    }
    if (pos + 2 > end) {
        return MAXUINT32;
    }
    n = (ULONG)ie[pos] | (ULONG)ie[pos + 1] << 8;
    pos += 2;
    for (i = 0; i < n && pos + 4 <= end; i++, pos += 4) {
        if (ie[pos] == 0x00 && ie[pos + 1] == 0x0F && ie[pos + 2] == 0xAC) {
            a1 = a1 || ie[pos + 3] == 1;
            a2 = a2 || ie[pos + 3] == 2;
        }
    }
    if (!ccmp) {
        return MAXUINT32;
    }
    if (a2 && Psk) {
        return 2;
    }
    if (a1 && Eap) {
        return 1;
    }
    return MAXUINT32;
}

static VOID
Step(_In_ PRTW_WIFI W, _In_ PCSTR Text)
{
    (VOID)RtlStringCchCopyA(W->ConnStep, sizeof(W->ConnStep), Text);
}

static BOOLEAN SsidHidden(_In_reads_(Len) const UCHAR *Body, _In_ ULONG Len);

/* what the last join heard on its channel */
static VOID
PutJoin(_In_ PRTW_WIFI W)
{
    PRTW_DEVICE_CONTEXT ctx = W->Ctx;
    WCHAR seen[4 * 19 + 1];
    PWCHAR p = seen;
    size_t left = RTL_NUMBER_OF(seen);
    ULONG i;

    seen[0] = 0;
    for (i = 0; i < ctx->JoinSeenCount && i < 4; i++) {
        const UCHAR *m = ctx->JoinSeen[i];

        (VOID)RtlStringCchPrintfExW(p, left, &p, &left, 0, L"%s%02X:%02X:%02X:%02X:%02X:%02X", i ? L" " : L"",
                                    m[0], m[1], m[2], m[3], m[4], m[5]);
    }
    RtwRegString(ctx, L"W4Join",
                 L"target %02X:%02X:%02X:%02X:%02X:%02X ch %u, step '%S': frames %u, beacons/probe responses %u "
                 L"from %s; target beacons %u, probe responses %u, fallback %u, hidden SSID %u",
                 ctx->ConnBssid[0], ctx->ConnBssid[1], ctx->ConnBssid[2], ctx->ConnBssid[3], ctx->ConnBssid[4],
                 ctx->ConnBssid[5], W->ConnChannel, W->ConnStep, ctx->JoinFrames, ctx->JoinBeacons,
                 seen[0] ? seen : L"none", ctx->JoinTargetBeacons, ctx->JoinTargetProbeResp, W->JoinFallback,
                 SsidHidden(W->ConnBody, W->ConnBodyLen));
}

/*
 * The next management frame from our AP with this subtype, within Ms;
 * TRUE with W->Mgmt and *Len (no FCS). A deauthentication or
 * disassociation meanwhile ends the wait (FALSE).
 */
static BOOLEAN
WaitMgmt(_In_ PRTW_WIFI W, _In_ ULONG Subtype, _In_ ULONG Ms, _Out_ ULONG *Len)
{
    PRTW_DEVICE_CONTEXT ctx = W->Ctx;
    ULONG start = NowMs();

    *Len = 0;
    while (NowMs() - start < Ms && !ctx->WorkerStop) {
        const u8 *f;
        u32 len = 0, sub = 0;

        WdfInterruptAcquireLock(ctx->Interrupt);
        f = rtw_fq_peek(&ctx->RxMgmt, &len, NULL);
        if (f != NULL) {
            if (len > sizeof(W->Mgmt)) {
                len = sizeof(W->Mgmt);
            }
            RtlCopyMemory(W->Mgmt, f, len);
            rtw_fq_pop(&ctx->RxMgmt);
        }
        WdfInterruptReleaseLock(ctx->Interrupt);
        if (f == NULL) {
            RtwDelayMs(2);
            continue;
        }
        sub = (W->Mgmt[0] >> 4) & 15u;
        if (sub == Subtype && len >= 24 + 6) {
            *Len = len;
            return TRUE;
        }
        if (sub == 10 || sub == 12) {
            return FALSE;
        }
    }
    return FALSE;
}

static BOOLEAN
WaitBeacon(_In_ PRTW_WIFI W, _In_ ULONG Ms)
{
    ULONG start = NowMs();

    while (!W->Ctx->BeaconSeen && NowMs() - start < Ms && !W->Ctx->WorkerStop) {
        RtwDelayMs(5);
    }
    return W->Ctx->BeaconSeen != 0;
}

static VOID
ForgetBss(_In_ PRTW_DEVICE_CONTEXT Ctx)
{
    InterlockedExchange(&Ctx->ConnBssidSet, 0);
    WdfInterruptAcquireLock(Ctx->Interrupt);
    Ctx->RxMgmt.head = Ctx->RxMgmt.tail;
    WdfInterruptReleaseLock(Ctx->Interrupt);
}

/*
 * One BSS: its channel, its BSSID in the address CAM, a beacon heard
 * (no transmission before that: DFS channels and good manners), open
 * system authentication, the association request with our elements, and
 * the firmware told about the link. RTW_OK or the step's error.
 */
/* the body names no SSID (missing, empty or zeros): a hidden network */
static BOOLEAN
SsidHidden(_In_reads_(Len) const UCHAR *Body, _In_ ULONG Len)
{
    const u8 *ie = rtw_ie_find(Body, Len, 12, 0);
    ULONG i;

    if (ie == NULL || ie[1] == 0) {
        return TRUE;
    }
    for (i = 0; i < ie[1]; i++) {
        if (ie[2 + i] != 0) {
            return FALSE;
        }
    }
    return TRUE;
}

static int
Join(_In_ PRTW_WIFI W, _In_reads_(6) const UCHAR *Bssid, _In_ UCHAR Channel, _In_ UINT32 Akm,
     _In_reads_(BodyLen) const UCHAR *Body, _In_ ULONG BodyLen)
{
    BOOLEAN hidden = SsidHidden(Body, BodyLen) && W->ConnSsidLen != 0;
    PRTW_DEVICE_CONTEXT ctx = W->Ctx;
    rtw_dev *d = &ctx->Core;
    UCHAR frame[24 + 4 + 512], ies[512];
    ULONG len, tries;
    u32 n, ieLen = 0;
    u16 capab, status, aid;
    int ret;

    W->Joins++;
    if (!ctx->Sta.created) {
        Step(W, "station create");
        ret = rtw_sta_create(d, &ctx->Sta, d->mac_addr);
        if (ret != RTW_OK) {
            return ret;
        }
    }
    Step(W, "channel");
    W->LinkBw = rtw_width_from_body(Body, BodyLen, Channel,
                                    (u8)(W->ChannelWidth >= 80 ? RTW_BW_80 : W->ChannelWidth >= 40 ? RTW_BW_40 : RTW_BW_20));
    W->LinkVht = rtw_link_vht(Body, BodyLen, Channel, W->LinkBw, W->PhyMode) != 0;
    ret = RtwJoinChannel(ctx, Channel, W->LinkBw, W->Iqk != 0);
    if (ret != RTW_OK) {
        return ret;
    }
    Step(W, "bssid");
    RtlCopyMemory(ctx->ConnBssid, Bssid, 6);
    InterlockedExchange(&ctx->BeaconSeen, 0);
    ForgetBss(ctx);
    InterlockedExchange(&ctx->ConnBssidSet, 1);
    ret = rtw_sta_set_bssid(d, &ctx->Sta, Bssid);
    if (ret != RTW_OK) {
        return ret;
    }
    /* every frame to the host while joining (the hardware's address and
     * beacon checks are not relied on), and a record of what was heard */
    RtwJoinWatch(ctx, TRUE, FALSE);
    Step(W, "beacon");
    W->JoinFallback = FALSE;
    if (!WaitBeacon(W, 1500)) {
        BOOLEAN probeResp = FALSE, heard = RtwScanHeard(ctx, Bssid, &probeResp);

        /* no beacon by BSSID: if the last scan heard it, and the channel is
         * not DFS or is in use (beacons from others), ask with a directed
         * and a wildcard probe and take its probe response instead */
        if (!heard || (IsDfs(Channel) && ctx->JoinBeacons == 0)) {
            return RTW_ETIMEOUT;
        }
        Step(W, "probe for a silent AP");
        W->JoinFallback = TRUE;
        for (tries = 0; tries < 3 && !ctx->BeaconSeen; tries++) {
            n = rtw_build_probe_req(frame, sizeof(frame), d->mac_addr, W->ConnSsid, W->ConnSsidLen,
                                    Channel > 14 ? RTW89_BAND_5G : RTW89_BAND_2G);
            if (n != 0 && RtwTxMgmt(ctx, frame, (USHORT)n) == RTW_OK) {
                ctx->ProbesSent++;
            }
            n = rtw_build_probe_req(frame, sizeof(frame), d->mac_addr, (const u8 *)"", 0,
                                    Channel > 14 ? RTW89_BAND_5G : RTW89_BAND_2G);
            if (n != 0 && RtwTxMgmt(ctx, frame, (USHORT)n) == RTW_OK) {
                ctx->ProbesSent++;
            }
            (VOID)WaitBeacon(W, 300);
        }
        if (!ctx->BeaconSeen) {
            return RTW_ETIMEOUT;
        }
    }

    /* a directed probe request first, as a station does before joining
     * (the AP's answer also confirms it hears us); after the beacon, so
     * DFS channels are covered too */
    Step(W, "probe");
    n = rtw_build_probe_req(frame, sizeof(frame), d->mac_addr, W->ConnSsid, W->ConnSsidLen,
                            Channel > 14 ? RTW89_BAND_5G : RTW89_BAND_2G);
    if (n != 0 && RtwTxMgmt(ctx, frame, (USHORT)n) == RTW_OK) {
        ctx->ProbesSent++;
        RtwDelayMs(30);
    }

    Step(W, "authentication");
    status = 0xFFFF;
    for (tries = 0; tries < 3 && status == 0xFFFF; tries++) {
        W->AuthTries++;
        n = rtw_build_auth(frame, sizeof(frame), d->mac_addr, Bssid, 0, 1, 0, NULL, 0);
        ret = RtwTxMgmt(ctx, frame, (USHORT)n);
        if (ret != RTW_OK) {
            return ret;
        }
        if (WaitMgmt(W, 11, 300, &len) && rtw_get_le16(W->Mgmt + 26) == 2) {
            status = rtw_get_le16(W->Mgmt + 28);
        }
    }
    W->LastAuthStatus = status;
    if (status != 0) {
        return RTW_EPERM;
    }

    Step(W, "association");
    ret = rtw_build_assoc_ies(Body, BodyLen, Akm, hidden ? W->ConnSsid : NULL, hidden ? W->ConnSsidLen : 0, ies,
                              sizeof(ies), &ieLen);
    if (ret == RTW_OK) {
        ret = rtw_assoc_ies_mode(ies, sizeof(ies), &ieLen, W->LinkBw, W->TxLdpc != 0, W->LinkVht);
    }
    if (ret != RTW_OK) {
        return ret;
    }
    capab = (u16)(0x0001u | (rtw_get_le16(Body + 10) & (0x0010u | 0x0020u | 0x0400u)));
    n = rtw_build_assoc_req(frame, sizeof(frame), d->mac_addr, Bssid, capab, 10, ies, ieLen);
    if (n == 0 || n - 24 > sizeof(W->AssocReq)) {
        return RTW_EINVAL;
    }
    RtlCopyMemory(W->AssocReq, frame + 24, n - 24);
    W->AssocReqLen = (USHORT)(n - 24);
    status = 0xFFFF;
    aid = 0;
    for (tries = 0; tries < 3 && status == 0xFFFF; tries++) {
        W->AssocTries++;
        ret = RtwTxMgmt(ctx, frame, (USHORT)n);
        if (ret != RTW_OK) {
            return ret;
        }
        if (WaitMgmt(W, 1, 500, &len)) {
            status = rtw_get_le16(W->Mgmt + 26);
            aid = (u16)(rtw_get_le16(W->Mgmt + 28) & 0x3FFF);
            W->AssocRespLen = (USHORT)(len - 24 < sizeof(W->AssocResp) ? len - 24 : sizeof(W->AssocResp));
            RtlCopyMemory(W->AssocResp, W->Mgmt + 24, W->AssocRespLen);
        }
    }
    W->LastAssocStatus = status;
    if (status != 0) {
        return RTW_EPERM;
    }

    Step(W, "linked");
    ctx->Sta.secured = W->ConnAkm != 0;
    ret = rtw_sta_link_params(d, &ctx->Sta, Body, BodyLen, Channel > 14, W->AssocTable != 0, W->Edca != 0);
    if (ret != RTW_OK) {
        return ret;
    }
    ret = rtw_sta_assoc(d, &ctx->Sta, aid, rtw_get_le16(Body + 8));
    if (ret != RTW_OK) {
        return ret;
    }
    ctx->Sta.tx_seq = 0;
    /* firmware rate adaptation from the AP's rates and HT capabilities
     * (rtw89_phy_ra_assoc); without it data stays at a fixed low rate */
    ctx->RaOn = FALSE;
    RtlZeroMemory(W->BaTid, sizeof(W->BaTid));
    ctx->TxQos = rtw_body_has_wmm(Body, BodyLen) != 0;
    ctx->BaTxState = 0;
    ctx->BaTxDensity = rtw_body_ampdu_density(Body, BodyLen);
    W->BaTxTries = 0;
    W->BaTxNextMs = NowMs() + 2000;
    W->LastRaKbps = 0;
    if (W->RateAdaptation) {
        rtw_ra_from_body(Body, BodyLen, Channel > 14, (int)W->ConnRssi, &W->Ra);
        rtw_ra_mode(&W->Ra, Body, BodyLen, W->LinkBw, W->LinkVht);
        W->RaStatus = (ULONG)rtw_sta_set_ra(d, &ctx->Sta, &W->Ra);
        ctx->TxLdpc = W->TxLdpc && W->Ra.ldpc;
        ctx->TxStbc = W->TxLdpc && W->Ra.stbc;
        ctx->RaOn = W->RaStatus == RTW_OK && W->Ra.mask != 0;
    }
    WdfInterruptAcquireLock(ctx->Interrupt);
    RtlZeroMemory(&ctx->RxDup, sizeof(ctx->RxDup));
    RtlZeroMemory(&ctx->RxPn, sizeof(ctx->RxPn));
    rtw_rx_link(&ctx->W2, Bssid);
    W->EapolRx0 = ctx->RxEapolKeys;
    WdfInterruptReleaseLock(ctx->Interrupt);
    W->EapolTx0 = ctx->TxEapolKeys;
    ctx->LastBeaconMs = NowMs();
    RtwNetFlush(ctx);
    /* linked: rtw89's filter again, or (LinkRxFilter 1, default) still
     * everything, filtered in RtwOnFrame */
    RtwJoinWatch(ctx, FALSE, W->LinkRxFilter != 0);
    InterlockedExchange(&ctx->Linked, 1);
    return RTW_OK;
}

static VOID
IndicateAssociation(_In_ PRTW_WIFI W, _In_reads_(6) const UCHAR *Bssid, _In_ BOOLEAN Success)
{
    WDI_INDICATION_ASSOCIATION_RESULT_LIST P;
    WDI_ASSOCIATION_RESULT_CONTAINER *e;
    WDI_PHY_TYPE phy;
    BOOLEAN rsn = W->ConnAkm != 0;
    UINT8 *tlv = NULL;
    ULONG tlvLen = 0;

    if (P.AssociationResults.AllocateElements(1, 0) != NDIS_STATUS_SUCCESS) {
        W->IndicationErrors++;
        return;
    }
    e = &P.AssociationResults.pElements[0];
    RtlCopyMemory(e->BSSID.Address, Bssid, 6);
    e->AssociationResultParameters.AssociationStatus =
        Success ? WDI_ASSOC_STATUS_SUCCESS : WDI_ASSOC_STATUS_ASSOC_FAILED_BY_PEER;
    e->AssociationResultParameters.StatusCode = (UINT16)(Success ? 0 : W->LastAssocStatus);
    e->AssociationResultParameters.ReAssociation = FALSE;
    e->AssociationResultParameters.AuthAlgorithm =
        W->ConnAkm == 2 ? WDI_AUTH_ALGO_RSNA_PSK : W->ConnAkm == 1 ? WDI_AUTH_ALGO_RSNA : WDI_AUTH_ALGO_80211_OPEN;
    e->AssociationResultParameters.UnicastCipherAlgorithm = rsn ? WDI_CIPHER_ALGO_CCMP : WDI_CIPHER_ALGO_NONE;
    e->AssociationResultParameters.MulticastDataCipherAlgorithm = rsn ? WDI_CIPHER_ALGO_CCMP : WDI_CIPHER_ALGO_NONE;
    e->AssociationResultParameters.MulticastMgmtCipherAlgorithm = WDI_CIPHER_ALGO_NONE;
    /* Windows authorizes the port itself after 802.1X and the 4-way handshake */
    e->AssociationResultParameters.PortAuthorized = Success && !rsn;
    e->AssociationResultParameters.WMMQoSEnabled = rtw_body_has_wmm(W->ConnBody, W->ConnBodyLen) != 0;
    e->AssociationResultParameters.DSInfo = WDI_DS_UNKNOWN;
    e->AssociationResultParameters.BandID = WdiBand(W->ConnChannel);
    e->AssociationResultParameters.IHVAssociationStatus = Success ? 0 : W->LastAssocStatus;
    if (Success) {
        /* the request's RSN element goes into message 2 */
        if (W->AssocReqLen != 0) {
            e->AssociationRequestFrame.SimpleAssign(W->AssocReq, W->AssocReqLen);
            e->Optional.AssociationRequestFrame_IsPresent = 1;
        }
        if (W->AssocRespLen != 0) {
            e->AssociationResponseFrame.SimpleAssign(W->AssocResp, W->AssocRespLen);
            e->Optional.AssociationResponseFrame_IsPresent = 1;
        }
        if (W->ConnBodyLen != 0) {
            e->BeaconProbeResponse.SimpleAssign(W->ConnBody, W->ConnBodyLen);
            e->Optional.BeaconProbeResponse_IsPresent = 1;
        }
    }
    /* VHT only when the capabilities named it (ReportCapabilities: ChannelWidth 80 or PhyMode 1) */
    phy = W->LinkVht && W->CapsVht ? WDI_PHY_TYPE_VHT : WDI_PHY_TYPE_HT;
    e->ActivePhyTypeList.SimpleAssign(&phy, 1);
    if (GenerateWdiIndicationAssociationResultFromIhv(&P, 0, &W->Tlv, &tlvLen, &tlv) != NDIS_STATUS_SUCCESS) {
        W->IndicationErrors++;
        return;
    }
    Indicate(W, WDI_INDICATION_ASSOCIATION_RESULT, W->Conn.PortId, WDI_TRANSACTION_ID_UNSOLICIT, W->Conn.Ihv,
             NDIS_STATUS_SUCCESS, tlv, tlvLen);
    FreeGenerated(tlv);
}

static VOID
IndicateLinkState(_In_ PRTW_WIFI W)
{
    PRTW_DEVICE_CONTEXT ctx = W->Ctx;
    WDI_INDICATION_LINK_STATE_CHANGE_PARAMETERS P;
    WDI_LINK_INFO_CONTAINER link;
    UINT8 *tlv = NULL;
    ULONG tlvLen = 0;

    RtlCopyMemory(P.LinkStateChangeParameters.PeerMACAddress.Address, ctx->ConnBssid, 6);
    /* the best rate both sides support (the firmware adapts below it), or the fixed 6M */
    {
        UINT32 best = 6000;

        if (ctx->RaOn && W->LastRaKbps != 0) {
            best = W->LastRaKbps;               /* what the firmware reports it uses */
        } else if (ctx->RaOn && (W->Ra.mode & RTW_RA_MODE_VHT)) {
            /* VHT: MCS 9, or 8 at 20 MHz where 9 does not exist */
            best = rtw_rate_kbps(2, (u8)(W->LinkBw == RTW_BW_20 ? 8 : 9), (u8)(W->Ra.ss_num + 1), W->LinkBw, W->Ra.sgi);
        } else if (ctx->RaOn && W->LinkBw != RTW_BW_20) {
            best = rtw_rate_kbps(1, 7, (u8)(W->Ra.ss_num + 1), W->LinkBw, W->Ra.sgi);
        } else if (ctx->RaOn && (W->Ra.mode & RTW_RA_MODE_HT)) {
            best = W->Ra.ss_num ? (W->Ra.sgi ? 144400 : 130000) : (W->Ra.sgi ? 72200 : 65000);
        } else if (ctx->RaOn) {
            best = 54000;
        }
        P.LinkStateChangeParameters.TxLinkSpeed = best;
        P.LinkStateChangeParameters.RxLinkSpeed = best;
    }
    P.LinkStateChangeParameters.LinkQuality = (UINT8)LinkQuality(W->ConnRssi);
    RtlZeroMemory(&link, sizeof(link));
    link.LinkID = 0;
    RtlCopyMemory(link.LocalLinkMACAddress.Address, ctx->Core.mac_addr, 6);
    RtlCopyMemory(link.PeerLinkMACAddress.Address, ctx->ConnBssid, 6);
    link.ChannelNumber = W->ConnChannel;
    link.BandId = WdiBand(W->ConnChannel);
    link.RSSI = W->ConnRssi;
    link.Bandwidth = 20u << W->LinkBw;
    P.LinkInfo.SimpleAssign(&link, 1);
    if (GenerateWdiIndicationLinkStateChangeFromIhv(&P, 0, &W->Tlv, &tlvLen, &tlv) != NDIS_STATUS_SUCCESS) {
        W->IndicationErrors++;
        return;
    }
    Indicate(W, WDI_INDICATION_LINK_STATE_CHANGE, W->Conn.PortId, WDI_TRANSACTION_ID_UNSOLICIT, W->Conn.Ihv,
             NDIS_STATUS_SUCCESS, tlv, tlvLen);
    FreeGenerated(tlv);
}

static VOID
IndicateDisassociation(_In_ PRTW_WIFI W, _In_ WDI_ASSOC_STATUS Reason)
{
    WDI_INDICATION_DISASSOCIATION_PARAMETERS P;
    UINT8 *tlv = NULL;
    ULONG tlvLen = 0;

    if (!W->Connected) {
        return;
    }
    W->Connected = FALSE;
    W->Disassociations++;
    RtlCopyMemory(P.DisconnectIndicationParameters.MacAddress.Address, W->Ctx->ConnBssid, 6);
    P.DisconnectIndicationParameters.DisassociationWABIReason = Reason;
    if (GenerateWdiIndicationDisassociationFromIhv(&P, 0, &W->Tlv, &tlvLen, &tlv) != NDIS_STATUS_SUCCESS) {
        W->IndicationErrors++;
        return;
    }
    Indicate(W, WDI_INDICATION_DISASSOCIATION, W->Conn.PortId, WDI_TRANSACTION_ID_UNSOLICIT, W->Conn.Ihv,
             NDIS_STATUS_SUCCESS, tlv, tlvLen);
    FreeGenerated(tlv);
}

/* Leave the network: a deauthentication when we are the one leaving, the
 * firmware told, the keys gone, both FIFOs empty, Windows told. */
static VOID
Leave(_In_ PRTW_WIFI W, _In_ BOOLEAN SendDeauth, _In_ WDI_ASSOC_STATUS Reason)
{
    PRTW_DEVICE_CONTEXT ctx = W->Ctx;
    UCHAR frame[32];
    WCHAR what[160];
    u32 n;

    if (ctx->Linked || W->Connected) {
        (VOID)RtlStringCchPrintfW(what, RTL_NUMBER_OF(what),
                                  L"link ended: WDI reason 0x%X, deauth sent %u, last WDI message %u, AP deauth "
                                  L"subtype %u reason %u, beacon %u ms ago",
                                  (ULONG)Reason, SendDeauth, W->TraceCount ? (ULONG)W->Trace[(W->TraceCount - 1) %
                                  RTW_WIFI_TRACE] : 0u, W->LastDeauthSubtype, W->LastDeauthReason,
                                  NowMs() - ctx->LastBeaconMs);
        RtwEvent(ctx, what);
        PutRecords(W);
    }

    if (ctx->Linked && SendDeauth && ctx->RadioReady) {
        n = rtw_build_deauth(frame, sizeof(frame), ctx->Core.mac_addr, ctx->ConnBssid, 3, 0);
        (VOID)RtwTxMgmt(ctx, frame, (USHORT)n);
        RtwDelayMs(10);
    }
    InterlockedExchange(&ctx->Linked, 0);
    if (RtwInterruptConnected(ctx)) {
        WdfInterruptAcquireLock(ctx->Interrupt);
        rtw_rx_link(&ctx->W2, NULL);
        WdfInterruptReleaseLock(ctx->Interrupt);
    } else {
        rtw_rx_link(&ctx->W2, NULL);
    }
    ctx->RaOn = FALSE;
    RtlZeroMemory(W->BaTid, sizeof(W->BaTid));
    RtwRxReorder(ctx, 0, FALSE, 0, 0);      /* before RtwNetFlush below empties the FIFO */
    RtwRxReorder(ctx, 1, FALSE, 0, 0);
    InterlockedExchange(&ctx->BaTxState, 0);
    ctx->TxQos = FALSE;
    if (ctx->Sta.created && ctx->RadioReady && (ctx->Sta.assoc || ctx->Sta.sec_valid)) {
        (VOID)rtw_sta_disconnect(&ctx->Core, &ctx->Sta);
    }
    RtwNetFlush(ctx);
    if (ctx->JoinWatch || W->LinkRxFilter) {
        RtwJoinWatch(ctx, FALSE, FALSE);
    }
    IndicateDisassociation(W, Reason);
    ForgetBss(ctx);
}

static VOID
ConnectFinish(_In_ PRTW_WIFI W, _In_ NDIS_STATUS Status)
{
    TaskDone(W, &W->Conn, WDI_INDICATION_CONNECT_COMPLETE, Status);
}

static BOOLEAN
Listed(_In_ const WDI_ADDRESS_LIST_CONTAINER *List, _In_ const UCHAR *Bssid, _In_ BOOLEAN BroadcastIsAny)
{
    static const UCHAR bcast[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
    UINT32 i;

    for (i = 0; i < List->ElementCount; i++) {
        if (RtlEqualMemory(List->pElements[i].Address, Bssid, 6) ||
            (BroadcastIsAny && RtlEqualMemory(List->pElements[i].Address, bcast, 6))) {
            return TRUE;
        }
    }
    return FALSE;
}

typedef struct _RTW_CAND {
    UCHAR Bssid[6];
    UCHAR Channel;
    UINT32 Akm;
    LONG Rssi;
    const UINT8 *Body;
    ULONG Len;
} RTW_CAND;

static VOID
TaskConnect(_In_ PRTW_WIFI W, _In_ WIFIREQUEST Request, _In_ const WDI_MESSAGE_HEADER *H, _In_ UINT InLen)
{
    PRTW_DEVICE_CONTEXT ctx = W->Ctx;
    WDI_TASK_CONNECT_PARAMETERS P;
    const WDI_CONNECT_PARAMETERS_CONTAINER *cp;
    BOOLEAN open = FALSE, psk = FALSE, eap = FALSE, ccmp = FALSE, none = FALSE;
    RTW_CAND cand[RTW_WIFI_CANDIDATES];
    ULONG nc = 0, i, k;
    NDIS_STATUS parsed;
    int ret = RTW_ENOENT;

    W->ConnectTasks++;
    parsed = ParseWdiTaskConnectToIhv((ULONG)(InLen - sizeof(*H)), (const UINT8 *)(H + 1), &W->Tlv, &P);
    if (parsed != NDIS_STATUS_SUCCESS) {
        CleanupParsedWdiTaskConnectToIhv(&P);
        WifiRequestComplete(Request, NdisToNt(parsed), 0);
        return;
    }
    if (!W->HwReady || !W->RadioOn || W->Conn.Active || !RtwWaitRadio(ctx, RTW_WIFI_RADIO_WAIT_MS)) {
        CleanupParsedWdiTaskConnectToIhv(&P);
        Complete(Request, W->Conn.Active ? STATUS_DEVICE_BUSY : STATUS_DEVICE_NOT_READY);
        return;
    }
    cp = &P.ConnectParameters;
    W->ConnSsidLen = 0;
    if (cp->SSIDList.ElementCount != 0 && cp->SSIDList.pElements[0].ElementCount <= 32) {
        W->ConnSsidLen = cp->SSIDList.pElements[0].ElementCount;
        RtlCopyMemory(W->ConnSsid, cp->SSIDList.pElements[0].pElements, W->ConnSsidLen);
    }
    for (i = 0; i < cp->AuthenticationAlgorithms.ElementCount; i++) {
        open = open || cp->AuthenticationAlgorithms.pElements[i] == WDI_AUTH_ALGO_80211_OPEN;
        psk = psk || cp->AuthenticationAlgorithms.pElements[i] == WDI_AUTH_ALGO_RSNA_PSK;
        eap = eap || cp->AuthenticationAlgorithms.pElements[i] == WDI_AUTH_ALGO_RSNA;
    }
    for (i = 0; i < cp->UnicastCipherAlgorithms.ElementCount; i++) {
        ccmp = ccmp || cp->UnicastCipherAlgorithms.pElements[i] == WDI_CIPHER_ALGO_CCMP;
        none = none || cp->UnicastCipherAlgorithms.pElements[i] == WDI_CIPHER_ALGO_NONE;
    }
    open = open && none;
    psk = psk && ccmp;
    eap = eap && ccmp;
    /* Windows lists the BSSIDs of the network best first; the strongest of
     * one SSID usually leads. A few are tried in its order. */
    for (i = 0; nc < RTW_WIFI_CANDIDATES && i < P.PreferredBSSEntryList.ElementCount; i++) {
        const WDI_CONNECT_BSS_ENTRY_CONTAINER *b = &P.PreferredBSSEntryList.pElements[i];
        const UINT8 *body = NULL;
        UINT32 len = 0, ch = b->ChannelInfo.ChannelNumber, akm;

        if (b->Optional.ProbeResponseFrame_IsPresent && b->ProbeResponseFrame.ElementCount != 0) {
            body = b->ProbeResponseFrame.pElements;
            len = b->ProbeResponseFrame.ElementCount;
        } else if (b->Optional.BeaconFrame_IsPresent && b->BeaconFrame.ElementCount != 0) {
            body = b->BeaconFrame.pElements;
            len = b->BeaconFrame.ElementCount;
        }
        if (body == NULL || len < 12 || len > sizeof(W->ConnBody) || ch == 0 || ch > 177) {
            continue;
        }
        if (cp->Optional.AllowedBSSIDs_IsPresent && cp->AllowedBSSIDs.ElementCount != 0 &&
            !Listed(&cp->AllowedBSSIDs, b->BSSID.Address, TRUE)) {
            continue;
        }
        if (cp->Optional.DisallowedBSSIDs_IsPresent && Listed(&cp->DisallowedBSSIDs, b->BSSID.Address, FALSE)) {
            continue;
        }
        akm = BssAkm(body, len, open, psk, eap);
        if (akm == MAXUINT32) {
            continue;
        }
        RtlCopyMemory(cand[nc].Bssid, b->BSSID.Address, 6);
        cand[nc].Channel = (UCHAR)ch;
        cand[nc].Akm = akm;
        cand[nc].Rssi = b->SignalInfo.RSSI;
        cand[nc].Body = body;
        cand[nc].Len = len;
        nc++;
    }
    if (nc == 0) {
        CleanupParsedWdiTaskConnectToIhv(&P);
        Complete(Request, STATUS_NOT_SUPPORTED);    /* WEP, TKIP, WPA3-SAE (W4c), ... */
        return;
    }
    AbortScan(W);
    /* a roam or a new network: leave the old one first */
    if (ctx->Linked || W->Connected) {
        Leave(W, TRUE, WDI_ASSOC_STATUS_DISASSOCIATED_BY_HOST);
    }
    TaskStart(&W->Conn, H);
    Complete(Request, STATUS_SUCCESS);              /* M3; the result follows */

    for (k = 0; k < nc && ret != RTW_OK && !ctx->WorkerStop; k++) {
        /* one try takes up to 5 s, and nothing else runs on the worker
         * meanwhile: WDI gives a connect 10 s, then aborts it and resets
         * the adapter. Windows comes back with the others. */
        if (NowMs() - W->Conn.StartMs > RTW_WIFI_JOIN_MS) {
            break;
        }
        W->ConnChannel = cand[k].Channel;
        W->ConnAkm = cand[k].Akm;
        W->ConnRssi = cand[k].Rssi;
        RtlCopyMemory(W->ConnBody, cand[k].Body, cand[k].Len);
        W->ConnBodyLen = (USHORT)cand[k].Len;
        W->AssocReqLen = W->AssocRespLen = 0;
        ret = Join(W, cand[k].Bssid, cand[k].Channel, cand[k].Akm, W->ConnBody, W->ConnBodyLen);
        PutJoin(W);
        if (ret != RTW_OK) {
            RtwJoinWatch(ctx, FALSE, FALSE);
            W->JoinFailures++;
            Leave(W, FALSE, WDI_ASSOC_STATUS_ASSOC_EXCHANGE_FAILURE);
        }
    }
    CleanupParsedWdiTaskConnectToIhv(&P);           /* the bodies were copied */
    if (ret == RTW_OK) {
        IndicateAssociation(W, ctx->ConnBssid, TRUE);
        W->Connected = TRUE;
        IndicateLinkState(W);
        ConnectFinish(W, NDIS_STATUS_SUCCESS);
        /* frames that came with the association (message 1, EAP request) */
        RtwW4AfterDpcRx(ctx);
    } else {
        IndicateAssociation(W, cand[0].Bssid, FALSE);
        ConnectFinish(W, NDIS_STATUS_FAILURE);
    }
    PutRecords(W);
}

static VOID
TaskDisconnect(_In_ PRTW_WIFI W, _In_ WIFIREQUEST Request, _In_ const WDI_MESSAGE_HEADER *H)
{
    WDI_MESSAGE_HEADER h = *H;

    RtwEvent(W->Ctx, L"WDI TASK_DISCONNECT from Windows");
    Complete(Request, STATUS_SUCCESS);      /* M3 */
    if (W->Conn.Active) {
        ConnectFinish(W, NDIS_STATUS_REQUEST_ABORTED);
    }
    Leave(W, TRUE, WDI_ASSOC_STATUS_DISASSOCIATED_BY_HOST);
    Indicate(W, WDI_INDICATION_DISCONNECT_COMPLETE, h.PortId, h.TransactionId, h.IhvSpecificId,
             NDIS_STATUS_SUCCESS, NULL, 0); /* M4 */
}

/* Between requests while linked: the AP's deauthentication or
 * disassociation, and beacon loss. */
/* an ADDBA request: accept it (BA CAM entry, immediate block ack, up to
 * 64 frames), so the AP aggregates; a DELBA frees the entry */
static VOID
BlockAck(_In_ PRTW_WIFI W, _In_reads_(Len) const UCHAR *F, _In_ ULONG Len)
{
    PRTW_DEVICE_CONTEXT ctx = W->Ctx;
    rtw_addba a;
    UCHAR frame[48];
    ULONG i, slot = MAXULONG;
    u32 n;

    W->ActionFrames++;
    if (Len >= 24 + 9 && F[24] == 3 && F[25] == 1) {
        u16 status = 0xFFFF;

        /* the answer to our ADDBA request: aggregate TID 0 from now on */
        if (rtw_parse_addba_resp(F, Len, &a, &status) == RTW_OK && a.tid == 0 && a.token == W->BaTxToken &&
            ctx->BaTxState == 1) {
            W->BaTxStatus = status;
            if (status == 0) {
                ctx->BaTxAggNum = (UCHAR)(a.buf_size == 0 || a.buf_size > 64 ? 64 : a.buf_size);
                InterlockedExchange(&ctx->BaTxState, 2);
                W->BaTxStarts++;
            } else {
                InterlockedExchange(&ctx->BaTxState, 3);        /* refused: not again on this link */
            }
        }
        return;
    }
    if (Len >= 24 + 6 && F[24] == 3 && F[25] == 2 && ((rtw_get_le16(F + 26) >> 11) & 1u) == 0) {
        /* DELBA from the recipient: our TX session for that TID ends */
        if (((rtw_get_le16(F + 26) >> 12) & 15u) == 0 && ctx->BaTxState == 2) {
            InterlockedExchange(&ctx->BaTxState, 0);
            W->BaTxDelbas++;
            W->BaTxNextMs = NowMs() + 10000;
        }
        return;
    }
    if (Len >= 24 + 6 && F[24] == 3 && F[25] == 2) {
        UCHAR tid = (UCHAR)((rtw_get_le16(F + 26) >> 12) & 15u);

        W->Delbas++;
        for (i = 0; i < 2; i++) {
            if (W->BaTid[i] == tid + 1) {
                (VOID)rtw_sta_ba_cam(&ctx->Core, &ctx->Sta, 0, (u8)i, tid, 0, 64);
                W->BaTid[i] = 0;
                RtwRxReorder(ctx, i, FALSE, 0, 0);
                RtwW4AfterDpcRx(ctx);
            }
        }
        return;
    }
    if (rtw_parse_addba_req(F, Len, &a) != RTW_OK) {
        return;
    }
    W->AddbaReqs++;
    if (!W->AmpduRx) {
        return;                         /* unanswered: the AP sends without aggregation */
    }
    /* the entry this TID has already, else a free one: never two for one TID */
    for (i = 0; i < 2; i++) {
        if (W->BaTid[i] == a.tid + 1) {
            slot = i;
        }
    }
    for (i = 0; i < 2 && slot == MAXULONG; i++) {
        if (W->BaTid[i] == 0) {
            slot = i;
        }
    }
    /* no static entry left: the hardware makes a dynamic one (rtw89 fw.c) */
    if (slot != MAXULONG && rtw_sta_ba_cam(&ctx->Core, &ctx->Sta, 1, (u8)slot, a.tid, a.ssn, a.buf_size) == RTW_OK) {
        W->BaTid[slot] = (UCHAR)(a.tid + 1);
        RtwRxReorder(ctx, slot, TRUE, a.tid, a.ssn);
        RtwW4AfterDpcRx(ctx);
    }
    n = rtw_build_addba_resp(frame, sizeof(frame), ctx->Core.mac_addr, ctx->ConnBssid, &a);
    if (n != 0 && RtwTxMgmt(ctx, frame, (USHORT)n) == RTW_OK) {
        W->AddbaAccepted++;
    }
}

/* Between requests while linked: the AP's management frames (block ack
 * offers, deauthentication, disassociation) and beacon loss. */
static VOID
LinkEvents(_In_ PRTW_WIFI W)
{
    PRTW_DEVICE_CONTEXT ctx = W->Ctx;
    BOOLEAN gone = FALSE;

    if (!ctx->Linked) {
        return;
    }
    for (;;) {
        const u8 *f;
        u32 len = 0, sub = 0;

        WdfInterruptAcquireLock(ctx->Interrupt);
        f = rtw_fq_peek(&ctx->RxMgmt, &len, NULL);
        if (f != NULL) {
            if (len > sizeof(W->Mgmt)) {
                len = sizeof(W->Mgmt);
            }
            RtlCopyMemory(W->Mgmt, f, len);
            rtw_fq_pop(&ctx->RxMgmt);
        }
        WdfInterruptReleaseLock(ctx->Interrupt);
        if (f == NULL) {
            break;
        }
        sub = (W->Mgmt[0] >> 4) & 15u;
        if (sub == 10 || sub == 12) {
            gone = TRUE;
            W->LastDeauthSubtype = sub;
            W->LastDeauthReason = len >= 26 ? rtw_get_le16(W->Mgmt + 24) : 0xFFFF;
        } else if (sub == 13) {
            BlockAck(W, W->Mgmt, len);
        }
    }
    /* TX aggregation: an ADDBA request for TID 0 once the port carries
     * data (keys in, or an open network) and frames are going out */
    if (!gone && W->AmpduTx && ctx->TxQos && (ctx->Sta.ptk_valid || W->ConnAkm == 0) && ctx->TxDataFrames > 16) {
        if (ctx->BaTxState == 0 && (LONG)(NowMs() - W->BaTxNextMs) >= 0 && W->BaTxTries < 3) {
            UCHAR frame[48];
            u32 n;

            W->BaTxToken++;
            n = rtw_build_addba_req(frame, sizeof(frame), ctx->Core.mac_addr, ctx->ConnBssid, W->BaTxToken, 0, 64,
                                    ctx->Sta.tx_seq);
            if (n != 0 && RtwTxMgmt(ctx, frame, (USHORT)n) == RTW_OK) {
                InterlockedExchange(&ctx->BaTxState, 1);
                W->BaTxSentMs = NowMs();
                W->BaTxTries++;
            }
        } else if (ctx->BaTxState == 1 && NowMs() - W->BaTxSentMs > 1000) {
            InterlockedExchange(&ctx->BaTxState, 0);            /* no answer: again in 10 s */
            W->BaTxNextMs = NowMs() + 10000;
        }
    }
    /* the rate the firmware's RA settled on and the signal, up to Windows when they change */
    if (!gone && W->Connected && NowMs() - W->LastLinkMs > 5000) {
        rtw_ra_rpt r;
        u8 raw[16];
        ULONG nrpt, nrssi;
        LONG rssi;
        BOOLEAN changed = FALSE;

        W->LastLinkMs = NowMs();
        WdfInterruptAcquireLock(ctx->Interrupt);
        nrpt = ctx->W2.ra_rpts;
        RtlCopyMemory(raw, ctx->W2.ra_rpt, sizeof(raw));
        nrssi = ctx->W2.link_rssis;
        rssi = ctx->W2.link_rssi16 / 16;
        WdfInterruptReleaseLock(ctx->Interrupt);
        /* the signal: the scan's value would stay for the whole connection */
        if (nrssi != 0 && (rssi - W->ConnRssi > 3 || W->ConnRssi - rssi > 3)) {
            W->ConnRssi = rssi;
            changed = TRUE;
        }
        if (nrpt != W->LastRaRpts && rtw_parse_ra_rpt(raw, sizeof(raw), &r) == RTW_OK && r.kbps != 0 &&
            r.kbps != W->LastRaKbps) {
            W->LastRaKbps = r.kbps;
            changed = TRUE;
        }
        if (changed) {
            IndicateLinkState(W);
        }
        W->LastRaRpts = nrpt;
    }
    if (gone) {
        W->PeerDeauths++;
        Leave(W, FALSE, WDI_ASSOC_STATUS_PEER_DEAUTHENTICATED);
    } else if (rtw_link_lost(ctx->LastBeaconMs, NowMs(), W->BeaconLossMs)) {
        W->BeaconLosses++;
        Leave(W, FALSE, WDI_ASSOC_STATUS_DISASSOCIATE_UNABLE_TO_MAINTAIN);
    }
}

/* --------------------------------------------------------------- keys */

static VOID
SetAddCipherKeys(_In_ PRTW_WIFI W, _In_ WIFIREQUEST Request, _In_ const WDI_MESSAGE_HEADER *H, _In_ UINT InLen)
{
    PRTW_DEVICE_CONTEXT ctx = W->Ctx;
    WDI_SET_ADD_CIPHER_KEYS_PARAMETERS P;
    NTSTATUS status = STATUS_SUCCESS;
    NDIS_STATUS parsed;
    UINT32 i;

    parsed = ParseWdiSetAddCipherKeysToIhv((ULONG)(InLen - sizeof(*H)), (const UINT8 *)(H + 1), &W->Tlv, &P);
    if (parsed != NDIS_STATUS_SUCCESS) {
        CleanupParsedWdiSetAddCipherKeysToIhv(&P);
        Complete(Request, NdisToNt(parsed));
        return;
    }
    for (i = 0; i < P.SetCipherKey.ElementCount && NT_SUCCESS(status); i++) {
        const WDI_SET_ADD_CIPHER_KEYS_CONTAINER *k = &P.SetCipherKey.pElements[i];
        BOOLEAN pairwise = k->CipherKeyTypeInfo.KeyType == WDI_CIPHER_KEY_TYPE_PAIRWISE_KEY;
        UINT8 id = k->Optional.CipherKeyID_IsPresent ? (UINT8)(k->CipherKeyID.CipherKeyID & 3) : 0;
        int rc;

        if (k->CipherKeyTypeInfo.CipherAlgorithm != WDI_CIPHER_ALGO_CCMP || !k->Optional.CCMPKey_IsPresent ||
            k->CCMPKey.ElementCount != 16 ||
            (!pairwise && k->CipherKeyTypeInfo.KeyType != WDI_CIPHER_KEY_TYPE_GROUP_KEY)) {
            status = STATUS_NOT_SUPPORTED;      /* CCMP pairwise and group only (no PMF yet) */
            break;
        }
        if (!ctx->Linked) {
            status = STATUS_INVALID_DEVICE_STATE;
            break;
        }
        if (pairwise) {
            /* message 4 leaves unencrypted before the key goes in: what
             * Windows queued is sent and its pages come back first. It may
             * not be in our FIFO yet but still in NetAdapterCx's TX ring:
             * the AP's key frames get one answer each, so wait until as many
             * went out as came in (as bcmwlsdio does) */
            ULONG waited = 0;

            while ((ctx->TxEapolKeys - W->EapolTx0 < ctx->RxEapolKeys - W->EapolRx0 ||
                    rtw_fq_count(&ctx->TxData) != 0 || RtwTxBusy(ctx, RTW89_TXCH_ACH0) != 0) &&
                   waited < 200 && !ctx->WorkerStop) {
                (VOID)RtwNetTxPump(ctx);
                RtwDelayMs(1);
                waited++;
            }
            W->KeyEapolWaitMs = waited;
            /* a later rekey counts from here */
            W->EapolRx0 = ctx->RxEapolKeys;
            W->EapolTx0 = ctx->TxEapolKeys;
        }
        WdfInterruptAcquireLock(ctx->Interrupt);
        rtw_rx_pn_key(&ctx->RxPn, pairwise, id, k->CCMPKey.pElements, (u32)NowMs());
        WdfInterruptReleaseLock(ctx->Interrupt);
        rc = rtw_sta_set_key(&ctx->Core, &ctx->Sta, pairwise, id, k->CCMPKey.pElements);
        W->Keys++;
        if (rc != RTW_OK) {
            W->KeyErrors++;
            status = STATUS_UNSUCCESSFUL;
        }
    }
    CleanupParsedWdiSetAddCipherKeysToIhv(&P);
    W->LastKeyStatus = (ULONG)status;
    Complete(Request, status);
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
        RtwEvent(W->Ctx, L"WDI SET_RADIO_STATE off from Windows");
        /* the radio stays up: off means no scans and no connection */
        AbortScan(W);
        if (W->Conn.Active) {
            ConnectFinish(W, NDIS_STATUS_REQUEST_ABORTED);
        }
        Leave(W, TRUE, WDI_ASSOC_STATUS_RADIO_OFF);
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
    RtwEvent(W->Ctx, L"WDI DOT11_RESET from Windows");
    Complete(Request, STATUS_SUCCESS);      /* M3 */
    AbortScan(W);
    if (W->Conn.Active) {
        ConnectFinish(W, NDIS_STATUS_REQUEST_ABORTED);
    }
    Leave(W, TRUE, WDI_ASSOC_STATUS_DISASSOCIATE_BY_DEVICE_RESET);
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
    W->Trace[W->TraceCount % RTW_WIFI_TRACE] = id;     /* the last RTW_WIFI_TRACE, oldest first in WdiTrace */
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
        TaskScan(W, Request, h, inLen);
        break;
    case WDI_ABORT_TASK:
        AbortTask(W, Request, h, inLen);
        break;
    case WDI_TASK_CONNECT:
        TaskConnect(W, Request, h, inLen);
        break;
    case WDI_SET_ADD_CIPHER_KEYS:
        SetAddCipherKeys(W, Request, h, inLen);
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
        /* accepted, nothing to do: the address stays the chip's, keys
         * go with the disconnect, every group frame goes up and Windows
         * filters, Windows keeps the network list */
        Complete(Request, STATUS_SUCCESS);
        break;
    default:
        /* GET_STATISTICS, SET_LOCATION_PRIVACY and the rest */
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
    BOOLEAN gap = FALSE;

    if (W == NULL) {
        return;
    }
    W->ScanDwellMs = Knob(Ctx, L"ScanDwellMs", 120, 20, 1000);
    W->ScanBands = Knob(Ctx, L"ScanBands", 3, 1, 3);
    W->ScanProbe = Knob(Ctx, L"ScanProbe", 0, 0, 1);
    W->ScanActive = Knob(Ctx, L"ScanActive", 1, 0, 1);
    W->BeaconLossMs = Knob(Ctx, L"BeaconLossMs", 8000, 1000, 60000);
    W->LinkRxFilter = Knob(Ctx, L"LinkRxFilter", 1, 0, 1);
    W->RateAdaptation = Knob(Ctx, L"RateAdaptation", 1, 0, 1);
    W->AmpduRx = Knob(Ctx, L"AmpduRx", 1, 0, 1);
    W->AmpduTx = Knob(Ctx, L"AmpduTx", 1, 0, 1);
    W->TxLdpc = Knob(Ctx, L"TxLdpc", Ctx->SpeedUp, 0, 1);
    W->AssocTable = Knob(Ctx, L"AssocTable", Ctx->SpeedUp, 0, 1);
    Ctx->RxReorderMs = Knob(Ctx, L"RxReorderMs", Ctx->SpeedUp ? 100 : 0, 0, 1000);
    W->Iqk = Knob(Ctx, L"Iqk", 0, 0, 1);
    W->ChannelWidth = Knob(Ctx, L"ChannelWidth", 20, 20, 80);
    W->PhyMode = Knob(Ctx, L"PhyMode", 0, 0, 1);
    W->Edca = Knob(Ctx, L"Edca", Ctx->SpeedUp, 0, 1);
    RtwRegString(Ctx, L"W4Worker", L"running");
    while (!Ctx->WorkerStop) {
        WIFIREQUEST r = Pop(W);

        if (r != NULL) {
            ULONG t0 = NowMs(), took;

            Dispatch(W, r);
            took = NowMs() - t0;
            if (took > W->SlowestMs) {
                W->SlowestMs = took;
                W->SlowestId = W->Trace[(W->TraceCount - 1) % RTW_WIFI_TRACE];
            }
        } else {
            LARGE_INTEGER t;

            /* the pump stopped at its budget: go on at once. Without free
             * pages the DPC wakes us, and 5 ms is for a lost wake */
            if (Ctx->SpeedUp && rtw_fq_count(&Ctx->TxData) != 0 && Ctx->Linked && Ctx->RadioReady && !Ctx->TxWaitingPages) {
                t.QuadPart = 0;
            } else {
                t.QuadPart = -10000LL * (LONGLONG)ScanWaitMs(W, rtw_fq_count(&Ctx->TxData) != 0 ? 5 : gap ? 10 : 1000);
            }
            (VOID)KeWaitForSingleObject(&Ctx->WakeEvent, Executive, KernelMode, FALSE, &t);
        }
        gap = RtwRxExpire(Ctx);
        ScanStep(W);
        LinkEvents(W);
        (VOID)RtwNetTxPump(Ctx);
        RtwRfkTrack(Ctx);
        if (NowMs() - W->LastRecordMs > 5000) {
            W->LastRecordMs = NowMs();
            PutSpeed(W);
            PutRecords(W);
        }
    }
    /* stopping (suspend, removal): a running scan ends, the link goes
     * (the MAC is powered off next); queued requests are failed by
     * RtwWifiPause (suspend) or ReleaseHardware */
    AbortScan(W);
    if (W->Conn.Active) {
        ConnectFinish(W, NDIS_STATUS_REQUEST_ABORTED);
    }
    Leave(W, TRUE, WDI_ASSOC_STATUS_DISASSOCIATE_BY_DEVICE_RESET);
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
    CX_PADDED<WIFI_DEVICE_CONFIG> cfgPad;
    WIFI_DEVICE_CONFIG &cfg = cfgPad.Value;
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

/* What WiFiCx is given, together 1.5 KB and more: from the pool, not the stack. */
typedef struct _RTW_WIFI_CAPS {
    CX_PADDED<WIFI_DEVICE_CAPABILITIES> Device;
    CX_PADDED<WIFI_STATION_CAPABILITIES> Station;
    CX_PADDED<WIFI_BAND_CAPABILITIES> Band;
    CX_PADDED<WIFI_PHY_CAPABILITIES> Phy;
    WDI_CHANNEL_MAPPING_ENTRY Channels5[RTW_WIFI_SCAN_CH_MAX];
} RTW_WIFI_CAPS;

/* PrepareHardware, after W1: the MAC address is known, the radio comes at D0 entry. */
static NTSTATUS
ReportCapabilities(_In_ PRTW_DEVICE_CONTEXT Ctx, _Inout_ RTW_WIFI_CAPS *Caps)
{
    static const UINT16 cck[] = { 2, 4, 11, 22 };
    static const UINT16 erp[] = { 2, 4, 11, 22, 12, 18, 24, 36, 48, 72, 96, 108 };
    static const UINT16 ofdm[] = { 12, 18, 24, 36, 48, 72, 96, 108 };
    static UINT32 width20 = 20;
    static UINT32 widths5[] = { 20, 40, 80 };       /* with CapsWide: as many as ChannelWidth allows */
    static WDI_PHY_TYPE phys24[] = { WDI_PHY_TYPE_HRDSSS, WDI_PHY_TYPE_ERP, WDI_PHY_TYPE_HT };
    static WDI_PHY_TYPE phys5[] = { WDI_PHY_TYPE_OFDM, WDI_PHY_TYPE_HT, WDI_PHY_TYPE_VHT };  /* VHT with CapsVht only */
    PRTW_WIFI W = Ctx->Wifi;
    WIFI_DEVICE_CAPABILITIES &dev = Caps->Device.Value;
    WIFI_STATION_CAPABILITIES &sta = Caps->Station.Value;
    WIFI_BAND_CAPABILITIES &bandCaps = Caps->Band.Value;
    WIFI_PHY_CAPABILITIES &phyCaps = Caps->Phy.Value;
    WIFI_BAND_INFO bands[2];
    WDI_CHANNEL_MAPPING_ENTRY chans24[14];
    WDI_CHANNEL_MAPPING_ENTRY (&chans5)[RTW_WIFI_SCAN_CH_MAX] = Caps->Channels5;
    DOT11_AUTH_CIPHER_PAIR unicast[3], mgmt[1];
    WIFI_PHY_INFO *phys;
    ULONG i, n24 = 0, n5 = 0, capsWide, capsWidth;
    NTSTATUS status;

    if (W == NULL) {
        return STATUS_INVALID_DEVICE_STATE;
    }
    /*
     * CapsWide 0 (the default): Windows hears of 20 MHz and HT only, as
     * before, whatever the link then runs at. 1: the widths ChannelWidth
     * allows on 5 GHz, and VHT when a link can be VHT. Counts and lists
     * only: no structure changes its Size (cx_padded.h).
     */
    capsWide = Knob(Ctx, L"CapsWide", 0, 0, 1);
    capsWidth = Knob(Ctx, L"ChannelWidth", 20, 20, 80);
    W->CapsVht = capsWide != 0 && (capsWidth >= 80 || Knob(Ctx, L"PhyMode", 0, 0, 1) != 0);
    SetAccepting(W, TRUE);
    W->HwReady = FALSE;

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

    /* open, WPA2-Personal and WPA2-Enterprise with CCMP */
    unicast[0].AuthAlgoId = DOT11_AUTH_ALGO_80211_OPEN;
    unicast[0].CipherAlgoId = DOT11_CIPHER_ALGO_NONE;
    unicast[1].AuthAlgoId = DOT11_AUTH_ALGO_RSNA_PSK;
    unicast[1].CipherAlgoId = DOT11_CIPHER_ALGO_CCMP;
    unicast[2].AuthAlgoId = DOT11_AUTH_ALGO_RSNA;
    unicast[2].CipherAlgoId = DOT11_CIPHER_ALGO_CCMP;
    mgmt[0] = unicast[0];
    /* WiFiCx of 26100 reads behind this one: CX_PADDED has zeros there (cx_padded.h) */
    sta.Size = sizeof(sta);
    sta.ScanSSIDListSize = RTW_WIFI_SCAN_SSIDS;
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
    sta.NumSupportedUnicastAlgorithms = 3;
    sta.UnicastAlgorithmsList = unicast;
    sta.NumSupportedMulticastDataAlgorithms = 3;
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
    bands[1].NumValidPhyTypes = W->CapsVht ? 3u : 2u;
    bands[1].ValidPhyTypeList = phys5;
    bands[1].NumValidChannelTypes = n5;
    bands[1].ValidChannelTypes = chans5;
    bands[1].NumChannelWidths = capsWide == 0 || capsWidth < 40 ? 1u : capsWidth < 80 ? 2u : 3u;
    bands[1].ChannelWidthList = widths5;
    bandCaps.Size = sizeof(bandCaps);
    bandCaps.NumBands = 2;
    bandCaps.BandInfoList = bands;
    status = WifiDeviceSetBandCapabilities(Ctx->Device, &bandCaps);
    RtwRegULong(Ctx, L"WifiBandCapsStatus", (ULONG)status);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    /* WIFI_PHY_INFO holds 126 rates each: too big for the stack */
    phys = (WIFI_PHY_INFO *)ExAllocatePool2(POOL_FLAG_NON_PAGED, 5 * sizeof(WIFI_PHY_INFO), RTW_WIFI_TAG);
    if (phys == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    FillPhy(&phys[0], WDI_PHY_TYPE_HRDSSS, cck, (ULONG)RTL_NUMBER_OF(cck));
    FillPhy(&phys[1], WDI_PHY_TYPE_ERP, erp, (ULONG)RTL_NUMBER_OF(erp));
    FillPhy(&phys[2], WDI_PHY_TYPE_HT, erp, (ULONG)RTL_NUMBER_OF(erp));
    FillPhy(&phys[3], WDI_PHY_TYPE_OFDM, ofdm, (ULONG)RTL_NUMBER_OF(ofdm));
    FillPhy(&phys[4], WDI_PHY_TYPE_VHT, ofdm, (ULONG)RTL_NUMBER_OF(ofdm));
    phyCaps.Size = sizeof(phyCaps);
    phyCaps.NumPhyTypes = W->CapsVht ? 5u : 4u;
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

extern "C" NTSTATUS
RtwWifiReportCapabilities(_In_ PRTW_DEVICE_CONTEXT Ctx)
{
    RTW_WIFI_CAPS *caps;
    NTSTATUS status;

    /* all zero, as the constructors of CX_PADDED would leave it */
    caps = (RTW_WIFI_CAPS *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*caps), RTW_WIFI_TAG);
    if (caps == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    status = ReportCapabilities(Ctx, caps);     /* WiFiCx keeps its own copy */
    ExFreePoolWithTag(caps, RTW_WIFI_TAG);
    return status;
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
