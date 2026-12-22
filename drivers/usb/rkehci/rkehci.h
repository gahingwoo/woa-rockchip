/*
 * rkehci.h - EHCI host controller driver on UCX for the USB 2.0 hosts of
 * the RK3566 and RK3588 (ACPI\RKCP0D20)
 *
 * What the Windows side adds to the controller logic (ehci_core.h): the
 * client requests, bounce memory, the UCX objects, timers and settings.
 * All DMA memory is WDF common buffers below 4 GiB, which are uncached on
 * these non-coherent SoCs (_CCA 0). It is touched only with aligned plain
 * loads and stores (rk_devmem.h, EhciDevRd/Wr), never with interlocked
 * operations: that is what makes the inbox usbehci fail here.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */
#pragma once

#include <ntddk.h>
#include <wdf.h>

/* The UCX headers use nameless members and ULONG bit fields. */
#pragma warning(push)
#pragma warning(disable: 4201 4214)
#include <ucxclass.h>
#pragma warning(pop)

#include "rk_devmem.h"
#include "ehci_core.h"

#define RKEHCI_TAG 'ehKR'

/* Bounce memory comes in common buffers of 64 KiB, cut into 16 KiB slots. */
#define RKEHCI_SLAB_SLOTS       4
#define RKEHCI_SLAB_BYTES       (RKEHCI_SLAB_SLOTS * EHCI_SLOT_BYTES)
#define RKEHCI_SLABS            64
#define RKEHCI_FIRST_SLABS      4       /* made at start, the others when an endpoint needs one */

#define RKEHCI_WATCHDOG_MS      100
#define RKEHCI_ADDRESS_TIMEOUT_MS  5000
#define RKEHCI_ADDRESS_SETTLE_MS   10   /* USB 2.0 9.2.6.3 asks for 2 */
#define RKEHCI_TT_CLEAR_MS      5000    /* UCX has this long to say it cleared the TT buffer */
#define RKEHCI_ISR_STORM_PER_SECOND 20000u  /* at most one a micro-frame is expected */
#define RKEHCI_SAFE_MS          30000   /* running this long ends the start guard */
#define RKEHCI_MAX_ATTEMPTS     3

typedef enum _RKEHCI_REQ_STATE {
    ReqNone = 0,
    ReqActive,              /* on the pipe */
    ReqAwaitCancel,         /* hardware done, the cancel routine completes it */
    ReqAwaitTtClear,        /* hardware done, UCX clears the hub's TT buffer first */
    ReqAwaitAddress,        /* SET_ADDRESS done, the device gets its recovery time */
} RKEHCI_REQ_STATE;

typedef struct _RKEHCI_USBDEVICE_CONTEXT RKEHCI_USBDEVICE_CONTEXT, *PRKEHCI_USBDEVICE_CONTEXT;

/* The Windows half of a pipe, same index as EHCI_CORE.Pipes. */
typedef struct _RKEHCI_PIPE {
    UCXENDPOINT Ucx;        /* NULL once UCX has deleted the endpoint */
    WDFQUEUE    Queue;
    SHORT       Slab;       /* its bounce memory */
    UCHAR       FirstSlot;
    UCHAR       Slots;      /* 0: none */
    UCHAR       Iso;        /* stream: its row in Hc->IsoSlot */
    UCHAR       IsoSlots;

    RKEHCI_REQ_STATE State;
    BOOLEAN     Cancelable;
    BOOLEAN     Cancelled;  /* the client cancelled it, or it timed out */
    WDFREQUEST  Request;
    PURB        Urb;        /* NULL: SET_ADDRESS for UCX */
    PUCHAR      Buffer;
    ULONGLONG   Deadline;   /* interrupt time, 0: none */
    EHCI_RESULT Result;
    ULONG       Done;
    UCHAR       NewAddress;
    PUSBDEVICE_ADDRESS AddressPayload;
    PRKEHCI_USBDEVICE_CONTEXT AddressDevice;
} RKEHCI_PIPE, *PRKEHCI_PIPE;

typedef struct _RKEHCI_SLAB {
    WDFCOMMONBUFFER Buffer;
    PUCHAR          Va;
    ULONG           Pa;
    UCHAR           Used;   /* one bit per slot */
} RKEHCI_SLAB;

typedef struct _RKEHCI_DEFERRED {
    WDFREQUEST  Request;    /* NULL: tell UCX that Endpoint cancels transfers */
    PURB        Urb;
    UCXENDPOINT Endpoint;
    NTSTATUS    Status;
    USBD_STATUS Usbd;
} RKEHCI_DEFERRED;

#define RKEHCI_DEFERRED_COUNT   (3 * EHCI_PIPES)

typedef struct _RKEHCI {
    WDFDEVICE       Device;
    UCXCONTROLLER   Ucx;
    UCXROOTHUB      RootHub;
    WDFINTERRUPT    Interrupt;
    WDFSPINLOCK     Lock;           /* the core, the pipes, the pools */
    WDFDMAENABLER   DmaEnabler;
    WDFCOMMONBUFFER DescBuffer;
    WDFDPC          CompletionDpc;
    WDFTIMER        Watchdog;
    WDFTIMER        TickTimer;
    WDFTIMER        AddressTimer;
    WDFWORKITEM     ReportWork;

    PUCHAR          Regs;
    ULONGLONG       RegsPa;

    ULONG           CfgDisable;     /* registry, platform.c */
    ULONG           CfgProbeOnly;
    ULONG           CfgSkipPlatformCheck;
    ULONG           CfgDiagRegistry;
    ULONG           CfgNoStartGuard;
    BOOLEAN         ReportNow;

    BOOLEAN         TickArmed;
    ULONG           TickDue;
    volatile LONG   Pending;        /* USBSTS bits the ISR acknowledged */
    BOOLEAN         ErrorTold;      /* UCX was asked for a controller reset */
    BOOLEAN         GuardSet;
    ULONG           RunningMs;
    ULONG           ReportTicks;

    /* ISR only, read elsewhere for diagnostics */
    ULONG           IsrCount;
    ULONG           IsrWindow;
    ULONG           IsrMaxPerSecond;
    ULONGLONG       IsrWindowStart;
    ULONG           IsrLastStatus;
    BOOLEAN         Storm;

    ULONG           AddressMap[4];
    ULONG           DeferredCount;
    RKEHCI_DEFERRED Deferred[RKEHCI_DEFERRED_COUNT];
    RKEHCI_SLAB     Slabs[RKEHCI_SLABS];
    LIST_ENTRY      IsoDone;        /* finished isochronous requests (isoch.c) */
    UCHAR           IsoSlot[EHCI_ISO_PIPES][EHCI_ISO_SLOTS];    /* slab * 4 + slot */
    EHCI_SLOT       IsoScratch[EHCI_ISO_SLOTS];                 /* lock held */
    RKEHCI_PIPE     Pipes[EHCI_PIPES];
    EHCI_CORE       Core;
} RKEHCI, *PRKEHCI;

typedef struct _RKEHCI_FDO_CONTEXT {
    PRKEHCI Hc;                     /* &Controller */
    RKEHCI  Controller;             /* zeroed by WDF, nonpaged, cached */
} RKEHCI_FDO_CONTEXT;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(RKEHCI_FDO_CONTEXT, RkEhciFdoContext)

typedef struct _RKEHCI_UCX_CONTEXT {
    PRKEHCI Hc;
} RKEHCI_UCX_CONTEXT;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(RKEHCI_UCX_CONTEXT, RkEhciUcxContext)

struct _RKEHCI_USBDEVICE_CONTEXT {
    PRKEHCI Hc;
    UCHAR   Speed;                  /* EHCI_SPEED_* */
    UCHAR   Address;                /* 0 until EVT_UCX_USBDEVICE_ADDRESS */
    UCHAR   TtPort;                 /* port of TtHub this device hangs on */
    USHORT  DefaultPipe;
    PRKEHCI_USBDEVICE_CONTEXT TtHub;    /* high speed hub in front of a slower device */
};
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(RKEHCI_USBDEVICE_CONTEXT, RkEhciUsbDeviceContext)

typedef struct _RKEHCI_ENDPOINT_CONTEXT {
    PRKEHCI Hc;
    USHORT  Pipe;
} RKEHCI_ENDPOINT_CONTEXT, *PRKEHCI_ENDPOINT_CONTEXT;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(RKEHCI_ENDPOINT_CONTEXT, RkEhciEndpointContext)

typedef struct _RKEHCI_QUEUE_CONTEXT {
    PRKEHCI Hc;
    USHORT  Pipe;
} RKEHCI_QUEUE_CONTEXT, *PRKEHCI_QUEUE_CONTEXT;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(RKEHCI_QUEUE_CONTEXT, RkEhciQueueContext)

/* First argument of every UCX request: an URB, an info structure or a payload. */
static __forceinline PVOID
RkEhciArg1(WDFREQUEST Request)
{
    WDF_REQUEST_PARAMETERS params;

    WDF_REQUEST_PARAMETERS_INIT(&params);
    WdfRequestGetParameters(Request, &params);
    return params.Parameters.Others.Arg1;
}

/* ---- driver.c ---- */
EVT_WDF_TIMER RkEhciEvtWatchdog;
EVT_WDF_TIMER RkEhciEvtTick;

/* ---- platform.c ---- */
VOID     RkEhciReadConfig(PRKEHCI Hc);
VOID     RkEhciReport(PRKEHCI Hc, PCWSTR Name, ULONG Value, BOOLEAN Flush);
NTSTATUS RkEhciStartGuard(PRKEHCI Hc);
VOID     RkEhciClearGuard(PRKEHCI Hc);
NTSTATUS RkEhciPlatformCheck(PRKEHCI Hc);
EVT_WDF_WORKITEM RkEhciEvtReportWork;

/* ---- roothub.c ---- */
NTSTATUS RkEhciRootHubCreate(PRKEHCI Hc);

/* ---- usbdevice.c ---- */
EVT_UCX_CONTROLLER_USBDEVICE_ADD RkEhciEvtUsbDeviceAdd;

/* ---- transfer.c ---- */
NTSTATUS RkEhciAllocateDma(PRKEHCI Hc);
USHORT   RkEhciAllocPipe(PRKEHCI Hc, UCHAR Type, ULONG IsoSlots);   /* PASSIVE, no lock */
VOID     RkEhciFailUrb(WDFREQUEST Request, PURB Urb, USBD_STATUS Usbd);
NTSTATUS RkEhciCreateQueue(PRKEHCI Hc, USHORT Pipe, UCXENDPOINT Endpoint);
NTSTATUS RkEhciSetAddress(PRKEHCI Hc, PRKEHCI_USBDEVICE_CONTEXT Device, WDFREQUEST Request,
                          PUSBDEVICE_ADDRESS Payload);
VOID     RkEhciFreeAddress(PRKEHCI Hc, UCHAR Address);
VOID     RkEhciCheckTimeouts(PRKEHCI Hc);
VOID     RkEhciComplete(PRKEHCI Hc);                            /* no lock */

/* ---- isoch.c ---- */
EVT_WDF_IO_QUEUE_IO_DEFAULT RkEhciEvtIsoDefault;
VOID     RkEhciIsoComplete(PRKEHCI Hc);                             /* no lock */

/* ---- transfer.c ---- */
EVT_WDF_DPC   RkEhciEvtCompletionDpc;
EVT_WDF_TIMER RkEhciEvtAddressTimer;
EVT_UCX_ENDPOINT_OK_TO_CANCEL_TRANSFERS RkEhciEvtOkToCancel;
