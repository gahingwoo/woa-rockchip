/*
 * scale.c - frames of another size than the pin's: scale and letterbox
 *
 * Browsers and video-call apps ask for 1280x720 or 640x480 whatever the
 * source sends, and some pick the largest size offered. The source frame is
 * fitted into the pin's size with its aspect ratio kept and black bars
 * around it.
 *
 * Each plane (Y, and the chroma plane as a 2-channel image) is scaled on its
 * own, by the cheapest method that fits:
 *   - same size: row copies;
 *   - exactly twice the size: pixel and row doubling;
 *   - smaller: box filter, each output pixel the mean of the source pixels it
 *     covers (integer bounds);
 *   - otherwise: bilinear, 8-bit weights.
 * So 1080p to 2160p NV12 is a Y doubling and a chroma copy, and 1080p to
 * 720p or 480p is a box filter over the source once.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "hdmirx.h"

#define FCC_NV12    0x3231564Eu
#define FCC_YUY2    0x32595559u

typedef struct _PLANE {
    const UCHAR *Data;
    ULONG       Stride;
    ULONG       Width;      /* in pixels; Channels bytes each */
    ULONG       Height;
} PLANE;

/* Fill Rows rows of Width pixels (Channels bytes) with Value per channel. */
static VOID
FillRect(_Out_ PUCHAR Dst, _In_ ULONG Stride, _In_ ULONG Width, _In_ ULONG Rows, _In_ ULONG Channels,
         _In_ UCHAR V0, _In_ UCHAR V1)
{
    ULONG y, x;

    for (y = 0; y < Rows; y++) {
        PUCHAR d = Dst + (SIZE_T)y * Stride;

        if (Channels == 1 || V0 == V1) {
            RtlFillMemory(d, (SIZE_T)Width * Channels, V0);
        } else {
            for (x = 0; x < Width; x++) {
                d[2 * x] = V0;
                d[2 * x + 1] = V1;
            }
        }
    }
}

static VOID
ScaleCopy(_In_ const PLANE *S, _Out_ PUCHAR Dst, _In_ ULONG DStride, _In_ ULONG Channels)
{
    ULONG y;

    for (y = 0; y < S->Height; y++) {
        RtlCopyMemory(Dst + (SIZE_T)y * DStride, S->Data + (SIZE_T)y * S->Stride, (SIZE_T)S->Width * Channels);
    }
}

static VOID
ScaleDouble(_In_ const PLANE *S, _Out_ PUCHAR Dst, _In_ ULONG DStride, _In_ ULONG Channels)
{
    ULONG y, x;

    for (y = 0; y < S->Height; y++) {
        const UCHAR *s = S->Data + (SIZE_T)y * S->Stride;
        PUCHAR d = Dst + (SIZE_T)(2 * y) * DStride;

        if (Channels == 1) {
            for (x = 0; x < S->Width; x++) {
                d[2 * x] = s[x];
                d[2 * x + 1] = s[x];
            }
        } else {
            const USHORT *s2 = (const USHORT *)s;
            USHORT *d2 = (USHORT *)d;

            for (x = 0; x < S->Width; x++) {
                d2[2 * x] = s2[x];
                d2[2 * x + 1] = s2[x];
            }
        }
        RtlCopyMemory(d + DStride, d, (SIZE_T)S->Width * 2 * Channels);
    }
}

/* Box filter down; Acc holds DW * Channels ULONGs. */
static VOID
ScaleBox(_In_ const PLANE *S, _Out_ PUCHAR Dst, _In_ ULONG DStride, _In_ ULONG DW, _In_ ULONG DH,
         _In_ ULONG Channels, _Inout_ ULONG *Acc, _Inout_ ULONG *X0)
{
    ULONG i, j, r, x, c;

    for (i = 0; i <= DW; i++) {
        X0[i] = (ULONG)(((ULONGLONG)i * S->Width) / DW);
    }
    for (j = 0; j < DH; j++) {
        ULONG y0 = (ULONG)(((ULONGLONG)j * S->Height) / DH);
        ULONG y1 = (ULONG)(((ULONGLONG)(j + 1) * S->Height) / DH);
        PUCHAR d = Dst + (SIZE_T)j * DStride;

        if (y1 <= y0) {
            y1 = y0 + 1;
        }
        RtlZeroMemory(Acc, (SIZE_T)DW * Channels * sizeof(ULONG));
        for (r = y0; r < y1; r++) {
            const UCHAR *s = S->Data + (SIZE_T)r * S->Stride;

            for (i = 0; i < DW; i++) {
                ULONG x1 = X0[i + 1] > X0[i] ? X0[i + 1] : X0[i] + 1;

                for (c = 0; c < Channels; c++) {
                    ULONG sum = 0;

                    for (x = X0[i]; x < x1; x++) {
                        sum += s[x * Channels + c];
                    }
                    Acc[i * Channels + c] += sum;
                }
            }
        }
        for (i = 0; i < DW; i++) {
            ULONG n = (X0[i + 1] > X0[i] ? X0[i + 1] - X0[i] : 1) * (y1 - y0);

            for (c = 0; c < Channels; c++) {
                d[i * Channels + c] = (UCHAR)((Acc[i * Channels + c] + n / 2) / n);
            }
        }
    }
}

/* Bilinear; X0 and Fx hold DW entries. */
static VOID
ScaleBilinear(_In_ const PLANE *S, _Out_ PUCHAR Dst, _In_ ULONG DStride, _In_ ULONG DW, _In_ ULONG DH,
              _In_ ULONG Channels, _Inout_ ULONG *X0, _Inout_ ULONG *Fx)
{
    ULONG i, j, c;

    for (i = 0; i < DW; i++) {
        LONGLONG sx = ((((LONGLONG)i * 2 + 1) * S->Width * 128) / DW) - 128;   /* 8.8, centre-aligned */

        if (sx < 0) {
            sx = 0;
        }
        X0[i] = (ULONG)(sx >> 8);
        Fx[i] = (ULONG)(sx & 0xff);
        if (X0[i] >= S->Width - 1) {
            X0[i] = S->Width - 1;
            Fx[i] = 0;
        }
    }
    for (j = 0; j < DH; j++) {
        LONGLONG sy = ((((LONGLONG)j * 2 + 1) * S->Height * 128) / DH) - 128;
        ULONG y0, fy;
        const UCHAR *r0, *r1;
        PUCHAR d = Dst + (SIZE_T)j * DStride;

        if (sy < 0) {
            sy = 0;
        }
        y0 = (ULONG)(sy >> 8);
        fy = (ULONG)(sy & 0xff);
        if (y0 >= S->Height - 1) {
            y0 = S->Height - 1;
            fy = 0;
        }
        r0 = S->Data + (SIZE_T)y0 * S->Stride;
        r1 = fy ? r0 + S->Stride : r0;
        for (i = 0; i < DW; i++) {
            ULONG xa = X0[i] * Channels, xb = (Fx[i] ? X0[i] + 1 : X0[i]) * Channels, fx = Fx[i];

            for (c = 0; c < Channels; c++) {
                ULONG top = r0[xa + c] * (256 - fx) + r0[xb + c] * fx;
                ULONG bot = r1[xa + c] * (256 - fx) + r1[xb + c] * fx;

                d[i * Channels + c] = (UCHAR)((top * (256 - fy) + bot * fy + 32768) >> 16);
            }
        }
    }
}

static VOID
ScalePlane(_In_ const PLANE *S, _Out_ PUCHAR Dst, _In_ ULONG DStride, _In_ ULONG DW, _In_ ULONG DH,
           _In_ ULONG Channels, _Inout_ ULONG *Work)
{
    if (DW == 0 || DH == 0 || S->Width == 0 || S->Height == 0) {
        return;
    }
    if (DW == S->Width && DH == S->Height) {
        ScaleCopy(S, Dst, DStride, Channels);
    } else if (DW == 2 * S->Width && DH == 2 * S->Height) {
        ScaleDouble(S, Dst, DStride, Channels);
    } else if (DW <= S->Width && DH <= S->Height) {
        ScaleBox(S, Dst, DStride, DW, DH, Channels, Work, Work + HRX_SCALE_MAX_W * 2);
    } else {
        ScaleBilinear(S, Dst, DStride, DW, DH, Channels, Work, Work + HRX_SCALE_MAX_W * 2);
    }
}

/*
 * Source F (any layout HrxConvert takes) into Dst, the pin's OutFourCC at
 * DW x DH. Tmp: DW * DH * 2 bytes, needed for YUY2 only. RgbTmp: the source
 * as NV12 (Width * Height * 3 / 2 bytes), needed for RGB sources only.
 * Work: HRX_SCALE_WORK_ULONGS.
 */
NTSTATUS
HrxScale(_In_ const HRX_FRAME_INFO *F, _In_ ULONG OutFourCC, _In_ ULONG DW, _In_ ULONG DH,
         _Out_ PUCHAR Dst, _Inout_opt_ PUCHAR Tmp, _Inout_opt_ PUCHAR RgbTmp,
         _Inout_ PUCHAR RowTmp, _Inout_ ULONG *Work)
{
    PLANE y, uv;
    ULONG rw, rh, rx, ry, cw, chh;
    PUCHAR outY, outUv;
    ULONG strideUvOut, uvRowsOut;
    NTSTATUS status;
    HRX_FRAME_INFO nv12;

    if (DW > HRX_SCALE_MAX_W || F->Width > HRX_SCALE_MAX_W || (DW & 1) || (DH & 1)) {
        return STATUS_NOT_SUPPORTED;
    }

    /* the source as a Y plane and a 2-channel chroma plane */
    if (F->PixFmt == 0) {
        /* RGB: through NV12 at the source size first */
        PUCHAR t = RgbTmp;

        if (t == NULL) {
            return STATUS_NOT_SUPPORTED;
        }
        status = HrxConvert(F, FCC_NV12, t, RowTmp);
        if (!NT_SUCCESS(status)) {
            return status;
        }
        nv12 = *F;
        nv12.PixFmt = 3;
        nv12.Va = t;
        nv12.VaUv = t + (SIZE_T)F->Width * F->Height;
        nv12.StrideY = F->Width;
        nv12.StrideUV = F->Width;
        F = &nv12;
    }
    y.Data = F->Va;
    y.Stride = F->StrideY;
    y.Width = F->Width;
    y.Height = F->Height;
    uv.Data = F->VaUv;
    uv.Stride = F->StrideUV;
    uv.Width = F->PixFmt == 2 ? F->Width : F->Width / 2;
    uv.Height = F->PixFmt == 3 ? F->Height / 2 : F->Height;

    /* the picture rectangle, aspect kept, even sizes and offsets */
    if ((ULONGLONG)F->Width * DH > (ULONGLONG)F->Height * DW) {
        rw = DW;
        rh = (ULONG)(((ULONGLONG)DW * F->Height / F->Width) & ~1ull);
    } else {
        rh = DH;
        rw = (ULONG)(((ULONGLONG)DH * F->Width / F->Height) & ~1ull);
    }
    rx = ((DW - rw) / 2) & ~1u;
    ry = ((DH - rh) / 2) & ~1u;

    /* NV12 goes straight into Dst; YUY2 is made as NV16 in Tmp, then packed */
    if (OutFourCC == FCC_NV12) {
        outY = Dst;
        outUv = Dst + (SIZE_T)DW * DH;
        uvRowsOut = DH / 2;
    } else if (OutFourCC == FCC_YUY2 && Tmp != NULL) {
        outY = Tmp;
        outUv = Tmp + (SIZE_T)DW * DH;
        uvRowsOut = DH;
    } else {
        return STATUS_NOT_SUPPORTED;
    }
    strideUvOut = DW;   /* DW / 2 pairs of 2 bytes */
    cw = rw / 2;
    chh = OutFourCC == FCC_NV12 ? rh / 2 : rh;

    /* bars */
    if (rw != DW || rh != DH) {
        FillRect(outY, DW, DW, DH, 1, 16, 16);
        FillRect(outUv, strideUvOut, DW / 2, uvRowsOut, 2, 128, 128);
    }

    ScalePlane(&y, outY + (SIZE_T)ry * DW + rx, DW, rw, rh, 1, Work);
    ScalePlane(&uv, outUv + (SIZE_T)(OutFourCC == FCC_NV12 ? ry / 2 : ry) * strideUvOut + rx,
               strideUvOut, cw, chh, 2, Work);

    if (OutFourCC == FCC_YUY2) {
        ULONG j, i;

        for (j = 0; j < DH; j++) {
            const UCHAR *ly = outY + (SIZE_T)j * DW;
            const UCHAR *lc = outUv + (SIZE_T)j * strideUvOut;
            PUCHAR o = Dst + (SIZE_T)j * DW * 2;

            for (i = 0; i < DW; i += 2) {
                o[i * 2] = ly[i];
                o[i * 2 + 1] = lc[i];
                o[i * 2 + 2] = ly[i + 1];
                o[i * 2 + 3] = lc[i + 1];
            }
        }
    }
    return STATUS_SUCCESS;
}
