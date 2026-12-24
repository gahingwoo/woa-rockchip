/*
 * hid.c - the HID touch screen this driver presents, and how controller
 * frames become its reports
 *
 * One top-level collection, Digitizer / Touch Screen, the layout Windows
 * requires of an in-box touch screen:
 *
 *   input report 1     five finger collections, each with Tip Switch,
 *                      Contact Identifier, X and Y; then Scan Time and
 *                      Contact Count
 *   feature report 2   Contact Count Maximum = 5
 *
 * The X and Y ranges come from the panel geometry (_DSD), so the descriptor
 * is built at device add. Same layout and lift handling as gt9271.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "ft5x06.h"

typedef struct _FT_DESC_BUILDER {
    PUCHAR  Buf;
    ULONG   Len;
    ULONG   Max;
    BOOLEAN Overflow;
} FT_DESC_BUILDER;

static
VOID
FtPut(
    _Inout_ FT_DESC_BUILDER *B,
    _In_reads_(Count) const UCHAR *Bytes,
    _In_ ULONG Count
    )
{
    if (B->Len + Count > B->Max) {
        B->Overflow = TRUE;
        return;
    }
    RtlCopyMemory(B->Buf + B->Len, Bytes, Count);
    B->Len += Count;
}

/* A 4-byte item: Prefix, then Value little-endian. */
static
VOID
FtPut32(
    _Inout_ FT_DESC_BUILDER *B,
    _In_ UCHAR Prefix,
    _In_ ULONG Value
    )
{
    UCHAR item[5];

    item[0] = Prefix;
    item[1] = (UCHAR)(Value & 0xFF);
    item[2] = (UCHAR)((Value >> 8) & 0xFF);
    item[3] = (UCHAR)((Value >> 16) & 0xFF);
    item[4] = (UCHAR)((Value >> 24) & 0xFF);
    FtPut(B, item, sizeof(item));
}

#define PUT(...) { static const UCHAR _b[] = { __VA_ARGS__ }; FtPut(&b, _b, sizeof(_b)); }

NTSTATUS
FtBuildDescriptor(
    _Inout_ PFT_DEVICE_CONTEXT Ctx
    )
{
    FT_DESC_BUILDER b;
    const FT_GEOMETRY *g = &Ctx->Geo;
    ULONG maxX = (g->SwapXY ? g->SizeY : g->SizeX) - 1;
    ULONG maxY = (g->SwapXY ? g->SizeX : g->SizeY) - 1;
    ULONG physX = g->SwapXY ? g->PhysY : g->PhysX;
    ULONG physY = g->SwapXY ? g->PhysX : g->PhysY;
    ULONG i;

    b.Buf = Ctx->Descriptor;
    b.Len = 0;
    b.Max = sizeof(Ctx->Descriptor);
    b.Overflow = FALSE;

    PUT(0x05, 0x0D);                    /* USAGE_PAGE (Digitizers)          */
    PUT(0x09, 0x04);                    /* USAGE (Touch Screen)             */
    PUT(0xA1, 0x01);                    /* COLLECTION (Application)         */
    PUT(0x85, FT_REPORT_ID_TOUCH);      /*   REPORT_ID (1)                  */

    for (i = 0; i < FT_MAX_POINTS; i++) {
        PUT(0x05, 0x0D);                /*   USAGE_PAGE (Digitizers)        */
        PUT(0x09, 0x22);                /*   USAGE (Finger)                 */
        PUT(0xA1, 0x02);                /*   COLLECTION (Logical)           */
        PUT(0x09, 0x42);                /*     USAGE (Tip Switch)           */
        PUT(0x15, 0x00);                /*     LOGICAL_MINIMUM (0)          */
        PUT(0x25, 0x01);                /*     LOGICAL_MAXIMUM (1)          */
        PUT(0x75, 0x01);                /*     REPORT_SIZE (1)              */
        PUT(0x95, 0x01);                /*     REPORT_COUNT (1)             */
        PUT(0x81, 0x02);                /*     INPUT (Data,Var,Abs)         */
        PUT(0x95, 0x07);                /*     REPORT_COUNT (7)             */
        PUT(0x81, 0x03);                /*     INPUT (Cnst,Var,Abs)         */
        PUT(0x09, 0x51);                /*     USAGE (Contact Identifier)   */
        PUT(0x26, 0xFF, 0x00);          /*     LOGICAL_MAXIMUM (255)        */
        PUT(0x75, 0x08);                /*     REPORT_SIZE (8)              */
        PUT(0x95, 0x01);                /*     REPORT_COUNT (1)             */
        PUT(0x81, 0x02);                /*     INPUT (Data,Var,Abs)         */
        PUT(0x05, 0x01);                /*     USAGE_PAGE (Generic Desktop) */
        PUT(0x75, 0x10);                /*     REPORT_SIZE (16)             */
        PUT(0x55, 0x0E);                /*     UNIT_EXPONENT (-2)           */
        PUT(0x65, 0x11);                /*     UNIT (Centimeter, SI Linear) */
        PUT(0x35, 0x00);                /*     PHYSICAL_MINIMUM (0)         */
        PUT(0x09, 0x30);                /*     USAGE (X)                    */
        FtPut32(&b, 0x27, maxX);        /*     LOGICAL_MAXIMUM              */
        FtPut32(&b, 0x47, physX);       /*     PHYSICAL_MAXIMUM             */
        PUT(0x81, 0x02);                /*     INPUT (Data,Var,Abs)         */
        PUT(0x09, 0x31);                /*     USAGE (Y)                    */
        FtPut32(&b, 0x27, maxY);
        FtPut32(&b, 0x47, physY);
        PUT(0x81, 0x02);                /*     INPUT (Data,Var,Abs)         */
        PUT(0x45, 0x00);                /*     PHYSICAL_MAXIMUM (0)         */
        PUT(0x55, 0x00);                /*     UNIT_EXPONENT (0)            */
        PUT(0x65, 0x00);                /*     UNIT (None)                  */
        PUT(0xC0);                      /*   END_COLLECTION                 */
    }

    PUT(0x05, 0x0D);                    /*   USAGE_PAGE (Digitizers)        */
    PUT(0x55, 0x0C);                    /*   UNIT_EXPONENT (-4)             */
    PUT(0x66, 0x01, 0x10);              /*   UNIT (Seconds, SI Linear)      */
    PUT(0x47, 0xFF, 0xFF, 0x00, 0x00);  /*   PHYSICAL_MAXIMUM (65535)       */
    PUT(0x27, 0xFF, 0xFF, 0x00, 0x00);  /*   LOGICAL_MAXIMUM (65535)        */
    PUT(0x75, 0x10);                    /*   REPORT_SIZE (16)               */
    PUT(0x95, 0x01);                    /*   REPORT_COUNT (1)               */
    PUT(0x09, 0x56);                    /*   USAGE (Scan Time), 100 us      */
    PUT(0x81, 0x02);                    /*   INPUT (Data,Var,Abs)           */
    PUT(0x45, 0x00);                    /*   PHYSICAL_MAXIMUM (0)           */
    PUT(0x55, 0x00);                    /*   UNIT_EXPONENT (0)              */
    PUT(0x65, 0x00);                    /*   UNIT (None)                    */

    PUT(0x09, 0x54);                    /*   USAGE (Contact Count)          */
    PUT(0x25, FT_MAX_POINTS);           /*   LOGICAL_MAXIMUM (5)            */
    PUT(0x75, 0x08);                    /*   REPORT_SIZE (8)                */
    PUT(0x95, 0x01);                    /*   REPORT_COUNT (1)               */
    PUT(0x81, 0x02);                    /*   INPUT (Data,Var,Abs)           */

    PUT(0x85, FT_REPORT_ID_MAX_COUNT);  /*   REPORT_ID (2)                  */
    PUT(0x09, 0x55);                    /*   USAGE (Contact Count Maximum)  */
    PUT(0x25, FT_MAX_POINTS);           /*   LOGICAL_MAXIMUM (5)            */
    PUT(0xB1, 0x02);                    /*   FEATURE (Data,Var,Abs)         */
    PUT(0xC0);                          /* END_COLLECTION                   */

    if (b.Overflow) {
        return STATUS_BUFFER_OVERFLOW;
    }
    Ctx->DescriptorLength = (USHORT)b.Len;
    return STATUS_SUCCESS;
}

VOID
FtEvtVhfGetFeature(
    _In_ PVOID VhfClientContext,
    _In_ VHFOPERATIONHANDLE VhfOperationHandle,
    _In_opt_ PVOID VhfOperationContext,
    _In_ PHID_XFER_PACKET HidTransferPacket
    )
{
    NTSTATUS status = STATUS_NOT_SUPPORTED;
    FT_HID_FEATURE_MAX_COUNT *feature;

    UNREFERENCED_PARAMETER(VhfClientContext);
    UNREFERENCED_PARAMETER(VhfOperationContext);

    if (HidTransferPacket->reportId == FT_REPORT_ID_MAX_COUNT) {
        if (HidTransferPacket->reportBufferLen >= sizeof(FT_HID_FEATURE_MAX_COUNT)) {
            feature = (FT_HID_FEATURE_MAX_COUNT *)HidTransferPacket->reportBuffer;
            feature->ReportId = FT_REPORT_ID_MAX_COUNT;
            feature->ContactCountMaximum = FT_MAX_POINTS;
            status = STATUS_SUCCESS;
        } else {
            status = STATUS_BUFFER_TOO_SMALL;
        }
    }

    VhfAsyncOperationComplete(VhfOperationHandle, status);
}

static
NTSTATUS
FtSubmit(
    _In_ PFT_DEVICE_CONTEXT Ctx,
    _In_reads_(Count) const FT_HID_CONTACT *Contacts,
    _In_ ULONG Count,
    _In_ USHORT ScanTime
    )
{
    FT_HID_INPUT_REPORT report;
    HID_XFER_PACKET packet;
    NTSTATUS status;
    ULONG i;

    RtlZeroMemory(&report, sizeof(report));
    report.ReportId = FT_REPORT_ID_TOUCH;
    for (i = 0; i < Count && i < FT_MAX_POINTS; i++) {
        report.Contact[i] = Contacts[i];
    }
    report.ScanTime = ScanTime;
    report.ContactCount = (UCHAR)i;

    packet.reportBuffer = (PUCHAR)&report;
    packet.reportBufferLen = sizeof(report);
    packet.reportId = FT_REPORT_ID_TOUCH;

    status = VhfReadReportSubmit(Ctx->Vhf, &packet);
    if (!NT_SUCCESS(status) && Ctx->SubmitErrors++ < 10) {
        FT_LOG("VhfReadReportSubmit failed 0x%08X", status);
    }
    return status;
}

static
VOID
FtMakeContact(
    _Out_ FT_HID_CONTACT *Contact,
    _In_ const FT_POINT *Point,
    _In_ BOOLEAN Tip
    )
{
    Contact->Flags = Tip ? 1 : 0;
    Contact->ContactId = Point->Id;
    Contact->X = Point->X;
    Contact->Y = Point->Y;
}

static
LONG
FtFind(
    _In_reads_opt_(Count) const FT_POINT *Points,
    _In_ ULONG Count,
    _In_ UCHAR Id
    )
{
    ULONG i;

    if (Points == NULL) {
        return -1;
    }
    for (i = 0; i < Count; i++) {
        if (Points[i].Id == Id) {
            return (LONG)i;
        }
    }
    return -1;
}

/*
 * The scan time of the next frame, 100 us units, rolling over at 16 bits.
 * KeQueryInterruptTime only moves with the clock tick, up to 15.6 ms, so
 * two frames 10 ms apart could carry the same time: hence the precise one,
 * and never the same or an earlier value twice.
 */
static
USHORT
FtScanTime(
    _Inout_ PFT_DEVICE_CONTEXT Ctx
    )
{
    ULONG64 qpc;
    ULONGLONG t = KeQueryInterruptTimePrecise(&qpc) / 1000;

    if (t <= Ctx->LastScanTime) {
        t = Ctx->LastScanTime + 1;
    }
    Ctx->LastScanTime = t;
    return (USHORT)t;
}

/*
 * Tell Windows what changed between the contacts it knows (Down) and those
 * down now (Now). A contact that was down and is not any more is reported
 * once more with the tip switch clear, at the last position it had, which
 * is how Windows learns about a lift. A frame must not carry more contacts
 * than the maximum, or Windows drops the whole frame; when lifts and new
 * contacts together are more, the lifts go in a frame of their own first.
 *
 * Down changes only when the report was taken. If one is refused, Pending
 * stays set and the caller comes back: a lift that is lost here would leave
 * the contact down in Windows for good.
 *
 * Returns FALSE while something is still to be sent. Called with Ctx->Lock
 * held.
 */
BOOLEAN
FtSendPending(
    _In_ PFT_DEVICE_CONTEXT Ctx
    )
{
    FT_HID_CONTACT contacts[FT_MAX_POINTS];
    FT_POINT left[FT_MAX_POINTS];
    ULONG n, kept, added, i;
    LONG j;

    if (!Ctx->Pending || !Ctx->VhfStarted) {
        return TRUE;
    }

    /* Contacts that were down: still down (new position) or lifted. */
    n = 0;
    kept = 0;
    for (i = 0; i < Ctx->DownCount; i++) {
        j = FtFind(Ctx->Now, Ctx->NowCount, Ctx->Down[i].Id);
        if (j >= 0) {
            FtMakeContact(&contacts[n++], &Ctx->Now[j], TRUE);
            left[kept++] = Ctx->Now[j];
        } else {
            FtMakeContact(&contacts[n++], &Ctx->Down[i], FALSE);
        }
    }
    added = Ctx->NowCount - kept;

    if (n + added > FT_MAX_POINTS) {
        /* Lifts and moves first; then only the new ones are left to add. */
        if (!NT_SUCCESS(FtSubmit(Ctx, contacts, n, FtScanTime(Ctx)))) {
            return FALSE;
        }
        RtlCopyMemory(Ctx->Down, left, kept * sizeof(left[0]));
        Ctx->DownCount = kept;
        for (n = 0; n < kept; n++) {
            FtMakeContact(&contacts[n], &left[n], TRUE);
        }
    }

    for (i = 0; i < Ctx->NowCount && n < FT_MAX_POINTS; i++) {
        if (FtFind(Ctx->Down, Ctx->DownCount, Ctx->Now[i].Id) < 0) {
            FtMakeContact(&contacts[n++], &Ctx->Now[i], TRUE);
        }
    }

    /* Nothing down before and nothing now: no report at all. */
    if (n != 0 && !NT_SUCCESS(FtSubmit(Ctx, contacts, n, FtScanTime(Ctx)))) {
        return FALSE;
    }

    RtlCopyMemory(Ctx->Down, Ctx->Now, Ctx->NowCount * sizeof(Ctx->Now[0]));
    Ctx->DownCount = Ctx->NowCount;
    Ctx->Pending = FALSE;
    return TRUE;
}

/*
 * One controller frame: the contacts now down, each ID once. Called with
 * Ctx->Lock held.
 */
VOID
FtReportFrame(
    _In_ PFT_DEVICE_CONTEXT Ctx,
    _In_reads_opt_(Count) const FT_POINT *Now,
    _In_ ULONG Count
    )
{
    if (Now == NULL) {
        Count = 0;
    }
    if (Count > FT_MAX_POINTS) {
        Count = FT_MAX_POINTS;
    }
    if (Count != 0) {
        RtlCopyMemory(Ctx->Now, Now, Count * sizeof(Now[0]));
    }
    Ctx->NowCount = Count;
    Ctx->Pending = TRUE;
    (void)FtSendPending(Ctx);
}
