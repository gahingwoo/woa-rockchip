/*
 * ehci_core.h - the EHCI 1.0 controller logic of rkehci, in plain C
 *
 * Registers, queue heads (QH), queue element transfer descriptors (qTD),
 * the async ring, the periodic tree, transfers, unlinking and the root hub
 * ports. No Windows header is used here: the driver and test/ (a simulated
 * controller, run in CI) compile the same ehci_core.c. What the core needs
 * from outside are the EhciOs* functions at the end.
 *
 * The caller serialises every call (rkehci holds its spin lock). Functions
 * marked PASSIVE sleep and are called without the lock, while nothing else
 * can call in (start, suspend, resume, stop).
 *
 * Descriptor memory is uncached: it is touched with aligned 32-bit loads
 * and stores only (EhciDevRd, EhciDevWr), never with exclusives or atomics,
 * which abort there on these SoCs, and never with memset or memcpy.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */
#pragma once

typedef unsigned char  EU8;
typedef unsigned short EU16;
typedef unsigned int   EU32;

/* ---- Capability registers ---- */
#define EHCI_CAPLENGTH          0x00    /* bits 7:0 length, 31:16 HCIVERSION */
#define EHCI_HCSPARAMS          0x04
#define EHCI_HCCPARAMS          0x08
#define EHCI_HCS_N_PORTS(p)     ((p) & 0xF)
#define EHCI_HCS_PPC            (1u << 4)
#define EHCI_HCS_N_CC(p)        (((p) >> 12) & 0xF)
#define EHCI_HCC_64BIT          (1u << 0)

/* ---- Operational registers, from CAPLENGTH ---- */
#define EHCI_USBCMD             0x00
#define EHCI_USBSTS             0x04
#define EHCI_USBINTR            0x08
#define EHCI_FRINDEX            0x0C
#define EHCI_CTRLDSSEGMENT      0x10
#define EHCI_PERIODICLISTBASE   0x14
#define EHCI_ASYNCLISTADDR      0x18
#define EHCI_CONFIGFLAG         0x40
#define EHCI_PORTSC(n)          (0x44 + 4 * ((n) - 1))  /* n from 1 */
#define EHCI_REG_SPAN           0x100
#define EHCI_MAX_PORTS          15

#define EHCI_CMD_RS             (1u << 0)
#define EHCI_CMD_HCRESET        (1u << 1)
#define EHCI_CMD_PSE            (1u << 4)
#define EHCI_CMD_ASE            (1u << 5)
#define EHCI_CMD_IAAD           (1u << 6)
#define EHCI_CMD_ITC_1          (1u << 16)  /* at most one interrupt per micro-frame */
#define EHCI_CMD_RUN            (EHCI_CMD_ITC_1 | EHCI_CMD_ASE | EHCI_CMD_PSE | EHCI_CMD_RS)

#define EHCI_STS_INT            (1u << 0)
#define EHCI_STS_ERRINT         (1u << 1)
#define EHCI_STS_PCD            (1u << 2)
#define EHCI_STS_FLR            (1u << 3)
#define EHCI_STS_HSE            (1u << 4)
#define EHCI_STS_IAA            (1u << 5)
#define EHCI_STS_ACK            0x3Fu
#define EHCI_STS_HALTED         (1u << 12)
#define EHCI_INTR_ON            (EHCI_STS_INT | EHCI_STS_ERRINT | EHCI_STS_PCD | EHCI_STS_HSE | EHCI_STS_IAA)

#define EHCI_PORT_CCS           (1u << 0)
#define EHCI_PORT_CSC           (1u << 1)   /* write 1 to clear */
#define EHCI_PORT_PE            (1u << 2)
#define EHCI_PORT_PEC           (1u << 3)   /* write 1 to clear */
#define EHCI_PORT_OCA           (1u << 4)
#define EHCI_PORT_OCC           (1u << 5)   /* write 1 to clear */
#define EHCI_PORT_FPR           (1u << 6)
#define EHCI_PORT_SUSP          (1u << 7)
#define EHCI_PORT_PR            (1u << 8)
#define EHCI_PORT_LS_MASK       (3u << 10)
#define EHCI_PORT_LS_K          (1u << 10)  /* low speed device, before the port is enabled */
#define EHCI_PORT_PP            (1u << 12)
#define EHCI_PORT_OWNER         (1u << 13)
#define EHCI_PORT_CHANGES       (EHCI_PORT_CSC | EHCI_PORT_PEC | EHCI_PORT_OCC)

/* ---- Link pointers ---- */
#define EHCI_T                  1u          /* terminate */
#define EHCI_LINK_QH            2u
#define EHCI_PTR_MASK           0xFFFFFFE0u

/* ---- qTD: 32 bytes, 52 on a 64-bit controller, 64 here ---- */
#define EHCI_TD_SIZE            64
#define EHCI_TD_NEXT            0x00
#define EHCI_TD_ALT             0x04
#define EHCI_TD_TOKEN           0x08
#define EHCI_TD_BUF(i)          (0x0C + 4 * (i))
#define EHCI_TD_BUFHI(i)        (0x20 + 4 * (i))

#define EHCI_TOK_PING           (1u << 0)
#define EHCI_TOK_MMF            (1u << 2)
#define EHCI_TOK_XACT           (1u << 3)
#define EHCI_TOK_BABBLE         (1u << 4)
#define EHCI_TOK_DBE            (1u << 5)
#define EHCI_TOK_HALTED         (1u << 6)
#define EHCI_TOK_ACTIVE         (1u << 7)
#define EHCI_TOK_PID_OUT        (0u << 8)
#define EHCI_TOK_PID_IN         (1u << 8)
#define EHCI_TOK_PID_SETUP      (2u << 8)
#define EHCI_TOK_CERR(t)        (((t) >> 10) & 3)
#define EHCI_TOK_CERR_3         (3u << 10)
#define EHCI_TOK_IOC            (1u << 15)
#define EHCI_TOK_BYTES(n)       ((EU32)(n) << 16)
#define EHCI_TOK_LEFT(t)        (((t) >> 16) & 0x7FFF)
#define EHCI_TOK_DT             (1u << 31)

/* ---- QH: 48 bytes, 68 on a 64-bit controller, 128 here ---- */
#define EHCI_QH_SIZE            128
#define EHCI_QH_LINK            0x00
#define EHCI_QH_CHAR            0x04
#define EHCI_QH_CAPS            0x08
#define EHCI_QH_CURRENT         0x0C
#define EHCI_QH_NEXT            0x10
#define EHCI_QH_ALT             0x14
#define EHCI_QH_TOKEN           0x18

#define EHCI_CHAR_ADDR(a)       ((EU32)(a) & 0x7F)
#define EHCI_CHAR_EP(e)         (((EU32)(e) & 0xF) << 8)
#define EHCI_CHAR_EPS(s)        ((EU32)(s) << 12)
#define EHCI_CHAR_DTC           (1u << 14)  /* data toggle from the qTD */
#define EHCI_CHAR_H             (1u << 15)  /* head of the async ring */
#define EHCI_CHAR_MPS(m)        (((EU32)(m) & 0x7FF) << 16)
#define EHCI_CHAR_C             (1u << 27)  /* full or low speed control endpoint */
#define EHCI_CHAR_RL(n)         ((EU32)(n) << 28)
#define EHCI_CAPS_SMASK(m)      ((EU32)(m) & 0xFF)
#define EHCI_CAPS_CMASK(m)      (((EU32)(m) & 0xFF) << 8)
#define EHCI_CAPS_HUB(a)        (((EU32)(a) & 0x7F) << 16)
#define EHCI_CAPS_PORT(p)       (((EU32)(p) & 0x7F) << 23)
#define EHCI_CAPS_MULT(m)       ((EU32)(m) << 30)

#define EHCI_SPEED_FULL         0           /* the EPS encoding */
#define EHCI_SPEED_LOW          1
#define EHCI_SPEED_HIGH         2

#define EHCI_TYPE_CONTROL       0           /* the bmAttributes encoding */
#define EHCI_TYPE_ISO           1
#define EHCI_TYPE_BULK          2
#define EHCI_TYPE_INTERRUPT     3

/* ---- iTD: high speed isochronous, one frame. 64 bytes, 92 on a 64-bit controller ---- */
#define EHCI_ITD_NEXT           0x00
#define EHCI_ITD_TOKEN(u)       (0x04 + 4 * (u))
#define EHCI_ITD_BUF(i)         (0x24 + 4 * (i))
#define EHCI_ITD_ACTIVE         (1u << 31)
#define EHCI_ITD_DBE            (1u << 30)
#define EHCI_ITD_BABBLE         (1u << 29)
#define EHCI_ITD_XACT           (1u << 28)
#define EHCI_ITD_IOC            (1u << 15)

/* ---- siTD: full speed isochronous through a translator. 28 bytes, 36 with 64 bits ---- */
#define EHCI_LINK_SITD          4u
#define EHCI_SITD_CHAR          0x04
#define EHCI_SITD_MASK          0x08
#define EHCI_SITD_STATE         0x0C        /* low byte as in EHCI_TOK_* but for bit 6 */
#define EHCI_SITD_BUF0          0x10
#define EHCI_SITD_BUF1          0x14
#define EHCI_SITD_BACK          0x18
#define EHCI_SITD_ACTIVE        (1u << 7)
#define EHCI_SITD_ERR           (1u << 6)   /* the hub's translator answered ERR */
#define EHCI_SITD_IOC           (1u << 31)
#define EHCI_SITD_TP_BEGIN      (1u << 3)   /* the first of several start splits */

#define EHCI_ISO_PIPES          8
#define EHCI_ISO_NONE           0xFF
#define EHCI_ISO_FRAMES         32          /* descriptors of a stream, one a frame */
#define EHCI_ISO_STRIDE         128
#define EHCI_ISO_SLOTS          48          /* bounce slots for 3 x 1024 bytes a micro-frame */
#define EHCI_ISO_MAX_PACKETS    1024
#define EHCI_ISO_TICK_MS        10

/* ---- The descriptor block, one common buffer below 4 GiB ---- */
#define EHCI_FRAMES             1024
#define EHCI_PIPES              64
/*
 * Per pipe: qTD 0 and 1 are the anchors. The one that is not in use ends
 * every queue as an inactive qTD; the next transfer starts in it. The other
 * six are a ring for the rest of a transfer.
 */
#define EHCI_PIPE_TDS           8
#define EHCI_RING_TDS           (EHCI_PIPE_TDS - 2)
#define EHCI_PIPE_STRIDE        1024
#define EHCI_OFF_FRAMES         0
#define EHCI_OFF_HEAD           4096
#define EHCI_OFF_PIPES          8192
#define EHCI_PIPE_OFF_TD        128
#define EHCI_PIPE_OFF_SETUP     (EHCI_PIPE_OFF_TD + EHCI_PIPE_TDS * EHCI_TD_SIZE)
#define EHCI_OFF_ISO            (EHCI_OFF_PIPES + EHCI_PIPES * EHCI_PIPE_STRIDE)
#define EHCI_DESC_BYTES         (EHCI_OFF_ISO + EHCI_ISO_PIPES * EHCI_ISO_FRAMES * EHCI_ISO_STRIDE)

/* Bounce memory: a slot is what one qTD carries, page aligned. */
#define EHCI_SLOT_BYTES         16384
#define EHCI_BULK_SLOTS         4
#define EHCI_MAX_CONTROL        EHCI_SLOT_BYTES

#define EHCI_NONE               0xFFFF
#define EHCI_HEAD               0xFFFE      /* the ring's head QH, as a list index */

/* Periodic tree: interval 1, 2, 4 .. 32 frames, node = interval - 1 + phase. */
#define EHCI_MAX_INTERVAL       32
#define EHCI_NODES              63

/* What became of a transfer. */
typedef enum _EHCI_RESULT {
    EhciOk = 0,
    EhciStall,
    EhciXactError,
    EhciBabble,
    EhciBufferError,
    EhciMissedFrame,
    EhciCancelled,
    EhciTimedOut,
    EhciGone,
    EhciNotAccessed,        /* isochronous: the controller never came to it */
    EhciLate,               /* isochronous: it was sent too late for its frame */
} EHCI_RESULT;

typedef enum _EHCI_QH_STATE {
    QhIdle = 0,             /* in no list, the controller is done with it */
    QhLinked,
    QhWaitDoorbell,         /* out of the async ring, no doorbell rung for it yet */
    QhWaitAdvance,          /* the doorbell was rung after it was taken out */
    QhWaitFrame,            /* out of the periodic tree, two frames to wait */
} EHCI_QH_STATE;

typedef struct _EHCI_FLIGHT {
    EU8  Td;
    EU8  Slot;
    EU8  Data;              /* a data stage: counts, and copies on IN */
    EU32 Offset;
    EU32 Length;
} EHCI_FLIGHT;

typedef struct _EHCI_PIPE {
    EU8  InUse;
    EU8  Type;
    EU8  In;
    EU8  Speed;
    EU8  Endpoint;
    EU8  Address;
    EU8  HubAddress;        /* transaction translator, 0 for high speed */
    EU8  HubPort;
    EU16 MaxPacket;
    EU8  Mult;
    EU8  Interval;          /* bInterval */
    EU8  Slots;             /* bounce slots, 0 for isochronous */
    EU8  Iso;               /* index in EHCI_CORE.Iso, or EHCI_ISO_NONE */
    EU8 *Bounce;
    EU32 BouncePa;

    EHCI_QH_STATE Qh;
    EU8  WantLinked;        /* link it (again) once the controller is done with it */
    EU8  Free;              /* release it then */
    EU8  Halted;            /* stalled: waits for EhciPipeReset */
    EU8  ClearToggle;
    EU16 Prev, Next;        /* async ring neighbours, or the next pipe of a tree node */
    EU32 FrameStamp;

    EU16 Node;              /* periodic placement */
    EU8  Period;            /* frames */
    EU8  Phase;
    EU8  SMask, CMask;
    EU16 StartCost, CompleteCost;   /* bus time per micro-frame, in 1/16 us */

    EU8  Anchor;            /* 0 or 1: the inactive qTD that ends the queue */
    EU8  Tail;              /* the qTD the next chunk goes into */
    EU8  RingNext;
    EU8  SlotNext;

    /* The one transfer. */
    EU8  Active;
    EU8  XferIn;
    EU8  Aborting;
    EHCI_RESULT AbortResult;
    EHCI_RESULT Result;     /* valid in EhciOsTransferDone */
    EU32 Length;
    EU32 Queued;
    EU32 Done;              /* bytes moved */
    EU8  QueuedAll;
    EU8  FlightHead, FlightCount;
    EHCI_FLIGHT Flight[EHCI_PIPE_TDS];
} EHCI_PIPE;

/* ---- Isochronous streams (ehci_iso.c) ---- */
typedef struct _EHCI_SLOT {
    EU8 *Va;
    EU32 Pa;
} EHCI_SLOT;

/* One request of a stream. The caller owns it; EhciOsIsoDone gives it back. */
typedef struct _EHCI_ISO_REQ {
    struct _EHCI_ISO_REQ *Next;
    EU32 Pipe;
    EU32 Packets;
    EU32 Filled;            /* packets given to the controller, or too late for it */
    EU32 Completed;
    EU32 Errors;
    EU32 Bytes;
    EU32 StartFrame;        /* as EhciCoreFrame counts */
    EHCI_RESULT Result;     /* EhciOk when every packet has its own result */
    EU8  Queued;
} EHCI_ISO_REQ;

typedef struct _EHCI_ISO_RECORD {
    EHCI_ISO_REQ *Req;      /* 0: cancelled */
    EU32 Frame;
    EU32 First;             /* packet */
    EU8  Cleared;           /* cancelled before the controller could fetch it */
} EHCI_ISO_RECORD;

typedef struct _EHCI_ISO {
    EU16 Pipe;              /* EHCI_NONE: free */
    EU8  Split;             /* siTD */
    EU8  PerFrame;          /* packets */
    EU8  Uframe[8];         /* of each packet of a frame */
    EU8  Fresh;             /* nothing before it to follow on */
    EU8  SinceIoc;
    EU8  RecordHead, RecordCount;
    EU32 Stride;
    EU32 MaxBytes;          /* of a packet */
    EU32 NextFrame;
    EHCI_ISO_REQ *First, *Last;
    EHCI_ISO_REQ *Fill;     /* the first with packets not given out yet */
    EHCI_ISO_RECORD Record[EHCI_ISO_FRAMES];    /* the frames given out, in order */
    EHCI_SLOT Slot[EHCI_ISO_SLOTS];
} EHCI_ISO;

typedef enum _EHCI_ISO_STATUS {
    EhciIsoStarted = 0,
    EhciIsoNotReady,
    EhciIsoBadCount,
    EhciIsoBadStart,
} EHCI_ISO_STATUS;

typedef enum _EHCI_PORT_OP {
    PortIdle = 0,
    PortReset,              /* reset is being driven */
    PortResetSettle,        /* reset ended, the port gets 2 ms to become enabled */
    PortResume,
    PortResumeSettle,
} EHCI_PORT_OP;

typedef struct _EHCI_PORT {
    EHCI_PORT_OP Op;
    EU32 Due;               /* EhciOsNowMs */
    EU32 SoftChange;        /* C_PORT_SUSPEND and C_PORT_RESET, hub encoding */
    EU32 Told;              /* change bits the hub driver knows of */
    EU8  SuspendedByUs;
} EHCI_PORT;

typedef struct _EHCI_CORE {
    void *Os;
    EU8 *Desc;
    EU32 DescPa;
    EU32 OpBase;
    EU32 Hcs, Hcc;
    EU32 NumPorts;
    EU8  Running;
    EU8  Built;
    EU8  Doorbell;          /* rung, not answered yet */
    EU8  IgnoreOverCurrent;
    EU32 DoorbellAt;        /* EhciOsNowMs */
    EU32 LastFrame, FrameHigh;
    EU16 AsyncFirst;
    EU16 IsoFirst;          /* streams, in front of the interrupt tree */
    EHCI_ISO Iso[EHCI_ISO_PIPES];
    EU16 NodeFirst[EHCI_NODES];
    EU16 FrameLoad[EHCI_MAX_INTERVAL][8];
    EHCI_PIPE Pipes[EHCI_PIPES];
    EHCI_PORT Ports[EHCI_MAX_PORTS + 1];

    /* Counters for diagnostics. */
    EU32 Handoffs;
    EU32 LostDoorbells;
    EU32 Errors;
    EU32 LastErrorToken;
    EU32 LastErrorPipe;
} EHCI_CORE;

/* What EhciCoreInterrupt found besides finished transfers. */
#define EHCI_EVENT_PORTS        1u
#define EHCI_EVENT_HOST_ERROR   2u
#define EHCI_EVENT_GONE         4u

/* ---- Controller ---- */
int  EhciCoreInit(EHCI_CORE *C, void *Os);                      /* reads the capability registers */
void EhciCoreSetMemory(EHCI_CORE *C, EU8 *Desc, EU32 DescPa);
int  EhciCoreStart(EHCI_CORE *C);                               /* PASSIVE: reset and run */
void EhciCoreSuspend(EHCI_CORE *C);                             /* PASSIVE: ports suspended, halted */
int  EhciCoreResume(EHCI_CORE *C);                              /* PASSIVE: 0 when the state was lost */
void EhciCoreStop(EHCI_CORE *C);                                /* PASSIVE: reset, ports to the companion */
void EhciCoreEndWaits(EHCI_CORE *C);                            /* after Suspend: no QH is in use any more */
void EhciCoreFailAll(EHCI_CORE *C);                             /* after Stop: the same, and end every transfer */
EU32 EhciCoreInterrupt(EHCI_CORE *C, EU32 Status);              /* DPC work, Status: acknowledged USBSTS bits */
EU32 EhciCoreTick(EHCI_CORE *C);                                /* returns ms until it wants to run again, 0: not */
EU32 EhciCoreFrame(EHCI_CORE *C);
EU32 EhciCoreNow(EHCI_CORE *C, EU32 *Uframe);                   /* the frame, and where in it */

/* ---- Pipes ---- */
EU32 EhciPipeAlloc(EHCI_CORE *C, EU8 Type, EU8 *Bounce, EU32 BouncePa, EU8 Slots);
void EhciPipeRelease(EHCI_CORE *C, EU32 Pipe);                  /* now, or once the controller is done */
void EhciPipeSetup(EHCI_CORE *C, EU32 Pipe);                    /* endpoint fields changed, pipe idle */
int  EhciPipeSchedule(EHCI_CORE *C, EU32 Pipe);                 /* at DATA0; 0: no bandwidth */
void EhciPipeDeschedule(EHCI_CORE *C, EU32 Pipe);
int  EhciPipeSubmit(EHCI_CORE *C, EU32 Pipe, const EU8 *Setup, EU32 Length, int In);
void EhciPipeAbort(EHCI_CORE *C, EU32 Pipe, EHCI_RESULT Why);
void EhciPipeReset(EHCI_CORE *C, EU32 Pipe, int KeepToggle);    /* after a stall */

/*
 * ---- Isochronous ----
 * EhciPipeAlloc without slots, then EhciIsoAttach with the EhciIsoSlots of
 * them the endpoint needs, EhciPipeSetup and EhciPipeSchedule as for others.
 */
EU32 EhciIsoSlots(EU32 Speed, EU32 MaxPacket, EU32 Mult, EU32 Interval);
int  EhciIsoAttach(EHCI_CORE *C, EU32 Pipe, const EHCI_SLOT *Slots, EU32 Count);
EHCI_ISO_STATUS EhciIsoSubmit(EHCI_CORE *C, EU32 Pipe, EHCI_ISO_REQ *R, EU32 Packets, int Asap,
                              EU32 StartFrameNumber);
void EhciIsoCancel(EHCI_CORE *C, EHCI_ISO_REQ *R, EHCI_RESULT Why);     /* ends it before it returns */
/* Between ehci_core.c and ehci_iso.c */
void EhciIsoPrepare(EHCI_CORE *C, EU32 Pipe);
void EhciIsoCancelAll(EHCI_CORE *C, EU32 Pipe, EHCI_RESULT Why);
int  EhciIsoService(EHCI_CORE *C);

/* ---- Root hub, USB 2.0 hub class encoding (11.24.2) ---- */
#define HUB_PORT_ENABLE         1
#define HUB_PORT_SUSPEND        2
#define HUB_PORT_RESET          4
#define HUB_PORT_POWER          8
#define HUB_C_PORT_CONNECTION   16
#define HUB_C_PORT_ENABLE       17
#define HUB_C_PORT_SUSPEND      18
#define HUB_C_PORT_OVER_CURRENT 19
#define HUB_C_PORT_RESET        20
#define HUB_PORT_TEST           21
#define HUB_PORT_INDICATOR      22
#define HUB_CHANGE_MASK         0x001F0000u

EU32 EhciPortStatus(EHCI_CORE *C, EU32 Port);                   /* wPortStatus | wPortChange << 16 */
int  EhciPortSet(EHCI_CORE *C, EU32 Port, EU32 Feature);        /* 0: not a feature of the port */
int  EhciPortClear(EHCI_CORE *C, EU32 Port, EU32 Feature);
int  EhciPortNews(EHCI_CORE *C);                                /* a change the hub driver was not told of */

/* ---- What the core asks of its surroundings ---- */
EU32 EhciOsRead(void *Os, EU32 Reg);
void EhciOsWrite(void *Os, EU32 Reg, EU32 Value);
void EhciOsBarrier(void);
void EhciOsSleepMs(void *Os, EU32 Ms);                          /* PASSIVE functions only */
EU32 EhciOsNowMs(void *Os);
void EhciOsArmTick(void *Os, EU32 Ms);                          /* call EhciCoreTick in Ms */
/* Move Length bytes between the client buffer at Offset and uncached Dev. */
void EhciOsCopy(void *Os, EU32 Pipe, EU8 *Dev, EU32 Offset, EU32 Length, int ToDevice);
/*
 * The transfer is over and the pipe is ready for the next: Result, Done.
 * Of the core it may call EhciPipeSetup only.
 */
void EhciOsTransferDone(void *Os, EU32 Pipe);
/* Isochronous: a packet's place in the client buffer; its bytes; its result; the end. */
EU32 EhciOsIsoPacket(void *Os, EHCI_ISO_REQ *R, EU32 Packet, EU32 *Offset);
void EhciOsIsoCopy(void *Os, EHCI_ISO_REQ *R, EU8 *Dev, EU32 Offset, EU32 Length, int ToDevice);
void EhciOsIsoPacketDone(void *Os, EHCI_ISO_REQ *R, EU32 Packet, EHCI_RESULT Result, EU32 Length);
void EhciOsIsoDone(void *Os, EHCI_ISO_REQ *R);      /* must not call back into the core */

#if defined(_KERNEL_MODE)
#include <intrin.h>
static __forceinline EU32 EhciDevRd(volatile void *P)
{
    return (EU32)__iso_volatile_load32((const volatile __int32 *)P);
}
static __forceinline void EhciDevWr(volatile void *P, EU32 V)
{
    __iso_volatile_store32((volatile __int32 *)P, (__int32)V);
}
#else
/* The test runs its controller in here, between any two accesses. */
EU32 EhciDevRd(volatile void *P);
void EhciDevWr(volatile void *P, EU32 V);
#endif
