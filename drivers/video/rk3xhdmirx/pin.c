/*
 * pin.c - the KS filter and its video capture pin
 *
 * One filter (KSCATEGORY_VIDEO_CAMERA, KSCATEGORY_CAPTURE, KSCATEGORY_VIDEO)
 * with one capture pin. The pin offers YUY2 and NV12 at 1920x1080 and
 * 1280x720, 60 frames per second, and is pin-centric: a high resolution
 * timer ticks once per frame and asks KS to process; the process callback
 * fills the next buffer.
 *
 * Stage 0 has no capture path yet, so every frame is a "no signal" pattern:
 * colour bars with a white band that moves down one step per frame, which
 * shows the KS side (Camera app, OBS through ksproxy) working on its own.
 *
 * Written from the Microsoft AVStream documentation (KSFILTER_DESCRIPTOR,
 * KSPIN_DESCRIPTOR_EX, pin-centric processing, data intersection); no code
 * from the Windows-driver-samples AVStream samples.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "hdmirx.h"

#define HRX_FPS                 60
#define HRX_FRAME_100NS         (10000000LL / HRX_FPS)
#define HRX_MAX_PENDING_TICKS   2

#define HRX_FOURCC(a, b, c, d) \
    ((ULONG)(UCHAR)(a) | ((ULONG)(UCHAR)(b) << 8) | ((ULONG)(UCHAR)(c) << 16) | ((ULONG)(UCHAR)(d) << 24))
#define HRX_FCC_YUY2            HRX_FOURCC('Y', 'U', 'Y', '2')
#define HRX_FCC_NV12            HRX_FOURCC('N', 'V', '1', '2')

/* ---- GUIDs (values from the WDK's STATIC_ macros) ----------------------- */

static const GUID g_TypeVideo       = { STATIC_KSDATAFORMAT_TYPE_VIDEO };
static const GUID g_SpecVideoInfo   = { STATIC_KSDATAFORMAT_SPECIFIER_VIDEOINFO };
static const GUID g_PinNameCapture  = { STATIC_PINNAME_VIDEO_CAPTURE };
static const GUID g_RefFilter       = { STATIC_KSNAME_Filter };

static const GUID g_FilterCategories[] = {
    { STATIC_KSCATEGORY_VIDEO_CAMERA },
    { STATIC_KSCATEGORY_CAPTURE },
    { STATIC_KSCATEGORY_VIDEO },
};

/* MEDIASUBTYPE_<fourcc>: the FOURCC in Data1, then the fixed tail. */
static VOID
HrxFourccGuid(_Out_ GUID *Guid, _In_ ULONG FourCC)
{
    static const UCHAR tail[8] = { 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 };

    Guid->Data1 = FourCC;
    Guid->Data2 = 0x0000;
    Guid->Data3 = 0x0010;
    RtlCopyMemory(Guid->Data4, tail, sizeof(tail));
}

/* ---- Formats -------------------------------------------------------------- */

typedef struct _HRX_FORMAT_DEF {
    ULONG   FourCC;
    USHORT  BitCount;
    ULONG   Width;
    ULONG   Height;
    ULONG   Fps;
} HRX_FORMAT_DEF;

/* 4K at 30 only: 4K60 needs HDMI 2.0 scrambling (SCDC), not done yet. */
static const HRX_FORMAT_DEF g_FormatDefs[] = {
    { HRX_FCC_NV12, 12, 1920, 1080, 60 },
    { HRX_FCC_YUY2, 16, 1920, 1080, 60 },
    { HRX_FCC_NV12, 12, 1280,  720, 60 },
    { HRX_FCC_YUY2, 16, 1280,  720, 60 },
    { HRX_FCC_NV12, 12, 3840, 2160, 30 },
    { HRX_FCC_YUY2, 16, 3840, 2160, 30 },
    { HRX_FCC_NV12, 12,  640,  480, 60 },
    { HRX_FCC_YUY2, 16,  640,  480, 60 },
};
#define HRX_FORMAT_COUNT ARRAYSIZE(g_FormatDefs)

static KS_DATARANGE_VIDEO g_Ranges[HRX_FORMAT_COUNT];

static PKSDATARANGE g_RangePtrs[HRX_FORMAT_COUNT] = {
    (PKSDATARANGE)&g_Ranges[0],
    (PKSDATARANGE)&g_Ranges[1],
    (PKSDATARANGE)&g_Ranges[2],
    (PKSDATARANGE)&g_Ranges[3],
    (PKSDATARANGE)&g_Ranges[4],
    (PKSDATARANGE)&g_Ranges[5],
    (PKSDATARANGE)&g_Ranges[6],
    (PKSDATARANGE)&g_Ranges[7],
};

static ULONG
HrxImageSize(_In_ const HRX_FORMAT_DEF *Def)
{
    return Def->FourCC == HRX_FCC_NV12 ? Def->Width * Def->Height * 3 / 2
                                       : Def->Width * Def->Height * 2;
}

/* Called once from DriverEntry, before KS reads the descriptors. */
VOID
HrxInitFormats(VOID)
{
    ULONG i;

    for (i = 0; i < HRX_FORMAT_COUNT; i++) {
        const HRX_FORMAT_DEF *def = &g_FormatDefs[i];
        KS_DATARANGE_VIDEO *r = &g_Ranges[i];
        ULONG size = HrxImageSize(def);
        ULONGLONG bps;

        RtlZeroMemory(r, sizeof(*r));
        r->DataRange.FormatSize = sizeof(KS_DATARANGE_VIDEO);
        r->DataRange.SampleSize = size;
        r->DataRange.MajorFormat = g_TypeVideo;
        HrxFourccGuid(&r->DataRange.SubFormat, def->FourCC);
        r->DataRange.Specifier = g_SpecVideoInfo;

        r->bFixedSizeSamples = TRUE;
        r->bTemporalCompression = TRUE;

        r->ConfigCaps.guid = g_SpecVideoInfo;
        r->ConfigCaps.InputSize.cx = (LONG)def->Width;
        r->ConfigCaps.InputSize.cy = (LONG)def->Height;
        r->ConfigCaps.MinCroppingSize = r->ConfigCaps.InputSize;
        r->ConfigCaps.MaxCroppingSize = r->ConfigCaps.InputSize;
        r->ConfigCaps.CropGranularityX = 1;
        r->ConfigCaps.CropGranularityY = 1;
        r->ConfigCaps.CropAlignX = 1;
        r->ConfigCaps.CropAlignY = 1;
        r->ConfigCaps.MinOutputSize = r->ConfigCaps.InputSize;
        r->ConfigCaps.MaxOutputSize = r->ConfigCaps.InputSize;
        r->ConfigCaps.OutputGranularityX = 1;
        r->ConfigCaps.OutputGranularityY = 1;
        r->ConfigCaps.MinFrameInterval = 10000000LL / def->Fps;
        r->ConfigCaps.MaxFrameInterval = 10000000LL / def->Fps;
        bps = (ULONGLONG)size * 8 * def->Fps;
        r->ConfigCaps.MinBitsPerSecond = (LONG)(bps > MAXLONG ? MAXLONG : bps);
        r->ConfigCaps.MaxBitsPerSecond = r->ConfigCaps.MinBitsPerSecond;

        r->VideoInfoHeader.dwBitRate = (DWORD)r->ConfigCaps.MinBitsPerSecond;
        r->VideoInfoHeader.AvgTimePerFrame = 10000000LL / def->Fps;
        r->VideoInfoHeader.bmiHeader.biSize = sizeof(KS_BITMAPINFOHEADER);
        r->VideoInfoHeader.bmiHeader.biWidth = (LONG)def->Width;
        r->VideoInfoHeader.bmiHeader.biHeight = (LONG)def->Height;
        r->VideoInfoHeader.bmiHeader.biPlanes = 1;
        r->VideoInfoHeader.bmiHeader.biBitCount = def->BitCount;
        r->VideoInfoHeader.bmiHeader.biCompression = def->FourCC;
        r->VideoInfoHeader.bmiHeader.biSizeImage = size;
    }
}

/* The format definition a connection format names, or NULL. */
static const HRX_FORMAT_DEF *
HrxMatchFormat(_In_ const KSDATAFORMAT *Format)
{
    const KS_VIDEOINFOHEADER *vih;
    ULONG i, height;

    if (Format->FormatSize < sizeof(KS_DATAFORMAT_VIDEOINFOHEADER) ||
        !IsEqualGUID(&Format->Specifier, &g_SpecVideoInfo)) {
        return NULL;
    }
    vih = &((const KS_DATAFORMAT_VIDEOINFOHEADER *)Format)->VideoInfoHeader;
    height = (ULONG)(vih->bmiHeader.biHeight < 0 ? -vih->bmiHeader.biHeight : vih->bmiHeader.biHeight);
    for (i = 0; i < HRX_FORMAT_COUNT; i++) {
        if (vih->bmiHeader.biCompression == g_FormatDefs[i].FourCC &&
            (ULONG)vih->bmiHeader.biWidth == g_FormatDefs[i].Width &&
            height == g_FormatDefs[i].Height) {
            return &g_FormatDefs[i];
        }
    }
    return NULL;
}

/* ---- Pin ----------------------------------------------------------------- */

typedef struct _HRX_PIN {
    PKSPIN                  Pin;
    PHRX_DEVICE             Dev;
    const HRX_FORMAT_DEF   *Def;
    ULONG                   ImageSize;
    PEX_TIMER               Timer;
    BOOLEAN                 TimerSet;
    LONG                    Ticks;
    LONGLONG                FrameNumber;
    LONGLONG                Dropped;

    /* counters for Device Parameters (Pin*) */
    LONG                    TimerTicks;
    ULONG                   ProcessCalls;
    ULONG                   Frames;
    ULONG                   NoBuffer;
    ULONG                   SmallBuffer;
    ULONG                   LastExtent;
    ULONG                   LastHeaderSize;
    ULONG                   RealFrames;
    ULONG                   PatternFrames;
    ULONG                   SeqGaps;
    ULONG                   SizeMismatch;
    ULONG                   ConvertErrors;
    ULONGLONG               ConvertUsSum;
    ULONG                   ConvertUsMax;
    ULONG                   LastSeq;
    PUCHAR                  RowTmp;
    ULONG                   Hist[8];        /* invalidate + convert: <2 <4 <6 <8 <12 <16 <33 >=33 ms */
    ULONGLONG               InvalUsSum;
    ULONG                   InvalUsMax;
    ULONG                   ScaledFrames;
    ULONG                   RateSkipped;
    LONGLONG                LastDeliverQpc;
    PUCHAR                  ScaleTmp;       /* YUY2 pins: DW * DH * 2 */
    PUCHAR                  RgbTmp;         /* allocated on the first RGB frame that needs scaling */
    SIZE_T                  RgbTmpSize;
    ULONG                  *Work;
} HRX_PIN, *PHRX_PIN;

/* Pin counters into Device Parameters; PASSIVE_LEVEL only. */
static VOID
HrxPinReport(_In_ PHRX_PIN P, _In_ ULONG State)
{
    if (KeGetCurrentIrql() != PASSIVE_LEVEL) {
        return;
    }
    HrxWriteDiagDword(P->Dev, L"PinState", State);
    HrxWriteDiagDword(P->Dev, L"PinTimerTicks", (ULONG)P->TimerTicks);
    HrxWriteDiagDword(P->Dev, L"PinProcessCalls", P->ProcessCalls);
    HrxWriteDiagDword(P->Dev, L"PinFrames", P->Frames);
    HrxWriteDiagDword(P->Dev, L"PinNoBuffer", P->NoBuffer);
    HrxWriteDiagDword(P->Dev, L"PinSmallBuffer", P->SmallBuffer);
    HrxWriteDiagDword(P->Dev, L"PinLastExtent", P->LastExtent);
    HrxWriteDiagDword(P->Dev, L"PinLastHeaderSize", P->LastHeaderSize);
    HrxWriteDiagDword(P->Dev, L"PinImageSize", P->ImageSize);
    HrxWriteDiagDword(P->Dev, L"PinRealFrames", P->RealFrames);
    HrxWriteDiagDword(P->Dev, L"PinPatternFrames", P->PatternFrames);
    HrxWriteDiagDword(P->Dev, L"PinSeqGaps", P->SeqGaps);
    HrxWriteDiagDword(P->Dev, L"PinSizeMismatch", P->SizeMismatch);
    HrxWriteDiagDword(P->Dev, L"PinConvertErrors", P->ConvertErrors);
    HrxWriteDiagDword(P->Dev, L"PinConvertUsAvg", P->RealFrames ? (ULONG)(P->ConvertUsSum / P->RealFrames) : 0);
    HrxWriteDiagDword(P->Dev, L"PinConvertUsMax", P->ConvertUsMax);
    HrxWriteDiagDword(P->Dev, L"PinFourCC", P->Def ? P->Def->FourCC : 0);
    HrxWriteDiagDword(P->Dev, L"PinWidth", P->Def ? P->Def->Width : 0);
    HrxWriteDiagDword(P->Dev, L"PinHeight", P->Def ? P->Def->Height : 0);
    HrxWriteDiagDword(P->Dev, L"PinScaledFrames", P->ScaledFrames);
    HrxWriteDiagDword(P->Dev, L"PinRateSkipped", P->RateSkipped);
    HrxWriteDiagDword(P->Dev, L"PinInvalUsAvg", P->RealFrames ? (ULONG)(P->InvalUsSum / P->RealFrames) : 0);
    HrxWriteDiagDword(P->Dev, L"PinInvalUsMax", P->InvalUsMax);
    HrxWriteDiagValue(P->Dev, L"PinFrameMsHistogram", REG_BINARY, P->Hist, sizeof(P->Hist));
}

/* QPC time in 100 ns units: Frame Server expects sample times on the QPC clock. */
static LONGLONG
HrxQpc100ns(VOID)
{
    LARGE_INTEGER f, c = KeQueryPerformanceCounter(&f);

    return (LONGLONG)((c.QuadPart / f.QuadPart) * 10000000LL +
                      ((c.QuadPart % f.QuadPart) * 10000000LL) / f.QuadPart);
}

static EXT_CALLBACK HrxPinTimer;

static VOID
HrxPinTimer(_In_ PEX_TIMER Timer, _In_opt_ PVOID Context)
{
    PHRX_PIN p = (PHRX_PIN)Context;

    UNREFERENCED_PARAMETER(Timer);
    if (p == NULL) {
        return;
    }
    InterlockedIncrement(&p->TimerTicks);
    if (InterlockedIncrement(&p->Ticks) > HRX_MAX_PENDING_TICKS) {
        InterlockedDecrement(&p->Ticks);
        p->Dropped++;
    }
    KsPinAttemptProcessing(p->Pin, TRUE);
}

/* BT.709 limited range, 75% bars: white, yellow, cyan, green, magenta, red, blue, black. */
static const UCHAR g_BarY[8] = { 180, 168, 145, 133,  63,  51,  28,  16 };
static const UCHAR g_BarU[8] = { 128,  44, 147,  63, 193, 109, 212, 128 };
static const UCHAR g_BarV[8] = { 128, 136,  44,  52, 204, 212, 120, 128 };

static VOID
HrxFillPattern(_In_ PHRX_PIN P, _Out_writes_bytes_(P->ImageSize) PUCHAR Frame)
{
    const ULONG w = P->Def->Width, h = P->Def->Height;
    const ULONG bandTop = (ULONG)((P->FrameNumber * 4) % h);
    const ULONG bandRows = 16;
    ULONG x, y;

    if (P->Def->FourCC == HRX_FCC_YUY2) {
        const ULONG stride = w * 2;

        for (x = 0; x < w; x += 2) {
            ULONG bar = x * 8 / w;
            PUCHAR px = Frame + x * 2;

            px[0] = g_BarY[bar];
            px[1] = g_BarU[bar];
            px[2] = g_BarY[bar];
            px[3] = g_BarV[bar];
        }
        for (y = 1; y < h; y++) {
            RtlCopyMemory(Frame + y * stride, Frame, stride);
        }
        for (y = bandTop; y < bandTop + bandRows && y < h; y++) {
            PUCHAR row = Frame + y * stride;

            for (x = 0; x < stride; x += 2) {
                row[x] = 235;
                row[x + 1] = 128;
            }
        }
    } else {
        PUCHAR uv = Frame + w * h;

        for (x = 0; x < w; x++) {
            Frame[x] = g_BarY[x * 8 / w];
        }
        for (y = 1; y < h; y++) {
            RtlCopyMemory(Frame + y * w, Frame, w);
        }
        for (y = bandTop; y < bandTop + bandRows && y < h; y++) {
            RtlFillMemory(Frame + y * w, w, 235);
        }
        for (x = 0; x < w; x += 2) {
            ULONG bar = x * 8 / w;

            uv[x] = g_BarU[bar];
            uv[x + 1] = g_BarV[bar];
        }
        for (y = 1; y < h / 2; y++) {
            RtlCopyMemory(uv + y * w, uv, w);
        }
        for (y = bandTop / 2; y < (bandTop + bandRows) / 2 && y < h / 2; y++) {
            RtlFillMemory(uv + y * w, w, 128);
        }
    }
}

/* Times and frame info on a filled stream header. */
static VOID
HrxStampHeader(_In_ PHRX_PIN P, _Inout_ PKSSTREAM_HEADER Hdr, _In_ LONGLONG Time100ns)
{
    Hdr->PresentationTime.Time = Time100ns;
    Hdr->PresentationTime.Numerator = 1;
    Hdr->PresentationTime.Denominator = 1;
    Hdr->Duration = 10000000LL / P->Def->Fps;
    Hdr->OptionsFlags |= KSSTREAM_HEADER_OPTIONSF_TIMEVALID |
                         KSSTREAM_HEADER_OPTIONSF_DURATIONVALID |
                         KSSTREAM_HEADER_OPTIONSF_SPLICEPOINT;
    if (Hdr->Size >= sizeof(KSSTREAM_HEADER) + sizeof(KS_FRAME_INFO)) {
        PKS_FRAME_INFO fi = (PKS_FRAME_INFO)(Hdr + 1);

        fi->ExtendedHeaderSize = sizeof(KS_FRAME_INFO);
        fi->dwFrameFlags = KS_VIDEO_FLAG_FRAME;
        fi->PictureNumber = P->FrameNumber;
        fi->DropCount = P->Dropped;
    }
}

/*
 * Real frames: each one the DMA finished (the frame DPC asks KS to process)
 * is converted into the next queued buffer. Only when the source's size is
 * the pin's; otherwise the timer drives the test pattern.
 */
static VOID
HrxPinRealFrames(_In_ PKSPIN Pin, _In_ PHRX_PIN p)
{
    HRX_FRAME_INFO f;

    while (HrxHwTakeFrame(p->Dev, p->LastSeq, &f)) {
        PKSSTREAM_POINTER sp;
        LARGE_INTEGER t0, t1, freq;
        ULONG used = 0, us;
        NTSTATUS status;

        if (p->LastSeq != 0 && f.Seq > p->LastSeq + 1) {
            p->SeqGaps += f.Seq - p->LastSeq - 1;
            p->Dropped += f.Seq - p->LastSeq - 1;
        }
        p->LastSeq = f.Seq;

        /* a pin slower than the source (4K30 pin, 1080p60 source): every n-th frame */
        if (p->LastDeliverQpc != 0) {
            LARGE_INTEGER qf;
            LONGLONG minGap;

            (VOID)KeQueryPerformanceCounter(&qf);
            minGap = qf.QuadPart * 9 / (10 * (LONGLONG)p->Def->Fps);
            if (f.Qpc - p->LastDeliverQpc < minGap) {
                HrxHwReleaseFrame(p->Dev);
                p->RateSkipped++;
                continue;
            }
        }
        p->LastDeliverQpc = f.Qpc;
        sp = KsPinGetLeadingEdgeStreamPointer(Pin, KSSTREAM_POINTER_STATE_LOCKED);
        if (sp == NULL) {
            HrxHwReleaseFrame(p->Dev);
            p->Dropped++;
            p->NoBuffer++;
            p->FrameNumber++;
            continue;
        }
        p->LastExtent = sp->OffsetOut.Remaining;
        p->LastHeaderSize = sp->StreamHeader->Size;
        if (sp->OffsetOut.Remaining >= p->ImageSize) {
            LARGE_INTEGER ti;
            ULONG inv, total, b;

            t0 = KeQueryPerformanceCounter(&freq);
            if (f.Cached) {
                /* _CCA 0: drop what the CPU cached of this buffer before reading it */
                HrxDcacheCleanInvalidate(f.Va, f.UVOffset);
                if (f.VaUv != NULL && f.Bytes > f.UVOffset) {
                    HrxDcacheCleanInvalidate(f.VaUv, f.Bytes - f.UVOffset);
                }
            }
            ti = KeQueryPerformanceCounter(NULL);
            if (f.Width == p->Def->Width && f.Height == p->Def->Height) {
                status = HrxConvert(&f, p->Def->FourCC, sp->OffsetOut.Data, p->RowTmp);
            } else {
                if (f.PixFmt == 0 && p->RgbTmpSize < (SIZE_T)f.Width * f.Height * 3 / 2) {
                    if (p->RgbTmp != NULL) {
                        ExFreePoolWithTag(p->RgbTmp, HRX_POOL_TAG);
                    }
                    p->RgbTmpSize = (SIZE_T)f.Width * f.Height * 3 / 2;
                    p->RgbTmp = (PUCHAR)ExAllocatePool2(POOL_FLAG_NON_PAGED, p->RgbTmpSize, HRX_POOL_TAG);
                    if (p->RgbTmp == NULL) {
                        p->RgbTmpSize = 0;
                    }
                }
                status = HrxScale(&f, p->Def->FourCC, p->Def->Width, p->Def->Height, sp->OffsetOut.Data,
                                  p->ScaleTmp, p->RgbTmp, p->RowTmp, p->Work);
                p->ScaledFrames++;
            }
            t1 = KeQueryPerformanceCounter(NULL);
            inv = (ULONG)((ti.QuadPart - t0.QuadPart) * 1000000 / freq.QuadPart);
            us = (ULONG)((t1.QuadPart - ti.QuadPart) * 1000000 / freq.QuadPart);
            p->ConvertUsSum += us;
            if (us > p->ConvertUsMax) {
                p->ConvertUsMax = us;
            }
            p->InvalUsSum += inv;
            if (inv > p->InvalUsMax) {
                p->InvalUsMax = inv;
            }
            total = (inv + us) / 1000;
            b = total < 2 ? 0 : total < 4 ? 1 : total < 6 ? 2 : total < 8 ? 3 :
                total < 12 ? 4 : total < 16 ? 5 : total < 33 ? 6 : 7;
            p->Hist[b]++;
            if (NT_SUCCESS(status)) {
                used = p->ImageSize;
                p->RealFrames++;
                p->Frames++;
                HrxStampHeader(p, sp->StreamHeader, HrxQpcTo100ns(f.Qpc));
            } else {
                p->ConvertErrors++;
            }
        } else {
            p->SmallBuffer++;
        }
        HrxHwReleaseFrame(p->Dev);
        p->FrameNumber++;
        KsStreamPointerAdvanceOffsetsAndUnlock(sp, 0, used, TRUE);
    }
}

static NTSTATUS
HrxPinProcess(_In_ PKSPIN Pin)
{
    PHRX_PIN p = (PHRX_PIN)Pin->Context;
    HRX_SIGNAL signal;
    BOOLEAN real;

    HrxHwGetSignal(p->Dev, &signal);
    p->ProcessCalls++;

    real = p->Dev->Stream.Running && signal.Locked;
    if (real) {
        InterlockedExchange(&p->Ticks, 0);
        HrxPinRealFrames(Pin, p);
    }

    while (!real && InterlockedCompareExchange(&p->Ticks, 0, 0) > 0) {
        PKSSTREAM_POINTER sp;
        ULONG used = 0;

        InterlockedDecrement(&p->Ticks);
        sp = KsPinGetLeadingEdgeStreamPointer(Pin, KSSTREAM_POINTER_STATE_LOCKED);
        if (sp == NULL) {
            /* No buffer queued: this frame is lost. */
            p->Dropped++;
            p->NoBuffer++;
            p->FrameNumber++;
            continue;
        }
        p->LastExtent = sp->OffsetOut.Remaining;
        p->LastHeaderSize = sp->StreamHeader->Size;
        if (sp->OffsetOut.Remaining >= p->ImageSize) {
            /* no signal of this size: the test pattern */
            HrxFillPattern(p, sp->OffsetOut.Data);
            used = p->ImageSize;
            p->PatternFrames++;
            p->Frames++;
            HrxStampHeader(p, sp->StreamHeader, HrxQpc100ns());
        } else {
            p->SmallBuffer++;
        }
        p->FrameNumber++;
        KsStreamPointerAdvanceOffsetsAndUnlock(sp, 0, used, TRUE);
    }
    if ((p->ProcessCalls % 120) == 1) {
        HrxPinReport(p, KSSTATE_RUN);
    }
    return STATUS_PENDING;
}

static NTSTATUS
HrxPinCreate(_In_ PKSPIN Pin, _In_ PIRP Irp)
{
    PKSDEVICE ksdev = KsGetDevice(Pin);
    PHRX_PIN p;
    PKSALLOCATOR_FRAMING_EX framing;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(Irp);

    p = (PHRX_PIN)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*p), HRX_POOL_TAG);
    if (p == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    status = KsAddItemToObjectBag(Pin->Bag, p, NULL);
    if (!NT_SUCCESS(status)) {
        ExFreePoolWithTag(p, HRX_POOL_TAG);
        return status;
    }
    p->Pin = Pin;
    p->Dev = (PHRX_DEVICE)ksdev->Context;
    p->Def = HrxMatchFormat(Pin->ConnectionFormat);
    if (p->Def == NULL) {
        return STATUS_NO_MATCH;
    }
    p->ImageSize = HrxImageSize(p->Def);

    /* Frames of exactly one image: a private copy of the descriptor's framing. */
    status = KsEdit(Pin, &Pin->Descriptor, HRX_POOL_TAG);
    if (NT_SUCCESS(status)) {
        status = KsEdit(Pin, &((PKSPIN_DESCRIPTOR_EX)Pin->Descriptor)->AllocatorFraming, HRX_POOL_TAG);
    }
    if (!NT_SUCCESS(status)) {
        return status;
    }
    framing = (PKSALLOCATOR_FRAMING_EX)Pin->Descriptor->AllocatorFraming;
    framing->FramingItem[0].Frames = 4;
    framing->FramingItem[0].FramingRange.Range.MinFrameSize = p->ImageSize;
    framing->FramingItem[0].FramingRange.Range.MaxFrameSize = p->ImageSize;

    p->RowTmp = (PUCHAR)ExAllocatePool2(POOL_FLAG_NON_PAGED, HRX_ROW_TMP_BYTES, HRX_POOL_TAG);
    if (p->RowTmp == NULL || !NT_SUCCESS(KsAddItemToObjectBag(Pin->Bag, p->RowTmp, NULL))) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    p->Work = (ULONG *)ExAllocatePool2(POOL_FLAG_NON_PAGED, HRX_SCALE_WORK_ULONGS * sizeof(ULONG), HRX_POOL_TAG);
    if (p->Work == NULL || !NT_SUCCESS(KsAddItemToObjectBag(Pin->Bag, p->Work, NULL))) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    if (p->Def->FourCC == HRX_FCC_YUY2) {
        p->ScaleTmp = (PUCHAR)ExAllocatePool2(POOL_FLAG_NON_PAGED, (SIZE_T)p->Def->Width * p->Def->Height * 2,
                                              HRX_POOL_TAG);
        if (p->ScaleTmp == NULL || !NT_SUCCESS(KsAddItemToObjectBag(Pin->Bag, p->ScaleTmp, NULL))) {
            return STATUS_INSUFFICIENT_RESOURCES;
        }
    }

    p->Timer = ExAllocateTimer(HrxPinTimer, p, EX_TIMER_HIGH_RESOLUTION);
    if (p->Timer == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    Pin->Context = p;
    HRX_LOG("pin: %ux%u %s", p->Def->Width, p->Def->Height,
            p->Def->FourCC == HRX_FCC_NV12 ? "NV12" : "YUY2");
    return STATUS_SUCCESS;
}

/*
 * There is one receiver and one set of frame buffers, and KS allows a pin
 * for each time the filter is opened. The first pin that leaves the stop
 * state has the receiver until it is stopped or closed.
 */
static BOOLEAN
HrxPinTake(_In_ PHRX_PIN P)
{
    PVOID was = InterlockedCompareExchangePointer(&P->Dev->Stream.Owner, P, NULL);

    return was == NULL || was == P;
}

static VOID
HrxPinGive(_In_ PHRX_PIN P)
{
    (VOID)InterlockedCompareExchangePointer(&P->Dev->Stream.Owner, NULL, P);
}

static NTSTATUS
HrxPinClose(_In_ PKSPIN Pin, _In_ PIRP Irp)
{
    PHRX_PIN p = (PHRX_PIN)Pin->Context;

    UNREFERENCED_PARAMETER(Irp);
    if (p != NULL) {
        if (p->Dev->Stream.Owner == p) {
            HrxHwStreamWant(p->Dev, NULL);
            HrxPinGive(p);
        }
        if (p->RgbTmp != NULL) {
            ExFreePoolWithTag(p->RgbTmp, HRX_POOL_TAG);
            p->RgbTmp = NULL;
            p->RgbTmpSize = 0;
        }
    }
    if (p != NULL && p->Timer != NULL) {
        (VOID)ExDeleteTimer(p->Timer, TRUE, TRUE, NULL);
        p->Timer = NULL;
        p->TimerSet = FALSE;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS
HrxPinSetDataFormat(_In_ PKSPIN Pin, _In_opt_ PKSDATAFORMAT OldFormat,
                    _In_opt_ PKSMULTIPLE_ITEM OldAttributeList,
                    _In_ const KSDATARANGE *DataRange, _In_opt_ const KSATTRIBUTE_LIST *AttributeRange)
{
    PHRX_PIN p = (PHRX_PIN)Pin->Context;
    const HRX_FORMAT_DEF *def;

    UNREFERENCED_PARAMETER(OldAttributeList);
    UNREFERENCED_PARAMETER(DataRange);
    UNREFERENCED_PARAMETER(AttributeRange);

    def = HrxMatchFormat(Pin->ConnectionFormat);
    if (def == NULL) {
        return STATUS_NO_MATCH;
    }
    /* At creation (no old format) the pin context is not there yet. */
    if (OldFormat != NULL && p != NULL) {
        /* The frame size is fixed at creation: only the same size may follow. */
        if (HrxImageSize(def) != p->ImageSize) {
            return STATUS_NO_MATCH;
        }
        p->Def = def;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS
HrxPinSetDeviceState(_In_ PKSPIN Pin, _In_ KSSTATE ToState, _In_ KSSTATE FromState)
{
    PHRX_PIN p = (PHRX_PIN)Pin->Context;

    UNREFERENCED_PARAMETER(FromState);
    if (p == NULL || p->Timer == NULL) {
        return STATUS_SUCCESS;
    }
    if (ToState != KSSTATE_STOP && !HrxPinTake(p)) {
        return STATUS_DEVICE_BUSY;
    }
    if (ToState == KSSTATE_STOP && p->Dev->Stream.Owner != p) {
        return STATUS_SUCCESS;          /* never ran */
    }
    HrxPinReport(p, (ULONG)ToState);
    switch (ToState) {
    case KSSTATE_RUN:
        HrxHwStreamWant(p->Dev, Pin);
        if (!p->TimerSet) {
            (VOID)ExSetTimer(p->Timer, -(10000000LL / p->Def->Fps), 10000000LL / p->Def->Fps, NULL);
            p->TimerSet = TRUE;
        }
        break;
    case KSSTATE_PAUSE:
    case KSSTATE_ACQUIRE:
        HrxHwStreamWant(p->Dev, NULL);
        if (p->TimerSet) {
            (VOID)ExCancelTimer(p->Timer, NULL);
            p->TimerSet = FALSE;
        }
        break;
    case KSSTATE_STOP:
        HrxHwStreamWant(p->Dev, NULL);
        p->LastSeq = 0;
        p->LastDeliverQpc = 0;
        if (p->TimerSet) {
            (VOID)ExCancelTimer(p->Timer, NULL);
            p->TimerSet = FALSE;
        }
        InterlockedExchange(&p->Ticks, 0);
        p->FrameNumber = 0;
        p->Dropped = 0;
        HrxPinGive(p);
        break;
    default:
        break;
    }
    return STATUS_SUCCESS;
}

/*
 * Data intersection: KS has matched the major type, subtype and specifier
 * (with wildcards). A caller range that names a size must name ours.
 */
static NTSTATUS
HrxPinIntersect(_In_ PVOID Context, _In_ PIRP Irp, _In_ PKSP_PIN PinInstance,
                _In_ PKSDATARANGE CallerRange, _In_ PKSDATARANGE OurRange,
                _In_ ULONG BufferSize, _Out_writes_bytes_to_opt_(BufferSize, *DataSize) PVOID Data,
                _Out_ PULONG DataSize)
{
    const KS_DATARANGE_VIDEO *ours = (const KS_DATARANGE_VIDEO *)OurRange;
    PKS_DATAFORMAT_VIDEOINFOHEADER out;
    const ULONG need = sizeof(KS_DATAFORMAT_VIDEOINFOHEADER);

    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(Irp);
    UNREFERENCED_PARAMETER(PinInstance);

    *DataSize = 0;
    if (OurRange->FormatSize < sizeof(KS_DATARANGE_VIDEO)) {
        return STATUS_NO_MATCH;
    }
    if (CallerRange->FormatSize >= sizeof(KS_DATARANGE_VIDEO) &&
        IsEqualGUID(&CallerRange->Specifier, &g_SpecVideoInfo)) {
        const KS_DATARANGE_VIDEO *caller = (const KS_DATARANGE_VIDEO *)CallerRange;
        LONG ch = caller->VideoInfoHeader.bmiHeader.biHeight;

        if (ch < 0) {
            ch = -ch;
        }
        if (caller->VideoInfoHeader.bmiHeader.biWidth != 0 &&
            (caller->VideoInfoHeader.bmiHeader.biWidth != ours->VideoInfoHeader.bmiHeader.biWidth ||
             ch != ours->VideoInfoHeader.bmiHeader.biHeight)) {
            return STATUS_NO_MATCH;
        }
    }

    if (BufferSize == 0) {
        *DataSize = need;
        return STATUS_BUFFER_OVERFLOW;
    }
    if (BufferSize < need || Data == NULL) {
        return STATUS_BUFFER_TOO_SMALL;
    }

    out = (PKS_DATAFORMAT_VIDEOINFOHEADER)Data;
    out->DataFormat = ours->DataRange;
    out->DataFormat.FormatSize = need;
    out->DataFormat.Flags = 0;
    out->VideoInfoHeader = ours->VideoInfoHeader;
    *DataSize = need;
    return STATUS_SUCCESS;
}

/* ---- Descriptors --------------------------------------------------------- */

static const KSPIN_DISPATCH g_PinDispatch = {
    HrxPinCreate,           /* Create */
    HrxPinClose,            /* Close */
    HrxPinProcess,          /* Process */
    NULL,                   /* Reset */
    HrxPinSetDataFormat,    /* SetDataFormat */
    HrxPinSetDeviceState,   /* SetDeviceState */
    NULL,                   /* Connect */
    NULL,                   /* Disconnect */
    NULL,                   /* Clock */
    NULL,                   /* Allocator */
};

static DECLARE_SIMPLE_FRAMING_EX(
    g_PinFraming,
    STATIC_KSMEMORY_TYPE_KERNEL_NONPAGED,
    KSALLOCATOR_REQUIREMENTF_SYSTEM_MEMORY | KSALLOCATOR_REQUIREMENTF_PREFERENCES_ONLY,
    4,
    FILE_64_BYTE_ALIGNMENT,
    640 * 480 * 3 / 2,
    3840 * 2160 * 2);

static const KSPIN_DESCRIPTOR_EX g_PinDescriptors[] = {
    {
        &g_PinDispatch,
        NULL,                               /* AutomationTable */
        {
            0, NULL,                        /* Interfaces: default */
            0, NULL,                        /* Mediums: default */
            HRX_FORMAT_COUNT, g_RangePtrs,  /* DataRanges */
            KSPIN_DATAFLOW_OUT,
            KSPIN_COMMUNICATION_BOTH,
            &g_PinNameCapture,              /* Category */
            &g_PinNameCapture,              /* Name */
            0                               /* Reserved */
        },
        KSPIN_FLAG_PROCESS_IN_RUN_STATE_ONLY | KSPIN_FLAG_DO_NOT_INITIATE_PROCESSING,
        1,                                  /* InstancesPossible */
        1,                                  /* InstancesNecessary */
        &g_PinFraming,
        HrxPinIntersect,
    },
};

static const KSFILTER_DISPATCH g_FilterDispatch = { NULL, NULL, NULL, NULL };

const KSFILTER_DESCRIPTOR HrxFilterDescriptor = {
    &g_FilterDispatch,
    NULL,                                   /* AutomationTable */
    KSFILTER_DESCRIPTOR_VERSION,
    0,                                      /* Flags */
    &g_RefFilter,                           /* ReferenceGuid */
    ARRAYSIZE(g_PinDescriptors), sizeof(KSPIN_DESCRIPTOR_EX), g_PinDescriptors,
    ARRAYSIZE(g_FilterCategories), g_FilterCategories,
    0, sizeof(KSNODE_DESCRIPTOR), NULL,     /* no nodes */
    0, NULL,                                /* default connections */
    NULL,                                   /* ComponentId */
};
