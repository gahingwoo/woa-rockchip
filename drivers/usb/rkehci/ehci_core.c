/*
 * ehci_core.c - the EHCI 1.0 controller logic of rkehci (ehci_core.h)
 *
 * How the queues avoid races with the controller:
 *
 * - Every queue ends in an inactive qTD, the pipe's free anchor. A transfer
 *   is written into it, and storing its token, last and with one 32-bit
 *   store, is what starts it. The QH overlay is not touched for that. All
 *   qTDs of the transfer have the other anchor as Alternate Next, so a short
 *   packet and a normal end both leave the controller at the new end of the
 *   queue (EHCI 4.10.2).
 * - A QH is only rewritten after it has left the schedule: out of the async
 *   ring and past the Async Advance doorbell (4.8.2), or two frames out of
 *   the periodic tree. Errors, cancels and timeouts all take that way. The
 *   two exceptions, the endpoint words and the token of a pipe that has
 *   nothing to run, are single stores to words the controller only reads
 *   then.
 *
 * sunxi_ehci (THIRD_PARTY.md) was read for the pitfalls it met on hardware;
 * the schedule here is a different one.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "ehci_core.h"

#define DOORBELL_POLL_MS    10
#define DOORBELL_LOST_MS    100
#define RESET_MS            52      /* TDRSTR is 50 (USB 2.0 7.1.7.5); the clock counts whole ms */
#define RESUME_MS           22      /* TDRSMDN is 20 */
#define SETTLE_MS           3
#define UFRAME_LIMIT        1600    /* 100 of 125 us, in 1/16 us (USB 2.0 5.7.4) */

/* ---- Accessors ---- */

static EU32 OpRd(EHCI_CORE *C, EU32 Reg)
{
    return EhciOsRead(C->Os, C->OpBase + Reg);
}

static void OpWr(EHCI_CORE *C, EU32 Reg, EU32 Value)
{
    EhciOsWrite(C->Os, C->OpBase + Reg, Value);
}

/* EHCI_HEAD or a pipe number. */
static EU32 QhOff(EU32 Qh)
{
    return Qh == EHCI_HEAD ? EHCI_OFF_HEAD : EHCI_OFF_PIPES + Qh * EHCI_PIPE_STRIDE;
}

static EU32 QhPa(EHCI_CORE *C, EU32 Qh)
{
    return C->DescPa + QhOff(Qh);
}

static EU32 QhRd(EHCI_CORE *C, EU32 Qh, EU32 Word)
{
    return EhciDevRd(C->Desc + QhOff(Qh) + Word);
}

static void QhWr(EHCI_CORE *C, EU32 Qh, EU32 Word, EU32 Value)
{
    EhciDevWr(C->Desc + QhOff(Qh) + Word, Value);
}

static EU32 TdOff(EU32 Pipe, EU32 Td)
{
    return EHCI_OFF_PIPES + Pipe * EHCI_PIPE_STRIDE + EHCI_PIPE_OFF_TD + Td * EHCI_TD_SIZE;
}

static EU32 TdPa(EHCI_CORE *C, EU32 Pipe, EU32 Td)
{
    return C->DescPa + TdOff(Pipe, Td);
}

static EU32 TdRd(EHCI_CORE *C, EU32 Pipe, EU32 Td, EU32 Word)
{
    return EhciDevRd(C->Desc + TdOff(Pipe, Td) + Word);
}

static void TdWr(EHCI_CORE *C, EU32 Pipe, EU32 Td, EU32 Word, EU32 Value)
{
    EhciDevWr(C->Desc + TdOff(Pipe, Td) + Word, Value);
}

static EU32 PipeNo(EHCI_CORE *C, EHCI_PIPE *P)
{
    return (EU32)(P - C->Pipes);
}

/* A has reached or passed B, on a counter that wraps. */
static int Reached(EU32 A, EU32 B)
{
    return (int)(A - B) >= 0;
}

/* ---- Transfers ---- */

/* The qTD the controller has to continue with. */
static EU32 FirstTd(EHCI_PIPE *P)
{
    return P->FlightCount ? P->Flight[P->FlightHead].Td : P->Anchor;
}

static void AddFlight(EHCI_PIPE *P, EU32 Td, EU32 Slot, int Data, EU32 Offset, EU32 Length)
{
    EHCI_FLIGHT *f = &P->Flight[(P->FlightHead + P->FlightCount) % EHCI_PIPE_TDS];

    f->Td = (EU8)Td;
    f->Slot = (EU8)Slot;
    f->Data = (EU8)Data;
    f->Offset = Offset;
    f->Length = Length;
    P->FlightCount++;
}

/* An inactive qTD that leads nowhere. */
static void WriteEndTd(EHCI_CORE *C, EU32 Pipe, EU32 Td)
{
    TdWr(C, Pipe, Td, EHCI_TD_TOKEN, 0);
    TdWr(C, Pipe, Td, EHCI_TD_NEXT, EHCI_T);
    TdWr(C, Pipe, Td, EHCI_TD_ALT, EHCI_T);
}

/* The token goes last: the qTD may be the one the controller waits at. */
static void WriteTd(EHCI_CORE *C, EU32 Pipe, EU32 Td, EU32 Next, EU32 Alt, EU32 Token, EU32 Pa)
{
    EU32 i;

    TdWr(C, Pipe, Td, EHCI_TD_NEXT, Next);
    TdWr(C, Pipe, Td, EHCI_TD_ALT, Alt);
    TdWr(C, Pipe, Td, EHCI_TD_BUF(0), Pa);
    for (i = 1; i < 5; i++)
        TdWr(C, Pipe, Td, EHCI_TD_BUF(i), Pa ? (Pa & ~0xFFFu) + i * 4096 : 0);
    EhciOsBarrier();
    TdWr(C, Pipe, Td, EHCI_TD_TOKEN, Token | EHCI_TOK_ACTIVE | EHCI_TOK_CERR_3);
    EhciOsBarrier();
}

/* Bulk and interrupt: fill the free slots with the next pieces. */
static void FillChunks(EHCI_CORE *C, EHCI_PIPE *P)
{
    EU32 pipe = PipeNo(C, P);
    EU32 end = TdPa(C, pipe, P->Anchor ^ 1u);
    /* Every piece but the last is whole packets, or it would end as a short one. */
    EU32 most = EHCI_SLOT_BYTES / P->MaxPacket * P->MaxPacket;

    while (!P->QueuedAll && P->FlightCount < P->Slots) {
        EU32 len = P->Length - P->Queued, td = P->Tail, slot = P->SlotNext, offset = P->Queued;
        EU32 pa = P->BouncePa + slot * EHCI_SLOT_BYTES, next = end;

        if (len > most)
            len = most;
        P->Queued += len;
        P->QueuedAll = P->Queued == P->Length;
        if (!P->QueuedAll) {
            P->Tail = (EU8)(2 + P->RingNext);
            P->RingNext = (EU8)((P->RingNext + 1) % EHCI_RING_TDS);
            WriteEndTd(C, pipe, P->Tail);
            next = TdPa(C, pipe, P->Tail);
        }
        P->SlotNext = (EU8)((P->SlotNext + 1) % P->Slots);

        if (len && !P->XferIn)
            EhciOsCopy(C->Os, pipe, P->Bounce + slot * EHCI_SLOT_BYTES, offset, len, 1);
        AddFlight(P, td, slot, 1, offset, len);
        WriteTd(C, pipe, td, next, end,
                (P->XferIn ? EHCI_TOK_PID_IN : EHCI_TOK_PID_OUT) | EHCI_TOK_IOC | EHCI_TOK_BYTES(len), pa);
    }
}

/* SETUP, an optional DATA stage, STATUS: written back to front, SETUP starts it. */
static void QueueControl(EHCI_CORE *C, EHCI_PIPE *P, const EU8 *Setup)
{
    EU32 pipe = PipeNo(C, P), end = TdPa(C, pipe, P->Anchor ^ 1u), len = P->Length;
    EU32 setupPa = C->DescPa + EHCI_OFF_PIPES + pipe * EHCI_PIPE_STRIDE + EHCI_PIPE_OFF_SETUP;
    EU8 *setupVa = C->Desc + EHCI_OFF_PIPES + pipe * EHCI_PIPE_STRIDE + EHCI_PIPE_OFF_SETUP;
    EU32 data = 2, status = 3, i;

    for (i = 0; i < 8; i += 4)
        EhciDevWr(setupVa + i, (EU32)Setup[i] | (EU32)Setup[i + 1] << 8 |
                  (EU32)Setup[i + 2] << 16 | (EU32)Setup[i + 3] << 24);
    if (len && !P->XferIn)
        EhciOsCopy(C->Os, pipe, P->Bounce, 0, len, 1);

    AddFlight(P, P->Anchor, 0, 0, 0, 8);
    if (len)
        AddFlight(P, data, 0, 1, 0, len);
    AddFlight(P, status, 0, 0, 0, 0);
    P->Queued = len;
    P->QueuedAll = 1;

    WriteTd(C, pipe, status, end, end,
            (len && P->XferIn ? EHCI_TOK_PID_OUT : EHCI_TOK_PID_IN) | EHCI_TOK_DT | EHCI_TOK_IOC, 0);
    if (len)
        /* A short IN goes on with the status stage. */
        WriteTd(C, pipe, data, TdPa(C, pipe, status), TdPa(C, pipe, status),
                (P->XferIn ? EHCI_TOK_PID_IN : EHCI_TOK_PID_OUT) | EHCI_TOK_DT | EHCI_TOK_BYTES(len),
                P->BouncePa);
    WriteTd(C, pipe, P->Anchor, TdPa(C, pipe, len ? data : status), EHCI_T,
            EHCI_TOK_PID_SETUP | EHCI_TOK_BYTES(8), setupPa);
}

/* Take the first qTD off the books, its token is final. 1: it was a short data stage. */
static int RetireFlight(EHCI_CORE *C, EHCI_PIPE *P, EU32 Token)
{
    EHCI_FLIGHT f = P->Flight[P->FlightHead];
    EU32 left = EHCI_TOK_LEFT(Token), n;

    P->FlightHead = (EU8)((P->FlightHead + 1) % EHCI_PIPE_TDS);
    P->FlightCount--;
    if (!f.Data)
        return 0;
    n = left <= f.Length ? f.Length - left : 0;
    if (n && P->XferIn) {
        EhciOsBarrier();        /* the data is read after the token */
        EhciOsCopy(C->Os, PipeNo(C, P), P->Bounce + f.Slot * EHCI_SLOT_BYTES, f.Offset, n, 0);
    }
    P->Done += n;
    return n < f.Length;
}

static void DropFlights(EHCI_CORE *C, EHCI_PIPE *P)
{
    while (P->FlightCount) {
        TdWr(C, PipeNo(C, P), P->Flight[P->FlightHead].Td, EHCI_TD_TOKEN, 0);
        P->FlightHead = (EU8)((P->FlightHead + 1) % EHCI_PIPE_TDS);
        P->FlightCount--;
    }
}

static void EndTransfer(EHCI_CORE *C, EHCI_PIPE *P, EHCI_RESULT Result)
{
    DropFlights(C, P);
    P->Active = 0;
    P->Aborting = 0;
    P->Anchor = (EU8)(P->Anchor ^ 1);
    P->Result = Result;
}

/*
 * A halted qTD: the retry counter tells a STALL (retries left) from a
 * transaction that failed three times. The error bits alone do not: they
 * also record a retry that worked.
 */
static EHCI_RESULT ResultOf(EU32 Token)
{
    if (Token & EHCI_TOK_BABBLE)
        return EhciBabble;
    if (EHCI_TOK_CERR(Token) && !(Token & (EHCI_TOK_MMF | EHCI_TOK_DBE)))
        return EhciStall;
    if (Token & EHCI_TOK_DBE)
        return EhciBufferError;
    if (Token & EHCI_TOK_MMF)
        return EhciMissedFrame;
    return EhciXactError;
}

static void ScanPipe(EHCI_CORE *C, EHCI_PIPE *P)
{
    EU32 pipe = PipeNo(C, P);

    if (!P->Active || P->Aborting)
        return;
    while (P->FlightCount) {
        EU32 token = TdRd(C, pipe, P->Flight[P->FlightHead].Td, EHCI_TD_TOKEN);

        if (token & EHCI_TOK_ACTIVE)
            break;
        if (token & EHCI_TOK_HALTED) {
            C->Errors++;
            C->LastErrorToken = token;
            C->LastErrorPipe = pipe;
            P->Halted = P->Type != EHCI_TYPE_CONTROL;
            EhciPipeAbort(C, pipe, ResultOf(token));
            return;
        }
        if ((RetireFlight(C, P, token) && P->Type != EHCI_TYPE_CONTROL) ||
            (!P->FlightCount && P->QueuedAll)) {
            EndTransfer(C, P, EhciOk);
            EhciOsTransferDone(C->Os, pipe);
            return;
        }
    }
    if (!P->QueuedAll)
        FillChunks(C, P);
}

/* The controller has let go of the QH: what did the aborted transfer still move? */
static void HarvestAbort(EHCI_CORE *C, EHCI_PIPE *P)
{
    EU32 pipe = PipeNo(C, P);
    EHCI_RESULT result = P->AbortResult;

    while (P->FlightCount) {
        EU32 td = P->Flight[P->FlightHead].Td;
        EU32 token = TdRd(C, pipe, td, EHCI_TD_TOKEN);

        if (token & EHCI_TOK_ACTIVE) {
            /* Stopped in the middle of it: the overlay has the count. */
            token = QhRd(C, pipe, EHCI_QH_TOKEN);
            if ((QhRd(C, pipe, EHCI_QH_CURRENT) & EHCI_PTR_MASK) == TdPa(C, pipe, td) &&
                (token & EHCI_TOK_ACTIVE)) {
                TdWr(C, pipe, td, EHCI_TD_TOKEN, 0);
                (void)RetireFlight(C, P, token);
            }
            break;
        }
        if (token & EHCI_TOK_HALTED) {
            (void)RetireFlight(C, P, token);
            break;
        }
        if ((RetireFlight(C, P, token) && P->Type != EHCI_TYPE_CONTROL) ||
            (!P->FlightCount && P->QueuedAll)) {
            result = EhciOk;    /* it was over before the abort */
            break;
        }
    }
    EndTransfer(C, P, result);
}

/* ---- Periodic placement ---- */

static EU32 HsCost(EU32 Bytes)
{
    /* 60 bytes a microsecond, 7/6 for bit stuffing, 60 bytes for tokens and gaps */
    return (Bytes * 7 / 6 + 60) * 16 / 60;
}

static int SharesFrames(const EHCI_PIPE *P, EU32 Period, EU32 Phase)
{
    EU32 m = P->Period < Period ? P->Period : Period;

    return (P->Phase & (m - 1)) == (Phase & (m - 1));
}

/* The fullest micro-frame if the pipe went here. */
static EU32 PeakLoad(EHCI_CORE *C, EHCI_PIPE *P, EU32 Period, EU32 Phase, EU32 SMask, EU32 CMask)
{
    EU32 f, u, peak = 0;

    for (f = Phase; f < EHCI_MAX_INTERVAL; f += Period) {
        for (u = 0; u < 8; u++) {
            EU32 l = C->FrameLoad[f][u];

            if (SMask >> u & 1)
                l += P->StartCost;
            else if (CMask >> u & 1)
                l += P->CompleteCost;
            else
                continue;
            if (l > peak)
                peak = l;
        }
    }
    return peak;
}

static void AddLoad(EHCI_CORE *C, EHCI_PIPE *P, int Add)
{
    EU32 f, u;

    for (f = P->Phase; f < EHCI_MAX_INTERVAL; f += P->Period) {
        for (u = 0; u < 8; u++) {
            EU32 l = (P->SMask >> u & 1) ? P->StartCost : (P->CMask >> u & 1) ? P->CompleteCost : 0;

            C->FrameLoad[f][u] = (EU16)(Add ? C->FrameLoad[f][u] + l : C->FrameLoad[f][u] - l);
        }
    }
}

/*
 * The full speed bus behind one translator, in bytes a micro-frame of each
 * frame that a pipe with this period and phase would share. A transaction
 * runs in the micro-frames after its start split, 188 bytes in each (USB 2.0
 * 11.18.1); low speed takes eight times as long.
 */
static void TtBusy(EHCI_CORE *C, EHCI_PIPE *P, EU32 Period, EU32 Phase, int IsoOnly, EU32 Busy[9])
{
    EU32 i, u;

    for (u = 0; u < 9; u++)
        Busy[u] = 0;
    for (i = 0; i < EHCI_PIPES; i++) {
        EHCI_PIPE *o = &C->Pipes[i];
        EU32 left;

        if (o == P || !o->InUse || o->Node == EHCI_NONE || o->Speed == EHCI_SPEED_HIGH ||
            o->HubAddress != P->HubAddress || (IsoOnly && o->Type != EHCI_TYPE_ISO) ||
            !SharesFrames(o, Period, Phase))
            continue;
        for (u = 0; !(o->SMask >> u & 1); u++)
            ;
        for (left = (EU32)o->MaxPacket * (o->Speed == EHCI_SPEED_LOW ? 8 : 1); left && ++u < 8;) {
            EU32 n = left < 188 ? left : 188;

            Busy[u] += n;
            left -= n;
        }
    }
}

/*
 * An isochronous endpoint: interval 2^(bInterval-1) micro-frames at high
 * speed, frames at full speed. A full speed packet has to start and end in
 * one frame, splits included (no back pointers), which leaves 752 bytes for
 * IN and all 1023 for OUT, and a translator gets no more than its bus can
 * carry in each micro-frame.
 */
static int PlaceIso(EHCI_CORE *C, EHCI_PIPE *P)
{
    EU32 exponent = P->Interval ? P->Interval - 1u : 0, period = 1, step = 8, starts, phase, u, best = ~0u;
    EU32 parts = (P->MaxPacket + 187u) / 188;

    if (!P->MaxPacket || exponent > 15)
        return 0;
    if (P->Speed == EHCI_SPEED_HIGH) {
        if (exponent < 3)
            step = 1u << exponent;
        else
            period = 1u << (exponent - 3);
        starts = step;
        P->StartCost = (EU16)HsCost((EU32)P->MaxPacket * P->Mult);
        P->CompleteCost = 0;
    } else {
        EU32 piece = P->MaxPacket < 188 ? P->MaxPacket : 188;

        period = 1u << exponent;
        if (parts + (P->In ? 4 : 1) > 8)
            return 0;
        starts = P->In ? 5 - parts : 8 - parts;
        P->StartCost = (EU16)HsCost(P->In ? 0 : piece);
        P->CompleteCost = (EU16)HsCost(P->In ? piece : 0);
    }
    if (period > EHCI_MAX_INTERVAL)
        return 0;

    for (phase = 0; phase < period; phase++) {
        EU32 busy[9];

        TtBusy(C, P, period, phase, 0, busy);
        for (u = 0; u < starts; u++) {
            EU32 smask = 0, cmask = 0, peak, bit, left = P->MaxPacket;

            if (P->Speed == EHCI_SPEED_HIGH) {
                for (bit = u; bit < 8; bit += step)
                    smask |= 1u << bit;
            } else {
                if (P->In) {
                    smask = 1u << u;
                    cmask = ((1u << (parts + 2)) - 1) << (u + 2);
                } else {
                    smask = ((1u << parts) - 1) << u;
                }
                for (bit = u + 1; left; bit++) {
                    EU32 n = left < 188 ? left : 188;

                    if (busy[bit] + n > 188)
                        break;
                    left -= n;
                }
                if (left)
                    continue;
            }
            peak = PeakLoad(C, P, period, phase, smask, cmask);
            if (peak > UFRAME_LIMIT || peak >= best)
                continue;
            best = peak;
            P->Period = (EU8)period;
            P->Phase = (EU8)phase;
            P->SMask = (EU8)smask;
            P->CMask = (EU8)cmask;
        }
    }
    if (best == ~0u)
        return 0;
    P->Node = (EU16)(P->Period - 1 + P->Phase);
    AddLoad(C, P, 1);
    return 1;
}

/*
 * Interval, phase and micro-frames of an interrupt pipe: the emptiest place.
 * High speed: every 2^(bInterval-1) micro-frames. Full and low speed, through
 * the hub's transaction translator: a start split in micro-frame 0 to 3 and
 * complete splits in the second to fourth after it, so that a transaction
 * never runs into the next frame (no FSTN needed). Pipes of one translator
 * are kept apart, because it runs their transactions one after another.
 */
static int PlaceInterrupt(EHCI_CORE *C, EHCI_PIPE *P)
{
    EU32 period = 1, step = 8, uframes, phase, u, i, best = ~0u;
    EU32 interval = P->Interval ? P->Interval : 1;

    if (P->Speed == EHCI_SPEED_HIGH) {
        if (interval > 16)
            interval = 16;
        if (interval < 4)
            step = 1u << (interval - 1);
        else
            period = 1u << (interval - 4);
        P->StartCost = (EU16)HsCost((EU32)P->MaxPacket * P->Mult);
        P->CompleteCost = 0;
        uframes = step;
    } else {
        while (period * 2 <= interval && period < EHCI_MAX_INTERVAL)
            period *= 2;
        P->StartCost = (EU16)HsCost(P->In ? 0 : P->MaxPacket);
        P->CompleteCost = (EU16)HsCost(P->In ? P->MaxPacket : 0);
        uframes = 4;
    }
    if (period > EHCI_MAX_INTERVAL)
        period = EHCI_MAX_INTERVAL;

    for (phase = 0; phase < period; phase++) {
        EU32 busy[9];

        TtBusy(C, P, period, phase, 1, busy);
        for (u = 0; u < uframes; u++) {
            EU32 smask = 0, cmask = 0, peak, clash = 0, bit;

            if (P->Speed == EHCI_SPEED_HIGH) {
                for (bit = u; bit < 8; bit += step)
                    smask |= 1u << bit;
            } else {
                smask = 1u << u;
                cmask = 7u << (u + 2) & 0xFF;
            }
            peak = PeakLoad(C, P, period, phase, smask, cmask);
            if (peak > UFRAME_LIMIT)
                continue;
            for (i = 0; cmask && i < EHCI_PIPES; i++) {
                EHCI_PIPE *o = &C->Pipes[i];

                if (o != P && o->InUse && o->Node != EHCI_NONE && o->CMask &&
                    o->HubAddress == P->HubAddress && SharesFrames(o, period, phase)) {
                    if (o->SMask & smask)
                        clash += 2;
                    else if (o->SMask & (smask << 1 | smask >> 1))
                        clash += 1;
                }
            }
            /* Next to a stream of the same translator, where that leaves room. */
            if (cmask && busy[u + 1])
                clash += 2;
            peak += clash * 0x10000;
            if (peak < best) {
                best = peak;
                P->Period = (EU8)period;
                P->Phase = (EU8)phase;
                P->SMask = (EU8)smask;
                P->CMask = (EU8)cmask;
            }
        }
    }
    if (best == ~0u)
        return 0;
    P->Node = (EU16)(P->Period - 1 + P->Phase);
    AddLoad(C, P, 1);
    return 1;
}

static void FreePlacement(EHCI_CORE *C, EHCI_PIPE *P)
{
    if (P->Node == EHCI_NONE)
        return;
    AddLoad(C, P, 0);
    P->Node = EHCI_NONE;
    P->SMask = P->CMask = 0;
}

/* The first QH a frame that reaches this node has to run. */
static EU32 NodeEntry(EHCI_CORE *C, EU32 Interval, EU32 Phase)
{
    for (; Interval; Interval /= 2, Phase &= Interval ? Interval - 1 : 0) {
        EU32 first = C->NodeFirst[Interval - 1 + Phase];

        if (first != EHCI_NONE)
            return QhPa(C, first) | EHCI_LINK_QH;
    }
    return EHCI_T;
}

/*
 * Relink the periodic tree: a frame runs the pipes with the longest interval
 * first and ends with those that every frame runs. From the short intervals
 * up and back to front, so that whatever a pointer leads to is linked
 * already; words that do not change are not written.
 */
static void LinkPeriodic(EHCI_CORE *C)
{
    EU32 interval, phase, i, entry[EHCI_MAX_INTERVAL], last = EHCI_NONE, n;

    for (interval = 1; interval <= EHCI_MAX_INTERVAL; interval *= 2) {
        for (phase = 0; phase < interval; phase++) {
            EU32 first = C->NodeFirst[interval - 1 + phase];
            EU32 link = interval == 1 ? EHCI_T : NodeEntry(C, interval / 2, phase & (interval / 2 - 1));

            for (last = EHCI_NONE; last != first;) {
                for (n = first; C->Pipes[n].Next != last; n = C->Pipes[n].Next)
                    ;
                if (QhRd(C, n, EHCI_QH_LINK) != link)
                    QhWr(C, n, EHCI_QH_LINK, link);
                link = QhPa(C, n) | EHCI_LINK_QH;
                last = n;
            }
        }
    }
    EhciOsBarrier();
    for (i = 0; i < EHCI_MAX_INTERVAL; i++)
        entry[i] = NodeEntry(C, EHCI_MAX_INTERVAL, i);
    /* The streams in front of it, each with its own descriptor for the frame. */
    for (last = EHCI_NONE; last != C->IsoFirst;) {
        for (n = C->IsoFirst; C->Pipes[n].Next != last; n = C->Pipes[n].Next)
            ;
        for (i = 0; i < EHCI_ISO_FRAMES; i++) {
            EU32 at = EHCI_OFF_ISO + (C->Pipes[n].Iso * EHCI_ISO_FRAMES + i) * EHCI_ISO_STRIDE;

            if (EhciDevRd(C->Desc + at) != entry[i])
                EhciDevWr(C->Desc + at, entry[i]);
            entry[i] = (C->DescPa + at) | (C->Pipes[n].Speed == EHCI_SPEED_HIGH ? 0 : EHCI_LINK_SITD);
        }
        EhciOsBarrier();
        last = n;
    }
    for (i = 0; i < EHCI_FRAMES; i++)
        if (EhciDevRd(C->Desc + EHCI_OFF_FRAMES + i * 4) != entry[i % EHCI_MAX_INTERVAL])
            EhciDevWr(C->Desc + EHCI_OFF_FRAMES + i * 4, entry[i % EHCI_MAX_INTERVAL]);
    EhciOsBarrier();
}

/* ---- Queue heads ---- */

static void WriteEndpointWords(EHCI_CORE *C, EHCI_PIPE *P)
{
    EU32 pipe = PipeNo(C, P), mult = P->Speed == EHCI_SPEED_HIGH && P->Mult ? P->Mult : 1;
    EU32 ch = EHCI_CHAR_ADDR(P->Address) | EHCI_CHAR_EP(P->Endpoint) | EHCI_CHAR_EPS(P->Speed) |
              EHCI_CHAR_MPS(P->MaxPacket);

    if (P->Type == EHCI_TYPE_CONTROL) {
        ch |= EHCI_CHAR_DTC;
        if (P->Speed != EHCI_SPEED_HIGH)
            ch |= EHCI_CHAR_C;
    }
    /* NAK counter reload: high speed only, and not in the periodic schedule (4.9) */
    if (P->Speed == EHCI_SPEED_HIGH && P->Type != EHCI_TYPE_INTERRUPT)
        ch |= EHCI_CHAR_RL(4);
    QhWr(C, pipe, EHCI_QH_CAPS, EHCI_CAPS_SMASK(P->SMask) | EHCI_CAPS_CMASK(P->CMask) |
         EHCI_CAPS_HUB(P->HubAddress) | EHCI_CAPS_PORT(P->HubPort) | EHCI_CAPS_MULT(mult));
    QhWr(C, pipe, EHCI_QH_CHAR, ch);
}

/* The whole QH, while it is in no schedule. The data toggle is kept. */
static void WriteQh(EHCI_CORE *C, EHCI_PIPE *P)
{
    EU32 pipe = PipeNo(C, P), token;

    if (P->Type == EHCI_TYPE_ISO) {
        EhciIsoPrepare(C, pipe);
        return;
    }
    token = QhRd(C, pipe, EHCI_QH_TOKEN) & (EHCI_TOK_DT | EHCI_TOK_PING);
    if (P->ClearToggle || P->Type == EHCI_TYPE_CONTROL)
        token = 0;
    P->ClearToggle = 0;
    if (P->Halted)
        token |= EHCI_TOK_HALTED;
    WriteEndpointWords(C, P);
    QhWr(C, pipe, EHCI_QH_CURRENT, 0);
    QhWr(C, pipe, EHCI_QH_NEXT, TdPa(C, pipe, FirstTd(P)));
    QhWr(C, pipe, EHCI_QH_ALT, EHCI_T);
    QhWr(C, pipe, EHCI_QH_TOKEN, token);
    EhciOsBarrier();
}

static void LinkQh(EHCI_CORE *C, EHCI_PIPE *P)
{
    EU32 pipe = PipeNo(C, P);

    if (P->Type == EHCI_TYPE_ISO) {
        P->Next = C->IsoFirst;
        C->IsoFirst = (EU16)pipe;
        LinkPeriodic(C);
    } else if (P->Type == EHCI_TYPE_INTERRUPT) {
        P->Next = C->NodeFirst[P->Node];
        C->NodeFirst[P->Node] = (EU16)pipe;
        LinkPeriodic(C);
    } else {
        P->Prev = EHCI_HEAD;
        P->Next = C->AsyncFirst;
        if (P->Next != EHCI_NONE)
            C->Pipes[P->Next].Prev = (EU16)pipe;
        C->AsyncFirst = (EU16)pipe;
        QhWr(C, pipe, EHCI_QH_LINK, QhRd(C, EHCI_HEAD, EHCI_QH_LINK));
        EhciOsBarrier();
        QhWr(C, EHCI_HEAD, EHCI_QH_LINK, QhPa(C, pipe) | EHCI_LINK_QH);
        EhciOsBarrier();
    }
    P->Qh = QhLinked;
}

static void FreePipe(EHCI_CORE *C, EHCI_PIPE *P)
{
    if (P->Iso != EHCI_ISO_NONE)
        C->Iso[P->Iso].Pipe = EHCI_NONE;
    P->Iso = EHCI_ISO_NONE;
    P->InUse = 0;
    P->Free = 0;
}

/* The controller is done with this QH: do what waited for that. */
static void QhReleased(EHCI_CORE *C, EHCI_PIPE *P)
{
    EU32 pipe = PipeNo(C, P);
    int done = 0;

    P->Qh = QhIdle;
    if (P->Aborting) {
        HarvestAbort(C, P);
        done = 1;
    }
    if (P->WantLinked && !P->Free) {
        WriteQh(C, P);
        LinkQh(C, P);
    } else {
        FreePlacement(C, P);
    }
    if (done)
        EhciOsTransferDone(C->Os, pipe);
    if (P->Free)
        FreePipe(C, P);
}

static void RingDoorbell(EHCI_CORE *C)
{
    EU32 i, any = 0;

    for (i = 0; i < EHCI_PIPES; i++) {
        if (C->Pipes[i].InUse && C->Pipes[i].Qh == QhWaitDoorbell) {
            C->Pipes[i].Qh = QhWaitAdvance;
            any = 1;
        }
    }
    if (!any)
        return;
    C->Doorbell = 1;
    C->DoorbellAt = EhciOsNowMs(C->Os);
    EhciOsBarrier();
    OpWr(C, EHCI_USBCMD, EHCI_CMD_RUN | EHCI_CMD_IAAD);
    EhciOsArmTick(C->Os, DOORBELL_POLL_MS);
}

static void UnlinkQh(EHCI_CORE *C, EHCI_PIPE *P)
{
    EU32 pipe = PipeNo(C, P);

    if (P->Qh != QhLinked)
        return;
    /* The QH keeps its own link: the controller may still be on it. */
    if (P->Type == EHCI_TYPE_INTERRUPT || P->Type == EHCI_TYPE_ISO) {
        EU16 *at = P->Type == EHCI_TYPE_ISO ? &C->IsoFirst : &C->NodeFirst[P->Node];

        while (*at != pipe)
            at = &C->Pipes[*at].Next;
        *at = P->Next;
        LinkPeriodic(C);
        if (C->Running)     /* stopped, the registers may be unmapped already */
            P->FrameStamp = OpRd(C, EHCI_FRINDEX);
        P->Qh = QhWaitFrame;
    } else {
        QhWr(C, P->Prev, EHCI_QH_LINK, QhRd(C, pipe, EHCI_QH_LINK));
        EhciOsBarrier();
        if (P->Prev == EHCI_HEAD)
            C->AsyncFirst = P->Next;
        else
            C->Pipes[P->Prev].Next = P->Next;
        if (P->Next != EHCI_NONE)
            C->Pipes[P->Next].Prev = P->Prev;
        P->Qh = QhWaitDoorbell;
    }
    if (!C->Running)
        QhReleased(C, P);
    else if (P->Qh == QhWaitFrame)
        EhciOsArmTick(C->Os, SETTLE_MS);
    else if (!C->Doorbell)
        RingDoorbell(C);
}

/* Returns 1 while a QH still waits for the controller. */
static int ProcessWaits(EHCI_CORE *C)
{
    EU32 i, now;
    int waiting = 0;

    if (C->Doorbell) {
        int answered = !(OpRd(C, EHCI_USBCMD) & EHCI_CMD_IAAD);

        if (!answered && Reached(EhciOsNowMs(C->Os), C->DoorbellAt + DOORBELL_LOST_MS)) {
            C->LostDoorbells++;
            answered = 1;
        }
        if (answered) {
            C->Doorbell = 0;
            for (i = 0; i < EHCI_PIPES; i++)
                if (C->Pipes[i].InUse && C->Pipes[i].Qh == QhWaitAdvance)
                    QhReleased(C, &C->Pipes[i]);
            RingDoorbell(C);
        }
        waiting = C->Doorbell;
    }
    now = OpRd(C, EHCI_FRINDEX);
    for (i = 0; i < EHCI_PIPES; i++) {
        EHCI_PIPE *P = &C->Pipes[i];

        if (!P->InUse || P->Qh != QhWaitFrame)
            continue;
        if (((now - P->FrameStamp) & 0x3FFF) >= 16)
            QhReleased(C, P);
        else
            waiting = 1;
    }
    return waiting;
}

/* The controller stands still and reads nothing: every wait is over. */
void EhciCoreEndWaits(EHCI_CORE *C)
{
    EU32 i;

    C->Doorbell = 0;
    for (i = 0; i < EHCI_PIPES; i++)
        if (C->Pipes[i].InUse && C->Pipes[i].Qh > QhLinked)
            QhReleased(C, &C->Pipes[i]);
}

/* ---- Pipes ---- */

EU32 EhciPipeAlloc(EHCI_CORE *C, EU8 Type, EU8 *Bounce, EU32 BouncePa, EU8 Slots)
{
    EU32 i, t;
    EHCI_PIPE *P;

    for (i = 0; i < EHCI_PIPES && C->Pipes[i].InUse; i++)
        ;
    if (i == EHCI_PIPES)
        return EHCI_NONE;
    P = &C->Pipes[i];
    P->InUse = 1;
    P->Type = Type;
    P->In = 0;
    P->Speed = EHCI_SPEED_HIGH;
    P->Endpoint = P->Address = P->HubAddress = P->HubPort = 0;
    P->MaxPacket = 8;
    P->Mult = 1;
    P->Interval = 1;
    P->Slots = Slots;
    P->Iso = EHCI_ISO_NONE;
    P->Bounce = Bounce;
    P->BouncePa = BouncePa;
    P->Qh = QhIdle;
    P->WantLinked = P->Free = P->Halted = 0;
    P->ClearToggle = 1;
    P->Prev = P->Next = P->Node = EHCI_NONE;
    P->SMask = P->CMask = 0;
    P->Anchor = P->RingNext = P->SlotNext = 0;
    P->Active = P->Aborting = 0;
    P->FlightHead = P->FlightCount = 0;
    for (t = 0; t < EHCI_PIPE_TDS; t++)
        WriteEndTd(C, i, t);
    return i;
}

void EhciPipeRelease(EHCI_CORE *C, EU32 Pipe)
{
    EHCI_PIPE *P = &C->Pipes[Pipe];

    if (!P->InUse)
        return;
    P->Free = 1;
    EhciPipeDeschedule(C, Pipe);
    if (P->InUse && P->Qh == QhIdle)
        FreePipe(C, P);
}

void EhciPipeSetup(EHCI_CORE *C, EU32 Pipe)
{
    EHCI_PIPE *P = &C->Pipes[Pipe];

    if (P->Type == EHCI_TYPE_ISO)
        return;             /* its descriptors are written by EhciPipeSchedule */
    if (P->MaxPacket == 0)
        P->MaxPacket = 8;
    /* Off the schedule WriteQh does it. */
    if (P->Qh == QhLinked && !P->Active) {
        WriteEndpointWords(C, P);
        EhciOsBarrier();
    }
}

int EhciPipeSchedule(EHCI_CORE *C, EU32 Pipe)
{
    EHCI_PIPE *P = &C->Pipes[Pipe];

    /* No packets, as in the idle setting of a headset's voice link: nothing to do. */
    if (P->Type == EHCI_TYPE_ISO && P->MaxPacket == 0)
        return 1;
    if (P->Type == EHCI_TYPE_ISO && P->Iso == EHCI_ISO_NONE)
        return 0;
    if (P->Qh == QhLinked) {
        EhciPipeReset(C, Pipe, 0);
        return 1;
    }
    if (P->Type == EHCI_TYPE_ISO && P->Node == EHCI_NONE && !PlaceIso(C, P))
        return 0;
    if (P->Type == EHCI_TYPE_INTERRUPT && P->Node == EHCI_NONE && !PlaceInterrupt(C, P))
        return 0;
    P->WantLinked = 1;
    P->ClearToggle = 1;
    P->Halted = 0;
    if (P->Qh == QhIdle) {
        WriteQh(C, P);
        LinkQh(C, P);
    }
    return 1;
}

void EhciPipeDeschedule(EHCI_CORE *C, EU32 Pipe)
{
    EHCI_PIPE *P = &C->Pipes[Pipe];

    P->WantLinked = 0;
    if (P->Type == EHCI_TYPE_ISO)
        EhciIsoCancelAll(C, Pipe, EhciCancelled);
    if (P->Active)
        EhciPipeAbort(C, Pipe, EhciCancelled);
    else
        UnlinkQh(C, P);
}

int EhciPipeSubmit(EHCI_CORE *C, EU32 Pipe, const EU8 *Setup, EU32 Length, int In)
{
    EHCI_PIPE *P = &C->Pipes[Pipe];

    if (!P->InUse || !P->WantLinked || P->Active || !P->Slots ||
        (P->Type == EHCI_TYPE_CONTROL) != (Setup != 0) ||
        (Setup && Length > EHCI_MAX_CONTROL))
        return 0;
    P->Active = 1;
    P->Aborting = 0;
    P->XferIn = In != 0;
    P->Length = Length;
    P->Queued = P->Done = 0;
    P->QueuedAll = 0;
    P->FlightHead = P->FlightCount = 0;
    P->Tail = P->Anchor;
    P->Result = EhciOk;
    WriteEndTd(C, Pipe, P->Anchor ^ 1u);
    if (Setup)
        QueueControl(C, P, Setup);
    else
        FillChunks(C, P);
    return 1;
}

void EhciPipeAbort(EHCI_CORE *C, EU32 Pipe, EHCI_RESULT Why)
{
    EHCI_PIPE *P = &C->Pipes[Pipe];

    if (!P->Active || P->Aborting)
        return;
    P->Aborting = 1;
    P->AbortResult = Why;
    if (P->Qh == QhIdle)
        QhReleased(C, P);
    else
        UnlinkQh(C, P);     /* or it is on its way out already */
}

void EhciPipeReset(EHCI_CORE *C, EU32 Pipe, int KeepToggle)
{
    EHCI_PIPE *P = &C->Pipes[Pipe];
    int halted = P->Halted;
    EU32 token;

    if (P->Type == EHCI_TYPE_ISO)
        return;             /* no handshake, so no halt and no toggle */
    P->Halted = 0;
    if (P->Qh != QhLinked) {
        if (!KeepToggle)
            P->ClearToggle = 1;
        return;
    }
    if (P->Active && !halted)
        return;             /* it is moving data: its toggle is the right one */
    /*
     * Linked, with nothing to run: the controller only reads. After a short
     * packet the overlay is at its Alternate Next because bytes are left, so
     * Next is set right before the token loses that count.
     */
    token = QhRd(C, Pipe, EHCI_QH_TOKEN) & (EHCI_TOK_DT | EHCI_TOK_PING);
    if (!KeepToggle)
        token &= ~EHCI_TOK_DT;
    QhWr(C, Pipe, EHCI_QH_NEXT, TdPa(C, Pipe, FirstTd(P)));
    EhciOsBarrier();
    QhWr(C, Pipe, EHCI_QH_TOKEN, token);
    EhciOsBarrier();
}

/* ---- Controller ---- */

int EhciCoreInit(EHCI_CORE *C, void *Os)
{
    EU32 cap;

    C->Os = Os;
    cap = EhciOsRead(Os, EHCI_CAPLENGTH);
    C->OpBase = cap & 0xFF;
    C->Hcs = EhciOsRead(Os, EHCI_HCSPARAMS);
    C->Hcc = EhciOsRead(Os, EHCI_HCCPARAMS);
    C->NumPorts = EHCI_HCS_N_PORTS(C->Hcs);
    return cap != 0xFFFFFFFF && (cap >> 16) >= 0x95 && C->OpBase >= 0x0C && !(C->OpBase & 3) &&
           C->NumPorts && C->OpBase + EHCI_PORTSC(C->NumPorts) + 4 <= EHCI_REG_SPAN;
}

void EhciCoreSetMemory(EHCI_CORE *C, EU8 *Desc, EU32 DescPa)
{
    C->Desc = Desc;
    C->DescPa = DescPa;
    C->Built = 0;
}

static void Build(EHCI_CORE *C)
{
    EU32 i;

    for (i = 0; i < EHCI_DESC_BYTES; i += 4)
        EhciDevWr(C->Desc + i, 0);
    for (i = 0; i < EHCI_FRAMES; i++)
        EhciDevWr(C->Desc + EHCI_OFF_FRAMES + i * 4, EHCI_T);
    QhWr(C, EHCI_HEAD, EHCI_QH_LINK, QhPa(C, EHCI_HEAD) | EHCI_LINK_QH);
    QhWr(C, EHCI_HEAD, EHCI_QH_CHAR, EHCI_CHAR_H | EHCI_CHAR_EPS(EHCI_SPEED_HIGH));
    QhWr(C, EHCI_HEAD, EHCI_QH_CAPS, EHCI_CAPS_MULT(1));
    QhWr(C, EHCI_HEAD, EHCI_QH_NEXT, EHCI_T);
    QhWr(C, EHCI_HEAD, EHCI_QH_ALT, EHCI_T);
    QhWr(C, EHCI_HEAD, EHCI_QH_TOKEN, EHCI_TOK_HALTED);
    EhciOsBarrier();
    C->AsyncFirst = C->IsoFirst = EHCI_NONE;
    for (i = 0; i < EHCI_ISO_PIPES; i++)
        C->Iso[i].Pipe = EHCI_NONE;
    for (i = 0; i < EHCI_NODES; i++)
        C->NodeFirst[i] = EHCI_NONE;
    for (i = 0; i < EHCI_MAX_INTERVAL * 8; i++)
        C->FrameLoad[i / 8][i % 8] = 0;
    for (i = 0; i < EHCI_PIPES; i++)
        C->Pipes[i].InUse = 0;
    C->Built = 1;
}

/* Schedules and interrupts off, then until the controller has stopped (2.3.1). */
static int Halt(EHCI_CORE *C)
{
    EU32 i;

    OpWr(C, EHCI_USBINTR, 0);
    OpWr(C, EHCI_USBCMD, EHCI_CMD_ITC_1);
    for (i = 0; i < 20; i++) {
        if (OpRd(C, EHCI_USBSTS) & EHCI_STS_HALTED)
            return 1;
        EhciOsSleepMs(C->Os, 1);
    }
    return 0;
}

static int Reset(EHCI_CORE *C)
{
    EU32 i;

    if (!Halt(C))
        return 0;
    OpWr(C, EHCI_USBCMD, EHCI_CMD_HCRESET);
    for (i = 0; i < 250; i++) {
        if (!(OpRd(C, EHCI_USBCMD) & EHCI_CMD_HCRESET))
            return 1;
        EhciOsSleepMs(C->Os, 1);
    }
    return 0;
}

static EU32 PortBits(EU32 Ps, EU32 Set, EU32 Clear)
{
    return (Ps & ~EHCI_PORT_CHANGES & ~Clear) | Set;
}

static void Run(EHCI_CORE *C)
{
    if (C->Hcc & EHCI_HCC_64BIT)
        OpWr(C, EHCI_CTRLDSSEGMENT, 0);
    OpWr(C, EHCI_PERIODICLISTBASE, C->DescPa + EHCI_OFF_FRAMES);
    OpWr(C, EHCI_ASYNCLISTADDR, QhPa(C, EHCI_HEAD));
    OpWr(C, EHCI_USBSTS, EHCI_STS_ACK);
    EhciOsBarrier();
    OpWr(C, EHCI_USBCMD, EHCI_CMD_RUN);
    (void)OpRd(C, EHCI_USBCMD);
}

int EhciCoreStart(EHCI_CORE *C)
{
    EU32 n;

    C->Running = 0;
    if (!C->Built)
        Build(C);
    if (!Reset(C))
        return 0;
    for (n = 1; n <= C->NumPorts; n++) {
        C->Ports[n].Op = PortIdle;
        C->Ports[n].SoftChange = C->Ports[n].Told = 0;
        C->Ports[n].SuspendedByUs = 0;
    }
    Run(C);
    /* Every port here; those of full and low speed devices go back one by one. */
    OpWr(C, EHCI_CONFIGFLAG, 1);
    (void)OpRd(C, EHCI_CONFIGFLAG);
    EhciOsSleepMs(C->Os, 5);
    if (C->Hcs & EHCI_HCS_PPC) {
        for (n = 1; n <= C->NumPorts; n++)
            OpWr(C, EHCI_PORTSC(n), PortBits(OpRd(C, EHCI_PORTSC(n)), EHCI_PORT_PP, 0));
        EhciOsSleepMs(C->Os, 20);
    }
    C->Running = 1;
    OpWr(C, EHCI_USBINTR, EHCI_INTR_ON);
    return 1;
}

void EhciCoreSuspend(EHCI_CORE *C)
{
    EU32 n;

    if (!C->Running)
        return;
    for (n = 1; n <= C->NumPorts; n++) {
        EU32 ps = OpRd(C, EHCI_PORTSC(n));

        C->Ports[n].Op = PortIdle;
        C->Ports[n].SuspendedByUs = 0;
        if (ps & EHCI_PORT_PR) {
            OpWr(C, EHCI_PORTSC(n), PortBits(ps, 0, EHCI_PORT_PR));
            C->Ports[n].SoftChange |= 1u << 4;
            continue;
        }
        if ((ps & EHCI_PORT_PE) && !(ps & (EHCI_PORT_SUSP | EHCI_PORT_OWNER))) {
            OpWr(C, EHCI_PORTSC(n), PortBits(ps, EHCI_PORT_SUSP, 0));
            C->Ports[n].SuspendedByUs = 1;
        }
    }
    EhciOsSleepMs(C->Os, 5);
    C->Running = 0;
    (void)Halt(C);
}

int EhciCoreResume(EHCI_CORE *C)
{
    EU32 n;
    int any = 0;

    /* A power loss or a firmware that reset it: start over instead. */
    if (!C->Built || OpRd(C, EHCI_CONFIGFLAG) != 1 ||
        (OpRd(C, EHCI_PERIODICLISTBASE) & ~0xFFFu) != C->DescPa + EHCI_OFF_FRAMES ||
        !(OpRd(C, EHCI_USBSTS) & EHCI_STS_HALTED))
        return 0;
    Run(C);
    for (n = 1; n <= C->NumPorts; n++) {
        if (!C->Ports[n].SuspendedByUs)
            continue;
        OpWr(C, EHCI_PORTSC(n), PortBits(OpRd(C, EHCI_PORTSC(n)), EHCI_PORT_FPR, 0));
        any = 1;
    }
    if (any) {
        EhciOsSleepMs(C->Os, RESUME_MS);
        for (n = 1; n <= C->NumPorts; n++) {
            if (C->Ports[n].SuspendedByUs)
                OpWr(C, EHCI_PORTSC(n), PortBits(OpRd(C, EHCI_PORTSC(n)), 0, EHCI_PORT_FPR));
            C->Ports[n].SuspendedByUs = 0;
        }
        EhciOsSleepMs(C->Os, SETTLE_MS);
    }
    C->Running = 1;
    OpWr(C, EHCI_USBINTR, EHCI_INTR_ON);
    return 1;
}

void EhciCoreStop(EHCI_CORE *C)
{
    C->Running = 0;
    (void)Reset(C);
    OpWr(C, EHCI_CONFIGFLAG, 0);
}

void EhciCoreFailAll(EHCI_CORE *C)
{
    EU32 i;

    EhciCoreEndWaits(C);
    for (i = 0; i < EHCI_PIPES; i++)
        if (C->Pipes[i].InUse) {
            EhciIsoCancelAll(C, i, EhciGone);
            EhciPipeAbort(C, i, EhciGone);
        }
}

EU32 EhciCoreNow(EHCI_CORE *C, EU32 *Uframe)
{
    EU32 index = OpRd(C, EHCI_FRINDEX), f = (index >> 3) & 0x7FF;

    if (Uframe)
        *Uframe = index & 7;
    if (f < C->LastFrame)
        C->FrameHigh += 0x800;
    C->LastFrame = f;
    return C->FrameHigh + f;
}

EU32 EhciCoreFrame(EHCI_CORE *C)
{
    return EhciCoreNow(C, 0);
}

/* ---- Root hub ---- */

/* Full or low speed: the companion's. It gets the port back when the device leaves. */
static void Handoff(EHCI_CORE *C, EU32 Port, EU32 Ps)
{
    if (!EHCI_HCS_N_CC(C->Hcs))
        return;
    OpWr(C, EHCI_PORTSC(Port), PortBits(Ps, EHCI_PORT_OWNER, 0));
    C->Handoffs++;
}

static void StartResume(EHCI_CORE *C, EU32 Port)
{
    C->Ports[Port].Op = PortResume;
    C->Ports[Port].Due = EhciOsNowMs(C->Os) + RESUME_MS;
    EhciOsArmTick(C->Os, RESUME_MS);
}

EU32 EhciPortStatus(EHCI_CORE *C, EU32 Port)
{
    EHCI_PORT *q = &C->Ports[Port];
    EU32 ps = OpRd(C, EHCI_PORTSC(Port)), s = 0, c = q->SoftChange;

    if (!(C->Hcs & EHCI_HCS_PPC) || (ps & EHCI_PORT_PP))
        s |= 1u << 8;
    if (!(ps & EHCI_PORT_OWNER)) {
        if (ps & EHCI_PORT_CCS)
            s |= 1u << 0;
        if (ps & EHCI_PORT_PE)
            s |= 1u << 1 | 1u << 10;    /* only high speed devices are enabled here */
        if (ps & EHCI_PORT_SUSP)
            s |= 1u << 2;
        if ((ps & EHCI_PORT_PR) || q->Op == PortResetSettle)
            s |= 1u << 4;
        if ((ps & EHCI_PORT_CCS) && !(ps & EHCI_PORT_PE) &&
            (ps & EHCI_PORT_LS_MASK) == EHCI_PORT_LS_K)
            s |= 1u << 9;
    }
    if (ps & EHCI_PORT_CSC)
        c |= 1u << 0;
    if (ps & EHCI_PORT_PEC)
        c |= 1u << 1;
    if (!C->IgnoreOverCurrent) {
        if (ps & EHCI_PORT_OCA)
            s |= 1u << 3;
        if (ps & EHCI_PORT_OCC)
            c |= 1u << 3;
    }
    return s | c << 16;
}

int EhciPortSet(EHCI_CORE *C, EU32 Port, EU32 Feature)
{
    EHCI_PORT *q = &C->Ports[Port];
    EU32 ps = OpRd(C, EHCI_PORTSC(Port));

    switch (Feature) {
    case HUB_PORT_SUSPEND:
        if ((ps & EHCI_PORT_PE) && !(ps & (EHCI_PORT_OWNER | EHCI_PORT_PR)))
            OpWr(C, EHCI_PORTSC(Port), PortBits(ps, EHCI_PORT_SUSP, 0));
        return 1;
    case HUB_PORT_RESET:
        if (ps & EHCI_PORT_OWNER) {
            q->SoftChange |= 1u << 4;
            return 1;
        }
        if ((ps & (EHCI_PORT_CCS | EHCI_PORT_PE)) == EHCI_PORT_CCS &&
            (ps & EHCI_PORT_LS_MASK) == EHCI_PORT_LS_K && EHCI_HCS_N_CC(C->Hcs)) {
            /* Low speed shows on the lines: no reset needed to know (4.2.2). */
            Handoff(C, Port, ps);
            q->SoftChange |= 1u << 4;
            return 1;
        }
        OpWr(C, EHCI_PORTSC(Port), PortBits(ps, EHCI_PORT_PR, EHCI_PORT_PE));
        q->Op = PortReset;
        q->Due = EhciOsNowMs(C->Os) + RESET_MS;
        EhciOsArmTick(C->Os, RESET_MS);
        return 1;
    case HUB_PORT_POWER:
        if (C->Hcs & EHCI_HCS_PPC)
            OpWr(C, EHCI_PORTSC(Port), PortBits(ps, EHCI_PORT_PP, 0));
        return 1;
    case HUB_PORT_ENABLE:       /* only a reset enables a port */
    case HUB_PORT_TEST:
    case HUB_PORT_INDICATOR:
        return 1;
    default:
        return 0;
    }
}

int EhciPortClear(EHCI_CORE *C, EU32 Port, EU32 Feature)
{
    EHCI_PORT *q = &C->Ports[Port];
    EU32 ps = OpRd(C, EHCI_PORTSC(Port)), set = 0, clear = 0;

    switch (Feature) {
    case HUB_PORT_ENABLE:
        clear = EHCI_PORT_PE;
        break;
    case HUB_PORT_SUSPEND:
        if (!(ps & EHCI_PORT_SUSP) || q->Op != PortIdle)
            return 1;
        set = EHCI_PORT_FPR;
        StartResume(C, Port);
        break;
    case HUB_PORT_POWER:
        if (!(C->Hcs & EHCI_HCS_PPC))
            return 1;
        clear = EHCI_PORT_PP;
        break;
    case HUB_C_PORT_CONNECTION:
        set = EHCI_PORT_CSC;
        break;
    case HUB_C_PORT_ENABLE:
        set = EHCI_PORT_PEC;
        break;
    case HUB_C_PORT_OVER_CURRENT:
        set = EHCI_PORT_OCC;
        break;
    case HUB_C_PORT_SUSPEND:
        q->SoftChange &= ~(1u << 2);
        break;
    case HUB_C_PORT_RESET:
        q->SoftChange &= ~(1u << 4);
        break;
    case HUB_PORT_INDICATOR:
        return 1;
    default:
        return 0;
    }
    if (set | clear)
        OpWr(C, EHCI_PORTSC(Port), PortBits(ps, set, clear));
    /* A bit that is raised again later is news again. */
    q->Told &= EhciPortStatus(C, Port) & HUB_CHANGE_MASK;
    return 1;
}

int EhciPortNews(EHCI_CORE *C)
{
    EU32 n;
    int news = 0;

    for (n = 1; n <= C->NumPorts; n++) {
        EU32 change = EhciPortStatus(C, n) & HUB_CHANGE_MASK;

        if (change & ~C->Ports[n].Told)
            news = 1;
        C->Ports[n].Told = change;
    }
    return news;
}

/* The next step of a reset or a resume. Returns the ms until the one after it, 0: none. */
static EU32 PortStep(EHCI_CORE *C, EU32 Port)
{
    EHCI_PORT *q = &C->Ports[Port];
    EU32 now = EhciOsNowMs(C->Os), ps;

    if (q->Op == PortIdle)
        return 0;
    if (!Reached(now, q->Due))
        return q->Due - now;
    ps = OpRd(C, EHCI_PORTSC(Port));
    switch (q->Op) {
    case PortReset:
        OpWr(C, EHCI_PORTSC(Port), PortBits(ps, 0, EHCI_PORT_PR));
        q->Op = PortResetSettle;
        break;
    case PortResetSettle:
        if ((ps & EHCI_PORT_PR) && !Reached(now, q->Due + 20))
            return SETTLE_MS;
        if ((ps & (EHCI_PORT_CCS | EHCI_PORT_PE | EHCI_PORT_OWNER)) == EHCI_PORT_CCS)
            Handoff(C, Port, ps);
        q->Op = PortIdle;
        q->SoftChange |= 1u << 4;
        return 0;
    case PortResume:
        OpWr(C, EHCI_PORTSC(Port), PortBits(ps, 0, EHCI_PORT_FPR));
        q->Op = PortResumeSettle;
        break;
    default:
        q->Op = PortIdle;
        q->SoftChange |= 1u << 2;
        return 0;
    }
    q->Due = now + SETTLE_MS;
    return SETTLE_MS;
}

/* ---- Interrupts and time ---- */

EU32 EhciCoreInterrupt(EHCI_CORE *C, EU32 Status)
{
    EU32 events = 0, i;

    if (!C->Running)
        return 0;
    if (Status == 0xFFFFFFFF || OpRd(C, EHCI_USBSTS) == 0xFFFFFFFF)
        return EHCI_EVENT_GONE;
    (void)EhciCoreFrame(C);
    EhciOsBarrier();
    for (i = 0; i < EHCI_PIPES; i++)
        if (C->Pipes[i].InUse)
            ScanPipe(C, &C->Pipes[i]);
    if (ProcessWaits(C))
        EhciOsArmTick(C->Os, DOORBELL_POLL_MS);
    if (EhciIsoService(C))      /* after the waits: they bring streams back */
        EhciOsArmTick(C->Os, EHCI_ISO_TICK_MS);

    for (i = 1; i <= C->NumPorts; i++) {
        EU32 ps = OpRd(C, EHCI_PORTSC(i));

        /* A device woke up: the host ends the resume after 20 ms (4.3.2). */
        if ((ps & EHCI_PORT_SUSP) && (ps & EHCI_PORT_FPR) && C->Ports[i].Op == PortIdle)
            StartResume(C, i);
    }
    if (EhciPortNews(C))
        events |= EHCI_EVENT_PORTS;
    if (Status & EHCI_STS_HSE)
        events |= EHCI_EVENT_HOST_ERROR;
    return events;
}

EU32 EhciCoreTick(EHCI_CORE *C)
{
    EU32 next = 0, n, ms;

    if (!C->Running)
        return 0;
    if (ProcessWaits(C))
        next = SETTLE_MS;
    if (EhciIsoService(C) && !next)
        next = EHCI_ISO_TICK_MS;
    for (n = 1; n <= C->NumPorts; n++) {
        ms = PortStep(C, n);
        if (ms && (!next || ms < next))
            next = ms;
    }
    return next;
}
