/*
 * w4.c - milestone W4 on Windows (rtw8852bewifi.sys, Mode = wificx): the
 * chip and the radio for the WiFiCx adapter, the worker thread, and the
 * steps of a scan.
 *
 *   PrepareHardware   probe, then W1 (power on, firmware, efuse for the MAC
 *                     address, MAC init); the MAC stays on
 *   D0 entry          after a low-power state: W1's MAC start again
 *   D0 entry, post    the interrupt is on: W2's done ACK, then the BB/RF
 *                     init and RX calibrations of W3 (rtw_phy_init);
 *                     RadioReady from here
 *   D0 exit           RadioReady off, interrupt masked, MAC off
 *
 * The worker thread runs rtwwifi.cpp (Windows' WDI requests). A scan is
 * driven from there one channel at a time (RtwScanChannel), while the DPC
 * (w2.c) puts every beacon and probe response with its RSSI into the scan
 * store (rtwrx.c). Nothing is transmitted unless ScanProbe is 1: then
 * each scan sends one wildcard probe request on every channel outside the
 * 5 GHz DFS range (rtwtx.c, CH8), a first test of the TX path before W4b.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "rtw8852be.h"
#include "rtwcore.h"

static KSTART_ROUTINE RtwWorkerMain;

/* in ntifs.h, not ntddk.h; ntoskrnl exports it */
NTSYSAPI NTSTATUS NTAPI ZwWaitForSingleObject(_In_ HANDLE Handle, _In_ BOOLEAN Alertable,
                                              _In_opt_ PLARGE_INTEGER Timeout);

VOID
RtwDelayMs(_In_ ULONG Ms)
{
    LARGE_INTEGER t;

    t.QuadPart = -10000LL * (LONGLONG)(Ms ? Ms : 1);
    (VOID)KeDelayExecutionThread(KernelMode, FALSE, &t);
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

static VOID
W4Config(_In_ PRTW_DEVICE_CONTEXT Ctx, _Out_ rtw_w3_cfg *Cfg)
{
    /* the W3 knobs, which were board-tested with these defaults */
    Cfg->dack = (int)Knob(Ctx, L"W3Dack", 1, 0, 1);
    Cfg->rx_dck = (int)Knob(Ctx, L"W3RxDck", 1, 0, 2);
    Cfg->rf_h2c = (int)Knob(Ctx, L"W3RfH2c", 1, 0, 1);
}

/* ------------------------------------------------------ the event log */

/*
 * Events that end a link or restart the device, kept across restarts:
 * W4EventCount (never reset), W4Event0..7 (the last eight, round robin)
 * and W4EventLast, each "#n yyyy-mm-dd hh:mm:ss.mmm UTC | what | the
 * data path just before". PASSIVE_LEVEL.
 */
VOID
RtwEvent(_In_ PRTW_DEVICE_CONTEXT Ctx, _In_ PCWSTR What)
{
    LARGE_INTEGER now;
    TIME_FIELDS tf;
    WCHAR name[16];
    ULONG n = 0;
    const rtw_wd_pool *a0 = &Ctx->Core.wd[RTW89_TXCH_ACH0];

    (VOID)RtwRegQueryULong(Ctx, L"W4EventCount", &n);
    n++;
    RtwRegULong(Ctx, L"W4EventCount", n);
    KeQuerySystemTime(&now);
    RtlTimeToTimeFields(&now, &tf);
    (VOID)RtlStringCchPrintfW(name, RTL_NUMBER_OF(name), L"W4Event%u", n % 8);
    RtwRegString(Ctx, name,
                 L"#%u %04u-%02u-%02u %02u:%02u:%02u.%03u UTC | %s | linked %u radio %u, rx %u (to Windows %u, dropped %u), "
                 L"tx %u, ACH0 busy %u sent %u released %u, TX FIFO %u, pool full %u, pumps %u, D0 starts %u",
                 n, tf.Year, tf.Month, tf.Day, tf.Hour, tf.Minute, tf.Second, tf.Milliseconds, What, Ctx->Linked,
                 Ctx->RadioReady, Ctx->RxDataFrames, Ctx->RxDelivered, Ctx->RxDataDrops, Ctx->TxDataFrames, a0->busy,
                 a0->sent, a0->released, rtw_fq_count(&Ctx->TxData), Ctx->TxPoolFull, Ctx->TxPumps, Ctx->W4Starts);
    RtwRegString(Ctx, L"W4EventLast", L"#%u %04u-%02u-%02u %02u:%02u:%02u.%03u UTC | %s", n, tf.Year, tf.Month,
                 tf.Day, tf.Hour, tf.Minute, tf.Second, tf.Milliseconds, What);
}

/* ------------------------------------------------------- TX and FIFOs */

#define RTW_W4_MGMT_SLOTS   32      /* CH8 */
#define RTW_W4_DATA_SLOTS   128     /* ACH0 */
#define RTW_W4_RXDATA_FQ    512     /* several full aggregates while NetAdapter's thread waits for a CPU */
#define RTW_W4_RXMGMT_FQ    16
#define RTW_W4_TXDATA_FQ    128
#define RTW_W4_REORDER      128     /* two sessions of 64 */
#define RTW_W4_FRAMES       (RTW_W4_RXDATA_FQ + RTW_W4_RXMGMT_FQ + RTW_W4_TXDATA_FQ + RTW_W4_REORDER)

/* CH8 and ACH0 pages in one common buffer, and the frame FIFOs; kept until ReleaseHardware */
static VOID
TxAlloc(_In_ PRTW_DEVICE_CONTEXT Ctx)
{
    NTSTATUS status;
    u8 *m;

    if (Ctx->TxPool == NULL && Ctx->Dma != NULL) {
        status = WdfCommonBufferCreate(Ctx->Dma, (RTW_W4_MGMT_SLOTS + RTW_W4_DATA_SLOTS) * RTW_TX_SLOT_SIZE,
                                       WDF_NO_OBJECT_ATTRIBUTES, &Ctx->TxPool);
        RtwRegULong(Ctx, L"W4TxPoolStatus", (ULONG)status);
        if (!NT_SUCCESS(status)) {
            Ctx->TxPool = NULL;
        }
    }
    if (Ctx->FqMem == NULL) {
        Ctx->FqMem = (PUCHAR)ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                             (SIZE_T)RTW_W4_FRAMES * RTW_FQ_SLOT, RTW_POOL_TAG);
    }
    m = Ctx->FqMem;
    if (m != NULL) {
        rtw_fq_init(&Ctx->RxData, m, RTW_W4_RXDATA_FQ);
        m += RTW_W4_RXDATA_FQ * RTW_FQ_SLOT;
        rtw_fq_init(&Ctx->RxMgmt, m, RTW_W4_RXMGMT_FQ);
        m += RTW_W4_RXMGMT_FQ * RTW_FQ_SLOT;
        rtw_fq_init(&Ctx->TxData, m, RTW_W4_TXDATA_FQ);
        m += RTW_W4_TXDATA_FQ * RTW_FQ_SLOT;
        Ctx->Ro[0].mem = m;
        Ctx->Ro[1].mem = m + (RTW_W4_REORDER / 2) * RTW_FQ_SLOT;
    }
}

/* the pools from empty, at each D0 entry (MAC init starts every ring at 0) */
static VOID
TxReset(_In_ PRTW_DEVICE_CONTEXT Ctx)
{
    u8 *va;
    u64 dma;

    if (Ctx->TxPool == NULL) {
        return;
    }
    va = (u8 *)WdfCommonBufferGetAlignedVirtualAddress(Ctx->TxPool);
    dma = (u64)WdfCommonBufferGetAlignedLogicalAddress(Ctx->TxPool).QuadPart;
    RtlZeroMemory(va, (RTW_W4_MGMT_SLOTS + RTW_W4_DATA_SLOTS) * RTW_TX_SLOT_SIZE);
    (VOID)rtw_tx_pool_init(&Ctx->Core, RTW89_TXCH_CH8, va, dma, RTW_W4_MGMT_SLOTS);
    (VOID)rtw_tx_pool_init(&Ctx->Core, RTW89_TXCH_ACH0, va + RTW_W4_MGMT_SLOTS * RTW_TX_SLOT_SIZE,
                           dma + (u64)RTW_W4_MGMT_SLOTS * RTW_TX_SLOT_SIZE, RTW_W4_DATA_SLOTS);
}

VOID
RtwTxFree(_In_ PRTW_DEVICE_CONTEXT Ctx)
{
    RtlZeroMemory(&Ctx->Core.wd, sizeof(Ctx->Core.wd));
    if (Ctx->TxPool != NULL) {
        WdfObjectDelete(Ctx->TxPool);
        Ctx->TxPool = NULL;
    }
    if (Ctx->FqMem != NULL) {
        RtlZeroMemory(&Ctx->RxData, sizeof(Ctx->RxData));
        RtlZeroMemory(&Ctx->RxMgmt, sizeof(Ctx->RxMgmt));
        RtlZeroMemory(&Ctx->TxData, sizeof(Ctx->TxData));
        RtlZeroMemory(Ctx->Ro, sizeof(Ctx->Ro));
        ExFreePoolWithTag(Ctx->FqMem, RTW_POOL_TAG);
        Ctx->FqMem = NULL;
    }
}

/* one frame onto its ring; the DPC frees pages under the same lock */
int
RtwTxSubmit(_In_ PRTW_DEVICE_CONTEXT Ctx, _In_ const rtw_tx_desc *T, _In_reads_(Len) const u8 *Frame, _In_ USHORT Len)
{
    int ret;

    if (!Ctx->RadioReady) {
        return RTW_EPERM;
    }
    WdfInterruptAcquireLock(Ctx->Interrupt);
    ret = rtw_tx_submit(&Ctx->Core, T, Frame, Len);
    WdfInterruptReleaseLock(Ctx->Interrupt);
    return ret;
}

/* a management frame on CH8 at the band's lowest rate */
int
RtwTxMgmt(_In_ PRTW_DEVICE_CONTEXT Ctx, _In_reads_(Len) const u8 *Frame, _In_ USHORT Len)
{
    rtw_tx_desc t;
    u8 band = Ctx->Core.phy.chan.channel > 14 ? RTW89_BAND_5G : RTW89_BAND_2G;
    int ret;

    rtw_tx_desc_mgmt(&t, Len, (Frame[4] & 1u) != 0, band, 0);
    ret = RtwTxSubmit(Ctx, &t, Frame, Len);
    if (ret == RTW_OK) {
        Ctx->TxMgmtFrames++;
    }
    return ret;
}

/* pages still out on a channel (release reports not back yet) */
ULONG
RtwTxBusy(_In_ PRTW_DEVICE_CONTEXT Ctx, _In_ ULONG Ch)
{
    ULONG n;

    WdfInterruptAcquireLock(Ctx->Interrupt);
    n = Ctx->Core.wd[Ch].busy;
    WdfInterruptReleaseLock(Ctx->Interrupt);
    return n;
}

int
RtwScanProbe(_In_ PRTW_DEVICE_CONTEXT Ctx, _In_ UCHAR Channel)
{
    u8 frame[64];
    u32 n;
    int ret;

    if (!Ctx->RadioReady || Ctx->Core.wd[RTW89_TXCH_CH8].slots == 0) {
        return RTW_EPERM;
    }
    n = rtw_build_probe_req(frame, sizeof(frame), Ctx->Core.mac_addr, (const u8 *)"", 0,
                            Channel > 14 ? RTW89_BAND_5G : RTW89_BAND_2G);
    ret = n != 0 ? RtwTxMgmt(Ctx, frame, (USHORT)n) : RTW_EINVAL;
    if (ret == RTW_OK) {
        Ctx->ProbesSent++;
    } else {
        Ctx->ProbeErrors++;
    }
    return ret;
}

/* ------------------------------------------------------- RX dispatch */

static BOOLEAN
MacEq(_In_reads_(6) const u8 *A, _In_reads_(6) const u8 *B)
{
    return RtlEqualMemory(A, B, 6) ? TRUE : FALSE;
}

/*
 * A data frame, in order, into NetAdapter's FIFO; the interrupt lock held.
 * Its packet number is checked here and not as the frame arrives: the
 * frames of a block ack session are in the sender's order only after the
 * reorder buffer (mac80211 checks it after reordering too). A repeated
 * frame comes after up to 63 later ones of its TID, and the sender's one
 * counter also numbers its frames of other TIDs in between, so on arrival
 * it can be further behind than the 64 numbers rtw_rx_pn_ok remembers.
 */
static void
PushRx(void *C, const u8 *F, u32 Len, u32 Tag)
{
    PRTW_DEVICE_CONTEXT ctx = (PRTW_DEVICE_CONTEXT)C;

    if (!rtw_rx_pn_ok(&ctx->RxPn, F, Len, (u32)(KeQueryInterruptTime() / 10000))) {
        ctx->RxDataDrops++;
        return;     /* sent before: a replay */
    }
    if (rtw_fq_push(&ctx->RxData, F, Len, Tag)) {
        ctx->RxPending = 1;
        ctx->RxDataFrames++;
    } else {
        ctx->RxDataDrops++;
    }
}

VOID
RtwRxReorder(_In_ PRTW_DEVICE_CONTEXT Ctx, _In_ ULONG Slot, _In_ BOOLEAN On, _In_ UCHAR Tid, _In_ USHORT Ssn)
{
    rtw_ro *ro = &Ctx->Ro[Slot & 1];

    if (RtwInterruptConnected(Ctx)) {
        WdfInterruptAcquireLock(Ctx->Interrupt);
        if (On && Ctx->RxReorderMs != 0) {
            rtw_ro_start(ro, Tid, Ssn, PushRx, Ctx);
        } else {
            rtw_ro_stop(ro, PushRx, Ctx);
        }
        WdfInterruptReleaseLock(Ctx->Interrupt);
    } else {
        rtw_ro_stop(ro, PushRx, Ctx);
    }
}

BOOLEAN
RtwRxExpire(_In_ PRTW_DEVICE_CONTEXT Ctx)
{
    ULONG now, i;
    BOOLEAN wait = FALSE, up;

    if (!Ctx->RoArmed || !RtwInterruptConnected(Ctx)) {
        return FALSE;
    }
    WdfInterruptAcquireLock(Ctx->Interrupt);
    now = (ULONG)(KeQueryInterruptTime() / 10000);
    for (i = 0; i < RTL_NUMBER_OF(Ctx->Ro); i++) {
        if (rtw_ro_expire(&Ctx->Ro[i], now, Ctx->RxReorderMs, PushRx, Ctx)) {
            wait = TRUE;
        }
    }
    Ctx->RoArmed = wait;        /* the DPC arms it again under this lock */
    up = Ctx->RxPending != 0;
    WdfInterruptReleaseLock(Ctx->Interrupt);
    if (up) {
        RtwW4AfterDpcRx(Ctx);
    }
    return wait;
}

/*
 * Every good 802.11 frame, from the DPC with the interrupt lock held
 * (DIRQL): beacons of our BSS mark it heard, the AP's management frames
 * to us go to the worker, its data frames to NetAdapter. Copies only.
 */
static void
RtwOnFrame(void *C, const rtw_rx_pkt *P)
{
    PRTW_DEVICE_CONTEXT ctx = (PRTW_DEVICE_CONTEXT)C;
    const u8 *f = P->data;
    u32 fc, type, sub;

    if (ctx->ConnBssidSet != 0 && ctx->Linked && P->len >= 20 + RTW_FCS_LEN && f[0] == 0x84) {
        /* a block ack request: the sender gave up on what is before its sequence number */
        ULONG i;
        u16 ssn = 0;
        u8 tid = 0;

        if (rtw_bar_parse(f, P->len - RTW_FCS_LEN, ctx->Core.mac_addr, ctx->ConnBssid, &tid, &ssn)) {
            for (i = 0; i < RTL_NUMBER_OF(ctx->Ro); i++) {
                if (ctx->Ro[i].on && ctx->Ro[i].tid == tid) {
                    rtw_ro_bar(&ctx->Ro[i], ssn, (u32)(KeQueryInterruptTime() / 10000), PushRx, ctx);
                }
            }
        }
        return;
    }
    if (P->len < 24 + RTW_FCS_LEN || ctx->ConnBssidSet == 0) {
        return;
    }
    fc = rtw_get_le16(f);
    type = (fc >> 2) & 3u;
    sub = (fc >> 4) & 15u;
    if (ctx->JoinWatch) {
        ctx->JoinFrames++;
        if (type == 0 && (sub == 8 || sub == 5)) {
            ULONG i;

            ctx->JoinBeacons++;
            for (i = 0; i < ctx->JoinSeenCount && !MacEq(ctx->JoinSeen[i], f + 16); i++) {
            }
            if (i == ctx->JoinSeenCount && i < RTL_NUMBER_OF(ctx->JoinSeen)) {
                RtlCopyMemory(ctx->JoinSeen[i], f + 16, 6);
                ctx->JoinSeenCount++;
            }
        }
    }
    /* anything from the AP shows it is still there (beacon loss) */
    if (MacEq(f + 10, ctx->ConnBssid)) {
        ctx->LastBeaconMs = (ULONG)(KeQueryInterruptTime() / 10000);
    }
    if (type == 0) {
        if ((sub == 8 || sub == 5) && MacEq(f + 16, ctx->ConnBssid)) {
            /* by BSSID only: a hidden AP's beacon names no SSID */
            ctx->LastBeaconMs = (ULONG)(KeQueryInterruptTime() / 10000);
            ctx->BeaconSeen = 1;
            if (sub == 8) {
                ctx->JoinTargetBeacons++;
            } else {
                ctx->JoinTargetProbeResp++;
            }
        } else if ((sub == 1 || sub == 3 || sub == 10 || sub == 11 || sub == 12 || sub == 13) &&
                   MacEq(f + 4, ctx->Core.mac_addr) && MacEq(f + 10, ctx->ConnBssid)) {
            if (rtw_fq_push(&ctx->RxMgmt, f, P->len - RTW_FCS_LEN, 0)) {
                ctx->MgmtPending = 1;
            }
        }
    } else if (type == 2 && ctx->Linked && MacEq(f + 10, ctx->ConnBssid) &&
               ((f[4] & 1u) != 0 || MacEq(f + 4, ctx->Core.mac_addr))) {
        if ((fc & 0x4000) != 0 && !P->hw_dec) {
            ctx->RxDataDrops++;
            return;     /* no key for it, or its MIC is wrong */
        }
        if (rtw_rx_dup(&ctx->RxDup, f, P->len)) {
            return;     /* a retry of a frame already taken (our ACK did not get through) */
        }
        /* the packet number: PushRx */
        if ((f[4] & 1u) == 0) {
            int tid = rtw_ro_tid(f, P->len);

            rtw_perf_rx(&ctx->Perf, P);
            if (tid >= 0) {
                ULONG i;

                for (i = 0; i < RTL_NUMBER_OF(ctx->Ro); i++) {
                    rtw_ro *ro = &ctx->Ro[i];

                    if (!ro->on || ro->tid != (u8)tid) {
                        continue;
                    }
                    rtw_ro_rx(ro, f, P->len, (u32)P->hw_dec, (u32)(KeQueryInterruptTime() / 10000), PushRx, ctx);
                    if (ro->count != 0 && !ctx->RoArmed) {
                        ctx->RoArmed = 1;
                        ctx->MgmtPending = 1;   /* wakes the worker: RtwRxExpire */
                    }
                    return;
                }
            }
        }
        PushRx(ctx, f, P->len, (u32)P->hw_dec);
    }
}

VOID
RtwW4AttachRx(_In_ PRTW_DEVICE_CONTEXT Ctx)
{
    WdfInterruptAcquireLock(Ctx->Interrupt);
    Ctx->W2.frame_fn = RtwOnFrame;
    Ctx->W2.frame_ctx = Ctx;
    WdfInterruptReleaseLock(Ctx->Interrupt);
}

/* the interrupt lock held, when there is an interrupt */
static VOID
SetJoinWatch(_In_ PRTW_DEVICE_CONTEXT Ctx, _In_ BOOLEAN On)
{
    if (On) {
        Ctx->JoinFrames = Ctx->JoinBeacons = Ctx->JoinSeenCount = 0;
        Ctx->JoinTargetBeacons = Ctx->JoinTargetProbeResp = 0;
    }
    Ctx->JoinWatch = On ? 1 : 0;
}

VOID
RtwJoinWatch(_In_ PRTW_DEVICE_CONTEXT Ctx, _In_ BOOLEAN On, _In_ BOOLEAN KeepAll)
{
    if (RtwInterruptConnected(Ctx)) {
        WdfInterruptAcquireLock(Ctx->Interrupt);
        SetJoinWatch(Ctx, On);
        WdfInterruptReleaseLock(Ctx->Interrupt);
    } else {
        SetJoinWatch(Ctx, On);      /* a worker that stops before D0 entry */
    }
    if (Ctx->RadioReady) {
        /* the scan filter: no address or beacon checks in the hardware;
         * RtwOnFrame keeps only what is ours */
        rtw_scan_rx_filter(&Ctx->Core, (On || KeepAll) ? 1 : 0, 0);
    }
}

BOOLEAN
RtwScanHeard(_In_ PRTW_DEVICE_CONTEXT Ctx, _In_reads_(6) const UCHAR *Bssid, _Out_ BOOLEAN *ProbeResp)
{
    const rtw_scan_store *s = Ctx->ScanStore;
    ULONG i;

    *ProbeResp = FALSE;
    for (i = 0; s != NULL && i < s->count; i++) {
        if (MacEq(s->e[i].bssid, Bssid)) {
            *ProbeResp = s->e[i].probe_resp != 0;
            return TRUE;
        }
    }
    return FALSE;
}

/* PASSIVE_LEVEL: NetAdapter told about frames already in the RX FIFO */
VOID
RtwW4AfterDpcRx(_In_ PRTW_DEVICE_CONTEXT Ctx)
{
    KIRQL irql;

    InterlockedExchange(&Ctx->RxPending, 1);
    KeRaiseIrql(DISPATCH_LEVEL, &irql);
    RtwW4AfterDpc(Ctx);
    KeLowerIrql(irql);
}

/* the DPC, after it released the interrupt lock (DISPATCH_LEVEL) */
VOID
RtwW4AfterDpc(_In_ PRTW_DEVICE_CONTEXT Ctx)
{
    NETPACKETQUEUE rx = NULL;

    if (InterlockedExchange(&Ctx->MgmtPending, 0) != 0) {
        KeSetEvent(&Ctx->WakeEvent, IO_NO_INCREMENT, FALSE);
    }
    if (InterlockedExchange(&Ctx->TxReleaseWake, 0) != 0) {
        Ctx->TxReleaseWakes++;
        KeSetEvent(&Ctx->WakeEvent, IO_NO_INCREMENT, FALSE);
    }
    if (InterlockedExchange(&Ctx->RxPending, 0) == 0) {
        return;
    }
    KeAcquireSpinLockAtDpcLevel(&Ctx->DataLock);
    if (Ctx->RxNotify && Ctx->RxQueue != NULL) {
        Ctx->RxNotify = FALSE;
        rx = Ctx->RxQueue;
        WdfObjectReference(rx);
    }
    KeReleaseSpinLockFromDpcLevel(&Ctx->DataLock);
    if (rx != NULL) {
        NetRxQueueNotifyMoreReceivedPacketsAvailable(rx);
        WdfObjectDereference(rx);
    }
}

/* PrepareHardware, after the probe: W1 with the MAC left on. */
BOOLEAN
RtwW4Prepare(_In_ PRTW_DEVICE_CONTEXT Ctx)
{
    const u8 *m = Ctx->Core.mac_addr;

    RtwRegString(Ctx, L"W4State", L"starting: W1");
    Ctx->Stage = RTW_STAGE_W3;      /* W1 leaves the MAC on for anything past W1 */
    RtwW1Run(Ctx);
    if (!Ctx->Core.powered || !Ctx->Core.fw_ready) {
        RtwRegString(Ctx, L"W4State", L"failed: W1 (see W1State, W1Error)");
        return FALSE;
    }
    if ((m[0] | m[1] | m[2] | m[3] | m[4] | m[5]) == 0 || (m[0] & m[1] & m[2] & m[3] & m[4] & m[5]) == 0xFF) {
        RtwRegString(Ctx, L"W4State", L"failed: no MAC address in the efuse");
        return FALSE;
    }
    TxAlloc(Ctx);
    RtwRegString(Ctx, L"W4State", L"W1 done, waiting for D0 entry");
    return TRUE;
}

/* D0 entry, before the interrupt is enabled: the MAC again after a low-power state. */
NTSTATUS
RtwW4D0Entry(_In_ PRTW_DEVICE_CONTEXT Ctx)
{
    rtw_dev *d = &Ctx->Core;
    int ret;

    if (d->ops == NULL || d->powered || Ctx->BdRings == NULL) {
        return STATUS_SUCCESS;      /* on since PrepareHardware, or W1 never ran */
    }
    RtwRegString(Ctx, L"W4State", L"D0 entry: MAC start");
    ret = rtw_core_start(d);
    RtwRegULong(Ctx, L"W4MacStartStatus", (ULONG)ret);
    if (ret != RTW_OK) {
        RtwRegString(Ctx, L"W4Error", L"MAC start: %S: %d (%S)", d->step != NULL ? d->step : "?", ret, d->last_err);
        RtwRegString(Ctx, L"W4State", L"failed: MAC start at D0 entry");
    }
    /* the device starts anyway: WiFiCx gets no radio, the values say why */
    return STATUS_SUCCESS;
}

/* D0 entry, interrupt connected and enabled: the RX path check, then the radio. */
VOID
RtwW4D0EntryPost(_In_ PRTW_DEVICE_CONTEXT Ctx)
{
    rtw_dev *d = &Ctx->Core;
    rtw_w3_cfg cfg;
    u64 t0;
    int ret;

    if (!d->powered) {
        return;
    }
    Ctx->W4Starts++;
    RtwRegULong(Ctx, L"W4Starts", Ctx->W4Starts);
    RtwRegString(Ctx, L"W4State", L"D0 entry: RX path check");
    if (!RtwW2Check(Ctx)) {
        RtwRegString(Ctx, L"W4State", L"failed: RX path (see W2State)");
        return;
    }
    RtwRegString(Ctx, L"W4State", L"D0 entry: phy init");
    W4Config(Ctx, &cfg);
    d->last_err[0] = '\0';
    t0 = (u64)KeQueryInterruptTime();
    ret = rtw_phy_init(d, &cfg);
    RtwRegULong(Ctx, L"W3PhyInitStatus", (ULONG)ret);
    RtwRegULong(Ctx, L"W3PhyInitMs", (ULONG)(((u64)KeQueryInterruptTime() - t0) / 10000));
    if (ret != RTW_OK) {
        RtwRegString(Ctx, L"W4Error", L"phy init: %S: %d (%S)", d->step != NULL ? d->step : "?", ret, d->last_err);
        RtwRegString(Ctx, L"W4State", L"failed: phy init");
        return;
    }
    RtwRegString(Ctx, L"W3Rfk", L"RCK %05X/%05X, DACK %s (timeouts %02X), RX DCK %u runs, SWSI timeouts %u",
                 d->phy.rck[0], d->phy.rck[1], d->phy.dack_done ? L"done" : L"not run", d->phy.dack_timeouts,
                 d->phy.rx_dck_runs, d->phy.swsi_timeouts);
    /* one TX power for all rates until rtw89's tables are ported (TxPowerDbm, 0: untouched) */
    {
        ULONG dbm = Knob(Ctx, L"TxPowerDbm", 14, 0, 20);

        if (dbm != 0) {
            rtw_txpwr_default(d, (s8)(dbm * 2));
        }
        RtwRegString(Ctx, L"W4TxPower", L"%u dBm for every rate (0: not set), reference %08X", dbm,
                     rtw_txpwr_ref_cw(0));
    }
    TxReset(Ctx);
    Ctx->Sta.created = 0;       /* MAC init cleared the firmware's station */
    InterlockedExchange(&Ctx->Linked, 0);
    RtwW4AttachRx(Ctx);
    InterlockedExchange(&Ctx->RadioReady, 1);
    RtwRegString(Ctx, L"W4State", L"radio ready");
    KeSetEvent(&Ctx->WakeEvent, IO_NO_INCREMENT, FALSE);
}

/* D0 exit, before the interrupt is disabled (the worker is stopped by now). */
VOID
RtwW4D0Exit(_In_ PRTW_DEVICE_CONTEXT Ctx)
{
    RtwEvent(Ctx, Ctx->Linked ? L"D0 exit while linked" : L"D0 exit");
    InterlockedExchange(&Ctx->RadioReady, 0);
    if (Ctx->Core.ops == NULL || !Ctx->Core.powered) {
        return;
    }
    if (Ctx->Interrupt != NULL) {
        WdfInterruptAcquireLock(Ctx->Interrupt);
        Ctx->W2.scan = NULL;
        Ctx->W2.frame_fn = NULL;
        InterlockedExchange(&Ctx->Linked, 0);
        rtw_pci_disable_intr(&Ctx->Core);
        WdfInterruptReleaseLock(Ctx->Interrupt);
        KeFlushQueuedDpcs();
    }
    rtw_core_stop(&Ctx->Core);
    RtwRegString(Ctx, L"PowerState", L"%s", Ctx->Core.powered ? L"on" : L"off");
    RtwRegString(Ctx, L"W4State", L"D0 exit: MAC off");
}

BOOLEAN
RtwWaitRadio(_In_ PRTW_DEVICE_CONTEXT Ctx, _In_ ULONG Ms)
{
    ULONG waited = 0;

    while (!Ctx->RadioReady && waited < Ms && !Ctx->WorkerStop) {
        RtwDelayMs(10);
        waited += 10;
    }
    return Ctx->RadioReady != 0;
}

/* ---------------------------------------------------------------- scan */

VOID
RtwScanBegin(_In_ PRTW_DEVICE_CONTEXT Ctx)
{
    rtw_scan_store_reset(Ctx->ScanStore);
    WdfInterruptAcquireLock(Ctx->Interrupt);
    RtlZeroMemory(Ctx->W2.ppdu_scan, sizeof(Ctx->W2.ppdu_scan));
    Ctx->W2.chan_idx = RTW_RX_CHANNELS_MAX;
    Ctx->W2.scan = Ctx->ScanStore;
    WdfInterruptReleaseLock(Ctx->Interrupt);
    rtw_scan_rx_filter(&Ctx->Core, 1, 0);
}

int
RtwScanChannel(_In_ PRTW_DEVICE_CONTEXT Ctx, _In_ UCHAR Channel)
{
    rtw_w3_cfg cfg;
    u8 band;
    int ret;

    if (!Ctx->RadioReady) {
        return RTW_EPERM;
    }
    W4Config(Ctx, &cfg);
    band = Ctx->Core.phy.chan.band;
    /* the radio already there (a scan while linked): leave it alone */
    ret = Ctx->Core.phy.chan.channel == Channel ? RTW_OK : rtw_set_channel(&Ctx->Core, Channel, &cfg);
    if (ret == RTW_OK && Ctx->Core.phy.chan.band != band) {
        rtw_rfk89_band(&Ctx->Core);     /* rtw8852b_rfk_band_changed; nothing unless Rfk89's TSSI runs */
    }
    WdfInterruptAcquireLock(Ctx->Interrupt);
    Ctx->W2.channel = Channel;      /* for beacons without a DS parameter set */
    WdfInterruptReleaseLock(Ctx->Interrupt);
    return ret;
}

/* what rtw89's calibrations did (W4Rfk89); PASSIVE_LEVEL, the worker */
static VOID
RfkReport(_In_ PRTW_DEVICE_CONTEXT Ctx, _In_ ULONG Ms)
{
    const rtw_phy_state *p = &Ctx->Core.phy;
    const rtw89b_result *r = &p->rfk89_res;

    RtwRegString(Ctx, L"W4Rfk89", L"Rfk89 0x%02X, runs %u, channel %u, width %u, %u ms; IQK failed 0x%02X (path A LOK 1, TX 2, "
                                  L"RX 4; B 10, 20, 40), DACK timeouts 0x%02X, DPK failed 0x%X, txagc 0x%02X 0x%02X, TSSI %u %u; "
                                  L"tracking %u rounds, thermal %u %u; not done: %u coexistence notices, %u TX stops",
                 Ctx->Rfk89, p->rfk89_runs, p->chan.channel, 20u << p->chan.bw, Ms, r->iqk_fail, r->dack_timeouts, r->dpk_fail,
                 r->dpk_txagc[0], r->dpk_txagc[1], r->tssi_mode[0], r->tssi_mode[1], p->rfk89_tracks, p->rfk89_thermal[0],
                 p->rfk89_thermal[1], p->rfk89_coex, p->rfk89_sch_tx);
}

/*
 * rtw89's track work (rtw8852b_rfk_track): every two seconds while linked
 * and on the channel that was calibrated, when Rfk89 has RTW89B_DPK_TRK.
 * The worker, PASSIVE_LEVEL: it is the only thread that uses the radio.
 */
VOID
RtwRfkTrack(_In_ PRTW_DEVICE_CONTEXT Ctx)
{
    ULONG now = (ULONG)(KeQueryInterruptTime() / 10000);
    const rtw_chan *c = &Ctx->Core.phy.chan;

    if ((Ctx->Rfk89 & RTW89B_DPK_TRK) == 0 || !Ctx->Linked || !Ctx->RadioReady || now - Ctx->RfkTrackMs < 2000 ||
        c->channel == 0 || c->channel != Ctx->RfkChannel || c->bw != Ctx->RfkBw) {
        return;
    }
    Ctx->RfkTrackMs = now;
    rtw_rfk89_track(&Ctx->Core);
    if ((Ctx->Core.phy.rfk89_tracks & 15u) == 1) {
        RfkReport(Ctx, 0);      /* every half minute */
    }
}

int
RtwJoinChannel(_In_ PRTW_DEVICE_CONTEXT Ctx, _In_ UCHAR Channel, _In_ UCHAR Bw, _In_ BOOLEAN Iqk)
{
    rtw_w3_cfg cfg;
    rtw_dev *d = &Ctx->Core;
    ULONG t0, rfk;
    int ret = RTW_OK;

    if (!Ctx->RadioReady) {
        return RTW_EPERM;
    }
    W4Config(Ctx, &cfg);
    /* Rfk89: which calibrations run as Linux rtw89 has them (rtw89rfk.c), RTW89B_* bits; 0: none */
    rfk = Knob(Ctx, L"Rfk89", 0, 0, RTW89B_ALL);
    if ((rfk & (RTW89B_TSSI | RTW89B_DPK)) != 0) {
        /* our RX DCK and IQK do not know of a path in TSSI mode, and rtw89 runs all four together */
        rfk |= RTW89B_RX_DCK | RTW89B_IQK;
    }
    Ctx->Rfk89 = rfk;
    if (Ctx->Core.phy.chan.channel != Channel || Ctx->Core.phy.chan.bw != Bw) {
        ret = rtw_set_channel_bw(&Ctx->Core, Channel, Bw, &cfg);
    }
    WdfInterruptAcquireLock(Ctx->Interrupt);
    Ctx->W2.channel = Channel;
    WdfInterruptReleaseLock(Ctx->Interrupt);
    if (ret == RTW_OK && rfk != 0) {
        /*
         * rtw8852b_rfk_init's RCK and DACK once after power on, then
         * rtw8852b_rfk_channel in its order: RX DCK, IQK, TSSI, DPK. A
         * calibration without its bit is ours when Iqk is set (RX DCK, IQK)
         * or does not run (TSSI, DPK).
         */
        t0 = (ULONG)(KeQueryInterruptTime() / 10000);
        if (!d->phy.rfk89_ready) {
            rtw_rfk89_run(d, rfk & (RTW89B_RCK | RTW89B_DACK));
        }
        if ((rfk & RTW89B_RX_DCK) != 0) {
            rtw_rfk89_run(d, RTW89B_RX_DCK);
        } else if (Iqk) {
            rtw_rfk_rx_dck(d);
        }
        if ((rfk & RTW89B_IQK) != 0) {
            rtw_rfk89_run(d, RTW89B_IQK);
        } else if (Iqk) {
            (VOID)rtw_rfk_iqk(d);
        }
        rtw_rfk89_run(d, rfk & (RTW89B_TSSI | RTW89B_DPK));
        rtw_rfk89_setup(d);     /* tracking alone, too */
        Ctx->RfkChannel = Channel;
        Ctx->RfkBw = Bw;
        Ctx->RfkTrackMs = (ULONG)(KeQueryInterruptTime() / 10000);
        RfkReport(Ctx, (ULONG)(KeQueryInterruptTime() / 10000) - t0);
    } else if (ret == RTW_OK && Iqk) {
        /* rtw8852b_rfk_channel, as far as it is written again here */
        t0 = (ULONG)(KeQueryInterruptTime() / 10000);
        rtw_rfk_rx_dck(&Ctx->Core);
        (VOID)rtw_rfk_iqk(&Ctx->Core);
        RtwRegString(Ctx, L"W4Iqk", L"runs %u, last: channel %u, width %u, failed 0x%02X (path A LOK 1, TX 2, RX 4; B 10, 20, "
                                    L"40), %u ms, timeouts in all %u",
                     Ctx->Core.phy.iqk_runs, Channel, 20u << Bw, Ctx->Core.phy.iqk_fail,
                     (ULONG)(KeQueryInterruptTime() / 10000) - t0, Ctx->Core.phy.iqk_timeouts);
    }
    return ret;
}

/* The DPC stops filling the store; the worker may read it from here on. */
VOID
RtwScanEnd(_In_ PRTW_DEVICE_CONTEXT Ctx)
{
    WdfInterruptAcquireLock(Ctx->Interrupt);
    Ctx->W2.scan = NULL;
    WdfInterruptReleaseLock(Ctx->Interrupt);
    if (Ctx->RadioReady) {
        rtw_scan_rx_filter(&Ctx->Core, 0, 0);
        rtw_rfk89_scan_end(&Ctx->Core);     /* rtw8852b_rfk_scan; nothing unless Rfk89's TSSI runs */
    }
}

/* -------------------------------------------------------------- worker */

static VOID
RtwWorkerMain(_In_ PVOID Context)
{
    PRTW_DEVICE_CONTEXT ctx = (PRTW_DEVICE_CONTEXT)Context;

    /* every sent frame passes through here: ahead of the programs that make
     * them (a budget per round keeps the pump from holding the CPU) */
    if (ctx->SpeedUp) {
        (VOID)KeSetPriorityThread(KeGetCurrentThread(), LOW_REALTIME_PRIORITY);
    }
    (VOID)ExSetTimerResolution(10000, TRUE);    /* 1 ms waits while a scan steps */
    RtwWifiRun(ctx);
    (VOID)ExSetTimerResolution(0, FALSE);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

NTSTATUS
RtwStartWorker(_In_ PRTW_DEVICE_CONTEXT Ctx)
{
    HANDLE h;
    NTSTATUS status;

    if (!Ctx->WifiMode || Ctx->Worker != NULL) {
        return STATUS_SUCCESS;
    }
    InterlockedExchange(&Ctx->WorkerStop, 0);
    status = PsCreateSystemThread(&h, THREAD_ALL_ACCESS, NULL, NULL, NULL, RtwWorkerMain, Ctx);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    status = ObReferenceObjectByHandle(h, THREAD_ALL_ACCESS, *PsThreadType, KernelMode, (PVOID *)&Ctx->Worker,
                                       NULL);
    if (!NT_SUCCESS(status)) {
        /* it runs, but RtwStopWorker could not wait for it: stop it now */
        Ctx->Worker = NULL;
        InterlockedExchange(&Ctx->WorkerStop, 1);
        KeSetEvent(&Ctx->WakeEvent, IO_NO_INCREMENT, FALSE);
        (VOID)ZwWaitForSingleObject(h, FALSE, NULL);
    }
    ZwClose(h);
    return status;
}

VOID
RtwStopWorker(_In_ PRTW_DEVICE_CONTEXT Ctx)
{
    if (Ctx->Worker == NULL) {
        return;
    }
    InterlockedExchange(&Ctx->WorkerStop, 1);
    KeSetEvent(&Ctx->WakeEvent, IO_NO_INCREMENT, FALSE);
    (VOID)KeWaitForSingleObject(Ctx->Worker, Executive, KernelMode, FALSE, NULL);
    ObDereferenceObject(Ctx->Worker);
    Ctx->Worker = NULL;
}
