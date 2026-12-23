/*
 * hdmirx.h - RK3588 HDMI receiver as an AVStream video capture device
 *
 * An AVStream (KS) minidriver for ACPI\RKCPDEE0, with KMDF in miniport mode
 * for the parts KS does not cover (_DSD through the ACPI I/O target). One
 * filter, one video capture pin.
 *
 * Layers:
 *   driver.c   DriverEntry, KS device dispatch (add, start, stop, remove),
 *              resources, the diagnostic snapshot in Device Parameters
 *   pin.c      filter and pin descriptors, formats, the streaming pin
 *   hw.c       the receiver, ported from mainline Linux
 *              drivers/media/platform/synopsys/hdmirx
 *   audio.c    the sound (AudioIn = 1): clock recovery, I2S7, its DMA ring
 *   audpin.c   the KS filter of the sound, one recording endpoint
 *   audio_math.c  the arithmetic of the two, tested on Linux
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#pragma once

#include <ntddk.h>
#include <wdf.h>
#include <wdfminiport.h>
#include <ntstrsafe.h>
#include <acpiioct.h>
#include <windef.h>
#define NOBITMAP
#include <mmreg.h>
#undef NOBITMAP
#include <unknown.h>
#include <ks.h>
#include <ksmedia.h>

#include "../../include/rk_dsd_km.h"
#include "../../include/pl330dma.h"
#include "audio_math.h"

#define HRX_POOL_TAG            'xRdH'

#define HRX_LOG(fmt, ...) \
    DbgPrintEx(DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL, "rk3xhdmirx: " fmt "\n", __VA_ARGS__)

/*
 * _CRS order, fixed by the firmware (edk2-rk3588 AcpiTables/HdmiRx.asl):
 * memory, then the interrupts hdmi, dma, cec, then the 5V detect GpioInt.
 */
#define HRX_IRQ_HDMI            0
#define HRX_IRQ_DMA             1
#define HRX_IRQ_CEC             2
#define HRX_IRQ_DET             3
#define HRX_IRQ_COUNT           4

/*
 * Registers outside _CRS, shared with other blocks, mapped read-only by
 * address (rk3588-base.dtsi): SYS_GRF, VO1_GRF, the CRU and PMU1 CRU, PMU1
 * and GPIO2 (the 5V detect pin, until the GpioInt is connected).
 */
#define HRX_SYS_GRF_BASE        0xFD58C000ULL
#define HRX_VO1_GRF_BASE        0xFD5A8000ULL
#define HRX_CRU_BASE            0xFD7C0000ULL
#define HRX_PMU1CRU_BASE        0xFD7F0000ULL
#define HRX_PMU1_BASE           0xFD8D8000ULL
#define HRX_GPIO2_BASE          0xFEC30000ULL

#define HRX_MAP_SIZE            0x1000

/* 5V detect on the TaishanPi 4M: GPIO2_C5, low with a source attached. */
#define HRX_DET_PIN             21

/* GPIO v2 (RK3588): EXT_PORT, the input level of all 32 pins. */
#define HRX_GPIO_EXT_PORT       0x70

/* The 5V detect pin is polled (no GPIO interrupt yet). */
#define HRX_DET_POLL_MS         200

typedef struct _HRX_SIGNAL {
    BOOLEAN     Locked;
    ULONG       Width;
    ULONG       Height;
    ULONG       FrameRateMilliHz;
    ULONG       PixFmt;             /* 0 RGB, 1 YUV422, 2 YUV444, 3 YUV420 */
} HRX_SIGNAL;

/* Stage 4: continuous capture into a ring of buffers (hw.c). */
#define HRX_RING            4
#define HRX_SKIP_FRAMES     6   /* snps_hdmirx.c FILTER_FRAME_CNT: the first frames come out zeroed */

typedef struct _HRX_FRAME_INFO {
    LONG        Index;
    PUCHAR      Va;                 /* Y (or the packed RGB) plane */
    PUCHAR      VaUv;               /* chroma plane; the file layout puts it at UVOffset */
    ULONG       Width, Height, PixFmt, StrideY, StrideUV, UVOffset;
    ULONG       Bytes;              /* bytes of image data: Y plane UVOffset, then chroma */
    BOOLEAN     Cached;             /* the CPU must invalidate before reading */
    LONGLONG    Qpc;                /* KeQueryPerformanceCounter at the DMA idle */
    ULONG       Seq;
} HRX_FRAME_INFO;

typedef struct _HRX_STREAM {
    PKINTERRUPT DmaInt;             /* GSIV 211, the DMA interrupt */
    CM_PARTIAL_RESOURCE_DESCRIPTOR DmaIrq;   /* its translated descriptor */
    BOOLEAN     HaveDmaIrq;
    NTSTATUS    ConnectStatus;
    KDPC        FrameDpc;

    BOOLEAN     Want;               /* a pin is running */
    PKSPIN      ActivePin;          /* under HRX_DEVICE.Lock */

    /* ISR state, under the interrupt spin lock */
    BOOLEAN     Running;
    LONG        Curr, Next, Latest, Reading;
    ULONG       LineFlags, Idles, Seq, IsrCount, Errors;
    ULONG       StormCount;
    ULONGLONG   StormStart;
    BOOLEAN     Storm;
    LONGLONG    Qpc[HRX_RING];
    ULONG       FrameSeq[HRX_RING];
    ULONG       Hist[64];           /* first 32 interrupts: DMA_STATUS1, time in us */
    ULONG       HistCount;
    ULONGLONG   HistStart;

    /* the buffers and their layout, set by the thread while not running */
    ULONG       Width, Height, PixFmt, StrideY, StrideUV, UVOffset, Bytes;
    /* one contiguous block per plane (the DMA takes a base per plane), below 4 GiB */
    PVOID       VaY[HRX_RING];
    PVOID       VaUv[HRX_RING];
    PHYSICAL_ADDRESS PaY[HRX_RING];
    PHYSICAL_ADDRESS PaUv[HRX_RING];
    SIZE_T      AllocY;
    SIZE_T      AllocUv;
    ULONG       RingCount;          /* 4, or 3 when 4K buffers do not all fit */
    MEMORY_CACHING_TYPE AllocCache;
    ULONG       Starts;
} HRX_STREAM;

/* State of the receiver thread (hw.c); only that thread touches the block. */
typedef struct _HRX_RX {
    PKTHREAD    Thread;
    KEVENT      Wake;
    BOOLEAN     Stop;

    ULONG       HpdLevel;           /* the HPD level in use: 1 = active high */
    BOOLEAN     HpdAuto;            /* no registry override: try both levels */
    ULONG       HpdFlips;
    ULONG       HpdResult;          /* 0 unknown, 1 TMDS seen with HpdLevel */
    ULONGLONG   HpdSince;           /* interrupt time HPD was last asserted */

    BOOLEAN     Plugged;
    BOOLEAN     Locked;
    ULONG       LockAttempts;
    ULONG       LockFails;
    ULONG       ModeChanges;
    ULONGLONG   NextLockTry;
    ULONGLONG   NextModeCheck;
    ULONG       DmaStatus2;         /* active size at lock, to see mode changes */
    ULONG       DmaStatus3;
    ULONG       PolarityToggled;
    BOOLEAN     Dvi;                /* no HDMI packets, so no sound */
    ULONG       LockSeq;            /* goes up with every lock */

    /* Stage 3: one frame to memory on request (CaptureRequest) */
    ULONG       CaptureSeq;
    ULONGLONG   NextStreamReport;
    ULONGLONG   StreamRetryAfter;
    PVOID       CapVa[2];           /* contiguous, below 4 GiB, write-combined */
    PHYSICAL_ADDRESS CapPa[2];
    SIZE_T      CapSize;
} HRX_RX;

/*
 * The sound (audio.c). One thread owns the audio registers of the receiver,
 * I2S7 and the DMA channel; the pin only empties Fifo.
 */
#define HRX_AUD_STAGING     512     /* frames copied out of the ring at a time */

typedef struct _HRX_AUD {
    BOOLEAN     Enabled;            /* AudioIn = 1 in Device Parameters */
    BOOLEAN     IgnoreMute;         /* AudioIgnoreMute = 1 */
    PKSFILTERFACTORY Factory;
    FAST_MUTEX  FilterLock;         /* the open filters, for the jack event */
    LIST_ENTRY  Filters;

    PKTHREAD    Thread;
    KEVENT      Wake;
    KEVENT      Exited;
    BOOLEAN     Stop;
    PEX_TIMER   Timer;
    BOOLEAN     TimerSet;

    /* what the pin wants, under HRX_DEVICE.Lock */
    PKSPIN      ActivePin;
    ULONG       WantRate;           /* 0: no pin runs */
    LONG        WantGen;
    LONG        CurGen;             /* the thread's copies */
    ULONG       CurRate;
    KSPIN_LOCK  FifoLock;           /* the pin reads Fifo under it */
    LONG        FifoGen;            /* and only when this is its own number */
    PVOID       FifoBuf;

    /* the DMA channel, from pl330dma */
    WDFIOTARGET Target;
    PL330DMA_CAPTURE_INTERFACE Dma;
    HANDLE      Channel;
    BOOLEAN     DmaOk;
    volatile LONG DmaHold;          /* pl330dma is being removed: let go of it */
    KEVENT      DmaReleased;
    ULONGLONG   NextDmaTry;
    NTSTATUS    DmaStatus;

    volatile UCHAR *I2s;
    PVOID       Ring;
    BOOLEAN     RingLost;
    PHYSICAL_ADDRESS RingPa;
    ULONG       GpllHz;

    /* the capture while it runs */
    BOOLEAN     HwOn;
    BOOLEAN     ReceiverOn;         /* its I2S output, kept over a restart */
    ULONG       Fs;
    ULONG       LockSeq;
    ULONG       ReadPos, LastPos;
    ULONGLONG   SettleUntil, RetryAfter, NextServo, OkSince;
    ULONG       OkLooks, StallLooks, MismatchLooks;
    LONGLONG    LastQpc;
    hxa_servo   Servo;

    /* the source */
    ULONG       AcrMissing, StableLooks, LastFs, RawFs;
    ULONGLONG   SoundSince, SoundLast;
    volatile LONG Jack;             /* 1: a source with sound */

    /* silence while there is no sound */
    LONGLONG    SilenceQpc;
    ULONGLONG   SilenceDone;

    /* counters for Device Parameters (Aud*) */
    ULONG       Starts, StartFails, Restarts, Mutes, FifoErrors, Overruns, Stalls, Late, JackChanges;
    ULONG       LastFifo, LastProc, MinFill, MaxFill, LastVerdict, LastFault;
    NTSTATUS    LastStart;
    ULONGLONG   Frames;
    ULONGLONG   NextReport;

    hxa_fifo    Fifo;
    hxa_mix     Mix;
    hxa_s32     Staging[HRX_AUD_STAGING * 2];
} HRX_AUD;

typedef struct _HRX_DEVICE {
    PKSDEVICE           KsDevice;
    WDFDEVICE           WdfDevice;

    PHYSICAL_ADDRESS    MmioPhys;
    ULONG               MmioLength;
    volatile UCHAR     *Mmio;

    volatile UCHAR     *SysGrf;
    volatile UCHAR     *Vo1Grf;
    volatile UCHAR     *Cru;
    volatile UCHAR     *PmuCru;
    volatile UCHAR     *Pmu;
    volatile UCHAR     *Gpio2;

    ULONG               IrqCount;
    ULONG               IrqGsiv[HRX_IRQ_COUNT];
    USHORT              IrqFlags[HRX_IRQ_COUNT];

    ULONG               HpdTriggerLevel;    /* _DSD hpd-trigger-level, ~0 if absent */
    BOOLEAN             DetActiveLow;       /* _DSD hdmirx-det-active-low */

    BOOLEAN             ClocksOk;           /* PD_VO1 on and pclk_hdmirx open */

    /* 5V detect poll */
    KTIMER              DetTimer;
    KDPC                DetDpc;
    BOOLEAN             DetTimerRunning;
    LONG                DetLevel;           /* raw pin level, -1 before the first read */
    LONG                DetChanges;
    PIO_WORKITEM        DetWorkItem;
    LONG                DetWorkQueued;

    KSPIN_LOCK          Lock;
    HRX_SIGNAL          Signal;

    HRX_RX              Rx;
    HRX_STREAM          Stream;
    HRX_AUD             Aud;
} HRX_DEVICE, *PHRX_DEVICE;

/* driver.c */
VOID HrxWriteDiagDword(_In_ PHRX_DEVICE Dev, _In_z_ PCWSTR Name, _In_ ULONG Value);
VOID HrxWriteDiagValue(_In_ PHRX_DEVICE Dev, _In_z_ PCWSTR Name, _In_ ULONG Type,
                       _In_reads_bytes_(Size) const VOID *Data, _In_ ULONG Size);
BOOLEAN HrxReadParamDword(_In_ PHRX_DEVICE Dev, _In_z_ PCWSTR Name, _Out_ ULONG *Value);

/* hw.c */
_IRQL_requires_(PASSIVE_LEVEL)
VOID HrxHwProbe(_In_ PHRX_DEVICE Dev);
VOID HrxHwGetSignal(_In_ PHRX_DEVICE Dev, _Out_ HRX_SIGNAL *Signal);
BOOLEAN HrxHwSourcePresent(_In_ PHRX_DEVICE Dev);
_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS HrxHwStart(_In_ PHRX_DEVICE Dev);
_IRQL_requires_(PASSIVE_LEVEL)
VOID HrxHwStop(_In_ PHRX_DEVICE Dev);
VOID HrxHwStreamWant(_In_ PHRX_DEVICE Dev, _In_opt_ PKSPIN Pin);
BOOLEAN HrxHwTakeFrame(_In_ PHRX_DEVICE Dev, _In_ ULONG LastSeq, _Out_ HRX_FRAME_INFO *Frame);
VOID HrxHwReleaseFrame(_In_ PHRX_DEVICE Dev);
LONGLONG HrxQpcTo100ns(_In_ LONGLONG Qpc);

/* scale.c */
#define HRX_SCALE_MAX_W         4096
#define HRX_SCALE_WORK_ULONGS   (HRX_SCALE_MAX_W * 3 + 2)
NTSTATUS HrxScale(_In_ const HRX_FRAME_INFO *F, _In_ ULONG OutFourCC, _In_ ULONG DW, _In_ ULONG DH,
                  _Out_ PUCHAR Dst, _Inout_opt_ PUCHAR Tmp, _Inout_opt_ PUCHAR RgbTmp,
                  _Inout_ PUCHAR RowTmp, _Inout_ ULONG *Work);

/* cache.asm: DC CIVAC over [Va, Va + Length), then DSB SY */
VOID HrxDcacheCleanInvalidate(_In_ PVOID Va, _In_ SIZE_T Length);

/* convert.c */
#define HRX_ROW_TMP_BYTES   (4096 * 3 + 64)
NTSTATUS HrxConvert(_In_ const HRX_FRAME_INFO *F, _In_ ULONG OutFourCC,
                    _Out_ PUCHAR Dst, _Inout_updates_bytes_(HRX_ROW_TMP_BYTES) PUCHAR RowTmp);

/* audio.c */
_IRQL_requires_(PASSIVE_LEVEL)
VOID HrxAudInit(_In_ PHRX_DEVICE Dev);
_IRQL_requires_(PASSIVE_LEVEL)
VOID HrxAudEnable(_In_ PHRX_DEVICE Dev);
_IRQL_requires_(PASSIVE_LEVEL)
VOID HrxAudStart(_In_ PHRX_DEVICE Dev);
_IRQL_requires_(PASSIVE_LEVEL)
VOID HrxAudStop(_In_ PHRX_DEVICE Dev);
LONG HrxAudWant(_In_ PHRX_DEVICE Dev, _In_opt_ PKSPIN Pin, _In_ ULONG Rate);
ULONG HrxAudRead(_In_ PHRX_DEVICE Dev, _In_ LONG Gen, _Inout_ PVOID Out, _In_ ULONG Frames,
                 _In_ ULONG ContainerBits);

/* audpin.c */
extern const KSFILTER_DESCRIPTOR HrxAudFilterDescriptor;
VOID HrxAudSendJackEvent(_In_ PHRX_DEVICE Dev);

/* pin.c */
VOID HrxInitFormats(VOID);
extern const KSFILTER_DESCRIPTOR HrxFilterDescriptor;
