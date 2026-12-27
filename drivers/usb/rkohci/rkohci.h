/*
 * rkohci.h - OHCI 1.0a host controller driver on UCX (USB 1.1 companion of
 * the RK3588 USB 2.0 hosts, ACPI\RKCP0D21)
 *
 * The controller's registers, the HCCA, ED and TD layouts and the driver's
 * own state. All descriptor memory is one WDF common buffer below 4 GiB,
 * which is uncached on this non-coherent SoC (_CCA 0): it is touched only
 * with naturally aligned 32-bit accesses and RkDevZero/RkDevCopy
 * (rk_devmem.h), never with interlocked operations or memset/memcpy.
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

#define RKOHCI_TAG 'ihOR'

/* ---- Registers (OHCI 1.0a, chapter 7) ---- */
#define OHCI_REVISION           0x00
#define OHCI_CONTROL            0x04
#define OHCI_COMMAND_STATUS     0x08
#define OHCI_INTERRUPT_STATUS   0x0C
#define OHCI_INTERRUPT_ENABLE   0x10
#define OHCI_INTERRUPT_DISABLE  0x14
#define OHCI_HCCA               0x18
#define OHCI_PERIOD_CURRENT_ED  0x1C
#define OHCI_CONTROL_HEAD_ED    0x20
#define OHCI_CONTROL_CURRENT_ED 0x24
#define OHCI_BULK_HEAD_ED       0x28
#define OHCI_BULK_CURRENT_ED    0x2C
#define OHCI_DONE_HEAD          0x30
#define OHCI_FM_INTERVAL        0x34
#define OHCI_FM_REMAINING       0x38
#define OHCI_FM_NUMBER          0x3C
#define OHCI_PERIODIC_START     0x40
#define OHCI_LS_THRESHOLD       0x44
#define OHCI_RH_DESCRIPTOR_A    0x48
#define OHCI_RH_DESCRIPTOR_B    0x4C
#define OHCI_RH_STATUS          0x50
#define OHCI_RH_PORT_STATUS(n)  (0x54 + 4 * ((n) - 1))  /* n from 1 */
#define OHCI_REG_SPAN           0x100

/* HcControl */
#define OHCI_CTRL_CBSR_4_1      (3u << 0)
#define OHCI_CTRL_PLE           (1u << 2)
#define OHCI_CTRL_IE            (1u << 3)
#define OHCI_CTRL_CLE           (1u << 4)
#define OHCI_CTRL_BLE           (1u << 5)
#define OHCI_CTRL_HCFS_MASK     (3u << 6)
#define OHCI_CTRL_HCFS_RESET    (0u << 6)
#define OHCI_CTRL_HCFS_RESUME   (1u << 6)
#define OHCI_CTRL_HCFS_OPER     (2u << 6)
#define OHCI_CTRL_HCFS_SUSPEND  (3u << 6)
#define OHCI_CTRL_IR            (1u << 8)
#define OHCI_CTRL_RWC           (1u << 9)
#define OHCI_CTRL_RWE           (1u << 10)

/* HcCommandStatus */
#define OHCI_CS_HCR             (1u << 0)
#define OHCI_CS_CLF             (1u << 1)
#define OHCI_CS_BLF             (1u << 2)
#define OHCI_CS_OCR             (1u << 3)

/* HcInterruptStatus / Enable / Disable */
#define OHCI_INT_SO             (1u << 0)
#define OHCI_INT_WDH            (1u << 1)
#define OHCI_INT_SF             (1u << 2)
#define OHCI_INT_RD             (1u << 3)
#define OHCI_INT_UE             (1u << 4)
#define OHCI_INT_FNO            (1u << 5)
#define OHCI_INT_RHSC           (1u << 6)
#define OHCI_INT_OC             (1u << 30)
#define OHCI_INT_MIE            (1u << 31)

/* HcFmInterval */
#define OHCI_FI_DEFAULT         11999
#define OHCI_FI_MASK            0x3FFF
#define OHCI_FIT                (1u << 31)
#define OHCI_FSMPS(fi)          ((((fi) - 210) * 6 / 7) & 0x7FFF)
#define OHCI_LS_THRESHOLD_VALUE 0x628

/* HcRhDescriptorA */
#define OHCI_RHA_NDP_MASK       0xFF
#define OHCI_RHA_PSM            (1u << 8)
#define OHCI_RHA_NPS            (1u << 9)
#define OHCI_RHA_NOCP           (1u << 12)
#define OHCI_RHA_POTPGT(a)      ((a) >> 24)

/* HcRhStatus */
#define OHCI_RHS_LPS            (1u << 0)   /* write: ClearGlobalPower */
#define OHCI_RHS_OCI            (1u << 1)
#define OHCI_RHS_DRWE           (1u << 15)
#define OHCI_RHS_LPSC           (1u << 16)  /* write: SetGlobalPower */
#define OHCI_RHS_OCIC           (1u << 17)
#define OHCI_RHS_CRWE           (1u << 31)

/*
 * HcRhPortStatus. The status half (bits 0-9) and the change half (16-20)
 * have the layout of a USB 2.0 hub's wPortStatus and wPortChange, so
 * GetPortStatus returns the register masked. Writes are commands.
 */
#define OHCI_PS_CCS             (1u << 0)   /* write: ClearPortEnable */
#define OHCI_PS_PES             (1u << 1)   /* write: SetPortEnable */
#define OHCI_PS_PSS             (1u << 2)   /* write: SetPortSuspend */
#define OHCI_PS_POCI            (1u << 3)   /* write: ClearSuspendStatus */
#define OHCI_PS_PRS             (1u << 4)   /* write: SetPortReset */
#define OHCI_PS_PPS             (1u << 8)   /* write: SetPortPower */
#define OHCI_PS_LSDA            (1u << 9)   /* write: ClearPortPower */
#define OHCI_PS_CSC             (1u << 16)
#define OHCI_PS_PESC            (1u << 17)
#define OHCI_PS_PSSC            (1u << 18)
#define OHCI_PS_OCIC            (1u << 19)
#define OHCI_PS_PRSC            (1u << 20)
#define OHCI_PS_STATUS_MASK     0x0000031Fu
#define OHCI_PS_CHANGE_MASK     0x001F0000u

/* ---- HCCA (OHCI 4.4), 256 bytes, 256-byte aligned ---- */
#define OHCI_HCCA_SIZE          256
#define OHCI_HCCA_INTERRUPT(i)  (4 * (i))   /* 32 entries */
#define OHCI_HCCA_FRAME_NUMBER  0x80        /* 16 bits, read as a ULONG */
#define OHCI_HCCA_DONE_HEAD     0x84
#define OHCI_NUM_INTERRUPTS     32

/* ---- Endpoint descriptor (OHCI 4.2), 16 bytes, 16-byte aligned ---- */
#define OHCI_ED_SIZE            16
#define OHCI_ED_DW0             0
#define OHCI_ED_TAILP           4
#define OHCI_ED_HEADP           8
#define OHCI_ED_NEXT            12

#define OHCI_ED_FA(a)           ((ULONG)(a) & 0x7F)
#define OHCI_ED_FA_MASK         0x7Fu
#define OHCI_ED_EN(e)           (((ULONG)(e) & 0xF) << 7)
#define OHCI_ED_D_TD            (0u << 11)
#define OHCI_ED_D_OUT           (1u << 11)
#define OHCI_ED_D_IN            (2u << 11)
#define OHCI_ED_S               (1u << 13)  /* low speed */
#define OHCI_ED_K               (1u << 14)  /* skip */
#define OHCI_ED_F               (1u << 15)  /* isochronous format */
#define OHCI_ED_MPS(m)          (((ULONG)(m) & 0x7FF) << 16)
#define OHCI_ED_MPS_MASK        (0x7FFu << 16)
#define OHCI_ED_HEADP_H         (1u << 0)   /* halted */
#define OHCI_ED_HEADP_C         (1u << 1)   /* toggle carry */
#define OHCI_ED_PTR_MASK        0xFFFFFFF0u

/* ---- General transfer descriptor (OHCI 4.3.1), 16 bytes ---- */
#define OHCI_TD_SIZE            16
#define OHCI_TD_DW0             0
#define OHCI_TD_CBP             4
#define OHCI_TD_NEXT            8
#define OHCI_TD_BE              12

#define OHCI_TD_R               (1u << 18)
#define OHCI_TD_DP_SETUP        (0u << 19)
#define OHCI_TD_DP_OUT          (1u << 19)
#define OHCI_TD_DP_IN           (2u << 19)
#define OHCI_TD_DI(n)           (((ULONG)(n) & 7) << 21)
#define OHCI_TD_T_CARRY         (0u << 24)  /* toggle from the ED */
#define OHCI_TD_T_DATA0         (2u << 24)
#define OHCI_TD_T_DATA1         (3u << 24)
#define OHCI_TD_CC_NOT_ACCESSED (0xFu << 28)
#define OHCI_TD_CC(dw0)         ((dw0) >> 28)

/* Condition codes (OHCI 4.3.3) */
#define OHCI_CC_NO_ERROR        0x0
#define OHCI_CC_CRC             0x1
#define OHCI_CC_BIT_STUFFING    0x2
#define OHCI_CC_TOGGLE_MISMATCH 0x3
#define OHCI_CC_STALL           0x4
#define OHCI_CC_NOT_RESPONDING  0x5
#define OHCI_CC_PID_CHECK       0x6
#define OHCI_CC_UNEXPECTED_PID  0x7
#define OHCI_CC_DATA_OVERRUN    0x8
#define OHCI_CC_DATA_UNDERRUN   0x9
#define OHCI_CC_BUFFER_OVERRUN  0xC
#define OHCI_CC_BUFFER_UNDERRUN 0xD

/* ---- Pools in the common buffer ---- */
/*
 * Periodic skeleton: one dummy ED per (interval, branch): interval I in
 * 1, 2, 4, ..., 32 has I branches, at index I - 1 + branch. Branch b of
 * interval I links to branch b mod I/2 of interval I/2, and HCCA slot i to
 * branch i of interval 32, so frame i visits exactly the branches b with
 * i mod I == b: an ED behind branch b of interval I is polled every I ms.
 */
#define OHCI_PERIODIC_NODES     63
#define OHCI_ED_CONTROL_HEAD    63
#define OHCI_ED_BULK_HEAD       64
#define OHCI_ED_FIRST_PIPE      65
#define OHCI_ED_COUNT           128
#define OHCI_TD_COUNT           512
#define OHCI_BOUNCE_COUNT       32
#define OHCI_BOUNCE_SIZE        4096        /* one page: a TD never crosses a page */
#define OHCI_SETUP_SIZE         8
#define OHCI_NONE               0xFFFF

#define OHCI_OFF_HCCA           0
#define OHCI_OFF_ED             OHCI_HCCA_SIZE
#define OHCI_OFF_TD             (OHCI_OFF_ED + OHCI_ED_COUNT * OHCI_ED_SIZE)
#define OHCI_OFF_SETUP          (OHCI_OFF_TD + OHCI_TD_COUNT * OHCI_TD_SIZE)
#define OHCI_OFF_BOUNCE         ROUND_TO_PAGES(OHCI_OFF_SETUP + OHCI_ED_COUNT * OHCI_SETUP_SIZE)
#define OHCI_DMA_BYTES          (OHCI_OFF_BOUNCE + OHCI_BOUNCE_COUNT * OHCI_BOUNCE_SIZE)

#define OHCI_MAX_PORTS          15
#define OHCI_LIST_NONE          0
#define OHCI_LIST_CONTROL       1
#define OHCI_LIST_BULK          2
#define OHCI_LIST_PERIODIC      3

/* TD software flags */
#define TD_SW_DUMMY             0x01
#define TD_SW_DATA              0x02
#define TD_SW_LAST              0x04
#define TD_SW_ORPHAN            0x08

typedef struct _OHCI_TD_SW {
    BOOLEAN InUse;
    UCHAR   Flags;
    USHORT  Pipe;           /* ED index of the owning pipe */
    ULONG   StartPa;        /* CBP when queued, for the transferred length */
    ULONG   Length;
} OHCI_TD_SW;

typedef enum _OHCI_XFER_STATE {
    XferIdle = 0,
    XferActive,             /* TDs on the ED */
    XferRetiredAwaitCancel, /* hardware done, the cancel routine completes it */
    XferAborting,           /* ED skipped, waiting a frame to take the TDs back */
} OHCI_XFER_STATE;

typedef enum _OHCI_XFER_KIND {
    XferKindUrb = 0,
    XferKindSetAddress,     /* SET_ADDRESS for EVT_UCX_USBDEVICE_ADDRESS */
} OHCI_XFER_KIND;

/*
 * A pipe is one ED with its dummy TD, its setup slot and (for every type
 * but isochronous) a bounce page. Pipes live in the controller, indexed by
 * ED, so that an ED UCX has already deleted can still wait out the frame
 * the controller may be using it in.
 */
typedef struct _OHCI_PIPE {
    BOOLEAN     InUse;
    BOOLEAN     Scheduled;
    BOOLEAN     EdReclaim;          /* unlinked, waiting for a frame */
    BOOLEAN     FreeAfterReclaim;   /* the UCX endpoint is gone */
    BOOLEAN     AbortReclaim;       /* XferAborting, waiting for a frame */
    BOOLEAN     LowSpeed;
    BOOLEAN     In;                 /* bulk and interrupt direction */
    UCHAR       Type;               /* USB_ENDPOINT_TYPE_* */
    UCHAR       List;
    UCHAR       EndpointNumber;
    UCHAR       Interval;           /* bInterval, ms */
    USHORT      MaxPacket;
    USHORT      DummyTd;
    USHORT      Bounce;
    USHORT      Node;               /* periodic skeleton node */
    USHORT      SwPrev;             /* ED index before this one in its list */
    USHORT      SwNext;             /* ED index after it, or OHCI_NONE */
    ULONG       EdStamp;            /* frame of the unlink */
    ULONG       AbortStamp;         /* frame of the skip */
    UCXENDPOINT Ucx;
    WDFQUEUE    Queue;

    /* The one transfer in flight (the endpoint queue is sequential). */
    OHCI_XFER_STATE State;
    OHCI_XFER_KIND  Kind;
    WDFREQUEST  Request;
    PURB        Urb;
    BOOLEAN     Cancelable;
    BOOLEAN     XferIn;
    BOOLEAN     Finished;
    PUCHAR      Buffer;             /* system address of the client buffer */
    ULONG       Length;             /* whole transfer */
    ULONG       Offset;             /* bytes done in earlier chunks */
    ULONG       Chunk;              /* bytes in the chunk on the ED */
    ULONG       Actual;             /* bytes of the chunk transferred */
    USBD_STATUS Result;
    USBD_STATUS AbortStatus;
    NTSTATUS    AbortNt;
    ULONGLONG   Deadline;           /* interrupt time, 0 = none */
    UCHAR       NewAddress;
    PUSBDEVICE_ADDRESS AddressPayload;
    PVOID       AddressDevice;      /* POHCI_USBDEVICE_CONTEXT */
} OHCI_PIPE, *POHCI_PIPE;

typedef struct _OHCI_DEFERRED {
    WDFREQUEST  Request;
    PURB        Urb;
    NTSTATUS    Status;
    USBD_STATUS UsbdStatus;
} OHCI_DEFERRED;

#define OHCI_DEFERRED_COUNT 64
/* Of these, kept for transfers in flight: one per pipe with a bounce page. */
#define OHCI_DEFERRED_ACTIVE OHCI_BOUNCE_COUNT

/* Port event ring, DiagPortHistory (REG_BINARY, pairs of ULONGs). */
#define OHCI_HIST_COUNT              32
#define OHCI_HIST_GET_STATUS         0x01u      /* GetPortStatus returned a new value */
#define OHCI_HIST_SET_FEATURE        0x02u      /* SetPortFeature(selector) */
#define OHCI_HIST_CLEAR_FEATURE      0x03u      /* ClearPortFeature(selector) */
#define OHCI_HIST_RHSC               0x04u      /* RHSC in the interrupt DPC */
#define OHCI_HIST_POLL_NOTIFY        0x05u      /* watchdog or reset timer found a new change */
#define OHCI_HIST_INTERRUPT_TX       0x06u      /* status change bitmap sent, map in the low byte */
#define OHCI_HIST_RESET_DONE         0x07u      /* reset timer saw PRS clear */
#define OHCI_HIST_RESET_TIMEOUT      0x08u      /* PRS still set after 50 polls */

typedef struct _OHCI_CONTROLLER {
    WDFDEVICE       Device;
    UCXCONTROLLER   Ucx;
    UCXROOTHUB      RootHub;
    WDFINTERRUPT    Interrupt;
    WDFSPINLOCK     Lock;
    WDFDMAENABLER   DmaEnabler;
    WDFCOMMONBUFFER CommonBuffer;
    WDFDPC          CompletionDpc;
    WDFTIMER        Watchdog;
    WDFTIMER        AddressTimer;   /* SET_ADDRESS recovery time */
    WDFREQUEST      AddressRequest;

    PUCHAR          Regs;
    SIZE_T          RegsLength;
    ULONGLONG       RegsPa;         /* 0xFC840000 OHC0, 0xFC8C0000 OHC1 */
    ULONG           CfgDisable;     /* registry switches, platform.c */
    ULONG           CfgProbeOnly;
    ULONG           CfgPhyClockOn;
    ULONG           CfgSkipPlatformCheck;
    ULONG           CfgBringUp;
    ULONG           CfgDiagRegistry;
    BOOLEAN         ReportNow;      /* write Probe* values even without DiagRegistry */

    /* Diagnostics, written to Device Parameters once a second (platform.c) */
    volatile ULONG  Stage;          /* last OHCI_STAGE_* reached */
    WDFWORKITEM     ReportWork;
    ULONG           ReportTicks;    /* watchdog ticks since the last report */
    ULONG           IsrCount;       /* ISR entries; ISR-only writers */
    ULONG           IsrUnclaimed;
    ULONG           IsrWindowCount;
    ULONG           IsrMaxPerSecond;
    ULONGLONG       IsrWindowStart; /* KeQueryInterruptTime, 100 ns */
    ULONG           IsrLastStatus;  /* HcInterruptStatus & enable at the last claim */
    BOOLEAN         Storm;          /* ISR took every source down */
    ULONG           StormStatus;
    ULONG           StormEnable;
    ULONG           DpcCount;

    /* Root hub change tracking (roothub.c) */
    WDFTIMER        ResetTimer;     /* polls a port reset to its end */
    ULONG           ResetPolls;
    ULONG           ToldChange[OHCI_MAX_PORTS + 1];  /* change bits the hub was told of */
    ULONG           PortNotifies;   /* UcxRootHubPortChanged calls */
    volatile LONG   HistNext;
    ULONG           Hist[OHCI_HIST_COUNT][2];      /* event, HcRhPortStatus */
    ULONG           HistLastPs;     /* GetPortStatus value last recorded */
    BOOLEAN         Started;        /* in D0 and operational */
    BOOLEAN         IrqConnected;   /* KMDF has the interrupt connected: MIE may be on */
    BOOLEAN         SkeletonBuilt;
    BOOLEAN         RhscMasked;     /* RHSC off until the hub clears the changes */
    ULONG           NumPorts;
    ULONG           RhDescA;
    ULONG           FmInterval;     /* FI */
    ULONG           FrameHigh;      /* for the 32-bit frame number */

    PUCHAR          Dma;            /* common buffer, uncached */
    ULONG           DmaPa;          /* below 4 GiB */

    OHCI_PIPE       Pipes[OHCI_ED_COUNT];
    OHCI_TD_SW      TdSw[OHCI_TD_COUNT];
    USHORT          TdFree[OHCI_TD_COUNT];
    ULONG           TdFreeCount;
    BOOLEAN         BounceUsed[OHCI_BOUNCE_COUNT];
    ULONG           NodeLoad[OHCI_PERIODIC_NODES];
    ULONG           AddressMap[4];  /* USB addresses 1..127 in use */

    OHCI_DEFERRED   Deferred[OHCI_DEFERRED_COUNT];
    ULONG           DeferredCount;
} OHCI_CONTROLLER, *POHCI_CONTROLLER;

typedef struct _OHCI_FDO_CONTEXT {
    POHCI_CONTROLLER Hc;            /* &Controller */
    OHCI_CONTROLLER  Controller;    /* zeroed by WDF, nonpaged */
} OHCI_FDO_CONTEXT;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(OHCI_FDO_CONTEXT, OhciFdoContext)

typedef struct _OHCI_UCX_CONTEXT {
    POHCI_CONTROLLER Hc;
} OHCI_UCX_CONTEXT;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(OHCI_UCX_CONTEXT, OhciUcxContext)

typedef struct _OHCI_USBDEVICE_CONTEXT {
    POHCI_CONTROLLER Hc;
    USB_DEVICE_SPEED Speed;
    UCHAR            Address;       /* 0 until EVT_UCX_USBDEVICE_ADDRESS */
    USHORT           DefaultPipe;   /* OHCI_NONE until the default endpoint exists */
} OHCI_USBDEVICE_CONTEXT, *POHCI_USBDEVICE_CONTEXT;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(OHCI_USBDEVICE_CONTEXT, OhciUsbDeviceContext)

typedef struct _OHCI_ENDPOINT_CONTEXT {
    POHCI_CONTROLLER Hc;
    USHORT           Pipe;
} OHCI_ENDPOINT_CONTEXT, *POHCI_ENDPOINT_CONTEXT;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(OHCI_ENDPOINT_CONTEXT, OhciEndpointContext)

typedef struct _OHCI_QUEUE_CONTEXT {
    POHCI_CONTROLLER Hc;
    USHORT           Pipe;
} OHCI_QUEUE_CONTEXT, *POHCI_QUEUE_CONTEXT;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(OHCI_QUEUE_CONTEXT, OhciQueueContext)

/*
 * ---- Accessors ----
 * Regs is NULL before PrepareHardware maps it and after ReleaseHardware: an
 * endpoint that is cleaned up, or a root hub request that comes in, then
 * reads all ones like a removed controller instead of faulting.
 */
static __forceinline ULONG OhciRead(POHCI_CONTROLLER Hc, ULONG Reg)
{
    if (Hc->Regs == NULL)
        return 0xFFFFFFFF;
    return READ_REGISTER_ULONG((volatile ULONG *)(Hc->Regs + Reg));
}

static __forceinline void OhciWrite(POHCI_CONTROLLER Hc, ULONG Reg, ULONG Value)
{
    if (Hc->Regs == NULL)
        return;
    WRITE_REGISTER_ULONG((volatile ULONG *)(Hc->Regs + Reg), Value);
}

/*
 * Descriptor writes must reach memory before the register write that hands
 * them to the controller, and the controller's writes must be visible
 * before descriptors are read back: a full-system DSB on ARM64.
 */
static __forceinline void OhciBarrier(void)
{
#if defined(_M_ARM64)
    __dsb(_ARM64_BARRIER_SY);
#else
    KeMemoryBarrier();
#endif
}

static __forceinline volatile ULONG *OhciEd(POHCI_CONTROLLER Hc, ULONG Ed, ULONG Off)
{
    return (volatile ULONG *)(Hc->Dma + OHCI_OFF_ED + Ed * OHCI_ED_SIZE + Off);
}

static __forceinline ULONG OhciEdPa(POHCI_CONTROLLER Hc, ULONG Ed)
{
    return Hc->DmaPa + OHCI_OFF_ED + Ed * OHCI_ED_SIZE;
}

static __forceinline volatile ULONG *OhciTd(POHCI_CONTROLLER Hc, ULONG Td, ULONG Off)
{
    return (volatile ULONG *)(Hc->Dma + OHCI_OFF_TD + Td * OHCI_TD_SIZE + Off);
}

static __forceinline ULONG OhciTdPa(POHCI_CONTROLLER Hc, ULONG Td)
{
    return Hc->DmaPa + OHCI_OFF_TD + Td * OHCI_TD_SIZE;
}

static __forceinline PUCHAR OhciBounceVa(POHCI_CONTROLLER Hc, ULONG Slot)
{
    return Hc->Dma + OHCI_OFF_BOUNCE + Slot * OHCI_BOUNCE_SIZE;
}

static __forceinline ULONG OhciBouncePa(POHCI_CONTROLLER Hc, ULONG Slot)
{
    return Hc->DmaPa + OHCI_OFF_BOUNCE + Slot * OHCI_BOUNCE_SIZE;
}

static __forceinline PUCHAR OhciSetupVa(POHCI_CONTROLLER Hc, ULONG Ed)
{
    return Hc->Dma + OHCI_OFF_SETUP + Ed * OHCI_SETUP_SIZE;
}

static __forceinline ULONG OhciSetupPa(POHCI_CONTROLLER Hc, ULONG Ed)
{
    return Hc->DmaPa + OHCI_OFF_SETUP + Ed * OHCI_SETUP_SIZE;
}

/* TD index from its bus address, OHCI_NONE when it is not one of ours. */
static __forceinline ULONG OhciTdFromPa(POHCI_CONTROLLER Hc, ULONG Pa)
{
    ULONG off = Pa - (Hc->DmaPa + OHCI_OFF_TD);

    if (Pa < Hc->DmaPa + OHCI_OFF_TD || (off & (OHCI_TD_SIZE - 1)) ||
        off / OHCI_TD_SIZE >= OHCI_TD_COUNT)
        return OHCI_NONE;
    return off / OHCI_TD_SIZE;
}

/* ---- hc.c ---- */
NTSTATUS OhciAllocateDma(POHCI_CONTROLLER Hc);
NTSTATUS OhciStart(POHCI_CONTROLLER Hc);
VOID     OhciStop(POHCI_CONTROLLER Hc);
VOID     OhciInterruptsOn(POHCI_CONTROLLER Hc);
ULONG    OhciFrameNumber(POHCI_CONTROLLER Hc);
VOID     OhciInterruptDpcWork(POHCI_CONTROLLER Hc);
USHORT   OhciAllocTd(POHCI_CONTROLLER Hc, USHORT Pipe);
VOID     OhciFreeTd(POHCI_CONTROLLER Hc, ULONG Td);
USHORT   OhciAllocPipe(POHCI_CONTROLLER Hc, UCHAR Type, BOOLEAN NeedBounce);
VOID     OhciReleasePipe(POHCI_CONTROLLER Hc, USHORT Pipe);
VOID     OhciWriteEdControl(POHCI_CONTROLLER Hc, POHCI_PIPE P, UCHAR Address);
VOID     OhciSchedulePipe(POHCI_CONTROLLER Hc, USHORT Pipe, ULONG Interval);
VOID     OhciDeschedulePipe(POHCI_CONTROLLER Hc, USHORT Pipe);
VOID     OhciArmFrameWait(POHCI_CONTROLLER Hc);
VOID     OhciDefer(POHCI_CONTROLLER Hc, WDFREQUEST Request, PURB Urb,
                   NTSTATUS Status, USBD_STATUS UsbdStatus);
UCHAR    OhciAllocAddress(POHCI_CONTROLLER Hc);
VOID     OhciFreeAddress(POHCI_CONTROLLER Hc, UCHAR Address);

EVT_WDF_DPC        OhciEvtCompletionDpc;
EVT_WDF_TIMER      OhciEvtWatchdog;
EVT_WDF_TIMER      OhciEvtAddressTimer;

/* ---- platform.c ---- */
/* ProbeResult bits (Device Parameters) */
#define OHCI_PROBE_USB_ROOT_GATED    0x0001u    /* aclk/hclk_usb(_root) */
#define OHCI_PROBE_HCLK_GATED        0x0002u    /* hclk_host<n>, hclk_host_arb<n> */
#define OHCI_PROBE_CLK48_GATED       0x0004u    /* utmi_ohci_clk48_host<n> */
#define OHCI_PROBE_HOST_RESET        0x0008u    /* a host soft reset asserted */
#define OHCI_PROBE_PHY_RESET         0x0010u    /* SRST_OTGPHY_U2_<n> asserted */
#define OHCI_PROBE_PHY_SIDDQ         0x0020u    /* PHY analog powered down */
#define OHCI_PROBE_PHY_SUSPENDED     0x0040u    /* phy_sus forced */
#define OHCI_PROBE_PHY_CLKOUT_OFF    0x0080u    /* clkout_ctl set: clocks may stop in suspend */
#define OHCI_PROBE_PHY_CLKOUT_FIXED  0x0100u    /* ... and the driver cleared it */
#define OHCI_PROBE_UNKNOWN_BASE      0x8000u    /* not an RK3588 OHCI address */

/* ProbeStage values, written and flushed before the step */
#define OHCI_STAGE_PLATFORM          0x10u      /* reading CRU, PMU1CRU, PHY GRF */
#define OHCI_STAGE_REG_READ          0x20u      /* + n: the n-th OHCI register read (ProbeOnly 2) */
#define OHCI_STAGE_REG_READ_DONE     0x2Fu
#define OHCI_STAGE_START             0x30u      /* first OHCI access of a normal start */
#define OHCI_STAGE_STARTED           0x40u      /* PrepareHardware done */
#define OHCI_STAGE_D0_ENTRY          0x50u      /* EvtDeviceD0Entry called */
#define OHCI_STAGE_USB_RESET         0x51u      /* OhciStart: UsbReset done, about to HCR */
#define OHCI_STAGE_HCR_DONE          0x52u      /* HCR completed (not flushed: 2 ms rule) */
#define OHCI_STAGE_REGS_SET          0x53u      /* HCCA, heads, FmInterval written (not flushed) */
#define OHCI_STAGE_INT_ENABLED       0x54u      /* HcInterruptEnable written (not flushed) */
#define OHCI_STAGE_OPERATIONAL       0x55u      /* UsbOperational, flushed */
#define OHCI_STAGE_START_DONE        0x56u      /* OhciStart returned */
#define OHCI_STAGE_D0_DONE           0x57u      /* D0Entry returning: KMDF connects the interrupt next */
#define OHCI_STAGE_INT_CONNECTED     0x60u      /* D0EntryPostInterruptsEnabled: interrupt live */
#define OHCI_STAGE_FIRST_ISR         0x61u      /* first ISR entry (not flushed) */
#define OHCI_STAGE_FIRST_DPC         0x62u      /* first interrupt DPC (not flushed) */
#define OHCI_STAGE_RH_INFO           0x70u      /* UCX asked for root hub info */
#define OHCI_STAGE_RH_PORT_STATUS    0x71u      /* first GetPortStatus */
#define OHCI_STAGE_RHSC              0x80u      /* first RHSC: a port changed */
#define OHCI_STAGE_STORM             0xE0u      /* ISR storm cap tripped */

/* More ISR entries than this in one second and every source is masked. */
#define OHCI_ISR_STORM_PER_SECOND    5000u

VOID     OhciReadConfig(POHCI_CONTROLLER Hc);
VOID     OhciReport(POHCI_CONTROLLER Hc, PCWSTR Name, ULONG Value, BOOLEAN Flush);
VOID     OhciStage(POHCI_CONTROLLER Hc, ULONG Stage);
NTSTATUS OhciPlatformCheck(POHCI_CONTROLLER Hc);
VOID     OhciProbeRegisters(POHCI_CONTROLLER Hc);
EVT_WDF_WORKITEM OhciEvtReportWork;

/* Stage without a flush, any IRQL; the report work item writes it. */
static __forceinline VOID OhciMark(POHCI_CONTROLLER Hc, ULONG Stage)
{
    Hc->Stage = Stage;
}

/* ---- roothub.c ---- */
NTSTATUS OhciRootHubCreate(POHCI_CONTROLLER Hc);
VOID     OhciRootHubRecheckRhsc(POHCI_CONTROLLER Hc);
BOOLEAN  OhciRootHubNewChanges(POHCI_CONTROLLER Hc);
VOID     OhciHist(POHCI_CONTROLLER Hc, ULONG Code, ULONG Arg, ULONG PortStatus);
EVT_WDF_TIMER OhciEvtResetTimer;

/* ---- usbdevice.c ---- */
EVT_UCX_CONTROLLER_USBDEVICE_ADD OhciEvtUsbDeviceAdd;

/* ---- transfer.c ---- */
NTSTATUS OhciCreatePipeQueue(POHCI_CONTROLLER Hc, USHORT Pipe, UCXENDPOINT Endpoint);
VOID     OhciRetireTd(POHCI_CONTROLLER Hc, ULONG Td, USHORT *Finished, ULONG *FinishedCount);
VOID     OhciFinishPipe(POHCI_CONTROLLER Hc, USHORT Pipe);
VOID     OhciBeginAbort(POHCI_CONTROLLER Hc, POHCI_PIPE P, USBD_STATUS Usbd, NTSTATUS Nt);
VOID     OhciReclaimAbort(POHCI_CONTROLLER Hc, USHORT Pipe);
VOID     OhciCheckTimeouts(POHCI_CONTROLLER Hc);
VOID     OhciFailAll(POHCI_CONTROLLER Hc);
NTSTATUS OhciStartSetAddress(POHCI_CONTROLLER Hc, USHORT Pipe, WDFREQUEST Request,
                             PUSBDEVICE_ADDRESS Payload, UCHAR Address);
VOID     OhciEmptyEd(POHCI_CONTROLLER Hc, POHCI_PIPE P, BOOLEAN ClearHalt, BOOLEAN ClearToggle);
