/*
 * w3.c - milestone W3 on Windows: bring the radio up and run a passive
 * scan. Runs from W2 (D0 entry, interrupt connected and enabled, MAC on,
 * W2's done ACK received):
 *
 *   rtw_phy_init       BB/RF tables from the firmware elements, Wi-Fi-only
 *                      coex, NCTL, RCK, DACK, RX DCK, PPDU status on
 *   rtw_scan_rx_filter accept beacons and probe responses from any BSS
 *   per channel        rtw_set_channel, then dwell W3DwellMs while the DPC
 *                      (w2.c) parses beacons into the BSS list
 *
 * then records the list (strongest first) as W3Bss0..W3Bss31 and returns
 * to W2, which masks interrupts and powers the MAC off. Nothing is sent:
 * a passive scan only listens, so TX power and TX calibration are not
 * needed yet.
 *
 * Knobs (Device Parameters, REG_DWORD): W3DwellMs (20..2000, default 150),
 * W3Bands (1 2.4 GHz, 2 5 GHz, 3 both, default 3), W3Channel (one channel
 * only, 0 all), W3Dack (default 1), W3RxDck (0, 1 at init and band change,
 * 2 every channel; default 1), W3RfH2c (default 1), W3RxFilter (raw
 * R_AX_RX_FLTR_OPT value for the scan, 0: the rtw89 scan filter).
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "rtw8852be.h"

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
RecordPhy(_In_ PRTW_DEVICE_CONTEXT Ctx)
{
    const rtw_phy_state *p = &Ctx->Core.phy;

    RtwRegString(Ctx, L"W3Tables", L"BB %u regs, gain %u, radio A %u, radio B %u, NCTL %u (fw elements)",
                 p->bb.n, p->bb_gain.n, p->radio[0].n, p->radio[1].n, p->nctl.n);
    RtwRegString(Ctx, L"W3Phy",
                 L"BB %u writes, gain %u entries, RF A %u B %u writes, RF H2C %u/%u (dropped %u), NCTL %u writes "
                 L"(poll %s), RPL bias %u/%u",
                 p->bb_writes, p->bb_gain_entries, p->rf_writes[0], p->rf_writes[1], p->rf_h2c[0], p->rf_h2c[1],
                 p->rf_h2c_dropped, p->nctl_writes, p->nctl_ok ? L"ok" : L"timeout", p->offset_base, p->rssi_base);
    RtwRegString(Ctx, L"W3Rfk",
                 L"RCK %05X/%05X, DACK %s (timeouts %02X), ADDCK %03X %03X / %03X %03X, RX DCK %u runs, "
                 L"SWSI timeouts %u",
                 p->rck[0], p->rck[1], p->dack_done ? L"done" : L"not run", p->dack_timeouts, p->addck[0][0],
                 p->addck[0][1], p->addck[1][0], p->addck[1][1], p->rx_dck_runs, p->swsi_timeouts);
}

static VOID
RecordBss(_In_ PRTW_DEVICE_CONTEXT Ctx)
{
    const rtw_bss_list *l = &Ctx->W3Bss;
    WCHAR name[16], ssid[40], rssi[16];
    ULONG i;

    RtwRegULong(Ctx, L"W3BssCount", l->count);
    for (i = 0; i < RTW_BSS_MAX; i++) {
        const rtw_bss *b = &l->bss[i];

        (VOID)RtlStringCchPrintfW(name, ARRAYSIZE(name), L"W3Bss%u", i);
        if (i >= l->count) {
            RtwRegString(Ctx, name, L"");
            continue;
        }
        if (b->ssid_len == 0 || b->ssid[0] == '\0') {
            (VOID)RtlStringCchCopyW(ssid, ARRAYSIZE(ssid), L"(hidden)");
        } else {
            (VOID)rtw_ssid_utf16(b, (u16 *)ssid, (u32)ARRAYSIZE(ssid));
        }
        if (b->rssi == -128) {
            (VOID)RtlStringCchCopyW(rssi, ARRAYSIZE(rssi), L"? dBm");
        } else {
            (VOID)RtlStringCchPrintfW(rssi, ARRAYSIZE(rssi), L"%d dBm", b->rssi);
        }
        RtwRegString(Ctx, name, L"%s | %02X:%02X:%02X:%02X:%02X:%02X | ch %u | %s | %u beacons | interval %u",
                     ssid, b->bssid[0], b->bssid[1], b->bssid[2], b->bssid[3], b->bssid[4], b->bssid[5],
                     b->channel, rssi, b->beacons, b->interval);
    }
}

/* at PASSIVE_LEVEL, from RtwW2Run: interrupt enabled, MAC on, firmware running */
VOID
RtwW3Run(_In_ PRTW_DEVICE_CONTEXT Ctx)
{
    rtw_dev *d = &Ctx->Core;
    PRTW_W2_STATS w = &Ctx->W2;
    rtw_w3_cfg cfg;
    LARGE_INTEGER t;
    ULONG dwell, bands, only, fltr, i, done = 0, failed = 0, heard = 0;
    WCHAR hits[256];
    size_t left;
    PWCHAR pos;
    u64 t0;
    int ret;

    /* not pageable: it takes the interrupt lock (DIRQL) around the DPC's data */
    dwell = Knob(Ctx, L"W3DwellMs", RTW_W3_DWELL_DEFAULT, 20, 2000);
    bands = Knob(Ctx, L"W3Bands", 3, 1, 3);
    only = Knob(Ctx, L"W3Channel", 0, 0, 177);
    fltr = Knob(Ctx, L"W3RxFilter", 0, 0, 0xFFFFFFFF);
    cfg.dack = (int)Knob(Ctx, L"W3Dack", 1, 0, 1);
    cfg.rx_dck = (int)Knob(Ctx, L"W3RxDck", 1, 0, 2);
    cfg.rf_h2c = (int)Knob(Ctx, L"W3RfH2c", 1, 0, 1);
    cfg.coex = (int)Knob(Ctx, L"Coex", 0, 0, 2);

    RtwRegString(Ctx, L"W3State", L"running: phy init");
    RtwRegString(Ctx, L"W3Error", L"");
    d->last_err[0] = '\0';

    t0 = (u64)KeQueryInterruptTime();
    ret = rtw_phy_init(d, &cfg);
    RtwRegULong(Ctx, L"W3PhyInitStatus", (ULONG)ret);
    RtwRegULong(Ctx, L"W3PhyInitMs", (ULONG)(((u64)KeQueryInterruptTime() - t0) / 10000));
    RecordPhy(Ctx);
    if (ret != RTW_OK) {
        RtwRegString(Ctx, L"W3Error", L"%S: %d (%S)", d->step != NULL ? d->step : "?", ret, d->last_err);
        RtwRegString(Ctx, L"W3State", L"failed in phy init");
        return;
    }

    /* a fresh list for the scan (the DPC writes it under the interrupt lock) */
    WdfInterruptAcquireLock(Ctx->Interrupt);
    RtlZeroMemory(&w->bss, sizeof(w->bss));
    RtlZeroMemory(w->ppdu_bss, sizeof(w->ppdu_bss));
    RtlZeroMemory(w->chan_rx, sizeof(w->chan_rx));
    w->beacons = w->crc = w->ppdu_rssi = w->ppdu_bad = w->ppdu_unmatched = 0;
    w->chan_idx = RTW_W3_CHANNELS_MAX;
    WdfInterruptReleaseLock(Ctx->Interrupt);

    rtw_scan_rx_filter(d, 1, fltr);
    RtwRegString(Ctx, L"W3State", L"running: scan, %u ms per channel", dwell);
    t.QuadPart = -10 * 1000 * (LONGLONG)dwell;
    for (i = 0; i < rtw_scan_channel_count && i < RTW_W3_CHANNELS_MAX; i++) {
        u8 ch = rtw_scan_channels[i];

        if ((only != 0 && ch != only) || (ch <= 14 && !(bands & 1)) || (ch > 14 && !(bands & 2))) {
            continue;
        }
        ret = rtw_set_channel(d, ch, &cfg);
        if (ret != RTW_OK) {
            failed++;
            continue;
        }
        WdfInterruptAcquireLock(Ctx->Interrupt);
        w->channel = ch;
        w->chan_idx = i;
        WdfInterruptReleaseLock(Ctx->Interrupt);
        (VOID)KeDelayExecutionThread(KernelMode, FALSE, &t);
        done++;
    }
    WdfInterruptAcquireLock(Ctx->Interrupt);
    w->chan_idx = RTW_W3_CHANNELS_MAX;
    Ctx->W3Bss = w->bss;
    WdfInterruptReleaseLock(Ctx->Interrupt);
    rtw_scan_rx_filter(d, 0, 0);

    /* "1:12 6:30 36:4": channels where anything was heard, and how much */
    hits[0] = L'\0';
    pos = hits;
    left = ARRAYSIZE(hits);
    for (i = 0; i < rtw_scan_channel_count && i < RTW_W3_CHANNELS_MAX; i++) {
        if (w->chan_rx[i] != 0) {
            heard++;
            (VOID)RtlStringCchPrintfExW(pos, left, &pos, &left, 0, L"%s%u:%u", hits[0] ? L" " : L"",
                                        rtw_scan_channels[i], w->chan_rx[i]);
        }
    }
    rtw_bss_sort(&Ctx->W3Bss);
    RtwRegULong(Ctx, L"W3Channels", done);
    RtwRegString(Ctx, L"W3ChannelHits", L"%s", hits[0] ? hits : L"none");
    RtwRegString(Ctx, L"W3Rx",
                 L"wifi %u (beacons/probe responses %u, CRC errors %u), PPDU status %u (RSSI %u, unparsable %u, "
                 L"unmatched %u), channel set failures %u, LCK retries %u timeouts %u",
                 w->wifi, w->beacons, w->crc, w->ppdu, w->ppdu_rssi, w->ppdu_bad, w->ppdu_unmatched, failed,
                 d->phy.lck_retries, d->phy.lck_timeouts);
    RtwRegString(Ctx, L"W3Rfk",
                 L"RCK %05X/%05X, DACK %s (timeouts %02X), ADDCK %03X %03X / %03X %03X, RX DCK %u runs, "
                 L"SWSI timeouts %u",
                 d->phy.rck[0], d->phy.rck[1], d->phy.dack_done ? L"done" : L"not run", d->phy.dack_timeouts,
                 d->phy.addck[0][0], d->phy.addck[0][1], d->phy.addck[1][0], d->phy.addck[1][1],
                 d->phy.rx_dck_runs, d->phy.swsi_timeouts);
    RecordBss(Ctx);
    if (Ctx->W3Bss.count != 0) {
        RtwRegString(Ctx, L"W3State", L"scan done: %u BSS on %u channels (%u with beacons)", Ctx->W3Bss.count,
                     done, heard);
    } else {
        RtwRegString(Ctx, L"W3State", L"scan done: no BSS heard on %u channels (wifi frames %u)", done,
                     w->wifi);
    }
}
