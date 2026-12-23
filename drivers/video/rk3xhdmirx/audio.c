/*
 * audio.c - the sound of the HDMI input
 *
 * The way of a sample (RK3588 TRM part 2 chapter 25, part 1 chapters 12, 22):
 *
 *   TMDS audio packets -> the receiver's audio FIFO -> its I2S output, which
 *   gives bit clock and LRCK, both from clk_hdmirx_aud = 128 fs -> I2S7, a
 *   slave that can only receive -> PL330 DMAC2, request 21 -> a ring in
 *   memory -> hxa_mix (fades, sample rate) -> Fifo -> the KS pin (audpin.c)
 *
 * clk_hdmirx_aud comes from our crystal, the samples from the source's. So
 * the thread here reads the rate from the ACR packets (N, CTS and the TMDS
 * clock), sets the clock's fractional divider, and then trims it by the fill
 * level of the receiver's FIFO.
 *
 * Every 10 ms the thread takes the DMA position first and then looks at the
 * receiver. Only when that look finds nothing wrong are the samples up to the
 * position passed on, less the last 5 ms, which are kept for a fade out. A
 * mute, a lost signal, a new sample rate or an error therefore ends in a
 * fade, and nothing captured around it is ever heard; the client gets silence
 * at its own pace until the sound is good again, then a fade in.
 *
 * The receiver's audio sequence follows mainline Linux
 * drivers/media/platform/synopsys/hdmirx/snps_hdmirx.c (hdmirx_audio_setup,
 * hdmirx_audio_work; Copyright (C) 2025 Collabora, Ltd., Rockchip
 * Electronics, Igor Paunovic, and Ricardo Pardini's audio reset), I2S7's
 * sound/soc/rockchip/rockchip_i2s_tdm.c (Copyright (c) 2021 Rockchip
 * Electronics Co. Ltd., Sugar Zhang, Nicolas Frattaroli), both GPL-2.0.
 *
 * All of it is off unless AudioIn = 1 in Device Parameters.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "hdmirx.h"
#include "hdmirx_regs.h"

/* GUID_PL330DMA_CAPTURE_INTERFACE (drivers/include/pl330dma.h) */
static const GUID g_CaptureInterface =
    { 0x7c1e5a90, 0x3b0d, 0x4e6f, { 0x8a, 0x42, 0x5d, 0x91, 0x0c, 0x6e, 0x27, 0xb3 } };

/* The receiver's audio registers that hdmirx_regs.h does not have (TRM). */
#define AUDIO_SWRESETREQ        BIT(9)          /* GLOBAL_SWRESET_REQUEST */
#define CMU_AUDCLK_FREQ         0x0080
#define AUDIO_PROC_STATUS1      0x0490
#define AUD_MUTE_ST             BIT(8)
#define AUD_FMT_ST_MASK         0x7             /* 0: L-PCM or IEC 61937 samples */
#define AUDIO_PROC_CHSTAT_SP0_L1 0x04a0
#define AUDIO_PROC_CHSTAT_SP0_L2 0x04a4
#define PKTDEC_AUDIF_PB3_0      0x1244

/* CRU, clk-rk3588.c and TRM part 1 chapter 2; hiword write masks */
#define CRU_GPLL_CON(x)         (0x1c0 + (x) * 4)
#define CRU_CLKSEL_CON(x)       (0x300 + (x) * 4)
#define CRU_CLKGATE_CON(x)      (0x800 + (x) * 4)
#define CRU_SOFTRST_CON(x)      (0xa00 + (x) * 4)
/* CON138: [8] 0 = GPLL, [7:0] divider - 1; CON139: m << 16 | n; CON140[0]: fraction */
#define AUD_SRC_MASK            0x1ffu
#define GATE61_AUD              (BIT(12) | BIT(13) | BIT(14))
/* I2S7: gate 60 [0] hclk [1] src [2] frac [3] mclk; reset 60 [0] hclk [3] mclk */
#define GATE60_I2S7             (BIT(0) | BIT(1) | BIT(2) | BIT(3))
#define SRST60_I2S7             (BIT(0) | BIT(3))

/* I2S7, the I2S/TDM block (rockchip_i2s_tdm.h, TRM part 1 chapter 22) */
#define I2S7_BASE               0xFDDF8000u
#define I2S_RXCR                0x0004
#define I2S_CKR                 0x0008
#define I2S_DMACR               0x0010
#define I2S_INTCR               0x0014
#define I2S_INTSR               0x0018
#define I2S_XFER                0x001c
#define I2S_CLR                 0x0020
#define I2S_RXDR                0x0028
#define I2S_VERSION             0x003c
#define RXCR_PATHS              (0xe4u << 17)   /* FIFO n from line n */
#define RXCR_VDW_32             31u             /* 2 channels, I2S, MSB first */
#define CKR_SLAVE               (BIT(27) | 0x00070000u | (63u << 8) | 63u)
#define DMACR_RDE               BIT(24)
#define DMACR_RDL_16            (15u << 16)
#define INTCR_RXOIC             BIT(18)
#define INTCR_RXOIE             BIT(17)
#define INTSR_RXOI              BIT(17)
#define XFER_RXS                BIT(1)
#define CLR_RXC                 BIT(1)

#define AUD_DMA_NAME            L"\\DosDevices\\DMA2"
#define AUD_DMA_REQUEST         21              /* TRM table: DMAC2, I2S7_8ch_rx */
/* 85 ms at 192 kHz, 341 ms at 48 kHz */
#define AUD_RING_BYTES          (128u * 1024)
#define AUD_RING_PERIOD         4096u
#define AUD_FRAME_BYTES         8u
/* what the DMA may not have written yet although its address says so */
#define AUD_RING_GUARD          64u

#define AUD_FIFO_FRAMES         65536u          /* 200 ms at 192 kHz is 38400 */
#define AUD_TICK_100NS          100000LL        /* 10 ms, while a pin runs */
#define AUD_IDLE_100NS          2500000LL       /* 250 ms otherwise */
#define AUD_SETTLE_MS           60              /* the FIFO fills to its pass level */
#define AUD_START_LOOKS         3               /* the same rate this often in a row */
#define AUD_OK_LOOKS            3               /* good looks before the fade in */
#define AUD_JACK_ON_MS          400
#define AUD_JACK_OFF_MS         2000

#define RD(dev, reg)        READ_REGISTER_ULONG((volatile ULONG *)((dev)->Mmio + (reg)))
#define WR(dev, reg, val)   WRITE_REGISTER_ULONG((volatile ULONG *)((dev)->Mmio + (reg)), (val))
#define CRD(dev, reg)       READ_REGISTER_ULONG((volatile ULONG *)((dev)->Cru + (reg)))
#define CWR(dev, reg, val)  WRITE_REGISTER_ULONG((volatile ULONG *)((dev)->Cru + (reg)), (val))
#define IRD(a, reg)         READ_REGISTER_ULONG((volatile ULONG *)((a)->I2s + (reg)))
#define IWR(a, reg, val)    WRITE_REGISTER_ULONG((volatile ULONG *)((a)->I2s + (reg)), (val))

static ULONGLONG
AudNowMs(VOID)
{
    return KeQueryInterruptTime() / 10000;
}

static VOID
AudSleepMs(_In_ ULONG Ms)
{
    LARGE_INTEGER t;

    t.QuadPart = -10000LL * Ms;
    KeDelayExecutionThread(KernelMode, FALSE, &t);
}

/* ---- the DMA channel ------------------------------------------------------- */

static VOID
AudFreeChannel(_Inout_ HRX_AUD *A)
{
    if (A->Channel != NULL) {
        if (!A->Dma.FreeCaptureChannel(A->Dma.InterfaceHeader.Context, A->Channel)) {
            A->RingLost = TRUE;         /* it did not stop: never free its ring */
        }
        A->Channel = NULL;
    }
}

static EVT_WDF_IO_TARGET_QUERY_REMOVE AudDmaQueryRemove;
static EVT_WDF_IO_TARGET_REMOVE_CANCELED AudDmaRemoveCanceled;
static EVT_WDF_IO_TARGET_REMOVE_COMPLETE AudDmaRemoveComplete;

typedef struct _AUD_TARGET_CONTEXT {
    PHRX_DEVICE Dev;
} AUD_TARGET_CONTEXT, *PAUD_TARGET_CONTEXT;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(AUD_TARGET_CONTEXT, AudTargetContext)

/* pl330dma goes (an update, Device Manager): give the channel back first. */
static NTSTATUS
AudDmaQueryRemove(_In_ WDFIOTARGET Target)
{
    HRX_AUD *a = &AudTargetContext(Target)->Dev->Aud;
    LARGE_INTEGER wait;

    KeClearEvent(&a->DmaReleased);
    InterlockedExchange(&a->DmaHold, 1);
    KeSetEvent(&a->Wake, IO_NO_INCREMENT, FALSE);
    wait.QuadPart = -30000000LL;
    if (KeWaitForSingleObject(&a->DmaReleased, Executive, KernelMode, FALSE, &wait) != STATUS_SUCCESS) {
        InterlockedExchange(&a->DmaHold, 0);
        return STATUS_DEVICE_BUSY;
    }
    WdfIoTargetCloseForQueryRemove(Target);
    return STATUS_SUCCESS;
}

static VOID
AudDmaRemoveCanceled(_In_ WDFIOTARGET Target)
{
    InterlockedExchange(&AudTargetContext(Target)->Dev->Aud.DmaHold, 0);
}

static VOID
AudDmaRemoveComplete(_In_ WDFIOTARGET Target)
{
    WdfIoTargetClose(Target);
    InterlockedExchange(&AudTargetContext(Target)->Dev->Aud.DmaHold, 0);
}

static VOID
AudCloseDma(_In_ PHRX_DEVICE Dev)
{
    HRX_AUD *a = &Dev->Aud;

    AudFreeChannel(a);
    a->DmaOk = FALSE;
    if (a->Target != NULL) {
        WdfObjectDelete(a->Target);
        a->Target = NULL;
    }
}

static NTSTATUS
AudOpenDma(_In_ PHRX_DEVICE Dev)
{
    HRX_AUD *a = &Dev->Aud;
    WDF_OBJECT_ATTRIBUTES attributes;
    WDF_IO_TARGET_OPEN_PARAMS params;
    UNICODE_STRING name;
    NTSTATUS status;

    if (Dev->WdfDevice == NULL) {
        return STATUS_DEVICE_NOT_READY;
    }
    AudCloseDma(Dev);
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attributes, AUD_TARGET_CONTEXT);
    attributes.ParentObject = Dev->WdfDevice;
    status = WdfIoTargetCreate(Dev->WdfDevice, &attributes, &a->Target);
    if (!NT_SUCCESS(status)) {
        a->Target = NULL;
        return status;
    }
    AudTargetContext(a->Target)->Dev = Dev;

    RtlInitUnicodeString(&name, AUD_DMA_NAME);
    WDF_IO_TARGET_OPEN_PARAMS_INIT_OPEN_BY_NAME(&params, &name, GENERIC_READ | GENERIC_WRITE);
    params.ShareAccess = FILE_SHARE_READ | FILE_SHARE_WRITE;
    params.EvtIoTargetQueryRemove = AudDmaQueryRemove;
    params.EvtIoTargetRemoveCanceled = AudDmaRemoveCanceled;
    params.EvtIoTargetRemoveComplete = AudDmaRemoveComplete;
    status = WdfIoTargetOpen(a->Target, &params);
    if (NT_SUCCESS(status)) {
        RtlZeroMemory(&a->Dma, sizeof(a->Dma));
        status = WdfIoTargetQueryForInterface(a->Target, &g_CaptureInterface, (PINTERFACE)&a->Dma,
                                              sizeof(a->Dma), 1, NULL);
    }
    if (NT_SUCCESS(status)) {
        a->Channel = a->Dma.GetCaptureChannel(a->Dma.InterfaceHeader.Context, AUD_DMA_REQUEST);
        if (a->Channel == NULL) {
            status = STATUS_INSUFFICIENT_RESOURCES;
        }
    }
    if (!NT_SUCCESS(status)) {
        AudCloseDma(Dev);
        return status;
    }
    a->DmaOk = TRUE;
    return STATUS_SUCCESS;
}

/* Offset in the ring up to which the samples are in memory. */
static ULONG
AudRingPos(_In_ HRX_AUD *A)
{
    UINT32 dst = A->RingPa.LowPart, state = 0, fault = 0;

    A->Dma.GetCapturePosition(A->Dma.InterfaceHeader.Context, A->Channel, &dst, &state, &fault);
    if (fault != 0) {
        A->LastFault = fault;
    }
    dst -= A->RingPa.LowPart;
    if (dst > AUD_RING_BYTES) {
        return A->LastPos;
    }
    dst = (dst + AUD_RING_BYTES - AUD_RING_GUARD) % AUD_RING_BYTES;
    return dst & ~31u;
}

/* ---- I2S7 -------------------------------------------------------------------- */

static VOID
AudI2sPrepare(_In_ PHRX_DEVICE Dev)
{
    /*
     * Gates open, resets released. Its mclk stays what it is, 12 MHz from the
     * crystal after a reset and under Linux too: the block is a slave and
     * takes bit clock and LRCK from the receiver.
     */
    CWR(Dev, CRU_CLKGATE_CON(60), GATE60_I2S7 << 16);
    CWR(Dev, CRU_SOFTRST_CON(60), SRST60_I2S7 << 16);
    KeStallExecutionProcessor(20);
}

/*
 * Stop receiving and clear the FIFO. The clear needs the receiver's bit
 * clock; without one it stays pending. The block must not be reset then
 * (rockchip_snd_xfer_clear: that can stop it until the next reboot), so it is
 * left pending and AudI2sStart waits for it.
 */
static VOID
AudI2sStop(_In_ HRX_AUD *A)
{
    ULONG i;

    IWR(A, I2S_DMACR, DMACR_RDL_16);
    IWR(A, I2S_XFER, 0);
    KeStallExecutionProcessor(150);
    IWR(A, I2S_CLR, CLR_RXC);
    for (i = 0; i < 10 && (IRD(A, I2S_CLR) & CLR_RXC) != 0; i++) {
        KeStallExecutionProcessor(15);
    }
}

static NTSTATUS
AudI2sStart(_In_ HRX_AUD *A)
{
    ULONGLONG until = AudNowMs() + 100;
    NTSTATUS status;

    while ((IRD(A, I2S_CLR) & CLR_RXC) != 0) {
        if (AudNowMs() > until) {
            return STATUS_IO_TIMEOUT;           /* no bit clock */
        }
        AudSleepMs(1);
    }
    IWR(A, I2S_XFER, 0);
    IWR(A, I2S_CKR, CKR_SLAVE);
    IWR(A, I2S_RXCR, RXCR_PATHS | RXCR_VDW_32);
    IWR(A, I2S_DMACR, DMACR_RDL_16);
    IWR(A, I2S_INTCR, INTCR_RXOIC | (31u << 20));
    /* only for its status bit: the interrupt itself (GSIV 219) is not connected */
    IWR(A, I2S_INTCR, INTCR_RXOIE | (31u << 20));

    status = A->Dma.StartCapture(A->Dma.InterfaceHeader.Context, A->Channel, I2S7_BASE + I2S_RXDR,
                                 A->RingPa.LowPart, AUD_RING_BYTES, AUD_RING_PERIOD);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    IWR(A, I2S_DMACR, DMACR_RDL_16 | DMACR_RDE);
    IWR(A, I2S_XFER, XFER_RXS);
    return STATUS_SUCCESS;
}

/* ---- the receiver's audio part ------------------------------------------------- */

static VOID
AudSetClock(_In_ PHRX_DEVICE Dev, _In_ ULONG Fs, _In_ LONG Ppm)
{
    ULONG frac = hxa_frac(hxa_audclk_mhz(Fs, Ppm), Dev->Aud.GpllHz);

    if (frac != 0) {
        CWR(Dev, CRU_CLKSEL_CON(139), frac);
    }
}

static VOID
AudFifoInit(_In_ PHRX_DEVICE Dev)
{
    WR(Dev, AUDIO_FIFO_CONTROL, AFIFO_INIT_P);
    KeStallExecutionProcessor(200);
    WR(Dev, AUDIO_FIFO_CONTROL, 0);
}

static VOID
AudReceiverStart(_In_ PHRX_DEVICE Dev, _In_ ULONG Fs)
{
    /* TRM 25.6.1.7: from GPLL, undivided, through the fraction */
    AudSetClock(Dev, Fs, 0);
    CWR(Dev, CRU_CLKSEL_CON(138), AUD_SRC_MASK << 16);
    CWR(Dev, CRU_CLKSEL_CON(140), (BIT(0) << 16) | BIT(0));
    CWR(Dev, CRU_CLKGATE_CON(61), GATE61_AUD << 16);
    KeStallExecutionProcessor(20);

    AudFifoInit(Dev);
    WR(Dev, AUDIO_FIFO_THR_PASS, HXA_FIFO_TARGET / 4);
    WR(Dev, AUDIO_FIFO_THR, AFIFO_THR_LOW_QST(0x20) | AFIFO_THR_HIGH_QST(0x160));
    WR(Dev, AUDIO_FIFO_MUTE_THR, AFIFO_THR_MUTE_LOW_QST(0x8) | AFIFO_THR_MUTE_HIGH_QST(0x178));
    WR(Dev, AUDIO_PROC_CONFIG0, RD(Dev, AUDIO_PROC_CONFIG0) | I2S_EN);
    WR(Dev, GLOBAL_SWENABLE, RD(Dev, GLOBAL_SWENABLE) | AUDIO_ENABLE);
    /* without this there is no bit clock after a source was plugged in */
    WR(Dev, GLOBAL_SWRESET_REQUEST, AUDIO_SWRESETREQ);
}

static VOID
AudHwStop(_In_ PHRX_DEVICE Dev, _In_ BOOLEAN Final)
{
    HRX_AUD *a = &Dev->Aud;

    if (a->HwOn) {
        a->HwOn = FALSE;
        AudI2sStop(a);
        (VOID)a->Dma.StopCapture(a->Dma.InterfaceHeader.Context, a->Channel);
    }
    if (Final && a->ReceiverOn) {
        a->ReceiverOn = FALSE;
        WR(Dev, AUDIO_PROC_CONFIG0, RD(Dev, AUDIO_PROC_CONFIG0) & ~I2S_EN);
        WR(Dev, GLOBAL_SWENABLE, RD(Dev, GLOBAL_SWENABLE) & ~AUDIO_ENABLE);
    }
    a->StableLooks = 0;
}

static NTSTATUS
AudHwStart(_In_ PHRX_DEVICE Dev, _In_ ULONG Fs)
{
    HRX_AUD *a = &Dev->Aud;
    ULONGLONG now;
    NTSTATUS status;

    a->Starts++;
    a->LockSeq = Dev->Rx.LockSeq;
    AudReceiverStart(Dev, Fs);
    a->ReceiverOn = TRUE;
    status = AudI2sStart(a);
    a->LastStart = status;
    now = AudNowMs();
    if (!NT_SUCCESS(status)) {
        a->StartFails++;
        a->RetryAfter = now + 500;
        return status;
    }
    a->HwOn = TRUE;
    a->Fs = Fs;
    a->LastPos = 0;
    a->LastPos = AudRingPos(a);
    a->ReadPos = a->LastPos;
    a->OkLooks = 0;
    a->StallLooks = 0;
    a->MismatchLooks = 0;
    a->SettleUntil = now + AUD_SETTLE_MS;
    a->NextServo = now + 200;
    a->LastQpc = KeQueryPerformanceCounter(NULL).QuadPart;
    hxa_servo_init(&a->Servo);
    return STATUS_SUCCESS;
}

/* ---- one look ------------------------------------------------------------------- */

static VOID
AudLookSource(_In_ PHRX_DEVICE Dev, _Out_ hxa_look *L)
{
    HRX_AUD *a = &Dev->Aud;
    hxa_u32 cts, n;

    RtlZeroMemory(L, sizeof(*L));
    L->Locked = Dev->Rx.Plugged && Dev->Rx.Locked && !Dev->Rx.Dvi;
    if (!L->Locked) {
        a->AcrMissing = HXA_ACR_MISS_MAX;
        a->LastFs = 0;
        a->RawFs = 0;
        L->AcrMissing = (int)a->AcrMissing;
        return;
    }
    /* ACR packets come about once a millisecond while the source sends sound */
    if (RD(Dev, PKT_2_INT_STATUS) & PKTDEC_ACR_RCV_IRQ) {
        WR(Dev, PKT_2_INT_CLEAR, PKTDEC_ACR_RCV_CLEAR);
        a->AcrMissing = 0;
    } else if (a->AcrMissing < HXA_ACR_MISS_MAX) {
        a->AcrMissing++;
    }
    L->AcrMissing = (int)a->AcrMissing;
    hxa_acr(RD(Dev, PKTDEC_ACR_PB3_0), RD(Dev, PKTDEC_ACR_PB7_4), &cts, &n);
    a->RawFs = hxa_fs_measured(RD(Dev, CMU_TMDSQPCLK_FREQ), cts, n);
    L->FsNow = hxa_fs_nearest(a->RawFs);
    if (L->FsNow != 0 && L->FsNow == a->LastFs) {
        a->StableLooks++;
    } else {
        a->StableLooks = 0;
    }
    a->LastFs = L->FsNow;
}

static VOID
AudLookReceiver(_In_ PHRX_DEVICE Dev, _Inout_ hxa_look *L)
{
    HRX_AUD *a = &Dev->Aud;
    hxa_chstat cs;

    a->LastFifo = RD(Dev, AUDIO_FIFO_STATUS2);
    a->LastProc = RD(Dev, AUDIO_PROC_STATUS1);
    hxa_channel_status(RD(Dev, AUDIO_PROC_CHSTAT_SP0_L1), RD(Dev, AUDIO_PROC_CHSTAT_SP0_L2), &cs);

    if (Dev->Rx.LockSeq != a->LockSeq) {
        L->Locked = 0;          /* locked anew since the start */
    }
    /*
     * The receiver's thread looks at the lock four times a second. Look here
     * too: what a pulled cable garbles is still in the FIFO, some ms behind.
     */
    if ((RD(Dev, MAINUNIT_STATUS) & TMDSVALID_STABLE_ST) == 0 ||
        (RD(Dev, CMU_STATUS) & TMDSQPCLK_LOCKED_ST) == 0) {
        L->Locked = 0;
    }
    L->FsSet = a->Fs;
    a->MismatchLooks = L->FsNow == a->Fs ? 0 : a->MismatchLooks + 1;
    L->FsMismatch = (int)a->MismatchLooks;
    L->FifoError = (a->LastFifo & (AFIFO_UNDERFLOW_ST | AFIFO_OVERFLOW_ST)) != 0;
    L->RxOverrun = (IRD(a, I2S_INTSR) & INTSR_RXOI) != 0;
    L->DmaStall = (int)a->StallLooks;
    L->Mute = !a->IgnoreMute && (a->LastProc & AUD_MUTE_ST) != 0;
    L->NonPcm = cs.NonPcm || (a->LastProc & AUD_FMT_ST_MASK) != 0;
}

/* ---- the samples ------------------------------------------------------------------ */

/* Good samples from ReadPos up to To. HDMI has 24 bits at most, at the top. */
static VOID
AudTake(_In_ HRX_AUD *A, _In_ ULONG To)
{
    ULONG left = hxa_ring_advance(A->ReadPos, To, AUD_RING_BYTES) / AUD_FRAME_BYTES;

    while (left != 0) {
        const volatile ULONG *src = (const volatile ULONG *)((PUCHAR)A->Ring + A->ReadPos);
        ULONG n = (AUD_RING_BYTES - A->ReadPos) / AUD_FRAME_BYTES, i;

        n = min(n, min(left, HRX_AUD_STAGING));
        for (i = 0; i < n * 2; i++) {
            A->Staging[i] = (hxa_s32)(src[i] & 0xffffff00u);
        }
        hxa_mix_push(&A->Mix, A->Staging, n);
        A->Frames += n;
        A->ReadPos = (A->ReadPos + n * AUD_FRAME_BYTES) % AUD_RING_BYTES;
        left -= n;
    }
}

static VOID
AudSilenceBegin(_In_ HRX_AUD *A)
{
    A->SilenceQpc = KeQueryPerformanceCounter(NULL).QuadPart;
    A->SilenceDone = 0;
}

/* Silence at the client's rate, by the performance counter. */
static VOID
AudSilence(_In_ HRX_AUD *A)
{
    LARGE_INTEGER freq, now = KeQueryPerformanceCounter(&freq);
    ULONGLONG t = (ULONGLONG)(now.QuadPart - A->SilenceQpc);
    ULONGLONG f = (ULONGLONG)freq.QuadPart;
    ULONGLONG due = t / f * A->CurRate + t % f * A->CurRate / f;
    ULONGLONG n = due - A->SilenceDone;

    A->SilenceDone = due;
    if (n > A->CurRate / 10) {
        n = A->CurRate / 10;        /* this thread was held up: no burst */
    }
    hxa_mix_silence(&A->Mix, (hxa_u32)n);
}

static VOID
AudEndSound(_In_ HRX_AUD *A)
{
    if (A->Mix.Running) {
        hxa_mix_end(&A->Mix);
        AudSilenceBegin(A);
    }
    A->OkLooks = 0;
}

static VOID
AudRun(_In_ PHRX_DEVICE Dev, _Out_ hxa_look *L, _In_ ULONGLONG Now)
{
    HRX_AUD *a = &Dev->Aud;
    LARGE_INTEGER freq, qpc;
    ULONGLONG elapsedUs;
    ULONG pos, moved;
    hxa_verdict v;

    qpc = KeQueryPerformanceCounter(&freq);
    elapsedUs = (ULONGLONG)(qpc.QuadPart - a->LastQpc) * 1000000 / (ULONGLONG)freq.QuadPart;
    a->LastQpc = qpc.QuadPart;

    /* first the position, then the look that vouches for everything before it */
    pos = AudRingPos(a);
    moved = hxa_ring_advance(a->LastPos, pos, AUD_RING_BYTES);
    a->LastPos = pos;
    a->StallLooks = (moved == 0 && Now >= a->SettleUntil) ? a->StallLooks + 1 : 0;
    AudLookSource(Dev, L);
    AudLookReceiver(Dev, L);

    v = hxa_judge(L);
    if (v == HXA_RESTART && Now < a->SettleUntil && L->FsMismatch < HXA_MISMATCH_MAX) {
        v = HXA_MUTED;              /* the FIFO is empty at first */
    }
    if (elapsedUs * a->Fs / 1000000 > AUD_RING_BYTES / AUD_FRAME_BYTES * 3 / 4) {
        a->Late++;                  /* the ring may have gone round unseen */
        v = HXA_RESTART;
    }
    a->LastVerdict = (ULONG)v;

    if (v == HXA_LOST || v == HXA_RESTART) {
        AudEndSound(a);
        if (v == HXA_RESTART) {
            a->Restarts++;
            a->FifoErrors += L->FifoError != 0;
            a->Overruns += L->RxOverrun != 0;
            a->Stalls += L->DmaStall >= HXA_STALL_MAX;
        }
        /* soon after a good stretch, slower when it keeps failing */
        a->RetryAfter = Now + ((a->OkSince != 0 && Now - a->OkSince > 2000) ? 30 : 500);
        a->OkSince = 0;
        AudHwStop(Dev, FALSE);
        return;
    }

    if (Now >= a->SettleUntil && Now >= a->NextServo) {
        hxa_s32 fill = (hxa_s32)(a->LastFifo & 0xffff);
        LONG before = a->Servo.Ppm;

        a->NextServo = Now + hxa_servo_step(&a->Servo, fill);
        if (a->Servo.Ppm != before) {
            AudSetClock(Dev, a->Fs, a->Servo.Ppm);
        }
        a->MinFill = min(a->MinFill, (ULONG)fill);
        a->MaxFill = max(a->MaxFill, (ULONG)fill);
    }

    if (v == HXA_MUTED || Now < a->SettleUntil) {
        if (a->Mix.Running) {
            a->Mutes++;
        }
        AudEndSound(a);
        a->ReadPos = pos;
        return;
    }
    if (!a->Mix.Running) {
        a->ReadPos = pos;
        if (++a->OkLooks < AUD_OK_LOOKS) {
            return;
        }
        if (a->OkSince == 0) {
            a->OkSince = Now;
        }
        hxa_mix_begin(&a->Mix, a->Fs);
        return;
    }
    AudTake(a, pos);
}

/* ---- the jack ---------------------------------------------------------------------- */

/*
 * On when the source has sent sound for AUD_JACK_ON_MS. Off at once when the
 * source's 5 V goes, otherwise only after AUD_JACK_OFF_MS: a source that
 * changes its picture mode or sample rate has not been unplugged.
 */
static VOID
AudJack(_In_ PHRX_DEVICE Dev, _In_ const hxa_look *L, _In_ ULONGLONG Now)
{
    HRX_AUD *a = &Dev->Aud;
    LONG jack = a->Jack;

    if (L->Locked && L->AcrMissing == 0 && L->FsNow != 0) {
        if (a->SoundSince == 0) {
            a->SoundSince = Now;
        }
        a->SoundLast = Now;
        if (Now - a->SoundSince >= AUD_JACK_ON_MS) {
            jack = 1;
        }
    } else {
        a->SoundSince = 0;
        if (!Dev->Rx.Plugged || Now - a->SoundLast >= AUD_JACK_OFF_MS) {
            jack = 0;
        }
    }
    if (jack != a->Jack) {
        InterlockedExchange(&a->Jack, jack);
        a->JackChanges++;
        a->NextReport = 0;
        HRX_LOG("audio: %s", jack ? "source with sound" : "no sound");
        HrxAudSendJackEvent(Dev);
    }
}

/* ---- Device Parameters ---------------------------------------------------------------- */

static VOID
AudReport(_In_ PHRX_DEVICE Dev)
{
    HRX_AUD *a = &Dev->Aud;

    HrxWriteDiagDword(Dev, L"AudJack", (ULONG)a->Jack);
    HrxWriteDiagDword(Dev, L"AudJackChanges", a->JackChanges);
    HrxWriteDiagDword(Dev, L"AudDma", (ULONG)a->DmaStatus);
    HrxWriteDiagDword(Dev, L"AudSourceRate", a->LastFs);
    HrxWriteDiagDword(Dev, L"AudSourceRateRaw", a->RawFs);
    HrxWriteDiagDword(Dev, L"AudClientRate", a->CurRate);
    if (Dev->Rx.Locked) {
        HrxWriteDiagDword(Dev, L"AudAcrPb3_0", RD(Dev, PKTDEC_ACR_PB3_0));
        HrxWriteDiagDword(Dev, L"AudAcrPb7_4", RD(Dev, PKTDEC_ACR_PB7_4));
        HrxWriteDiagDword(Dev, L"AudInfoFrame", RD(Dev, PKTDEC_AUDIF_PB3_0));
    }
    if (a->Starts == 0) {
        return;
    }
    HrxWriteDiagDword(Dev, L"AudRunning", a->HwOn + (a->Mix.Running ? 2u : 0u));
    HrxWriteDiagDword(Dev, L"AudVerdict", a->LastVerdict);
    HrxWriteDiagDword(Dev, L"AudStarts", a->Starts);
    HrxWriteDiagDword(Dev, L"AudStartFails", a->StartFails);
    HrxWriteDiagDword(Dev, L"AudLastStart", (ULONG)a->LastStart);
    HrxWriteDiagDword(Dev, L"AudRestarts", a->Restarts);
    HrxWriteDiagDword(Dev, L"AudMutes", a->Mutes);
    HrxWriteDiagDword(Dev, L"AudFifoErrors", a->FifoErrors);
    HrxWriteDiagDword(Dev, L"AudOverruns", a->Overruns);
    HrxWriteDiagDword(Dev, L"AudStalls", a->Stalls);
    HrxWriteDiagDword(Dev, L"AudLate", a->Late);
    HrxWriteDiagDword(Dev, L"AudDropped", a->Fifo.Dropped);
    HrxWriteDiagDword(Dev, L"AudFrames", (ULONG)a->Frames);
    HrxWriteDiagDword(Dev, L"AudPpm", (ULONG)a->Servo.Ppm);
    HrxWriteDiagDword(Dev, L"AudFifo", a->LastFifo);
    HrxWriteDiagDword(Dev, L"AudFifoMin", a->MinFill);
    HrxWriteDiagDword(Dev, L"AudFifoMax", a->MaxFill);
    HrxWriteDiagDword(Dev, L"AudProcStatus", a->LastProc);
    HrxWriteDiagDword(Dev, L"AudChStatus0", RD(Dev, AUDIO_PROC_CHSTAT_SP0_L1));
    HrxWriteDiagDword(Dev, L"AudChStatus1", RD(Dev, AUDIO_PROC_CHSTAT_SP0_L2));
    HrxWriteDiagDword(Dev, L"AudClockKhz", RD(Dev, CMU_AUDCLK_FREQ) & 0xfffff);
    HrxWriteDiagDword(Dev, L"AudClockFrac", CRD(Dev, CRU_CLKSEL_CON(139)));
    HrxWriteDiagDword(Dev, L"AudDmaFault", a->LastFault);
}

/* ---- the thread --------------------------------------------------------------------------- */

static EXT_CALLBACK AudTimer;

static VOID
AudTimer(_In_ PEX_TIMER Timer, _In_opt_ PVOID Context)
{
    UNREFERENCED_PARAMETER(Timer);
    if (Context != NULL) {
        KeSetEvent(&((HRX_AUD *)Context)->Wake, IO_NO_INCREMENT, FALSE);
    }
}

/* The pin started, stopped or came back with another format. */
static VOID
AudSession(_In_ PHRX_DEVICE Dev, _In_ LONG Gen, _In_ ULONG Rate)
{
    HRX_AUD *a = &Dev->Aud;

    KIRQL irql;

    AudHwStop(Dev, TRUE);
    KeAcquireSpinLock(&a->FifoLock, &irql);
    a->FifoGen = 0;
    KeReleaseSpinLock(&a->FifoLock, irql);
    a->CurGen = Gen;
    a->CurRate = Rate;
    a->OkSince = 0;
    a->RetryAfter = 0;
    a->NextReport = 0;
    hxa_fifo_init(&a->Fifo, (hxa_s32 *)a->FifoBuf, AUD_FIFO_FRAMES, Rate / 5);
    hxa_mix_init(&a->Mix, &a->Fifo, Rate);
    if (Rate != 0) {
        a->MinFill = 0xffff;
        a->MaxFill = 0;
        AudSilenceBegin(a);
        KeAcquireSpinLock(&a->FifoLock, &irql);
        a->FifoGen = Gen;
        KeReleaseSpinLock(&a->FifoLock, irql);
        if (!a->TimerSet) {
            (VOID)ExSetTimer(a->Timer, -AUD_TICK_100NS, AUD_TICK_100NS, NULL);
            a->TimerSet = TRUE;
        }
    } else if (a->TimerSet) {
        (VOID)ExCancelTimer(a->Timer, NULL);
        a->TimerSet = FALSE;
    }
}

static VOID
AudTick(_In_ PHRX_DEVICE Dev)
{
    HRX_AUD *a = &Dev->Aud;
    ULONGLONG now = AudNowMs();
    hxa_look look;
    ULONG rate;
    LONG gen;
    KIRQL irql;

    KeAcquireSpinLock(&Dev->Lock, &irql);
    gen = a->WantGen;
    rate = a->WantRate;
    KeReleaseSpinLock(&Dev->Lock, irql);
    if (gen != a->CurGen) {
        AudSession(Dev, gen, rate);
    }

    if (InterlockedCompareExchange(&a->DmaHold, 0, 0) != 0) {
        AudEndSound(a);
        AudHwStop(Dev, TRUE);
        AudFreeChannel(a);
        a->DmaOk = FALSE;
        a->DmaStatus = STATUS_DEVICE_REMOVED;
        a->NextDmaTry = now + 2000;
        KeSetEvent(&a->DmaReleased, IO_NO_INCREMENT, FALSE);
    } else if (!a->DmaOk && now >= a->NextDmaTry) {
        a->NextDmaTry = now + 2000;     /* pl330dma may start after this driver */
        a->DmaStatus = AudOpenDma(Dev);
    }

    if (a->HwOn) {
        AudRun(Dev, &look, now);
    } else {
        AudLookSource(Dev, &look);
        if (rate != 0 && a->DmaOk && look.Locked && look.AcrMissing == 0 &&
            a->StableLooks >= AUD_START_LOOKS && now >= a->RetryAfter) {
            (VOID)AudHwStart(Dev, look.FsNow);
        }
    }
    if (rate != 0 && !a->Mix.Running) {
        AudSilence(a);
    }
    AudJack(Dev, &look, now);

    if (rate != 0) {
        KeAcquireSpinLock(&Dev->Lock, &irql);
        if (a->ActivePin != NULL) {
            KsPinAttemptProcessing(a->ActivePin, TRUE);
        }
        KeReleaseSpinLock(&Dev->Lock, irql);
    }
    if (now >= a->NextReport) {
        a->NextReport = now + 2000;
        AudReport(Dev);
    }
}

static KSTART_ROUTINE AudThread;

static VOID
AudThread(_In_ PVOID Context)
{
    PHRX_DEVICE dev = (PHRX_DEVICE)Context;
    HRX_AUD *a = &dev->Aud;
    LARGE_INTEGER idle;

    KeSetPriorityThread(KeGetCurrentThread(), LOW_REALTIME_PRIORITY);
    idle.QuadPart = -AUD_IDLE_100NS;
    while (!a->Stop) {
        AudTick(dev);
        (VOID)KeWaitForSingleObject(&a->Wake, Executive, KernelMode, FALSE, &idle);
    }
    AudSession(dev, 0, 0);
    AudCloseDma(dev);
    KeSetEvent(&a->Exited, IO_NO_INCREMENT, FALSE);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* ---- called from the other files --------------------------------------------------------------- */

/* The pin runs at Rate, or (Pin NULL) no longer. Returns the session's number. */
LONG
HrxAudWant(_In_ PHRX_DEVICE Dev, _In_opt_ PKSPIN Pin, _In_ ULONG Rate)
{
    HRX_AUD *a = &Dev->Aud;
    KIRQL irql;
    LONG gen;

    KeAcquireSpinLock(&Dev->Lock, &irql);
    if (Pin != NULL || a->ActivePin != NULL) {
        a->ActivePin = Pin;
        a->WantRate = Pin != NULL ? Rate : 0;
        a->WantGen = a->WantGen == MAXLONG ? 1 : a->WantGen + 1;
    }
    gen = a->WantGen;
    KeReleaseSpinLock(&Dev->Lock, irql);
    KeSetEvent(&a->Wake, IO_NO_INCREMENT, FALSE);
    return gen;
}

/* Up to Frames for the pin of session Gen; how many there were. */
ULONG
HrxAudRead(_In_ PHRX_DEVICE Dev, _In_ LONG Gen, _Inout_ PVOID Out, _In_ ULONG Frames,
           _In_ ULONG ContainerBits)
{
    HRX_AUD *a = &Dev->Aud;
    ULONG n = 0;
    KIRQL irql;

    KeAcquireSpinLock(&a->FifoLock, &irql);
    if (a->FifoGen == Gen && Gen != 0) {
        n = hxa_fifo_read(&a->Fifo, Out, Frames, ContainerBits);
    }
    KeReleaseSpinLock(&a->FifoLock, irql);
    return n;
}

/* From the KS Add dispatch. */
_IRQL_requires_(PASSIVE_LEVEL)
VOID
HrxAudInit(_In_ PHRX_DEVICE Dev)
{
    HRX_AUD *a = &Dev->Aud;

    KeInitializeEvent(&a->Wake, SynchronizationEvent, FALSE);
    KeInitializeEvent(&a->Exited, NotificationEvent, FALSE);
    KeInitializeEvent(&a->DmaReleased, NotificationEvent, FALSE);
    KeInitializeSpinLock(&a->FifoLock);
    ExInitializeFastMutex(&a->FilterLock);
    InitializeListHead(&a->Filters);
}

/*
 * From the KS Start dispatch, before the receiver's thread writes the EDID:
 * the endpoint's filter, if the sound is turned on. KS holds the device mutex
 * there, which KsCreateFilterFactory needs, and enables the filter's device
 * interfaces when the start succeeds.
 */
_IRQL_requires_(PASSIVE_LEVEL)
VOID
HrxAudEnable(_In_ PHRX_DEVICE Dev)
{
    HRX_AUD *a = &Dev->Aud;
    NTSTATUS status;
    ULONG v;

    if (a->Factory != NULL) {
        return;                         /* started again */
    }
    if (!HrxReadParamDword(Dev, L"AudioIn", &v) || v != 1) {
        return;
    }
    a->IgnoreMute = (BOOLEAN)(HrxReadParamDword(Dev, L"AudioIgnoreMute", &v) && v == 1);
    hxa_init_table();
    status = KsCreateFilterFactory(Dev->KsDevice->FunctionalDeviceObject, &HrxAudFilterDescriptor,
                                   NULL, NULL, 0, NULL, NULL, &a->Factory);
    HrxWriteDiagDword(Dev, L"AudFactory", (ULONG)status);
    if (!NT_SUCCESS(status)) {
        a->Factory = NULL;
        HRX_LOG("audio: filter factory failed 0x%08x", status);
        return;
    }
    a->Enabled = TRUE;
}

_IRQL_requires_(PASSIVE_LEVEL)
VOID
HrxAudStart(_In_ PHRX_DEVICE Dev)
{
    HRX_AUD *a = &Dev->Aud;
    PHYSICAL_ADDRESS lo, hi, none, i2s;
    NTSTATUS status;
    HANDLE h;

    if (!a->Enabled || a->Thread != NULL || Dev->Cru == NULL) {
        return;
    }
    a->GpllHz = hxa_pll_hz(CRD(Dev, CRU_GPLL_CON(0)), CRD(Dev, CRU_GPLL_CON(1)), CRD(Dev, CRU_GPLL_CON(2)));
    HrxWriteDiagDword(Dev, L"AudGpllHz", a->GpllHz);

    lo.QuadPart = 0;
    hi.QuadPart = 0xFFFFFFFFLL;         /* the PL330 takes 32-bit addresses */
    none.QuadPart = 0;
    i2s.QuadPart = I2S7_BASE;
    a->I2s = (volatile UCHAR *)MmMapIoSpaceEx(i2s, HRX_MAP_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    a->Ring = MmAllocateContiguousMemorySpecifyCache(AUD_RING_BYTES, lo, hi, none, MmWriteCombined);
    a->FifoBuf = ExAllocatePool2(POOL_FLAG_NON_PAGED, AUD_FIFO_FRAMES * AUD_FRAME_BYTES, HRX_POOL_TAG);
    a->Timer = ExAllocateTimer(AudTimer, a, EX_TIMER_HIGH_RESOLUTION);
    if (a->GpllHz == 0 || a->I2s == NULL || a->Ring == NULL || a->FifoBuf == NULL || a->Timer == NULL) {
        HrxWriteDiagDword(Dev, L"AudStartStatus", (ULONG)STATUS_INSUFFICIENT_RESOURCES);
        HrxAudStop(Dev);
        return;
    }
    a->RingPa = MmGetPhysicalAddress(a->Ring);

    AudI2sPrepare(Dev);
    HrxWriteDiagDword(Dev, L"AudI2sVersion", IRD(a, I2S_VERSION));
    HrxWriteDiagDword(Dev, L"AudI2sMclkSel", CRD(Dev, CRU_CLKSEL_CON(131)));

    a->Stop = FALSE;
    KeClearEvent(&a->Exited);
    a->CurGen = -1;
    a->DmaHold = 0;
    a->NextDmaTry = 0;
    a->SoundLast = 0;
    status = PsCreateSystemThread(&h, THREAD_ALL_ACCESS, NULL, NULL, NULL, AudThread, Dev);
    if (NT_SUCCESS(status)) {
        status = ObReferenceObjectByHandle(h, THREAD_ALL_ACCESS, *PsThreadType, KernelMode,
                                           (PVOID *)&a->Thread, NULL);
        if (!NT_SUCCESS(status)) {
            a->Thread = NULL;
            a->Stop = TRUE;
            KeSetEvent(&a->Wake, IO_NO_INCREMENT, FALSE);
            (VOID)KeWaitForSingleObject(&a->Exited, Executive, KernelMode, FALSE, NULL);
        }
        ZwClose(h);
    }
    HrxWriteDiagDword(Dev, L"AudStartStatus", (ULONG)status);
    if (!NT_SUCCESS(status)) {
        HrxAudStop(Dev);
    }
}

_IRQL_requires_(PASSIVE_LEVEL)
VOID
HrxAudStop(_In_ PHRX_DEVICE Dev)
{
    HRX_AUD *a = &Dev->Aud;

    if (a->Thread != NULL) {
        a->Stop = TRUE;
        KeSetEvent(&a->Wake, IO_NO_INCREMENT, FALSE);
        (VOID)KeWaitForSingleObject(a->Thread, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(a->Thread);
        a->Thread = NULL;
    }
    if (a->Timer != NULL) {
        (VOID)ExDeleteTimer(a->Timer, TRUE, TRUE, NULL);
        a->Timer = NULL;
        a->TimerSet = FALSE;
    }
    if (a->Ring != NULL && a->RingLost) {
        a->Ring = NULL;
        a->RingLost = FALSE;
    }
    if (a->Ring != NULL) {
        MmFreeContiguousMemorySpecifyCache(a->Ring, AUD_RING_BYTES, MmWriteCombined);
        a->Ring = NULL;
    }
    if (a->FifoBuf != NULL) {
        PVOID buf = a->FifoBuf;

        a->FifoBuf = NULL;
        ExFreePoolWithTag(buf, HRX_POOL_TAG);
    }
    if (a->I2s != NULL) {
        MmUnmapIoSpace((PVOID)a->I2s, HRX_MAP_SIZE);
        a->I2s = NULL;
    }
}
