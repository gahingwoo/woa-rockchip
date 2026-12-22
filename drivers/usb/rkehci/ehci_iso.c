/*
 * ehci_iso.c - isochronous streams of rkehci's EHCI core (ehci_core.h)
 *
 * Each stream has one descriptor for each of 32 frames: an iTD (high speed)
 * or an siTD (full speed through a hub's transaction translator). It is
 * linked into every frame of that number modulo 32 when the endpoint is
 * scheduled and stays there; a frame is started only by storing the active
 * bits of its descriptor, and an inactive one is passed over. So nothing is
 * linked or unlinked while a stream runs.
 *
 * Rules that keep software and controller apart:
 * - The controller may have fetched the running frame and the next one
 *   (EHCI 4.7.2.1). A descriptor is written only for a frame at least two
 *   away; a packet that is too late for that is reported as late.
 * - Results are taken when the active bits are gone, or when the frame has
 *   passed. What is still active then was missed by the controller; it is
 *   reported and cleared before the frame number comes round again.
 *
 * A request ends when all its packets have a result, so time alone ends it:
 * an unplugged device or a missed micro-frame cannot hang one.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "ehci_core.h"

#define LEAD            2       /* frames: the first one that is safe to write */
#define FRESH_LEAD      3       /* where a stream starts */
#define IOC_EVERY       8       /* frames, besides the end of each request */
#define START_RANGE     1024    /* USBD_ISO_START_FRAME_RANGE */
#define SPLIT_BYTES     188     /* one micro-frame of a full speed bus */

/* ---- Memory ---- */

static EU32 DescOff(EU32 Iso, EU32 Index)
{
    return EHCI_OFF_ISO + (Iso * EHCI_ISO_FRAMES + Index) * EHCI_ISO_STRIDE;
}

static EU32 DescRd(EHCI_CORE *C, EU32 Iso, EU32 Index, EU32 Word)
{
    return EhciDevRd(C->Desc + DescOff(Iso, Index) + Word);
}

static void DescWr(EHCI_CORE *C, EU32 Iso, EU32 Index, EU32 Word, EU32 Value)
{
    EhciDevWr(C->Desc + DescOff(Iso, Index) + Word, Value);
}

static EU32 BounceAt(EHCI_ISO *I, EU32 Offset)
{
    return I->Slot[Offset / EHCI_SLOT_BYTES].Pa + Offset % EHCI_SLOT_BYTES;
}

/* Between a client buffer and bounce memory, whose slots need not be neighbours. */
static void CopyPacket(EHCI_CORE *C, EHCI_ISO *I, EHCI_ISO_REQ *R, EU32 Bounce, EU32 Offset,
                       EU32 Length, int ToDevice)
{
    while (Length) {
        EU32 n = EHCI_SLOT_BYTES - Bounce % EHCI_SLOT_BYTES;

        if (n > Length)
            n = Length;
        EhciOsIsoCopy(C->Os, R, I->Slot[Bounce / EHCI_SLOT_BYTES].Va + Bounce % EHCI_SLOT_BYTES,
                      Offset, n, ToDevice);
        Bounce += n;
        Offset += n;
        Length -= n;
    }
}

/* Bytes between the buffers of two frames: whole pages, or a part of one page. */
static EU32 FrameStride(EU32 Speed, EU32 MaxPacket, EU32 Mult, EU32 Interval)
{
    EU32 bytes = MaxPacket * Mult, stride = 64;

    if (Speed == EHCI_SPEED_HIGH && Interval < 4)
        bytes *= 8u >> (Interval ? Interval - 1 : 0);
    if (bytes > 4096)
        return (bytes + 4095) / 4096 * 4096;
    while (stride < bytes)
        stride *= 2;
    return stride;
}

EU32 EhciIsoSlots(EU32 Speed, EU32 MaxPacket, EU32 Mult, EU32 Interval)
{
    if (!MaxPacket)
        return 0;
    return (FrameStride(Speed, MaxPacket, Mult, Interval) * EHCI_ISO_FRAMES + EHCI_SLOT_BYTES - 1) /
           EHCI_SLOT_BYTES;
}

/* ---- Descriptors ---- */

static void ClearFrame(EHCI_CORE *C, EHCI_ISO *I, EU32 Index)
{
    EU32 iso = (EU32)(I - C->Iso), n;

    if (I->Split) {
        DescWr(C, iso, Index, EHCI_SITD_STATE, 0);
    } else {
        for (n = 0; n < I->PerFrame; n++)
            DescWr(C, iso, Index, EHCI_ITD_TOKEN(I->Uframe[n]), 0);
    }
}

/* Everything that stays the same while the endpoint is scheduled. It is in no schedule. */
void EhciIsoPrepare(EHCI_CORE *C, EU32 Pipe)
{
    EHCI_PIPE *P = &C->Pipes[Pipe];
    EHCI_ISO *I = &C->Iso[P->Iso];
    EU32 i, n, u, iso = P->Iso;

    I->Split = P->Speed != EHCI_SPEED_HIGH;
    I->Stride = FrameStride(P->Speed, P->MaxPacket, P->Mult, P->Interval);
    I->MaxBytes = (EU32)P->MaxPacket * P->Mult;
    I->PerFrame = 0;
    for (u = 0; u < 8 && !I->Split; u++)
        if (P->SMask >> u & 1)
            I->Uframe[I->PerFrame++] = (EU8)u;
    if (I->Split)
        I->PerFrame = 1;
    I->RecordHead = I->RecordCount = 0;
    I->Fresh = !I->First;

    for (i = 0; i < EHCI_ISO_FRAMES; i++) {
        EU32 base = BounceAt(I, i * I->Stride) & ~0xFFFu;

        for (n = 0; n < EHCI_ISO_STRIDE; n += 4)
            DescWr(C, iso, i, n, n ? 0 : EHCI_T);
        if (I->Split) {
            DescWr(C, iso, i, EHCI_SITD_CHAR, (P->In ? 1u << 31 : 0) | (EU32)P->HubPort << 24 |
                   (EU32)P->HubAddress << 16 | (EU32)P->Endpoint << 8 | P->Address);
            DescWr(C, iso, i, EHCI_SITD_MASK, (EU32)P->CMask << 8 | P->SMask);
            DescWr(C, iso, i, EHCI_SITD_BACK, EHCI_T);
            continue;
        }
        for (n = 0; n < 7; n++) {
            EU32 page = n * 4096 < I->Stride ? BounceAt(I, i * I->Stride + n * 4096) & ~0xFFFu : base;

            if (n == 0)
                page |= (EU32)P->Endpoint << 8 | P->Address;
            else if (n == 1)
                page |= (P->In ? 1u << 11 : 0) | P->MaxPacket;
            else if (n == 2)
                page |= P->Mult;
            DescWr(C, iso, i, EHCI_ITD_BUF(n), page);
        }
    }
    EhciOsBarrier();
}

/* Give one frame of a request to the controller. */
static void StartFrame(EHCI_CORE *C, EHCI_ISO *I, EHCI_ISO_REQ *R, EU32 Frame)
{
    EU32 iso = (EU32)(I - C->Iso), index = Frame % EHCI_ISO_FRAMES, at = index * I->Stride, n;
    EU32 token[8], first = R->Filled;
    int in = C->Pipes[I->Pipe].In;
    int ioc = first + I->PerFrame >= R->Packets || ++I->SinceIoc >= IOC_EVERY;
    EHCI_ISO_RECORD *rec = &I->Record[(I->RecordHead + I->RecordCount) % EHCI_ISO_FRAMES];

    if (ioc)
        I->SinceIoc = 0;
    for (n = 0; n < I->PerFrame; n++) {
        EU32 offset, len = EhciOsIsoPacket(C->Os, R, first + n, &offset);
        EU32 bounce = at + n * I->MaxBytes, page = (at & 0xFFF) + n * I->MaxBytes;

        if (len > I->MaxBytes)
            len = I->MaxBytes;
        if (!in)
            CopyPacket(C, I, R, bounce, offset, len, 1);
        if (I->Split) {
            EU32 parts = len ? (len + SPLIT_BYTES - 1) / SPLIT_BYTES : 1, pa = BounceAt(I, at);

            DescWr(C, iso, index, EHCI_SITD_BUF0, pa);
            DescWr(C, iso, index, EHCI_SITD_BUF1, (pa & ~0xFFFu) |
                   (in ? 0 : (parts > 1 ? EHCI_SITD_TP_BEGIN : 0) | parts));
            token[0] = EHCI_SITD_ACTIVE | len << 16 | (ioc ? EHCI_SITD_IOC : 0);
        } else {
            token[n] = EHCI_ITD_ACTIVE | len << 16 | (page >> 12) << 12 | (page & 0xFFF) |
                       (ioc && n + 1 == I->PerFrame ? EHCI_ITD_IOC : 0);
        }
    }
    rec->Frame = Frame;
    rec->First = first;
    rec->Req = R;
    I->RecordCount++;
    R->Filled += I->PerFrame;

    EhciOsBarrier();
    for (n = 0; n < I->PerFrame; n++)
        DescWr(C, iso, index, I->Split ? EHCI_SITD_STATE : EHCI_ITD_TOKEN(I->Uframe[n]), token[n]);
    EhciOsBarrier();
}

/* ---- Results ---- */

static void PacketDone(EHCI_CORE *C, EHCI_ISO_REQ *R, EU32 Packet, EHCI_RESULT Result, EU32 Length)
{
    R->Completed++;
    if (Result != EhciOk)
        R->Errors++;
    R->Bytes += Length;
    EhciOsIsoPacketDone(C->Os, R, Packet, Result, Length);
}

static void TakeFrame(EHCI_CORE *C, EHCI_ISO *I, EHCI_ISO_RECORD *Rec)
{
    EU32 iso = (EU32)(I - C->Iso), index = Rec->Frame % EHCI_ISO_FRAMES, n;
    int in = C->Pipes[I->Pipe].In;

    for (n = 0; n < I->PerFrame; n++) {
        EU32 offset, asked = EhciOsIsoPacket(C->Os, Rec->Req, Rec->First + n, &offset), got, t;
        EHCI_RESULT result = EhciOk;

        if (asked > I->MaxBytes)
            asked = I->MaxBytes;
        if (I->Split) {
            t = DescRd(C, iso, index, EHCI_SITD_STATE);
            got = (t >> 16 & 0x3FF) <= asked ? asked - (t >> 16 & 0x3FF) : 0;
            if (t & EHCI_SITD_ACTIVE)
                result = EhciNotAccessed;
            else if (t & EHCI_TOK_BABBLE)
                result = EhciBabble;
            else if (t & EHCI_TOK_DBE)
                result = EhciBufferError;
            else if (t & EHCI_TOK_MMF)
                result = EhciMissedFrame;
            else if (t & (EHCI_TOK_XACT | EHCI_SITD_ERR))
                result = EhciXactError;
        } else {
            t = DescRd(C, iso, index, EHCI_ITD_TOKEN(I->Uframe[n]));
            got = t >> 16 & 0xFFF;
            if (got > asked)
                got = asked;
            if (t & EHCI_ITD_ACTIVE)
                result = EhciNotAccessed;
            else if (t & EHCI_ITD_BABBLE)
                result = EhciBabble;
            else if (t & EHCI_ITD_DBE)
                result = EhciBufferError;
            else if (t & EHCI_ITD_XACT)
                result = EhciXactError;
        }
        if (result != EhciOk)
            got = 0;
        else if (!in)
            got = asked;            /* the controller does not count what it sent */
        if (got && in) {
            EhciOsBarrier();        /* the data is read after the token */
            CopyPacket(C, I, Rec->Req, index * I->Stride + n * I->MaxBytes, offset, got, 0);
        }
        PacketDone(C, Rec->Req, Rec->First + n, result, got);
    }
}

static int StillActive(EHCI_CORE *C, EHCI_ISO *I, EU32 Index)
{
    EU32 iso = (EU32)(I - C->Iso), n;

    if (I->Split)
        return (DescRd(C, iso, Index, EHCI_SITD_STATE) & EHCI_SITD_ACTIVE) != 0;
    for (n = 0; n < I->PerFrame; n++)
        if (DescRd(C, iso, Index, EHCI_ITD_TOKEN(I->Uframe[n])) & EHCI_ITD_ACTIVE)
            return 1;
    return 0;
}

static void Harvest(EHCI_CORE *C, EHCI_ISO *I)
{
    EU32 uframe, now = EhciCoreNow(C, &uframe);

    while (I->RecordCount) {
        EHCI_ISO_RECORD *rec = &I->Record[I->RecordHead];
        EU32 index = rec->Frame % EHCI_ISO_FRAMES;
        int age = (int)(now - rec->Frame), passed = age > 1 || (age == 1 && uframe >= 1);

        if (!passed && (rec->Req ? StillActive(C, I, index) : !rec->Cleared))
            break;
        if (rec->Req)
            TakeFrame(C, I, rec);
        ClearFrame(C, I, index);
        I->RecordHead = (EU8)((I->RecordHead + 1) % EHCI_ISO_FRAMES);
        I->RecordCount--;
    }
}

static void Unqueue(EHCI_ISO *I, EHCI_ISO_REQ *R)
{
    EHCI_ISO_REQ **at = &I->First, *last = 0;

    while (*at && *at != R) {
        last = *at;
        at = &(*at)->Next;
    }
    if (!*at)
        return;
    *at = R->Next;
    if (I->Last == R)
        I->Last = last;
    if (I->Fill == R)
        I->Fill = R->Next;
    R->Queued = 0;
}

/* In the order they were sent. */
static void Finish(EHCI_CORE *C, EHCI_ISO *I)
{
    while (I->First && I->First->Completed == I->First->Packets) {
        EHCI_ISO_REQ *R = I->First;

        Unqueue(I, R);
        R->Result = EhciOk;
        EhciOsIsoDone(C->Os, R);
    }
}

/* ---- Queueing ---- */

static void Fill(EHCI_CORE *C, EHCI_ISO *I)
{
    EHCI_PIPE *P = &C->Pipes[I->Pipe];
    EU32 now = EhciCoreNow(C, 0), n;

    while (I->Fill && P->Qh == QhLinked) {
        EHCI_ISO_REQ *R = I->Fill;
        EU32 frame = R->StartFrame + R->Filled / I->PerFrame * P->Period;

        if (R->Filled == R->Packets) {
            I->Fill = R->Next;
            continue;
        }
        if ((int)(frame - now) < LEAD) {
            for (n = 0; n < I->PerFrame; n++)
                PacketDone(C, R, R->Filled++, EhciLate, 0);
            continue;
        }
        /* The descriptor's last use must be over, and its number not yet round again. */
        if ((int)(frame - now) >= EHCI_ISO_FRAMES - 1 || I->RecordCount == EHCI_ISO_FRAMES ||
            (I->RecordCount && frame - I->Record[I->RecordHead].Frame >= EHCI_ISO_FRAMES))
            break;
        StartFrame(C, I, R, frame);
    }
}

/* Every stream, from interrupts and ticks. 1: requests are waiting for time to pass. */
int EhciIsoService(EHCI_CORE *C)
{
    int waiting = 0;
    EU32 i;

    for (i = 0; i < EHCI_ISO_PIPES; i++) {
        EHCI_ISO *I = &C->Iso[i];

        if (I->Pipe == EHCI_NONE || (!I->First && !I->RecordCount))
            continue;
        if (C->Pipes[I->Pipe].Qh != QhLinked) {
            waiting |= I->First != 0;       /* it comes back in a moment */
            continue;
        }
        Harvest(C, I);
        Fill(C, I);
        Finish(C, I);
        if (I->First || I->RecordCount)
            waiting = 1;
    }
    return waiting;
}

EHCI_ISO_STATUS EhciIsoSubmit(EHCI_CORE *C, EU32 Pipe, EHCI_ISO_REQ *R, EU32 Packets, int Asap,
                              EU32 StartFrameNumber)
{
    EHCI_PIPE *P = &C->Pipes[Pipe];
    EHCI_ISO *I;
    EU32 now, start, off;

    if (!P->InUse || P->Type != EHCI_TYPE_ISO || P->Iso == EHCI_ISO_NONE || !P->WantLinked ||
        !C->Running)
        return EhciIsoNotReady;     /* on its way back into the schedule is fine, Fill waits */
    I = &C->Iso[P->Iso];
    if (!Packets || Packets > EHCI_ISO_MAX_PACKETS || Packets % I->PerFrame)
        return EhciIsoBadCount;     /* whole frames only, as USBD asks for */

    now = EhciCoreNow(C, 0);
    if (Asap) {
        /* Right behind the last request, or soon if that is over or none was. */
        start = I->NextFrame;
        if (I->Fresh || (int)(start - now) < LEAD)
            start = now + FRESH_LEAD;
    } else {
        start = StartFrameNumber;
        if ((int)(start - now) > START_RANGE || (int)(start - now) < -START_RANGE ||
            (I->First && (int)(start - I->NextFrame) < 0))
            return EhciIsoBadStart;
    }
    off = (start - P->Phase) & (P->Period - 1u);
    if (off)
        start += P->Period - off;

    R->Next = 0;
    R->Pipe = Pipe;
    R->Packets = Packets;
    R->Filled = R->Completed = R->Errors = R->Bytes = 0;
    R->StartFrame = start;
    R->Result = EhciOk;
    R->Queued = 1;
    I->NextFrame = start + Packets / I->PerFrame * P->Period;
    I->Fresh = 0;
    if (I->Last)
        I->Last->Next = R;
    else
        I->First = R;
    I->Last = R;
    if (!I->Fill)
        I->Fill = R;
    Fill(C, I);
    /* Wholly in the past it is over already, but it ends from EhciIsoService. */
    EhciOsArmTick(C->Os, EHCI_ISO_TICK_MS);
    return EhciIsoStarted;
}

/* Take one request off, now. Frames the controller may have fetched run out into bounce memory. */
static void Remove(EHCI_CORE *C, EHCI_ISO *I, EHCI_ISO_REQ *R, EHCI_RESULT Why)
{
    EU32 now = C->Running ? EhciCoreNow(C, 0) : 0, i;

    for (i = 0; i < I->RecordCount; i++) {
        EHCI_ISO_RECORD *rec = &I->Record[(I->RecordHead + i) % EHCI_ISO_FRAMES];

        if (rec->Req != R)
            continue;
        rec->Req = 0;
        rec->Cleared = !C->Running || (int)(rec->Frame - now) >= LEAD;
        if (rec->Cleared)
            ClearFrame(C, I, rec->Frame % EHCI_ISO_FRAMES);
    }
    while (I->RecordCount) {
        EHCI_ISO_RECORD *rec = &I->Record[(I->RecordHead + I->RecordCount - 1) % EHCI_ISO_FRAMES];

        if (rec->Req || !rec->Cleared)
            break;
        I->RecordCount--;
    }
    Unqueue(I, R);
    if (!I->First)
        I->Fresh = 1;
    R->Result = Why;
    EhciOsIsoDone(C->Os, R);
}

void EhciIsoCancel(EHCI_CORE *C, EHCI_ISO_REQ *R, EHCI_RESULT Why)
{
    EHCI_ISO *I = &C->Iso[C->Pipes[R->Pipe].Iso];

    if (!R->Queued)
        return;
    if (C->Running) {
        Harvest(C, I);
        Finish(C, I);           /* it may be over */
        if (!R->Queued)
            return;
    }
    Remove(C, I, R, Why);
}

void EhciIsoCancelAll(EHCI_CORE *C, EU32 Pipe, EHCI_RESULT Why)
{
    EHCI_ISO *I;

    if (C->Pipes[Pipe].Iso == EHCI_ISO_NONE)
        return;
    I = &C->Iso[C->Pipes[Pipe].Iso];
    while (I->First)
        EhciIsoCancel(C, I->First, Why);
}

/* ---- Endpoints ---- */

int EhciIsoAttach(EHCI_CORE *C, EU32 Pipe, const EHCI_SLOT *Slots, EU32 Count)
{
    EU32 i, n;

    for (i = 0; i < EHCI_ISO_PIPES; i++) {
        EHCI_ISO *I = &C->Iso[i];

        if (I->Pipe != EHCI_NONE)
            continue;
        if (!Count || Count > EHCI_ISO_SLOTS)
            return 0;
        for (n = 0; n < Count; n++)
            I->Slot[n] = Slots[n];
        I->Pipe = (EU16)Pipe;
        I->First = I->Last = I->Fill = 0;
        I->RecordHead = I->RecordCount = I->SinceIoc = 0;
        I->Fresh = 1;
        C->Pipes[Pipe].Iso = (EU8)i;
        return 1;
    }
    return 0;
}
