/*
 * convert.c - the receiver's frame layouts to the pin's NV12 and YUY2
 *
 * The DMA stores what the source sends (snps_hdmirx.c): RGB as 3 bytes per
 * pixel (B, G, R in memory, BGR24), YUV444 as NV24, YUV422 as NV16, YUV420
 * as NV12, each plane 64-byte aligned. The source buffers are
 * write-combined, so they are read in whole rows with NEON loads (or
 * RtlCopyMemory) and never byte by byte; RGB rows go through a cached row
 * buffer first. Chroma is subsampled by taking the even pixel and the even
 * row, no filtering. RGB to YUV is BT.709 limited range.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "hdmirx.h"
#include <arm64_neon.h>

#define FCC_NV12    0x3231564Eu
#define FCC_YUY2    0x32595559u

/* NV24 chroma row (U V per pixel) -> NV12 chroma row (U V per pixel pair). */
static VOID
UvEven(_In_ const UCHAR *Src, _Out_ UCHAR *Dst, _In_ ULONG Width)
{
    ULONG x = 0;

    for (; x + 32 <= Width; x += 32) {
        uint8x16x4_t v = vld4q_u8(Src + x * 2);     /* U even, V even, U odd, V odd */
        uint8x16x2_t o;

        o.val[0] = v.val[0];
        o.val[1] = v.val[1];
        vst2q_u8(Dst + x, o);
    }
    for (; x + 2 <= Width; x += 2) {
        Dst[x] = Src[x * 2];
        Dst[x + 1] = Src[x * 2 + 1];
    }
}

/* Y row + NV24 chroma row -> YUY2 row. */
static VOID
Yuy2FromNv24Row(_In_ const UCHAR *Y, _In_ const UCHAR *Uv, _Out_ UCHAR *Dst, _In_ ULONG Width)
{
    ULONG x = 0;

    for (; x + 32 <= Width; x += 32) {
        uint8x16x2_t y = vld2q_u8(Y + x);           /* Y even, Y odd */
        uint8x16x4_t c = vld4q_u8(Uv + x * 2);      /* U even, V even, U odd, V odd */
        uint8x16x4_t o;

        o.val[0] = y.val[0];
        o.val[1] = c.val[0];
        o.val[2] = y.val[1];
        o.val[3] = c.val[1];
        vst4q_u8(Dst + x * 2, o);
    }
    for (; x + 2 <= Width; x += 2) {
        Dst[x * 2] = Y[x];
        Dst[x * 2 + 1] = Uv[x * 2];
        Dst[x * 2 + 2] = Y[x + 1];
        Dst[x * 2 + 3] = Uv[x * 2 + 1];
    }
}

/* Y row + NV16/NV12 chroma row (U V per pixel pair) -> YUY2 row. */
static VOID
Yuy2FromNv12Row(_In_ const UCHAR *Y, _In_ const UCHAR *Uv, _Out_ UCHAR *Dst, _In_ ULONG Width)
{
    ULONG x = 0;

    for (; x + 32 <= Width; x += 32) {
        uint8x16x2_t y = vld2q_u8(Y + x);
        uint8x16x2_t c = vld2q_u8(Uv + x);          /* U, V for 16 pairs */
        uint8x16x4_t o;

        o.val[0] = y.val[0];
        o.val[1] = c.val[0];
        o.val[2] = y.val[1];
        o.val[3] = c.val[1];
        vst4q_u8(Dst + x * 2, o);
    }
    for (; x + 2 <= Width; x += 2) {
        Dst[x * 2] = Y[x];
        Dst[x * 2 + 1] = Uv[x];
        Dst[x * 2 + 2] = Y[x + 1];
        Dst[x * 2 + 3] = Uv[x + 1];
    }
}

/* Y = 16 + (47 R + 157 G + 16 B + 128) / 256 for one BGR24 row (cached). */
static VOID
YFromBgrRow(_In_ const UCHAR *Bgr, _Out_ UCHAR *Y, _In_ ULONG Width)
{
    ULONG x = 0;
    const uint8x8_t kr = vdup_n_u8(47), kg = vdup_n_u8(157), kb = vdup_n_u8(16), k16 = vdup_n_u8(16);
    const uint16x8_t rnd = vdupq_n_u16(128);

    for (; x + 16 <= Width; x += 16) {
        uint8x16x3_t p = vld3q_u8(Bgr + x * 3);     /* B, G, R */
        uint16x8_t lo = vmlal_u8(vmlal_u8(vmlal_u8(rnd, vget_low_u8(p.val[2]), kr),
                                          vget_low_u8(p.val[1]), kg), vget_low_u8(p.val[0]), kb);
        uint16x8_t hi = vmlal_u8(vmlal_u8(vmlal_u8(rnd, vget_high_u8(p.val[2]), kr),
                                          vget_high_u8(p.val[1]), kg), vget_high_u8(p.val[0]), kb);

        vst1q_u8(Y + x, vcombine_u8(vadd_u8(vshrn_n_u16(lo, 8), k16), vadd_u8(vshrn_n_u16(hi, 8), k16)));
    }
    for (; x < Width; x++) {
        const UCHAR *p = Bgr + x * 3;

        Y[x] = (UCHAR)(16 + ((47 * p[2] + 157 * p[1] + 16 * p[0] + 128) >> 8));
    }
}

static __inline UCHAR
Clamp8(_In_ LONG v)
{
    return (UCHAR)(v < 0 ? 0 : v > 255 ? 255 : v);
}

/* U, V of one BGR pixel, BT.709 limited range. */
static __inline VOID
UvFromBgr(_In_ const UCHAR *P, _Out_ UCHAR *U, _Out_ UCHAR *V)
{
    LONG b = P[0], g = P[1], r = P[2];

    *U = Clamp8(128 + ((-26 * r - 87 * g + 112 * b + 128) >> 8));
    *V = Clamp8(128 + ((112 * r - 102 * g - 10 * b + 128) >> 8));
}

NTSTATUS
HrxConvert(_In_ const HRX_FRAME_INFO *F, _In_ ULONG OutFourCC,
           _Out_ PUCHAR Dst, _Inout_updates_bytes_(HRX_ROW_TMP_BYTES) PUCHAR RowTmp)
{
    const ULONG w = F->Width, h = F->Height;
    const UCHAR *srcY = F->Va, *srcUv = F->VaUv;
    PUCHAR dstUv = Dst + (SIZE_T)w * h;
    ULONG y, x;

    if (w * 3 > HRX_ROW_TMP_BYTES || (w & 1) || (h & 1)) {
        return STATUS_NOT_SUPPORTED;
    }

    if (OutFourCC == FCC_NV12) {
        switch (F->PixFmt) {
        case 2:     /* NV24 */
        case 1:     /* NV16 */
        case 3:     /* NV12 */
            for (y = 0; y < h; y++) {
                RtlCopyMemory(Dst + (SIZE_T)y * w, srcY + (SIZE_T)y * F->StrideY, w);
            }
            for (y = 0; y < h / 2; y++) {
                const UCHAR *row = F->PixFmt == 3 ? srcUv + (SIZE_T)y * F->StrideUV
                                                  : srcUv + (SIZE_T)(y * 2) * F->StrideUV;

                if (F->PixFmt == 2) {
                    UvEven(row, dstUv + (SIZE_T)y * w, w);
                } else {
                    RtlCopyMemory(dstUv + (SIZE_T)y * w, row, w);
                }
            }
            return STATUS_SUCCESS;
        case 0:     /* BGR24 */
            for (y = 0; y < h; y++) {
                RtlCopyMemory(RowTmp, srcY + (SIZE_T)y * F->StrideY, w * 3);
                YFromBgrRow(RowTmp, Dst + (SIZE_T)y * w, w);
                if ((y & 1) == 0) {
                    PUCHAR uv = dstUv + (SIZE_T)(y / 2) * w;

                    for (x = 0; x < w; x += 2) {
                        UvFromBgr(RowTmp + x * 3, &uv[x], &uv[x + 1]);
                    }
                }
            }
            return STATUS_SUCCESS;
        default:
            return STATUS_NOT_SUPPORTED;
        }
    }

    if (OutFourCC == FCC_YUY2) {
        for (y = 0; y < h; y++) {
            PUCHAR out = Dst + (SIZE_T)y * w * 2;
            const UCHAR *ly = srcY + (SIZE_T)y * F->StrideY;

            switch (F->PixFmt) {
            case 2:
                Yuy2FromNv24Row(ly, srcUv + (SIZE_T)y * F->StrideUV, out, w);
                break;
            case 1:
                Yuy2FromNv12Row(ly, srcUv + (SIZE_T)y * F->StrideUV, out, w);
                break;
            case 3:
                Yuy2FromNv12Row(ly, srcUv + (SIZE_T)(y / 2) * F->StrideUV, out, w);
                break;
            case 0:
                RtlCopyMemory(RowTmp, ly, w * 3);
                for (x = 0; x < w; x += 2) {
                    UCHAR y2[2];

                    YFromBgrRow(RowTmp + x * 3, y2, 2);
                    out[x * 2] = y2[0];
                    out[x * 2 + 2] = y2[1];
                    UvFromBgr(RowTmp + x * 3, &out[x * 2 + 1], &out[x * 2 + 3]);
                }
                break;
            default:
                return STATUS_NOT_SUPPORTED;
            }
        }
        return STATUS_SUCCESS;
    }
    return STATUS_NOT_SUPPORTED;
}
