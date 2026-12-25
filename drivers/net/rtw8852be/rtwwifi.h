/*
 * rtwwifi.h - the WiFiCx front end of rtw8852bewifi.sys (rtwwifi.cpp).
 * It is bcmwlsdio's front end (wdicore.cpp, wificx.cpp, this repository)
 * with the Broadcom core's calls replaced by this driver's station: the
 * same request ring and worker, the same WDI message handling, a scan that
 * steps the radio one channel at a time instead of asking a FullMAC
 * firmware for one. Copied rather than shared because bcmwlsdio is
 * board-tested and carries the Windows 10 WDI variant in the same files.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#pragma once

#include "rtw8852be.h"
EXTERN_C_START
#include "rtwcore.h"     /* rtw_get_le16 */
EXTERN_C_END
#include <wificx.h>
#include <TlvGeneratorParser.hpp>

#define RTW_WIFI_TAG            'wWtR'
#define RTW_WIFI_RING           32          /* WIFIREQUESTs waiting for the worker */
#define RTW_WIFI_BSS_PER_IND    16          /* entries per BSS_ENTRY_LIST */
#define RTW_WIFI_TRACE          64          /* message IDs kept for WdiTrace */
#define RTW_WIFI_SCAN_MS        15000       /* a scan task ends (aborted) after this */
#define RTW_WIFI_RADIO_WAIT_MS  5000        /* a request that needs the radio waits this long for D0 entry */
#define RTW_WIFI_SCAN_CH_MAX    64
#define RTW_WIFI_CANDIDATES     4           /* BSSIDs of one network tried per connect */
#define RTW_WIFI_JOIN_MS        5000        /* no further one after this */
#define RTW_WIFI_SCAN_SSIDS     4           /* directed probe SSIDs per scan */

#ifndef NDIS_STATUS_REQUEST_ABORTED
#define NDIS_STATUS_REQUEST_ABORTED ((NDIS_STATUS)0xC001000CL)
#endif

typedef struct _RTW_WIFI_TASK {
    BOOLEAN Active;         /* M3 sent, M4 not yet */
    BOOLEAN Aborted;
    UINT16  PortId;
    UINT32  Tid;
    UINT32  Ihv;
    ULONG   StartMs;
} RTW_WIFI_TASK;

typedef struct _RTW_WIFI {
    PRTW_DEVICE_CONTEXT Ctx;
    TLV_CONTEXT Tlv;                    /* PeerVersion: the OS's WDI version */

    KSPIN_LOCK Lock;                    /* the ring and Accepting */
    WIFIREQUEST Ring[RTW_WIFI_RING];
    ULONG RingHead, RingCount;
    BOOLEAN Accepting;                  /* between PrepareHardware and ReleaseHardware */

    BOOLEAN HwReady;                    /* firmware up, capabilities reported */
    BOOLEAN RadioOn;                    /* Windows' software radio switch */
    BOOLEAN AdapterUp;
    UINT16  PortId;

    /* the scan: the radio steps through ScanCh, dwelling ScanDwellMs on each */
    RTW_WIFI_TASK Scan;
    BOOLEAN ScanRadio;                  /* RtwScanBegin done, RtwScanEnd not yet */
    UCHAR   ScanCh[RTW_WIFI_SCAN_CH_MAX];
    ULONG   ScanChCount, ScanIdx, ScanChanMs, ScanChErrors;
    ULONG   ScanDwellMs, ScanBands, ScanProbe, ScanActive;
    /* active scanning: the SSIDs Windows asked for (hidden networks), sent
     * with a wildcard probe after each channel switch; on DFS channels
     * only once a beacon was heard there */
    UCHAR   ScanSsid[RTW_WIFI_SCAN_SSIDS][32];
    UCHAR   ScanSsidLen[RTW_WIFI_SCAN_SSIDS];
    ULONG   ScanSsidCount;
    BOOLEAN ScanProbePending;
    ULONG   ScanBeacons0;
    ULONG   ScanChannelsAsked, ProbeRounds, ProbeRoundsDfs, ProbeRoundsSkipped;
    UCHAR   ConnSsid[32];
    ULONG   ConnSsidLen;

    /* the connection (W4b): one candidate after another, joined on the worker */
    RTW_WIFI_TASK Conn;
    BOOLEAN Connected;                  /* ASSOCIATION_RESULT (success) sent, no DISASSOCIATION since */
    UCHAR   ConnChannel;
    UINT32  ConnAkm;                    /* 0 open, 1 802.1X, 2 PSK */
    LONG    ConnRssi;
    USHORT  ConnBodyLen, AssocReqLen, AssocRespLen;
    UCHAR   ConnBody[RTW_SCAN_BODY_MAX];
    UCHAR   AssocReq[640], AssocResp[640];  /* bodies, from the capability field on */
    UCHAR   Mgmt[RTW_FQ_SLOT];
    ULONG   BeaconLossMs, LinkRxFilter;
    BOOLEAN JoinFallback;               /* the last join: heard by a probe response after no beacon */
    CHAR    ConnStep[48];               /* the last step a join reached */
    ULONG   AuthTries, AssocTries, LastAuthStatus, LastAssocStatus, Joins, JoinFailures, Disassociations;
    /* the EAPOL-Key counters at this link's start or its last pairwise key */
    ULONG   EapolRx0, EapolTx0, KeyEapolWaitMs;
    ULONG   Keys, KeyErrors, LastKeyStatus, BeaconLosses, PeerDeauths;
    /* W4c */
    ULONG   RateAdaptation, AmpduRx;    /* knobs */
    ULONG   Iqk, ChannelWidth;          /* knobs, not part of SpeedUp: IQ calibration at a join, MHz at most */
    UCHAR   LinkBw;                     /* RTW_BW_* */
    ULONG   PhyMode;                    /* knob: 1: VHT also with an AP that runs it at 20 or 40 MHz; 0: only at 80 MHz */
    BOOLEAN LinkVht;                    /* this link's rates are VHT (rtw_link_vht) */
    BOOLEAN CapsVht;                    /* Windows was told of VHT (knob CapsWide with ChannelWidth 80 or PhyMode 1) */
    ULONG   TxLdpc, AssocTable, Edca;   /* knobs: 0 leaves out what rtw89 sets and this driver did not */
    rtw_ra  Ra;
    ULONG   RaStatus;
    UCHAR   BaTid[2];                   /* BA CAM entries: TID + 1, 0 free */
    ULONG   SlowestMs, SlowestId;
    ULONG   AmpduTx, BaTxSentMs, BaTxNextMs, BaTxTries, BaTxStatus, BaTxStarts, BaTxDelbas;
    UCHAR   BaTxToken;
    ULONG   LastRaRpts, LastRaKbps, LastLinkMs;           /* the WDI request that held the worker longest */
    ULONG   AddbaReqs, AddbaAccepted, Delbas, ActionFrames, LastDeauthReason, LastDeauthSubtype;

    /* records (Device Parameters) */
    ULONG Msgs, Unsupported, Indications, IndicationErrors, ScanTasks, ScanDone, ScanAborted, ConnectTasks;
    ULONG BssIndicated, LastScanBss, LastScanMs, LastScanDropped, Refused;
    USHORT Trace[RTW_WIFI_TRACE];
    ULONG TraceCount;
    ULONG LastRecordMs;

    /* PutSpeed: the counters at the last record */
    rtw_perf SpeedPerf;
    ULONG64 SpeedTxBytes, SpeedDpcQpc;
    ULONG SpeedMs, SpeedTxFrames, SpeedTxQueued, SpeedDpcs, SpeedRxq, SpeedStatus[4];
} RTW_WIFI, *PRTW_WIFI;
