/*
 * rtw8852be.h - Realtek RTL8852BE (PCIe Wi-Fi 6) probe driver, first step
 * of a Windows driver for the TaishanPi 4M's M.2 E-key card. See DESIGN.md.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#pragma once

#include <ntddk.h>
#include <wdf.h>
#include <ntstrsafe.h>
#ifdef RTW_WIFICX
#include <netadaptercx.h>
#include <net/virtualaddress.h>
#endif

EXTERN_C_START

#include "rtwhal.h"      /* the portable core (rtwmac.c, rtwpci.c, rtwcore.c) */
#include "rtw89_regs.h"
#include "rtwfw.h"

#define RTW_POOL_TAG        'b8tR'
#define RTW_DEFAULT_FW_DIR  L"\\SystemRoot\\System32\\drivers\\rtw89"
#define RTW_FW_MAX_BYTES    (4u * 1024u * 1024u)

/* The DMA rings the probe allocates (not programmed into the chip). */
enum {
    RTW_RING_ACH0 = 0,  /* TX, best effort */
    RTW_RING_CH12,      /* TX, firmware download and H2C commands */
    RTW_RING_RXQ,       /* RX, frames */
    RTW_RING_RPQ,       /* RX, TX completion reports */
    RTW_RING_COUNT
};

/* registry StopAfter: how far PrepareHardware goes */
enum {
    RTW_STAGE_PROBE = 0,    /* read-only probe (the first branch's behaviour) */
    RTW_STAGE_W1,           /* + power on, firmware download, efuse, MAC init */
    RTW_STAGE_W2,           /* + interrupts and RX (a firmware done ACK through RXQ) */
    RTW_STAGE_W3,           /* + BB/RF init, calibration, passive scan into W3Bss* */
};

#define RTW_W3_DWELL_DEFAULT    150     /* ms per channel; W3DwellMs overrides, 20..2000 */
#define RTW_W3_CHANNELS_MAX     RTW_RX_CHANNELS_MAX

#define RTW_W1_RXBD_DEFAULT 64  /* RX BDs on RXQ; RTW_W1_RXBD_MAX, as rtw89, with SpeedUp; RxBdNum overrides */
#define RTW_W1_RXBD_MIN     16
#define RTW_W1_RXBD_MAX     256
#define RTW_W1_RPQ_BDS      64  /* at most, on RPQ: one buffer carries many release reports */

/* W2/W3: what the DPC saw (written at DISPATCH_LEVEL under the interrupt lock) */
typedef rtw_rx_stats RTW_W2_STATS, *PRTW_W2_STATS;

typedef struct _RTW_DEVICE_CONTEXT {
    WDFDEVICE Device;

    PUCHAR Mmio;
    SIZE_T MmioLength;
    PHYSICAL_ADDRESS MmioPhys;

    WDFDMAENABLER Dma;
    NTSTATUS DmaStatus;
    WDFCOMMONBUFFER Ring[RTW_RING_COUNT];

    ULONG ChipCv;
    BOOLEAN ChipAlive;

    /* firmware file, kept from the probe for the download */
    PUCHAR FwFile;
    ULONG FwFileLen;
    ULONG FwImageOffset;
    ULONG FwImageLen;
    BOOLEAN FwSelected;
    CHAR FwVer[24];             /* "0.29.29.19" */

    /* W1: the portable core and the DMA memory it runs on */
    ULONG Stage;
    rtw_dev Core;
    BUS_INTERFACE_STANDARD Bus;
    BOOLEAN BusValid;
    WDFCOMMONBUFFER BdRings;    /* every TX and RX BD ring, 4 KiB apart */
    WDFCOMMONBUFFER H2cBuf;     /* RTW_H2C_SLOTS firmware command slots */
    ULONG RxBdNum;              /* asked for; the rings' len says how many there are */
    WDFCOMMONBUFFER RxBuf[RTW89_RXCH_NUM][RTW_W1_RXBD_MAX];
    u8 *RxVa[RTW89_RXCH_NUM][RTW_W1_RXBD_MAX];
    u64 RxDma[RTW89_RXCH_NUM][RTW_W1_RXBD_MAX];
    u8 EfusePhy[0x600];
    u8 EfuseLog[RTW_EFUSE_LOG_SIZE];

    /* W2 */
    WDFINTERRUPT Interrupt;     /* only with StopAfter W2 or later */
    volatile LONG IntConnected; /* between EvtInterruptEnable and EvtInterruptDisable */
    RTW_W2_STATS W2;
    DECLSPEC_ALIGN(8) u8 RxFetch[RTW_RX_BUF_SIZE];  /* the DPC's copy of the RX buffer it handles */

    /* W3: the BSS list copied out of the DPC's, sorted */
    rtw_bss_list W3Bss;

    /*
     * W4 (rtw8852bewifi.sys only; Mode = wificx under the Class Net INF):
     * a WiFiCx Wi-Fi adapter. The chip is started at D0 entry and stopped
     * at D0 exit; the worker thread (w4.c) runs Windows' requests and the
     * scan, and is the only thread that changes the radio's channel.
     */
    BOOLEAN WifiMode;
    BOOLEAN SpeedUp;            /* registry SpeedUp: the default of every setting in README's speed table */
    volatile LONG RadioReady;   /* MAC on, PHY up, interrupt on: the worker may use the radio */
    PKTHREAD Worker;
    volatile LONG WorkerStop;
    KEVENT WakeEvent;
    rtw_scan_store *ScanStore;  /* non-paged, from DeviceAdd on */
    struct _RTW_WIFI *Wifi;     /* rtwwifi.cpp */
    ULONG W4Starts;
    /* W4a's optional TX test (ScanProbe): CH8 pages, release report statuses */
    WDFCOMMONBUFFER TxPool;
    ULONG TxStatus[4];          /* RTW_TX_DONE, _RETRY_LIMIT, _LIFE_TIME, _MACID_DROP */
    ULONG ProbesSent, ProbeErrors;

    /*
     * W4b: the station. The DPC (RtwOnFrame, interrupt lock held) writes
     * RxData and RxMgmt; RxAdvance and the worker read them under the
     * interrupt lock too. TxData is NetAdapter's to the worker, under
     * DataLock.
     */
    rtw_sta Sta;
    volatile LONG Linked;           /* associated: data frames pass */
    UCHAR ConnBssid[6];
    volatile LONG ConnBssidSet;
    volatile LONG BeaconSeen;
    volatile ULONG LastBeaconMs;
    PUCHAR FqMem;
    rtw_fq RxData, RxMgmt, TxData;
    volatile LONG RxPending, MgmtPending;
    BOOLEAN RxNotify, TxNotify;
    UCHAR TxGather[RTW_FQ_SLOT];    /* NetAdapter's TX queue serialises */
    UCHAR TxFrame[RTW_FQ_SLOT];     /* the worker's */
    /* the join's RX watch: frames heard on the channel while joining */
    volatile LONG JoinWatch;
    ULONG JoinFrames, JoinBeacons, JoinSeenCount, JoinTargetBeacons, JoinTargetProbeResp;
    UCHAR JoinSeen[4][6];
    ULONG RxEapolKeys, TxEapolKeys;
    ULONG RxDataFrames, RxDataDrops, RxDelivered, RxEapol, TxDataFrames, TxDataErrors, TxEapol, TxMgmtFrames;
    /* W4c */
    ULONG TxDropsNotLinked, TxDropsTooBig;
    /* TX flow: the worker waits for pages after RTW_ENOSPC, the DPC wakes it */
    volatile LONG TxWaitingPages, TxReleaseWake;
    volatile ULONG LastReleaseMs;
    ULONG TxPoolFull, TxBusyMax, TxReleaseWakes, TxPumps, TxPumpMaxMs;
    BOOLEAN RaOn;                   /* firmware rate adaptation for MAC ID 0 */
    /* TX block ack (TID 0): the worker owns it, the pump reads it */
    BOOLEAN TxQos;                  /* the AP has WMM: data goes as QoS data, TID 0 */
    volatile LONG BaTxState;        /* 0 none, 1 ADDBA sent, 2 aggregating, 3 given up */
    UCHAR BaTxAggNum, BaTxDensity;
    ULONG TxAggFrames;
    /* RX reordering, one per BA CAM entry (the DPC's and the worker's, under
     * the interrupt lock); RoArmed: the worker looks after an open gap */
    rtw_ro Ro[2];
    volatile LONG RoArmed;
    ULONG RxReorderMs;              /* a gap waits this long; 0: no reordering */
    rtw_perf Perf;                  /* the DPC's, under the interrupt lock */
    ULONG64 DpcQpc, TxBytes;        /* time in the DPC's service routine; 802.11 bytes submitted */
    ULONG DpcMaxUs, TxQueued;       /* the longest; the sum of ACH0's queue at each submit */
    ULONG Rfk89, RfkTrackMs;        /* registry Rfk89 (RTW89B_*) at the last join; the worker's */
    UCHAR RfkChannel, RfkBw;        /* what was calibrated */
    BOOLEAN TxLdpc, TxStbc;         /* what the AP receives, for the descriptors (the RA table says the same) */
    rtw_rxdup RxDup;                /* the DPC's, under the interrupt lock */
    rtw_rxpn RxPn;                  /* the same */
#ifdef RTW_WIFICX
    NETADAPTER Adapter;
    NETPACKETQUEUE TxQueue, RxQueue;
    KSPIN_LOCK DataLock;
    ULONG TxDrops, RxFrames;
#endif
} RTW_DEVICE_CONTEXT, *PRTW_DEVICE_CONTEXT;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(RTW_DEVICE_CONTEXT, RtwGetContext)

#define RTW_LOG(fmt, ...) \
    DbgPrintEx(DPFLTR_IHVNETWORK_ID, DPFLTR_INFO_LEVEL, "rtw8852be: " fmt "\n", __VA_ARGS__)

/* driver.c: values under the device's Device Parameters key */
VOID RtwRegULong(_In_ PRTW_DEVICE_CONTEXT Ctx, _In_ PCWSTR Name, _In_ ULONG Value);
VOID RtwRegString(_In_ PRTW_DEVICE_CONTEXT Ctx, _In_ PCWSTR Name, _In_ _Printf_format_string_ PCWSTR Format, ...);
NTSTATUS RtwRegQueryULong(_In_ PRTW_DEVICE_CONTEXT Ctx, _In_ PCWSTR Name, _Out_ PULONG Value);

/* probe.c */
VOID RtwProbePci(_In_ PRTW_DEVICE_CONTEXT Ctx);
NTSTATUS RtwProbeResources(_In_ PRTW_DEVICE_CONTEXT Ctx, _In_ WDFCMRESLIST Raw, _In_ WDFCMRESLIST Translated);
VOID RtwProbeChip(_In_ PRTW_DEVICE_CONTEXT Ctx);
VOID RtwProbeDma(_In_ PRTW_DEVICE_CONTEXT Ctx);
VOID RtwFreeDma(_In_ PRTW_DEVICE_CONTEXT Ctx);
VOID RtwProbeFirmware(_In_ PRTW_DEVICE_CONTEXT Ctx);
VOID RtwFreeFirmware(_In_ PRTW_DEVICE_CONTEXT Ctx);

/* driver.c */
NTSTATUS RtwRegQueryString(_In_ PRTW_DEVICE_CONTEXT Ctx, _In_ PCWSTR Name, _Out_writes_(Chars) PWCHAR Buf,
                           _In_ ULONG Chars);

/* w1.c */
ULONG RtwReadStage(_In_ PRTW_DEVICE_CONTEXT Ctx);
VOID RtwW1Run(_In_ PRTW_DEVICE_CONTEXT Ctx);
VOID RtwW1Release(_In_ PRTW_DEVICE_CONTEXT Ctx);

/* w2.c */
NTSTATUS RtwW2CreateInterrupt(_In_ PRTW_DEVICE_CONTEXT Ctx);
BOOLEAN RtwW2Check(_In_ PRTW_DEVICE_CONTEXT Ctx);
VOID RtwW2Run(_In_ PRTW_DEVICE_CONTEXT Ctx);

/*
 * Is there an interrupt to lock out? The worker runs from PrepareHardware on,
 * and stops in ReleaseHardware when a start fails half way, so it also runs
 * while the interrupt is not connected. WdfInterruptAcquireLock takes nothing
 * then, and WdfInterruptReleaseLock, when the interrupt is connected in
 * between, releases a lock nobody took. No ISR or DPC runs before the
 * connect. Ask once, and take and drop the lock in the same branch.
 */
BOOLEAN RtwInterruptConnected(_In_ PRTW_DEVICE_CONTEXT Ctx);

/* w3.c */
VOID RtwW3Run(_In_ PRTW_DEVICE_CONTEXT Ctx);

#ifdef RTW_WIFICX
/* w4.c: the chip and the radio in Wi-Fi mode, the worker thread, the scan steps */
BOOLEAN RtwW4Prepare(_In_ PRTW_DEVICE_CONTEXT Ctx);
NTSTATUS RtwW4D0Entry(_In_ PRTW_DEVICE_CONTEXT Ctx);
VOID RtwW4D0EntryPost(_In_ PRTW_DEVICE_CONTEXT Ctx);
VOID RtwW4D0Exit(_In_ PRTW_DEVICE_CONTEXT Ctx);
NTSTATUS RtwStartWorker(_In_ PRTW_DEVICE_CONTEXT Ctx);
VOID RtwStopWorker(_In_ PRTW_DEVICE_CONTEXT Ctx);
/* the radio may be used: TRUE at once, or after waiting at most Ms for D0 entry */
BOOLEAN RtwWaitRadio(_In_ PRTW_DEVICE_CONTEXT Ctx, _In_ ULONG Ms);
VOID RtwScanBegin(_In_ PRTW_DEVICE_CONTEXT Ctx);
int RtwScanChannel(_In_ PRTW_DEVICE_CONTEXT Ctx, _In_ UCHAR Channel);
/* the channel of a join: at its width (RTW_BW_*), with the IQ calibration when Iqk is set */
int RtwJoinChannel(_In_ PRTW_DEVICE_CONTEXT Ctx, _In_ UCHAR Channel, _In_ UCHAR Bw, _In_ BOOLEAN Iqk);
/* rtw89's calibration tracking, from the worker's loop (Rfk89 bit 0x40) */
VOID RtwRfkTrack(_In_ PRTW_DEVICE_CONTEXT Ctx);
VOID RtwScanEnd(_In_ PRTW_DEVICE_CONTEXT Ctx);
/* a wildcard probe request on the current channel (ScanProbe); RTW_OK or an error */
int RtwScanProbe(_In_ PRTW_DEVICE_CONTEXT Ctx, _In_ UCHAR Channel);
VOID RtwTxFree(_In_ PRTW_DEVICE_CONTEXT Ctx);
int RtwTxSubmit(_In_ PRTW_DEVICE_CONTEXT Ctx, _In_ const rtw_tx_desc *T, _In_reads_(Len) const u8 *Frame,
                _In_ USHORT Len);
int RtwTxMgmt(_In_ PRTW_DEVICE_CONTEXT Ctx, _In_reads_(Len) const u8 *Frame, _In_ USHORT Len);
ULONG RtwTxBusy(_In_ PRTW_DEVICE_CONTEXT Ctx, _In_ ULONG Ch);
VOID RtwW4AttachRx(_In_ PRTW_DEVICE_CONTEXT Ctx);
/* the join: every frame to the host (On), or rtw89's filter (or still all, LinkRxFilter 1) */
VOID RtwJoinWatch(_In_ PRTW_DEVICE_CONTEXT Ctx, _In_ BOOLEAN On, _In_ BOOLEAN KeepAll);
/* the last scan heard this BSSID; *ProbeResp: by a probe response */
BOOLEAN RtwScanHeard(_In_ PRTW_DEVICE_CONTEXT Ctx, _In_reads_(6) const UCHAR *Bssid, _Out_ BOOLEAN *ProbeResp);
VOID RtwW4AfterDpc(_In_ PRTW_DEVICE_CONTEXT Ctx);
/* the reorder buffer for BA CAM entry Slot: from Ssn on, or (On FALSE) emptied and off */
VOID RtwRxReorder(_In_ PRTW_DEVICE_CONTEXT Ctx, _In_ ULONG Slot, _In_ BOOLEAN On, _In_ UCHAR Tid, _In_ USHORT Ssn);
/* the worker: gaps that waited long enough; TRUE while one is open */
BOOLEAN RtwRxExpire(_In_ PRTW_DEVICE_CONTEXT Ctx);
VOID RtwW4AfterDpcRx(_In_ PRTW_DEVICE_CONTEXT Ctx);
/* a link end or restart, kept in Device Parameters across restarts (W4Event*) */
VOID RtwEvent(_In_ PRTW_DEVICE_CONTEXT Ctx, _In_ PCWSTR What);
/* rtwnet.c: the worker hands NetAdapter's TX FIFO to the hardware */
BOOLEAN RtwNetTxPump(_In_ PRTW_DEVICE_CONTEXT Ctx);
VOID RtwNetFlush(_In_ PRTW_DEVICE_CONTEXT Ctx);
VOID RtwDelayMs(_In_ ULONG Ms);

/* rtwnet.c: the station's NetAdapter (no data path before W4b) */
NTSTATUS RtwNetCreateAdapter(_In_ PRTW_DEVICE_CONTEXT Ctx, _Inout_ NETADAPTER_INIT *Init);
NTSTATUS RtwNetStart(_In_ PRTW_DEVICE_CONTEXT Ctx);

/* rtwwifi.cpp: the WiFiCx front end */
NTSTATUS RtwWifiPreDeviceCreate(_Inout_ PWDFDEVICE_INIT DeviceInit);
NTSTATUS RtwWifiPostDeviceCreate(_In_ PRTW_DEVICE_CONTEXT Ctx);
NTSTATUS RtwWifiReportCapabilities(_In_ PRTW_DEVICE_CONTEXT Ctx);
VOID RtwWifiRun(_In_ PRTW_DEVICE_CONTEXT Ctx);
VOID RtwWifiPause(_In_ PRTW_DEVICE_CONTEXT Ctx);
VOID RtwWifiResume(_In_ PRTW_DEVICE_CONTEXT Ctx);
VOID RtwWifiReleaseHardware(_In_ PRTW_DEVICE_CONTEXT Ctx);
VOID RtwWifiCleanup(_In_ PRTW_DEVICE_CONTEXT Ctx);
#endif

EXTERN_C_END
