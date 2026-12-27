/*
 * fusb302.c - FUSB302 CC detection, PD 2.0 source/DFP, DisplayPort Alt
 * Mode, and the USB-C port state machine (fusb302.h).
 *
 * Ported from the firmware (edk2-rk3588 gahingwoo fork,
 * Silicon/Rockchip/Library/Fusb302Lib: Fusb302Lib.c and Fusb302Pd.c, and
 * RK3588/Drivers/UsbDpPhyDxe/UsbcDp.c for the port), BSD-2-Clause-Patent
 * there, same author. Mainline Linux drivers/usb/typec/tcpm/fusb302.c,
 * tcpm.c and altmodes/displayport.c are the reference for every step.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "fusb302.h"

/* ---- registers (fusb302_reg.h) ---- */

#define REG_DEVICE_ID           0x01
#define REG_SWITCHES0           0x02
#define SW0_PU_EN2              0x80
#define SW0_PU_EN1              0x40
#define SW0_VCONN_CC2           0x20
#define SW0_VCONN_CC1           0x10
#define SW0_MEAS_CC2            0x08
#define SW0_MEAS_CC1            0x04
#define SW0_PDWN2               0x02
#define SW0_PDWN1               0x01
#define REG_SWITCHES1           0x03
#define SW1_POWERROLE           0x80
#define SW1_SPECREV0            0x20
#define SW1_DATAROLE            0x10
#define SW1_AUTO_GCRC           0x04
#define SW1_TXCC2               0x02
#define SW1_TXCC1               0x01
#define REG_MEASURE             0x04
#define MDAC_0V2                0x05
#define MDAC_1V6                0x26
#define REG_CONTROL0            0x06
#define CTL0_TX_FLUSH           0x40
#define CTL0_INT_MASK           0x20
#define REG_CONTROL1            0x07
#define CTL1_RX_FLUSH           0x04
#define REG_CONTROL3            0x09
#define CTL3_SEND_HARD_RESET    0x40
#define CTL3_RETRIES_3_AUTO     0x07
#define REG_MASK                0x0A
#define M_COLLISION             0x02
#define M_CRC_CHK               0x10
#define REG_POWER               0x0B
#define POWER_ALL               0x0F
#define REG_RESET               0x0C
#define RESET_SW                0x01
#define REG_MASKA               0x0E
#define REG_MASKB               0x0F
#define REG_INTERRUPTA          0x3E
#define IRQA_RETRYFAIL          0x10
#define IRQA_HARDSENT           0x08
#define IRQA_TX_SUCCESS         0x04
#define IRQA_HARDRESET          0x01
#define REG_INTERRUPTB          0x3F
#define REG_STATUS0             0x40
#define ST0_COMP                0x20
#define ST0_BC_LVL              0x03
#define REG_STATUS1             0x41
#define ST1_RX_EMPTY            0x20
#define REG_INTERRUPT           0x42
#define REG_FIFOS               0x43

/* ---- timers (pd.h, microseconds) ---- */

#define T_SEND_SOURCE_CAP       150000
#define T_SENDER_RESPONSE       60000
#define T_SRC_TRANSITION        30000
#define T_VDM_RESPONSE          60000
#define T_TX_DONE               10000
#define T_HPD_WAIT              2000000
#define T_VBUS_OFF              1000000
#define T_VBUS_ON               100000
#define T_VBUS_SINK_BOOT        150000  /* a sink's PD controller boots on VBUS */

#define CAPS_TRIES              10
#define CAPS_TRIES_NO_GOODCRC   6
#define GONE_POLLS              2

/* An 8-bit mask with Bits clear (no truncating cast for MSVC C4310). */
#define NOT8(Bits) ((upd_u8)(0xFFu & ~(unsigned)(Bits)))

#define LOG(o, ...) do { if ((o)->Log) (o)->Log((o)->Ctx, __VA_ARGS__); } while (0)

static int Rd(const FUSB_OPS *o, upd_u8 r, upd_u8 *v) { return o->Read(o->Ctx, r, v); }
static int Wr(const FUSB_OPS *o, upd_u8 r, upd_u8 v) { return o->Write(o->Ctx, r, v); }
static void Us(const FUSB_OPS *o, upd_u32 us) { o->DelayUs(o->Ctx, us); }
static upd_u64 Now(const FUSB_OPS *o) { return o->NowUs(o->Ctx); }

static int Rmw(const FUSB_OPS *o, upd_u8 r, upd_u8 set, upd_u8 clr)
{
    upd_u8 v;
    return Rd(o, r, &v) && Wr(o, r, (upd_u8)((v & ~clr) | set));
}

static void Zero(void *p, upd_u32 n)
{
    upd_u8 *b = (upd_u8 *)p;
    while (n--)
        *b++ = 0;
}

/* ---- CC (Fusb302Lib.c) ---- */

static upd_u8 SinkBcLvl(const FUSB_OPS *o, upd_u8 MeasCc, int *Ok)
{
    upd_u8 st0 = 0;

    *Ok = Wr(o, REG_SWITCHES0, SW0_PDWN1 | SW0_PDWN2 | MeasCc);
    Us(o, 1000);
    *Ok = *Ok && Rd(o, REG_STATUS0, &st0);
    return *Ok ? (upd_u8)(st0 & ST0_BC_LVL) : 0;
}

/* A sink's Rd: the line between the 0.2 V and 1.6 V thresholds. */
static int CcHasRd(const FUSB_OPS *o, upd_u8 PullUpAndMeasure, int *Ok)
{
    upd_u8 hi = 0, lo = 0;

    *Ok = Wr(o, REG_SWITCHES0, PullUpAndMeasure) && Wr(o, REG_MEASURE, MDAC_1V6);
    Us(o, 1000);
    *Ok = *Ok && Rd(o, REG_STATUS0, &hi);
    *Ok = *Ok && Wr(o, REG_MEASURE, MDAC_0V2);
    Us(o, 1000);
    *Ok = *Ok && Rd(o, REG_STATUS0, &lo);
    if (!*Ok)
        return 0;
    return !(hi & ST0_COMP) && (lo & ST0_COMP);
}

static int SoftReset(const FUSB_OPS *o)
{
    int ok = Wr(o, REG_RESET, RESET_SW);
    /* 100 us was not enough on CM5-IO (firmware, 2026-10-17). */
    Us(o, 10000);
    return ok;
}

void FusbProbe(const FUSB_OPS *o, FUSB_PROBE *P)
{
    int ok1, ok2, cc1 = 0, cc2 = 0;
    upd_u8 l1, l2;

    Zero(P, sizeof(*P));
    P->Partner = FusbNoChip;
    if (!Rd(o, REG_DEVICE_ID, &P->DeviceId))
        return;
    P->Partner = FusbI2cError;
    if (!(SoftReset(o) && Wr(o, REG_POWER, POWER_ALL)))
        goto done;

    /* Passive: a source? Rd stays on both lines. */
    l1 = SinkBcLvl(o, SW0_MEAS_CC1, &ok1);
    l2 = SinkBcLvl(o, SW0_MEAS_CC2, &ok2);
    if (!ok1 || !ok2)
        goto done;
    if (l1 || l2) {
        P->Partner = FusbSource;
        goto done;
    }

    /* Active, as a source; an I2C failure is retried once. */
    cc1 = CcHasRd(o, SW0_PU_EN1 | SW0_MEAS_CC1, &ok1);
    if (!ok1)
        cc1 = CcHasRd(o, SW0_PU_EN1 | SW0_MEAS_CC1, &ok1);
    cc2 = CcHasRd(o, SW0_PU_EN2 | SW0_MEAS_CC2, &ok2);
    if (!ok2)
        cc2 = CcHasRd(o, SW0_PU_EN2 | SW0_MEAS_CC2, &ok2);
    if (!ok1 || !ok2)
        P->Partner = FusbI2cError;
    else if (cc1 && cc2)
        P->Partner = FusbRdBoth;
    else if (!cc1 && !cc2)
        P->Partner = FusbOpen;
    else {
        P->Partner = FusbSink;
        P->Cc1 = cc1;
    }

done:
    /* Power-on state; then Rp on the line of a sink, as a host port does. */
    ok1 = SoftReset(o);
    if (ok1 && P->Partner == FusbSink) {
        if (Wr(o, REG_POWER, POWER_ALL) &&
            Wr(o, REG_SWITCHES0, P->Cc1 ? (SW0_PU_EN1 | SW0_MEAS_CC1) : (SW0_PU_EN2 | SW0_MEAS_CC2)))
            P->RpPresented = 1;
        else
            (void)SoftReset(o);
    }
    LOG(o, "probe: id 0x%02x, partner %d, %s, Rp %d", P->DeviceId, (int)P->Partner,
        P->Cc1 ? "CC1" : "CC2", P->RpPresented);
}

int FusbReset(const FUSB_OPS *o)
{
    return SoftReset(o);
}

int FusbWatchStart(const FUSB_OPS *o)
{
    return SoftReset(o) && Wr(o, REG_POWER, POWER_ALL) &&
           Wr(o, REG_SWITCHES0, SW0_PU_EN1 | SW0_PU_EN2 | SW0_MEAS_CC1) &&
           Wr(o, REG_MEASURE, MDAC_1V6);
}

int FusbWatchPoll(const FUSB_OPS *o, upd_u8 *Lines)
{
    upd_u8 s1 = ST0_COMP, s2 = ST0_COMP;
    int ok;

    *Lines = 0;
    ok = Wr(o, REG_SWITCHES0, SW0_PU_EN1 | SW0_PU_EN2 | SW0_MEAS_CC1);
    Us(o, 250);
    ok = ok && Rd(o, REG_STATUS0, &s1);
    ok = ok && Wr(o, REG_SWITCHES0, SW0_PU_EN1 | SW0_PU_EN2 | SW0_MEAS_CC2);
    Us(o, 250);
    ok = ok && Rd(o, REG_STATUS0, &s2);
    if (!ok)
        return 0;
    *Lines = (upd_u8)((!(s1 & ST0_COMP) ? 1 : 0) | (!(s2 & ST0_COMP) ? 2 : 0));
    return 1;
}

/* Our Rp and the measure block on the attached line: only the threshold moves.
 * 1 there, 0 gone, -1 the chip did not answer: that says nothing about the plug. */
int FusbSinkPresent(const FUSB_OPS *o)
{
    upd_u8 st0 = ST0_COMP;
    int ok = Wr(o, REG_MEASURE, MDAC_1V6);

    Us(o, 250);
    ok = ok && Rd(o, REG_STATUS0, &st0);
    return !ok ? -1 : !(st0 & ST0_COMP);
}

int FusbSourcePresent(const FUSB_OPS *o)
{
    int ok1, ok2;
    upd_u8 l1 = 0, l2;

    ok1 = Wr(o, REG_POWER, POWER_ALL);
    if (ok1)
        l1 = SinkBcLvl(o, SW0_MEAS_CC1, &ok1);
    l2 = SinkBcLvl(o, SW0_MEAS_CC2, &ok2);
    (void)Wr(o, REG_SWITCHES0, SW0_PDWN1 | SW0_PDWN2);
    return !ok1 || !ok2 ? -1 : (l1 || l2);
}

/* ---- PD (Fusb302Pd.c) ---- */

typedef struct {
    upd_u16 Hdr;
    upd_u32 Obj[7];
    upd_u32 N;
} PD_MSG;

typedef enum {
    PdRxNone = 0,
    PdRxMsg,
    PdRxHardReset,
    PdRxSoftReset,
    PdRxError
} PD_RX;

typedef struct {
    const FUSB_OPS *O;
    upd_u32 Pdo;
    FUSB_DP *Dp;
} PD_CTX;

static int PollIrqA(PD_CTX *c)
{
    upd_u8 v;

    if (!Rd(c->O, REG_INTERRUPTA, &v))
        return 0;
    c->Dp->IrqA |= v;
    return 1;
}

/*
 * The PD PHY on as tcpm_init + set_roles + set_pd_rx leave it for a source:
 * Rp and the measure block on the attached line, BMC TX on it, source/DFP,
 * PD 2.0 GoodCRCs, three hardware retries, FIFOs flushed.
 */
static int PdInit(PD_CTX *c, int Cc1, int Vconn)
{
    const FUSB_OPS *o = c->O;
    upd_u8 sw0, sw1, d;
    int ok;

    sw0 = Cc1 ? (SW0_PU_EN1 | SW0_MEAS_CC1) : (SW0_PU_EN2 | SW0_MEAS_CC2);
    if (Vconn)
        sw0 |= Cc1 ? SW0_VCONN_CC2 : SW0_VCONN_CC1;
    sw1 = SW1_POWERROLE | SW1_SPECREV0 | SW1_DATAROLE | SW1_AUTO_GCRC | (Cc1 ? SW1_TXCC1 : SW1_TXCC2);

    ok = Wr(o, REG_SWITCHES0, sw0) &&
         Wr(o, REG_CONTROL3, CTL3_RETRIES_3_AUTO) &&
         Wr(o, REG_MASK, NOT8(M_COLLISION)) &&
         Wr(o, REG_MASKA, NOT8(IRQA_RETRYFAIL | IRQA_HARDSENT | IRQA_TX_SUCCESS | IRQA_HARDRESET)) &&
         Wr(o, REG_MASKB, NOT8(1u)) &&
         Rmw(o, REG_CONTROL0, CTL0_TX_FLUSH, 0) &&
         Rmw(o, REG_CONTROL1, CTL1_RX_FLUSH, 0) &&
         Wr(o, REG_SWITCHES1, sw1) &&
         Rd(o, REG_INTERRUPTA, &d) &&
         Rd(o, REG_INTERRUPTB, &d) &&
         Rd(o, REG_INTERRUPT, &d);
    c->Dp->TxId = 0;
    c->Dp->RxId = -1;
    c->Dp->IrqA = 0;
    return ok;
}

/* One SOP message, waiting for GoodCRC (TX_SUCCESS) or RETRYFAIL. */
static int PdTx(PD_CTX *c, upd_u32 Type, const upd_u32 *Obj, upd_u32 N)
{
    upd_u8 buf[40], irq;
    upd_u32 len;
    upd_u64 end;

    len = UpdFifoMessage(UpdHeader(Type, N, c->Dp->TxId), Obj, N, buf);
    if (len == 0 || len > 30)
        return 0;
    c->Dp->IrqA &= NOT8(IRQA_TX_SUCCESS | IRQA_RETRYFAIL);
    (void)Rd(c->O, REG_INTERRUPT, &irq);
    if (!c->O->WriteBurst(c->O->Ctx, REG_FIFOS, buf, len))
        return 0;
    end = Now(c->O) + T_TX_DONE;
    do {
        if (!PollIrqA(c))
            return 0;
        if (c->Dp->IrqA & IRQA_TX_SUCCESS) {
            c->Dp->IrqA &= NOT8(IRQA_TX_SUCCESS);
            c->Dp->TxId = (upd_u8)((c->Dp->TxId + 1) & 7);
            return 1;
        }
        if (c->Dp->IrqA & IRQA_RETRYFAIL) {
            c->Dp->IrqA &= NOT8(IRQA_RETRYFAIL);
            return 0;
        }
        Us(c->O, 100);
    } while (Now(c->O) < end);
    return 0;
}

static int PdTxCtrl(PD_CTX *c, upd_u32 Type)
{
    return PdTx(c, Type, 0, 0);
}

static int PdTxSourceCaps(PD_CTX *c)
{
    c->Dp->CapsSent++;
    if (!PdTx(c, PD_DATA_SOURCE_CAP, &c->Pdo, 1))
        return 0;
    c->Dp->CapsAcked++;
    return 1;
}

/* Hard Reset (CONTROL3), waiting for HARDSENT. */
static int PdTxHardReset(PD_CTX *c)
{
    upd_u64 end;

    c->Dp->IrqA &= NOT8(IRQA_HARDSENT);
    if (!Rmw(c->O, REG_CONTROL3, CTL3_SEND_HARD_RESET, 0))
        return 0;
    end = Now(c->O) + T_TX_DONE;
    do {
        if (!PollIrqA(c))
            return 0;
        if (c->Dp->IrqA & IRQA_HARDSENT) {
            c->Dp->IrqA &= NOT8(IRQA_HARDSENT);
            return 1;
        }
        Us(c->O, 100);
    } while (Now(c->O) < end);
    return 0;
}

/* The next message for us: GoodCRCs and repeated MessageIDs dropped. A FIFO
 * that never reads empty (the chip gone from the bus, a partner that floods)
 * is an error, so that the caller always gets its turn back. */
#define RX_SKIP_MAX 64

static PD_RX PdRxOne(PD_CTX *c, PD_MSG *m)
{
    upd_u8 st1, head[3], rest[32];
    upd_u32 i, id, n;

    for (n = 0; n < RX_SKIP_MAX; n++) {
        if (!PollIrqA(c))
            return PdRxError;
        if (c->Dp->IrqA & IRQA_HARDRESET) {
            c->Dp->IrqA &= NOT8(IRQA_HARDRESET);
            return PdRxHardReset;
        }
        if (!Rd(c->O, REG_STATUS1, &st1))
            return PdRxError;
        if (st1 & ST1_RX_EMPTY)
            return PdRxNone;
        if (!c->O->ReadBurst(c->O->Ctx, REG_FIFOS, head, 3))
            return PdRxError;
        m->Hdr = (upd_u16)(head[1] | ((upd_u16)head[2] << 8));
        m->N = UpdHdrObjects(m->Hdr);
        if (!c->O->ReadBurst(c->O->Ctx, REG_FIFOS, rest, 4 * m->N + 4))
            return PdRxError;
        for (i = 0; i < m->N; i++)
            m->Obj[i] = rest[4 * i] | ((upd_u32)rest[4 * i + 1] << 8) |
                        ((upd_u32)rest[4 * i + 2] << 16) | ((upd_u32)rest[4 * i + 3] << 24);
        if (!UpdRxTokenIsSop(head[0]) || UpdIsCtrl(m->Hdr, PD_CTRL_GOODCRC))
            continue;
        id = UpdHdrMsgId(m->Hdr);
        if (!UpdIsCtrl(m->Hdr, PD_CTRL_SOFT_RESET) && c->Dp->RxId == (signed char)id)
            continue;
        c->Dp->RxId = (signed char)id;
        return PdRxMsg;
    }
    return PdRxError;
}

static void TakeStatus(PD_CTX *c, upd_u32 Status)
{
    c->Dp->StatusVdo = Status;
    c->Dp->Hpd = (Status & UPD_DP_STATUS_HPD) != 0;
}

/* What tcpm.c answers in SRC_READY. */
static PD_RX PdUnsolicited(PD_CTX *c, const PD_MSG *m)
{
    upd_u32 nak;

    if (UpdIsCtrl(m->Hdr, PD_CTRL_SOFT_RESET)) {
        c->Dp->TxId = 0;
        (void)PdTxCtrl(c, PD_CTRL_ACCEPT);
        c->Dp->RxId = -1;
        c->Dp->Contract = 0;
        return PdRxSoftReset;
    }
    if (UpdIsData(m->Hdr, PD_DATA_REQUEST)) {
        if (UpdRequestOk(m->Obj[0], c->Pdo) && PdTxCtrl(c, PD_CTRL_ACCEPT)) {
            Us(c->O, T_SRC_TRANSITION);
            c->Dp->Contract = PdTxCtrl(c, PD_CTRL_PS_RDY);
        } else {
            (void)PdTxCtrl(c, PD_CTRL_REJECT);
        }
        return PdRxNone;
    }
    if (UpdIsCtrl(m->Hdr, PD_CTRL_GET_SOURCE_CAP)) {
        (void)PdTxSourceCaps(c);
        return PdRxNone;
    }
    if (UpdIsCtrl(m->Hdr, PD_CTRL_GET_SINK_CAP) || UpdIsCtrl(m->Hdr, PD_CTRL_DR_SWAP) ||
        UpdIsCtrl(m->Hdr, PD_CTRL_PR_SWAP) || UpdIsCtrl(m->Hdr, PD_CTRL_VCONN_SWAP)) {
        (void)PdTxCtrl(c, PD_CTRL_REJECT);
        return PdRxNone;
    }
    if (UpdIsData(m->Hdr, PD_DATA_VENDOR_DEF) && UpdVdmStructured(m->Obj[0])) {
        if (UpdVdmCmd(m->Obj[0]) == UPD_VDM_ATTENTION && UpdVdmSvid(m->Obj[0]) == UPD_SVID_DP) {
            c->Dp->Attentions++;
            if (m->N >= 2) {
                if (m->Obj[1] & UPD_DP_STATUS_IRQ_HPD)
                    c->Dp->IrqHpds++;
                TakeStatus(c, m->Obj[1]);
            }
        } else if (UpdVdmCmdType(m->Obj[0]) == UPD_VDM_REQ) {
            nak = UpdVdmHeader(UpdVdmSvid(m->Obj[0]), UpdVdmCmd(m->Obj[0]),
                               UpdVdmObjPos(m->Obj[0]), UPD_VDM_NAK);
            (void)PdTx(c, PD_DATA_VENDOR_DEF, &nak, 1);
        }
    }
    return PdRxNone;
}

typedef int (*PD_WANT)(const PD_MSG *m, upd_u32 Arg);

static PD_RX PdWait(PD_CTX *c, PD_WANT Want, upd_u32 Arg, upd_u32 Usec, PD_MSG *m)
{
    upd_u64 end = Now(c->O) + Usec;
    PD_RX rx;

    do {
        rx = PdRxOne(c, m);
        if (rx == PdRxMsg) {
            if (Want && Want(m, Arg))
                return PdRxMsg;
            if (PdUnsolicited(c, m) == PdRxSoftReset)
                return PdRxSoftReset;
            continue;
        }
        if (rx == PdRxHardReset || rx == PdRxError)
            return rx;
        Us(c->O, 200);
    } while (Now(c->O) < end);
    return PdRxNone;
}

static int WantRequest(const PD_MSG *m, upd_u32 Arg)
{
    (void)Arg;
    return UpdIsData(m->Hdr, PD_DATA_REQUEST);
}

static int WantAccept(const PD_MSG *m, upd_u32 Arg)
{
    (void)Arg;
    return UpdIsCtrl(m->Hdr, PD_CTRL_ACCEPT);
}

static int WantVdmAnswer(const PD_MSG *m, upd_u32 SvidCmd)
{
    return UpdIsData(m->Hdr, PD_DATA_VENDOR_DEF) &&
           UpdVdmIsAnswer(m->Obj[0], SvidCmd >> 16, SvidCmd & 0xFF);
}

static int WantDpHpd(const PD_MSG *m, upd_u32 Arg)
{
    (void)Arg;
    return UpdIsData(m->Hdr, PD_DATA_VENDOR_DEF) && m->N >= 2 &&
           UpdVdmCmd(m->Obj[0]) == UPD_VDM_ATTENTION && UpdVdmSvid(m->Obj[0]) == UPD_SVID_DP &&
           (m->Obj[1] & UPD_DP_STATUS_HPD) != 0;
}

static PD_RX PdContract(PD_CTX *c)
{
    PD_MSG m;
    PD_RX rx;
    upd_u32 t;

    for (t = 0; t < CAPS_TRIES && !c->Dp->Contract; t++) {
        /* No GoodCRC at all: nothing on the far end speaks PD. */
        if (t >= CAPS_TRIES_NO_GOODCRC && c->Dp->CapsAcked == 0)
            break;
        if (!PdTxSourceCaps(c)) {
            Us(c->O, T_SEND_SOURCE_CAP);
            continue;
        }
        rx = PdWait(c, WantRequest, 0, T_SENDER_RESPONSE, &m);
        if (rx == PdRxHardReset || rx == PdRxError)
            return rx;
        if (rx != PdRxMsg)
            continue;
        if (UpdRequestOk(m.Obj[0], c->Pdo) && PdTxCtrl(c, PD_CTRL_ACCEPT)) {
            Us(c->O, T_SRC_TRANSITION);
            c->Dp->Contract = PdTxCtrl(c, PD_CTRL_PS_RDY);
        } else {
            (void)PdTxCtrl(c, PD_CTRL_REJECT);
        }
    }
    return c->Dp->Contract ? PdRxMsg : PdRxNone;
}

/* One structured VDM and its answer; BUSY and timeouts asked again (3). */
static int PdVdm(PD_CTX *c, upd_u32 Svid, upd_u32 Cmd, upd_u32 ObjPos, const upd_u32 *Vdo, PD_MSG *Ans)
{
    upd_u32 obj[2], n, t;
    PD_RX rx;

    Ans->N = 0;
    Ans->Hdr = 0;
    obj[0] = UpdVdmHeader(Svid, Cmd, ObjPos, UPD_VDM_REQ);
    n = 1;
    if (Vdo) {
        obj[1] = *Vdo;
        n = 2;
    }
    for (t = 0; t < 3; t++) {
        if (!PdTx(c, PD_DATA_VENDOR_DEF, obj, n))
            continue;
        rx = PdWait(c, WantVdmAnswer, (Svid << 16) | Cmd, T_VDM_RESPONSE, Ans);
        if (rx != PdRxMsg) {
            if (rx == PdRxNone)
                continue;
            return 0;
        }
        switch (UpdVdmCmdType(Ans->Obj[0])) {
        case UPD_VDM_ACK:
            return 1;
        case UPD_VDM_BUSY:
            Us(c->O, 50000);
            continue;
        default:
            return 0;
        }
    }
    return 0;
}

/*
 * Discover Identity, SVIDs, Modes for 0xFF01, then Enter Mode, DP Status,
 * DP Configure. Adopting (AdoptLanes != 0): DP Status before Enter Mode; an
 * ACK means the mode is still entered, and Configure is skipped when the
 * PHY already carries the pin's lane count.
 */
static void PdEnterDp(PD_CTX *c, upd_u32 AdoptLanes)
{
    FUSB_DP *dp = c->Dp;
    PD_MSG ans;
    upd_u32 i, pos = 0, vdo, pin;
    int entered = 0;

    if (!PdVdm(c, UPD_SVID_PD, UPD_VDM_DISC_IDENT, 0, 0, &ans) || ans.N < 2 || !UpdIdModal(ans.Obj[1])) {
        if (ans.N >= 2)
            dp->IdHeader = ans.Obj[1];
        return;
    }
    dp->IdHeader = ans.Obj[1];
    dp->Step = FusbDpIdentity;
    if (!PdVdm(c, UPD_SVID_PD, UPD_VDM_DISC_SVID, 0, 0, &ans) || ans.N < 2 ||
        !UpdSvidsHave(&ans.Obj[1], ans.N - 1, UPD_SVID_DP))
        return;
    dp->Step = FusbDpSvid;
    if (!PdVdm(c, UPD_SVID_DP, UPD_VDM_DISC_MODES, 0, 0, &ans))
        return;
    for (i = 1; i < ans.N; i++) {
        if (UpdDpModeUsable(ans.Obj[i])) {
            pos = i;
            dp->ModeVdo = ans.Obj[i];
            break;
        }
    }
    if (pos == 0)
        return;
    dp->ObjPos = pos;
    dp->Step = FusbDpModes;
    pin = UpdDpPickPin(dp->ModeVdo);
    if (pin == 0)
        return;

    vdo = UPD_DP_OUR_STATUS;
    if (AdoptLanes != 0 && PdVdm(c, UPD_SVID_DP, UPD_VDM_DP_STATUS, pos, &vdo, &ans)) {
        entered = 1;
        dp->Adopted = 1;
        dp->Step = FusbDpStatus;
        if (ans.N >= 2)
            TakeStatus(c, ans.Obj[1]);
        /* The firmware may have picked another pin of the same mode: the
         * PHY's lane count says which family it was. */
        if (AdoptLanes == 4 && UpdDpPinLanes(pin) != 4)
            pin = (UpdDpUfpPins(dp->ModeVdo) & UPD_DP_PIN_C) ? UPD_DP_PIN_C :
                  (UpdDpUfpPins(dp->ModeVdo) & UPD_DP_PIN_E) ? UPD_DP_PIN_E : pin;
        if (UpdDpPinLanes(pin) == AdoptLanes || AdoptLanes == FUSB_ADOPT_ANY) {
            dp->ConfigVdo = UpdDpConfigVdo(dp->ModeVdo, pin);
            goto configured;
        }
    }
    if (!entered) {
        if (!PdVdm(c, UPD_SVID_DP, UPD_VDM_ENTER_MODE, pos, 0, &ans))
            return;
        dp->Step = FusbDpEntered;
        vdo = UPD_DP_OUR_STATUS;
        if (!PdVdm(c, UPD_SVID_DP, UPD_VDM_DP_STATUS, pos, &vdo, &ans))
            return;
        if (ans.N >= 2)
            TakeStatus(c, ans.Obj[1]);
        dp->Step = FusbDpStatus;
    }
    dp->ConfigVdo = UpdDpConfigVdo(dp->ModeVdo, pin);
    if (!PdVdm(c, UPD_SVID_DP, UPD_VDM_DP_CONFIG, pos, &dp->ConfigVdo, &ans))
        return;

configured:
    dp->Step = FusbDpConfigured;
    dp->Configured = 1;
    dp->Pin = pin;
    dp->DpLanes = UpdDpPinLanes(pin);
    /* An adapter raises HPD once its own side has a monitor. */
    if (!dp->Hpd && !dp->Adopted) {
        if (PdWait(c, WantDpHpd, 0, T_HPD_WAIT, &ans) == PdRxMsg)
            TakeStatus(c, ans.Obj[1]);
    }
}

/* Ra (an e-marked cable, a VCONN-powered adapter) on the other line. */
static int OtherLineIsRa(const FUSB_OPS *o, int Cc1)
{
    upd_u8 st0 = 0;
    int ok;

    ok = Wr(o, REG_SWITCHES0, SW0_PU_EN1 | SW0_PU_EN2 | (Cc1 ? SW0_MEAS_CC2 : SW0_MEAS_CC1)) &&
         Wr(o, REG_MEASURE, MDAC_0V2);
    Us(o, 1000);
    ok = ok && Rd(o, REG_STATUS0, &st0);
    (void)Wr(o, REG_SWITCHES0, Cc1 ? (SW0_PU_EN1 | SW0_MEAS_CC1) : (SW0_PU_EN2 | SW0_MEAS_CC2));
    return ok && !(st0 & ST0_COMP);
}

/* Soft_Reset (MessageID 0) and its Accept: both sides' MessageIDs start
 * over, the contract is negotiated again, modes stay entered. 1 accepted,
 * 0 only its GoodCRC came, -1 not even that: nobody there speaks PD. */
static int PdSoftReset(PD_CTX *c)
{
    PD_MSG m;

    c->Dp->TxId = 0;
    c->Dp->RxId = -1;
    c->Dp->Contract = 0;
    if (!PdTxCtrl(c, PD_CTRL_SOFT_RESET))
        return -1;
    return PdWait(c, WantAccept, 0, T_SENDER_RESPONSE, &m) == PdRxMsg;
}

void FusbDpAltMode(const FUSB_OPS *o, const FUSB_PROBE *P, upd_u32 VbusMilliAmps,
                   int VconnSupply, int MayCycleVbus, upd_u32 AdoptLanes, FUSB_DP *Dp)
{
    PD_CTX c;
    upd_u32 attempt;
    PD_RX rx;
    int adopt = AdoptLanes != 0;

    Zero(Dp, sizeof(*Dp));
    if (P->Partner != FusbSink || !P->RpPresented)
        return;
    Dp->Cc1 = P->Cc1;
    c.O = o;
    c.Pdo = UpdSourcePdo(VbusMilliAmps ? VbusMilliAmps : 500);
    c.Dp = Dp;
    Dp->RxId = -1;
    if (adopt) {
        upd_u8 sw0 = 0;
        /* Keep the firmware's VCONN; measuring Ra now would drop it. */
        if (Rd(o, REG_SWITCHES0, &sw0))
            Dp->Vconn = (sw0 & (SW0_VCONN_CC1 | SW0_VCONN_CC2)) != 0;
    } else if (VconnSupply && OtherLineIsRa(o, P->Cc1)) {
        Dp->Vconn = 1;
    }

    for (attempt = 0; attempt < 3 && Dp->Step < FusbDpConfigured; attempt++) {
        if (!PdInit(&c, P->Cc1, Dp->Vconn)) {
            LOG(o, "PD set-up failed on I2C");
            break;
        }
        if (Dp->Vconn && attempt == 0 && !adopt)
            Us(o, 10000);
        Dp->Step = FusbDpPdInit;
        if (adopt) {
            int sr = PdSoftReset(&c);

            /* A partner that speaks PD may be started over without VBUS. A
             * plain USB device may not: what is left of the session is our
             * own last attempt, and the device is in use. */
            if (sr >= 0)
                MayCycleVbus = 1;
            if (sr <= 0 && MayCycleVbus) {
                /* No answer: a Hard Reset, then everything from the start. */
                LOG(o, "adopt: no Accept to Soft_Reset, sending Hard Reset");
                (void)PdTxHardReset(&c);
                adopt = 0;
                AdoptLanes = 0;
                if (o->Vbus) {
                    o->Vbus(o->Ctx, 0);
                    Us(o, T_VBUS_OFF);
                    o->Vbus(o->Ctx, 1);
                    Us(o, T_VBUS_ON);
                    Dp->VbusCycled = 1;
                }
                continue;
            }
        }
        rx = PdContract(&c);
        if (rx == PdRxHardReset || (rx == PdRxNone && !Dp->Contract)) {
            /* A sink that gave up on PD starts over only without VBUS. */
            if (!MayCycleVbus || !o->Vbus || Dp->VbusCycled ||
                (rx != PdRxHardReset && Dp->CapsAcked == 0))
                break;
            adopt = 0;
            AdoptLanes = 0;
            o->Vbus(o->Ctx, 0);
            Us(o, T_VBUS_OFF);
            o->Vbus(o->Ctx, 1);
            Us(o, T_VBUS_ON);
            Dp->VbusCycled = 1;
            continue;
        }
        if (rx == PdRxError)
            break;
        Dp->Step = FusbDpContract;
        PdEnterDp(&c, AdoptLanes);
        if (!Dp->Contract)
            continue;           /* a Soft_Reset during discovery */
        break;
    }
    LOG(o, "DP alt mode: step %d, caps %u/%u, VCONN %d, VBUS cycled %d, id 0x%08x mode 0x%08x "
        "status 0x%08x config 0x%08x, pin %c (%u lanes), HPD %d, adopted %d",
        (int)Dp->Step, Dp->CapsSent, Dp->CapsAcked, Dp->Vconn, Dp->VbusCycled, Dp->IdHeader,
        Dp->ModeVdo, Dp->StatusVdo, Dp->ConfigVdo, UpdDpPinName(Dp->Pin), Dp->DpLanes, Dp->Hpd,
        Dp->Adopted);
}

upd_u32 FusbDpService(const FUSB_OPS *o, upd_u32 VbusMilliAmps, FUSB_DP *Dp)
{
    PD_CTX c;
    PD_MSG m;
    PD_RX rx;
    upd_u32 ev = 0, i, irqHpdBefore = Dp->IrqHpds;
    int hpdBefore = Dp->Hpd;
    int present;
    upd_u8 d;

    c.O = o;
    c.Pdo = UpdSourcePdo(VbusMilliAmps ? VbusMilliAmps : 500);
    c.Dp = Dp;
    /* Clear what holds the INT pin low (the CRC_CHK of each message). */
    (void)Rd(o, REG_INTERRUPT, &d);
    (void)Rd(o, REG_INTERRUPTB, &d);
    for (i = 0; i < 4; i++) {
        rx = PdRxOne(&c, &m);
        if (rx == PdRxNone)
            break;
        if (rx == PdRxHardReset) {
            ev |= FUSB_EV_HARD_RESET;
            Dp->Contract = 0;
            break;
        }
        if (rx == PdRxError) {
            ev |= FUSB_EV_I2C_ERROR;
            break;
        }
        if (PdUnsolicited(&c, &m) == PdRxSoftReset) {
            ev |= FUSB_EV_SOFT_RESET;
            /* As a source: our caps again, the sink's Request, the contract. */
            (void)PdContract(&c);
        }
    }
    if (Dp->Hpd != hpdBefore)
        ev |= FUSB_EV_HPD_CHANGED;
    if (Dp->IrqHpds != irqHpdBefore)
        ev |= FUSB_EV_IRQ_HPD;

    /* Still attached? Two open readings in a row make a detach. */
    present = FusbSinkPresent(o);
    if (present == 0) {
        if (++Dp->DetachCount >= GONE_POLLS)
            ev |= FUSB_EV_DETACHED;
    } else if (present > 0) {
        Dp->DetachCount = 0;
    }
    return ev;
}

int FusbIrqEnable(const FUSB_OPS *o, int On)
{
    if (!On)
        return Rmw(o, REG_CONTROL0, CTL0_INT_MASK, 0);
    return Wr(o, REG_MASK, NOT8(M_COLLISION | M_CRC_CHK)) &&
           Rmw(o, REG_CONTROL0, 0, CTL0_INT_MASK);
}

/* ---- the port (UsbcDp.c) ---- */

const char *RkPortStateName(RK_PORT_STATE S)
{
    switch (S) {
    case RkPortOff:     return "off";
    case RkPortIdle:    return "idle";
    case RkPortSource:  return "source attached";
    case RkPortSinkUsb: return "USB device";
    case RkPortSinkDp:  return "DisplayPort";
    default:            return "?";
    }
}

static int MapsEqual(const UDP_TYPEC_MAP *a, const UDP_TYPEC_MAP *b)
{
    int i;

    if (a->DpLanes != b->DpLanes || a->Usb != b->Usb || a->AuxInvert != b->AuxInvert ||
        a->UsbRxPad != b->UsbRxPad)
        return 0;
    for (i = 0; i < 4; i++)
        if (a->LaneMuxDp[i] != b->LaneMuxDp[i] || a->DpLaneSel[i] != b->DpLaneSel[i])
            return 0;
    return 1;
}

static void SetVbus(RK_PORT *p, int On)
{
    if (p->Ops->Vbus)
        p->Ops->Vbus(p->Ops->Ctx, On);
    p->VbusOn = On;
}

void RkPortInit(RK_PORT *p, const FUSB_OPS *Ops, upd_u32 VbusMilliAmps, int VconnSupply, int UseIrq)
{
    Zero(p, sizeof(*p));
    p->Ops = Ops;
    p->VbusMilliAmps = VbusMilliAmps;
    p->VconnSupply = VconnSupply;
    p->UseIrq = UseIrq;
    p->VbusOn = -1;
    p->Remap = RK_PORT_REMAP_ALWAYS;
    (void)UdpTypecMap(0, 2, &p->Map);
}

void RkPortSetUsbOnly(RK_PORT *p)
{
    p->UsbOnly = 1;
    p->VconnSupply = 0;
}

void RkPortSetTwoLanes(RK_PORT *p, int Remap)
{
    p->TwoLanes = 1;
    p->Remap = Remap;
}

void RkPortPhyFailed(RK_PORT *p)
{
    p->PhyMapValid = 0;
    if (p->State == RkPortSinkDp) {
        p->State = RkPortSinkUsb;
        p->Generation++;
    }
}

void RkPortSetPhyMap(RK_PORT *p, const UDP_TYPEC_MAP *Map, int Valid)
{
    if (Valid)
        p->PhyMap = *Map;
    p->PhyMapValid = Valid;
}

void RkPortPhyApplied(RK_PORT *p)
{
    p->PhyMap = p->Map;
    p->PhyMapValid = 1;
}

/* The map a sink wants, and EV_MAP when the PHY has something else. */
static upd_u32 WantMap(RK_PORT *p)
{
    upd_u32 lanes = (p->State == RkPortSinkDp) ? p->Dp.DpLanes : 2;

    (void)UdpTypecMap(!p->Probe.Cc1, lanes, &p->Map);
    if (p->UsbOnly)
        return 0;           /* the PHY is the firmware's */
    if (p->PhyMapValid && MapsEqual(&p->Map, &p->PhyMap))
        return 0;
    if (p->Remap == RK_PORT_REMAP_ALWAYS || (p->Remap == RK_PORT_REMAP_DP && p->State == RkPortSinkDp))
        return RK_PORT_EV_MAP;
    if (p->State == RkPortSinkDp) {
        LOG(p->Ops, "DisplayPort on CC%d, the PHY's lanes are the other way round: not used", p->Probe.Cc1 ? 1 : 2);
        p->State = RkPortSinkUsb;
        p->WrongSide = 1;
    }
    return 0;
}

/* DisplayPort entered, or not; the lanes the PHY gives it. */
static RK_PORT_STATE SinkState(RK_PORT *p)
{
    if (!p->Dp.Configured || (p->Dp.DpLanes != 2 && p->Dp.DpLanes != 4))
        return RkPortSinkUsb;
    if (p->TwoLanes)
        p->Dp.DpLanes = 2;
    return RkPortSinkDp;
}

static upd_u32 GoIdle(RK_PORT *p, const char *Why)
{
    const FUSB_OPS *o = p->Ops;

    LOG(o, "%s (%s), port idle", Why, RkPortStateName(p->State));
    if (p->State != RkPortIdle && p->State != RkPortOff)
        p->Detaches++;
    /* A sink gone: our 5 V off, so a charger plugged in next meets no
     * second source (tcpm SRC_UNATTACHED). */
    SetVbus(p, 0);
    p->State = RkPortIdle;
    p->IgnoreLines = 0;
    p->GoneCount = 0;
    p->WrongSide = 0;
    Zero(&p->Dp, sizeof(p->Dp));
    (void)FusbWatchStart(o);
    p->Generation++;
    return RK_PORT_EV_CHANGED | RK_PORT_EV_DETACHED;
}

/* Probe, VBUS for a sink, PD and the alt mode (UsbcDp.c Attach). */
static upd_u32 Attach(RK_PORT *p, int MayCycleVbus)
{
    const FUSB_OPS *o = p->Ops;
    upd_u32 ev = RK_PORT_EV_CHANGED;

    Zero(&p->Dp, sizeof(p->Dp));
    p->WrongSide = 0;
    FusbProbe(o, &p->Probe);
    switch (p->Probe.Partner) {
    case FusbSink:
        if (p->VbusOn != 1) {
            SetVbus(p, 1);
            Us(o, T_VBUS_SINK_BOOT);
        }
        if (p->UsbOnly) {
            p->State = RkPortSinkUsb;
            p->Attaches++;
            break;
        }
        FusbDpAltMode(o, &p->Probe, p->VbusMilliAmps, p->VconnSupply, MayCycleVbus, 0, &p->Dp);
        p->State = SinkState(p);
        p->Attaches++;
        ev |= WantMap(p);
        break;
    case FusbSource:
        SetVbus(p, 0);
        p->State = RkPortSource;
        p->Attaches++;
        break;
    case FusbOpen:
    case FusbRdBoth:
        SetVbus(p, 0);
        p->State = RkPortIdle;
        break;
    default:
        p->State = RkPortOff;
        break;
    }
    if (p->State == RkPortSinkDp && p->UseIrq)
        (void)FusbIrqEnable(o, 1);
    p->GoneCount = 0;
    p->Generation++;
    return ev;
}

/*
 * What the RK3576 firmware leaves at ExitBootServices for a sink: our Rp on
 * its line (Rk3576Fusb302Lib), the 5 V on, no PD. The measure block, which it
 * does not always leave there, is put on the line.
 */
static int FirmwareSink(RK_PORT *p, int *Cc1)
{
    upd_u8 sw0;
    int pu1, pu2;

    if (!Rd(p->Ops, REG_SWITCHES0, &sw0))
        return 0;
    pu1 = (sw0 & SW0_PU_EN1) != 0;
    pu2 = (sw0 & SW0_PU_EN2) != 0;
    if (pu1 == pu2 || (sw0 & (SW0_PDWN1 | SW0_PDWN2)))
        return 0;
    if (!Wr(p->Ops, REG_SWITCHES0, pu1 ? (SW0_PU_EN1 | SW0_MEAS_CC1) : (SW0_PU_EN2 | SW0_MEAS_CC2)))
        return 0;
    *Cc1 = pu1;
    return FusbSinkPresent(p->Ops) > 0;
}

/*
 * A PD session the firmware left running: Rp on exactly one line,
 * automatic GoodCRC on, and the sink still there.
 */
static int FirmwareSession(RK_PORT *p, int *Cc1)
{
    const FUSB_OPS *o = p->Ops;
    upd_u8 sw0, sw1;
    int pu1, pu2;

    if (!Rd(o, REG_SWITCHES0, &sw0) || !Rd(o, REG_SWITCHES1, &sw1))
        return 0;
    pu1 = (sw0 & SW0_PU_EN1) != 0;
    pu2 = (sw0 & SW0_PU_EN2) != 0;
    if (!(sw1 & SW1_AUTO_GCRC) || pu1 == pu2)
        return 0;
    *Cc1 = pu1;
    return FusbSinkPresent(o) > 0;
}

upd_u32 RkPortStart(RK_PORT *p)
{
    const FUSB_OPS *o = p->Ops;
    upd_u8 id;
    int cc1 = 0;
    upd_u32 ev, lanes;

    if (!Rd(o, REG_DEVICE_ID, &id)) {
        p->State = RkPortOff;
        LOG(o, "no FUSB302 answering");
        return RK_PORT_EV_CHANGED;
    }
    p->Probe.DeviceId = id;
    if (p->UsbOnly && FirmwareSink(p, &cc1)) {
        p->Probe.Partner = FusbSink;
        p->Probe.Cc1 = cc1;
        p->Probe.RpPresented = 1;
        SetVbus(p, 1);
        LOG(o, "a USB device on CC%d, powered by the firmware", cc1 ? 1 : 2);
        p->State = RkPortSinkUsb;
        p->Adoptions++;
        p->Generation++;
        return RK_PORT_EV_CHANGED | WantMap(p);
    }
    if (!p->UsbOnly && FirmwareSession(p, &cc1)) {
        /* The PHY's DP lane count tells which pin family the firmware set. */
        lanes = (p->PhyMapValid && (p->PhyMap.DpLanes == 2 || p->PhyMap.DpLanes == 4)) ?
                p->PhyMap.DpLanes : 2;
        if (p->TwoLanes)
            lanes = FUSB_ADOPT_ANY;
        p->Probe.Partner = FusbSink;
        p->Probe.Cc1 = cc1;
        p->Probe.RpPresented = 1;
        p->VbusOn = 1;      /* the firmware switched it on for this sink */
        if (o->Vbus)
            o->Vbus(o->Ctx, 1);
        LOG(o, "adopting the firmware's PD session on CC%d, PHY %u DP lanes", cc1 ? 1 : 2, lanes);
        FusbDpAltMode(o, &p->Probe, p->VbusMilliAmps, p->VconnSupply, p->PhyDpOn, lanes, &p->Dp);
        p->Adoptions++;
        p->State = SinkState(p);
        if (p->Dp.VbusCycled)
            p->HardResets++;
        if (p->State == RkPortSinkDp && p->UseIrq)
            (void)FusbIrqEnable(o, 1);
        p->Generation++;
        return RK_PORT_EV_CHANGED | WantMap(p);
    }
    /* Anything else: as the firmware does at boot. What it powers already on
     * the RK3576 may be in use. */
    ev = Attach(p, !(p->TwoLanes && FirmwareSink(p, &cc1)));
    if (p->State == RkPortIdle) {
        SetVbus(p, 0);
        (void)FusbWatchStart(o);
    }
    return ev;
}

upd_u32 RkPortPollMs(const RK_PORT *p)
{
    switch (p->State) {
    case RkPortSinkDp:  return p->UseIrq ? 200 : 50;    /* Attentions, a Soft_Reset */
    case RkPortOff:     return 2000;
    default:            return 200;
    }
}

/* Two open readings in a row; one that failed neither counts nor clears. */
static int Gone(RK_PORT *p, int Present)
{
    if (Present == 0)
        p->GoneCount++;
    else if (Present > 0)
        p->GoneCount = 0;
    return p->GoneCount >= GONE_POLLS;
}

upd_u32 RkPortPoll(RK_PORT *p)
{
    const FUSB_OPS *o = p->Ops;
    upd_u8 lines;
    upd_u32 ev = 0, e;

    switch (p->State) {
    case RkPortIdle:
        if (!FusbWatchPoll(o, &lines))
            break;
        if (lines == 0) {
            p->IgnoreLines = 0;
            break;
        }
        if (lines == p->IgnoreLines)
            break;
        LOG(o, "something on CC%s%s, probing", (lines & 1) ? "1" : "", (lines & 2) ? "2" : "");
        ev = Attach(p, 1);
        if (p->State == RkPortIdle) {
            /* A lone Ra (a cable with nothing at the end): not again. */
            p->IgnoreLines = lines;
            (void)FusbWatchStart(o);
        }
        break;

    case RkPortSinkDp:
        e = FusbDpService(o, p->VbusMilliAmps, &p->Dp);
        if (e & FUSB_EV_DETACHED)
            return GoIdle(p, "unplugged");
        if (e & FUSB_EV_HARD_RESET) {
            /* The partner dropped the contract and the mode: as a source,
             * VBUS off and on (tcpm SRC_HARD_RESET_VBUS_OFF), then again. */
            p->HardResets++;
            LOG(o, "partner sent Hard Reset, starting over");
            SetVbus(p, 0);
            Us(o, T_VBUS_OFF);
            p->State = RkPortIdle;
            Zero(&p->Dp, sizeof(p->Dp));
            ev = Attach(p, 0) | RK_PORT_EV_DETACHED;
            break;
        }
        if (e & FUSB_EV_HPD_CHANGED) {
            p->Generation++;
            ev |= RK_PORT_EV_CHANGED | RK_PORT_EV_HPD;
        }
        if (e & FUSB_EV_IRQ_HPD) {
            p->Generation++;
            ev |= RK_PORT_EV_CHANGED | RK_PORT_EV_IRQ_HPD;
        }
        break;

    case RkPortSinkUsb:
        if (Gone(p, FusbSinkPresent(o)))
            return GoIdle(p, "unplugged");
        break;

    case RkPortSource:
        if (Gone(p, FusbSourcePresent(o)))
            return GoIdle(p, "source unplugged");
        break;

    case RkPortOff:
    default: {
        upd_u8 id;
        /* The chip back (the I2C controller's driver restarted)? */
        if (Rd(o, REG_DEVICE_ID, &id))
            ev = RkPortStart(p);
        break;
    }
    }
    return ev;
}
