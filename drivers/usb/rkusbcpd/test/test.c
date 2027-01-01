/*
 * test.c - rkusbcpd's port, PD and alt mode code against a simulated
 * FUSB302 and partner, and the PHY remap against fake registers.
 *
 *   make -C drivers/usb/rkusbcpd/test run
 *
 * The chip model: SWITCHES0/1, MEASURE, the comparator and BC_LVL from the
 * partner's termination (Rd, Rp, Ra, open), the TX FIFO tokens decoded
 * into messages, the partner's GoodCRC (TX_SUCCESS) and answers queued in
 * the RX FIFO with GoodCRCs between them, INTERRUPTA clear-on-read, Hard
 * Reset. The partner: a PD 2.0 sink that requests 5 V, answers Discover
 * Identity/SVIDs/Modes, Enter Mode, DP Status and Configure, Soft_Reset,
 * and sends Attentions when told to.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../fusb302.h"
#include "../udphy.h"
#include "../udphy76.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

/* ---- partner ---- */

enum { T_OPEN, T_SINK, T_SOURCE };

typedef struct {
    int Type;           /* T_* */
    int Cc1;            /* attached on CC1 */
    int Ra;             /* Ra on the other line (e-marked cable / VCONN-powered) */
    int Pd;             /* speaks PD */
    int IgnoreSoftReset;
    upd_u32 ModeVdo;    /* DP capabilities; 0: no DP */
    int HpdHigh;
    /* PD state */
    int Contract, Entered;
    upd_u32 Pin;
    upd_u8 TxId;
    int LastRxId;       /* our last MessageID seen, -1 none */
    int Vbus;
    /* what we sent */
    upd_u32 Vdm[64];
    int NVdm;
    int SoftResets, HardResets, Caps, Requests;
} PARTNER;

/* ---- chip ---- */

typedef struct {
    upd_u8 Reg[0x44];
    upd_u8 Rx[512];
    int RxHead, RxTail;
    upd_u8 IrqA;
    upd_u64 Now;
    int Vbus;
    int VbusCycles;
    int Stuck;          /* the RX FIFO never reads empty */
    int I2cDead;        /* no transfer on the bus works */
    PARTNER *P;
    int Verbose;
} SIM;

static SIM S;
static PARTNER Pt;

static void RxPush(upd_u8 b) { S.Rx[S.RxTail++ % sizeof(S.Rx)] = b; }

static void RxMsg(upd_u16 Hdr, const upd_u32 *Obj, upd_u32 N)
{
    RxPush(0xE0);
    RxPush((upd_u8)Hdr);
    RxPush((upd_u8)(Hdr >> 8));
    for (upd_u32 i = 0; i < N; i++) {
        RxPush((upd_u8)Obj[i]); RxPush((upd_u8)(Obj[i] >> 8));
        RxPush((upd_u8)(Obj[i] >> 16)); RxPush((upd_u8)(Obj[i] >> 24));
    }
    for (int i = 0; i < 4; i++)
        RxPush(0xCC);   /* CRC */
}

/* The sink's header: UFP, sink, PD 2.0. */
static upd_u16 PHdr(upd_u32 Type, upd_u32 N)
{
    upd_u16 h = (upd_u16)((Type & 0x1F) | (1u << 6) | ((Pt.TxId & 7u) << 9) | ((N & 7u) << 12));
    Pt.TxId = (upd_u8)((Pt.TxId + 1) & 7);
    return h;
}

static void PSend(upd_u32 Type, const upd_u32 *Obj, upd_u32 N) { RxMsg(PHdr(Type, N), Obj, N); }
static void PCtrl(upd_u32 Type) { PSend(Type, NULL, 0); }

static void PVdmAns(upd_u32 Req, upd_u32 CmdType, const upd_u32 *Vdo, upd_u32 N)
{
    upd_u32 o[7];
    o[0] = (Req & ~(3u << 6)) | (CmdType << 6);
    for (upd_u32 i = 0; i < N; i++)
        o[1 + i] = Vdo[i];
    PSend(PD_DATA_VENDOR_DEF, o, 1 + N);
}

static upd_u32 PStatus(void)
{
    return UPD_DP_CON_UFP_D | (Pt.HpdHigh ? UPD_DP_STATUS_HPD : 0);
}

/* The partner received one of our messages (after its GoodCRC). */
static void PartnerRx(upd_u16 Hdr, const upd_u32 *Obj, upd_u32 N)
{
    upd_u32 type = UpdHdrType(Hdr), id = UpdHdrMsgId(Hdr);

    if (UpdIsCtrl(Hdr, PD_CTRL_SOFT_RESET)) {
        Pt.SoftResets++;
        if (Pt.IgnoreSoftReset)
            return;
        Pt.TxId = 0;
        Pt.LastRxId = -1;
        Pt.Contract = 0;
        PCtrl(PD_CTRL_ACCEPT);
        return;
    }
    if ((int)id == Pt.LastRxId)
        return;     /* a retransmission */
    Pt.LastRxId = (int)id;
    if (N == 0) {
        if (type == PD_CTRL_PS_RDY)
            Pt.Contract = 1;
        return;
    }
    if (type == PD_DATA_SOURCE_CAP) {
        Pt.Caps++;
        /* object 1, 500 mA operating and max */
        upd_u32 rdo = (1u << 28) | (50u << 10) | 50u;
        Pt.Requests++;
        PSend(PD_DATA_REQUEST, &rdo, 1);
        return;
    }
    if (type == PD_DATA_VENDOR_DEF) {
        upd_u32 v = Obj[0], cmd = UpdVdmCmd(v), svid = UpdVdmSvid(v), vdo[4];
        if (Pt.NVdm < 64)
            Pt.Vdm[Pt.NVdm++] = v;
        if (!Pt.ModeVdo) {
            PVdmAns(v, UPD_VDM_NAK, NULL, 0);
            return;
        }
        if (svid == UPD_SVID_PD && cmd == UPD_VDM_DISC_IDENT) {
            vdo[0] = (1u << 26) | 0x1234; vdo[1] = 0; vdo[2] = 0x56780001;
            PVdmAns(v, UPD_VDM_ACK, vdo, 3);
        } else if (svid == UPD_SVID_PD && cmd == UPD_VDM_DISC_SVID) {
            vdo[0] = (UPD_SVID_DP << 16) | 0x0000;
            PVdmAns(v, UPD_VDM_ACK, vdo, 1);
        } else if (svid == UPD_SVID_DP && cmd == UPD_VDM_DISC_MODES) {
            PVdmAns(v, UPD_VDM_ACK, &Pt.ModeVdo, 1);
        } else if (svid == UPD_SVID_DP && cmd == UPD_VDM_ENTER_MODE) {
            Pt.Entered = 1;
            PVdmAns(v, UPD_VDM_ACK, NULL, 0);
        } else if (svid == UPD_SVID_DP && cmd == UPD_VDM_DP_STATUS) {
            if (!Pt.Entered) {
                PVdmAns(v, UPD_VDM_NAK, NULL, 0);
            } else {
                vdo[0] = PStatus();
                PVdmAns(v, UPD_VDM_ACK, vdo, 1);
            }
        } else if (svid == UPD_SVID_DP && cmd == UPD_VDM_DP_CONFIG) {
            if (!Pt.Entered) {
                PVdmAns(v, UPD_VDM_NAK, NULL, 0);
            } else {
                Pt.Pin = (Obj[1] >> 8) & 0xFF;
                PVdmAns(v, UPD_VDM_ACK, NULL, 0);
            }
        } else {
            PVdmAns(v, UPD_VDM_NAK, NULL, 0);
        }
    }
}

static void PartnerAttention(int Hpd, int IrqHpd)
{
    upd_u32 o[2];
    Pt.HpdHigh = Hpd;
    o[0] = UpdVdmHeader(UPD_SVID_DP, UPD_VDM_ATTENTION, 1, UPD_VDM_REQ);
    o[1] = PStatus() | (IrqHpd ? UPD_DP_STATUS_IRQ_HPD : 0);
    PSend(PD_DATA_VENDOR_DEF, o, 2);
}

/* Reset of the partner's PD (VBUS gone, Hard Reset). */
static void PartnerPdReset(void)
{
    Pt.Contract = 0;
    Pt.Entered = 0;
    Pt.Pin = 0;
    Pt.TxId = 0;
    Pt.LastRxId = -1;
}

/* ---- chip registers ---- */

static int PartnerOnCc(int Cc1Line)
{
    return Pt.Type != T_OPEN && (Pt.Cc1 == Cc1Line);
}

/* The comparator and BC_LVL for the measured line. */
static upd_u8 Status0(void)
{
    upd_u8 sw0 = S.Reg[0x02], mdac = S.Reg[0x04] & 0x3F, st = 0;
    int cc1 = (sw0 & 0x04) != 0, cc2 = (sw0 & 0x08) != 0;
    int line1;
    int pu;
    int mv;

    if (!cc1 && !cc2)
        return 0;
    line1 = cc1;
    pu = line1 ? (sw0 & 0x40) : (sw0 & 0x80);
    if (pu) {
        /* our Rp (80 uA) into what is on the line */
        if (PartnerOnCc(line1) && Pt.Type == T_SINK)
            mv = 410;               /* Rd 5.1k */
        else if (Pt.Type != T_OPEN && !PartnerOnCc(line1) && Pt.Ra)
            mv = 80;                /* Ra 1k */
        else
            mv = 3000;              /* open */
        if (mv > (mdac + 1) * 42)
            st |= 0x20;
    } else {
        /* our Rd: BC_LVL from a source's Rp */
        if (PartnerOnCc(line1) && Pt.Type == T_SOURCE)
            st |= 2;
    }
    return st;
}

static int Pending(void) { return S.RxHead != S.RxTail; }

/* A message we transmitted, from the FIFO tokens. */
static void TxFifo(const upd_u8 *b, upd_u32 len)
{
    upd_u32 i = 0;
    upd_u8 sw0 = S.Reg[0x02], sw1 = S.Reg[0x03];
    int txcc1 = (sw1 & 1) != 0, txcc2 = (sw1 & 2) != 0;
    int heard;

    while (i < len && (b[i] & 0xE0) != 0x80)    /* PACKSYM */
        i++;
    if (i >= len)
        return;
    upd_u32 bytes = b[i] & 0x1F;
    upd_u16 hdr = (upd_u16)(b[i + 1] | (b[i + 2] << 8));
    upd_u32 n = (bytes - 2) / 4, obj[7];
    for (upd_u32 k = 0; k < n; k++)
        obj[k] = b[i + 3 + 4 * k] | ((upd_u32)b[i + 4 + 4 * k] << 8) |
                 ((upd_u32)b[i + 5 + 4 * k] << 16) | ((upd_u32)b[i + 6 + 4 * k] << 24);
    (void)sw0;
    heard = Pt.Type == T_SINK && Pt.Pd && Pt.Vbus &&
            ((Pt.Cc1 && txcc1) || (!Pt.Cc1 && txcc2));
    if (!heard) {
        S.IrqA |= 0x10;     /* RETRYFAIL */
        return;
    }
    /* the partner's GoodCRC, then its answer */
    RxMsg((upd_u16)(PD_CTRL_GOODCRC | (1u << 6) | ((UpdHdrMsgId(hdr)) << 9)), NULL, 0);
    S.IrqA |= 0x04;         /* TX_SUCCESS */
    if (S.Verbose)
        printf("  tx hdr 0x%04x n %u obj0 0x%08x\n", hdr, n, n ? obj[0] : 0);
    PartnerRx(hdr, obj, n);
}

static int SimRead(void *c, upd_u8 r, upd_u8 *v)
{
    (void)c;
    S.Now += 50;
    if (Pt.Type == -1 || S.I2cDead)
        return 0;
    switch (r) {
    case 0x01: *v = 0x91; break;
    case 0x40: *v = Status0(); break;
    case 0x41: *v = Pending() || S.Stuck ? 0 : 0x20; break;
    case 0x3E: *v = S.IrqA; S.IrqA = 0; break;
    case 0x3F: case 0x42: *v = 0; break;
    case 0x43: *v = Pending() ? S.Rx[S.RxHead++ % sizeof(S.Rx)] : 0; break;
    default: *v = r < sizeof(S.Reg) ? S.Reg[r] : 0; break;
    }
    return 1;
}

static int SimWrite(void *c, upd_u8 r, upd_u8 v)
{
    (void)c;
    S.Now += 50;
    if (Pt.Type == -1 || S.I2cDead)
        return 0;
    if (r == 0x0C && (v & 1)) {             /* software reset */
        memset(S.Reg, 0, sizeof(S.Reg));
        S.Reg[0x02] = 0x03;
        S.Reg[0x06] = 0x24;
        S.RxHead = S.RxTail = 0;
        S.IrqA = 0;
        return 1;
    }
    if (r == 0x09 && (v & 0x40)) {          /* SEND_HARD_RESET */
        Pt.HardResets++;
        PartnerPdReset();
        S.IrqA |= 0x08;
        S.Reg[r] = (upd_u8)(v & ~0x40);
        return 1;
    }
    if (r == 0x07 && (v & 0x04)) {          /* RX flush */
        S.RxHead = S.RxTail = 0;
        v &= (upd_u8)~0x04;
    }
    if (r == 0x06)
        v &= (upd_u8)~0x40;                 /* TX flush self-clears */
    if (r < sizeof(S.Reg))
        S.Reg[r] = v;
    return 1;
}

static int SimReadBurst(void *c, upd_u8 r, upd_u8 *b, upd_u32 n)
{
    for (upd_u32 i = 0; i < n; i++)
        if (!SimRead(c, r, &b[i]))
            return 0;
    return 1;
}

static int SimWriteBurst(void *c, upd_u8 r, const upd_u8 *b, upd_u32 n)
{
    (void)c;
    S.Now += 50 * n;
    if (Pt.Type == -1 || S.I2cDead)
        return 0;
    if (r == 0x43)
        TxFifo(b, n);
    return 1;
}

static void SimDelay(void *c, upd_u32 us) { (void)c; S.Now += us; }
static upd_u64 SimNow(void *c) { (void)c; return S.Now; }

static void SimVbus(void *c, int on)
{
    (void)c;
    if (S.Vbus && !on) {
        S.VbusCycles++;
        PartnerPdReset();
    }
    S.Vbus = on;
    Pt.Vbus = on;
}

static void SimLog(void *c, const char *f, ...)
{
    va_list a;
    (void)c;
    if (!S.Verbose)
        return;
    va_start(a, f);
    printf("  log: ");
    vprintf(f, a);
    printf("\n");
    va_end(a);
}

static const FUSB_OPS Ops = { NULL, SimRead, SimWrite, SimReadBurst, SimWriteBurst, SimDelay, SimNow, SimVbus, SimLog };

static void Fresh(int Type, int Cc1, upd_u32 ModeVdo)
{
    memset(&S, 0, sizeof(S));
    memset(&Pt, 0, sizeof(Pt));
    S.Reg[0x02] = 0x03;
    S.Reg[0x06] = 0x24;
    S.Verbose = getenv("V") != NULL;
    Pt.Type = Type;
    Pt.Cc1 = Cc1;
    Pt.Pd = 1;
    Pt.ModeVdo = ModeVdo;
    Pt.HpdHigh = 1;
    Pt.LastRxId = -1;
}

static int SentVdm(upd_u32 Hdr)
{
    for (int i = 0; i < Pt.NVdm; i++)
        if (Pt.Vdm[i] == Hdr)
            return 1;
    return 0;
}

/* A USB-C to DP adapter cable: captive plug, pins C and E (bits 15:8). */
#define MODE_ADAPTER   (UPD_DP_CAP_UFP_D | ((UPD_DP_PIN_C | UPD_DP_PIN_E) << 8))
/* A dock: receptacle, pins C and D (bits 23:16). */
#define MODE_DOCK      (UPD_DP_CAP_UFP_D | UPD_DP_CAP_RECEPTACLE | ((UPD_DP_PIN_C | UPD_DP_PIN_D) << 16))

static void TestHeaders(void)
{
    CHECK(UpdVdmHeader(UPD_SVID_DP, UPD_VDM_DP_STATUS, 1, UPD_VDM_REQ) == 0xFF018110u);
    CHECK(UpdVdmHeader(UPD_SVID_DP, UPD_VDM_DP_CONFIG, 1, UPD_VDM_REQ) == 0xFF018111u);
    CHECK(UpdVdmHeader(UPD_SVID_DP, UPD_VDM_ENTER_MODE, 1, UPD_VDM_REQ) == 0xFF018104u);
    CHECK(UpdVdmHeader(UPD_SVID_PD, UPD_VDM_DISC_IDENT, 0, UPD_VDM_REQ) == 0xFF008001u);
    CHECK(UpdVdmHeader(UPD_SVID_DP, UPD_VDM_DISC_MODES, 0, UPD_VDM_REQ) == 0xFF018003u);
    CHECK(UpdHeader(PD_DATA_SOURCE_CAP, 1, 0) == 0x1161);
    CHECK(UpdHeader(PD_CTRL_SOFT_RESET, 0, 0) == 0x016D);
    CHECK(UpdSourcePdo(1500) == 0x04019096u);
    CHECK(UpdDpPickPin(MODE_ADAPTER) == UPD_DP_PIN_C);
    CHECK(UpdDpPickPin(MODE_DOCK) == UPD_DP_PIN_D);
    CHECK(UpdDpConfigVdo(MODE_ADAPTER, UPD_DP_PIN_C) == 0x0402u);
}

static RK_PORT Port;

static void StartIdle(void)
{
    UDP_TYPEC_MAP boot;
    int t = Pt.Type;

    Pt.Type = T_OPEN;
    (void)UdpTypecMap(0, 2, &boot);
    RkPortInit(&Port, &Ops, 1500, 1, 0);
    RkPortSetPhyMap(&Port, &boot, 1);
    RkPortStart(&Port);
    CHECK(Port.State == RkPortIdle);
    CHECK(S.Vbus == 0);
    Pt.Type = t;
}

static upd_u32 PollUntilAttached(void)
{
    upd_u32 ev = 0;
    for (int i = 0; i < 5 && (Port.State == RkPortIdle); i++)
        ev |= RkPortPoll(&Port);
    return ev;
}

static void TestHotplugAdapter(int Cc1)
{
    upd_u32 ev;

    Fresh(T_SINK, Cc1, MODE_ADAPTER);
    StartIdle();
    ev = PollUntilAttached();
    CHECK(Port.State == RkPortSinkDp);
    CHECK(Port.Dp.DpLanes == 4 && Port.Dp.Pin == UPD_DP_PIN_C);
    CHECK(ev & RK_PORT_EV_MAP);
    CHECK(Port.Map.DpLanes == 4 && !Port.Map.Usb);
    CHECK(Port.Map.AuxInvert == (Cc1 ? 0u : 1u));
    CHECK(S.Vbus == 1 && Pt.Contract && Pt.Entered && Pt.Pin == UPD_DP_PIN_C);
    CHECK(SentVdm(0xFF018110u) && SentVdm(0xFF018111u) && SentVdm(0xFF018104u));
    CHECK(Port.Dp.Hpd == 1);
    RkPortPhyApplied(&Port);

    /* a monitor behind the adapter goes away and comes back */
    PartnerAttention(0, 0);
    ev = RkPortPoll(&Port);
    CHECK((ev & RK_PORT_EV_HPD) && Port.Dp.Hpd == 0);
    PartnerAttention(1, 1);
    ev = RkPortPoll(&Port);
    CHECK((ev & RK_PORT_EV_HPD) && (ev & RK_PORT_EV_IRQ_HPD) && Port.Dp.Hpd == 1);

    /* pulled */
    Pt.Type = T_OPEN;
    ev = RkPortPoll(&Port);
    CHECK(Port.State == RkPortSinkDp);      /* one open reading is not a detach */
    ev = RkPortPoll(&Port);
    CHECK(Port.State == RkPortIdle && (ev & RK_PORT_EV_DETACHED) && S.Vbus == 0);

    /* and back, the other way round */
    Pt.Type = T_SINK;
    Pt.Cc1 = !Cc1;
    PartnerPdReset();
    ev = PollUntilAttached();
    CHECK(Port.State == RkPortSinkDp && (ev & RK_PORT_EV_MAP));
    CHECK(Port.Map.AuxInvert == (Cc1 ? 1u : 0u));
}

static void TestDock(void)
{
    Fresh(T_SINK, 1, MODE_DOCK);
    Pt.Ra = 1;
    StartIdle();
    (void)PollUntilAttached();
    CHECK(Port.State == RkPortSinkDp);
    CHECK(Port.Dp.Pin == UPD_DP_PIN_D && Port.Dp.DpLanes == 2 && Port.Map.Usb);
    CHECK(Port.Dp.Vconn == 1);
    CHECK((S.Reg[0x02] & 0x20) != 0);       /* VCONN on CC2 */
    /* pin D normal is the boot mapping: no PHY work */
    CHECK(Port.PhyMapValid && Port.Map.DpLanes == Port.PhyMap.DpLanes);
}

static void TestUsbDisk(void)
{
    Fresh(T_SINK, 0, 0);
    Pt.Pd = 0;
    StartIdle();
    (void)PollUntilAttached();
    CHECK(Port.State == RkPortSinkUsb);
    CHECK(S.Vbus == 1 && S.VbusCycles == 0);
    CHECK(Port.Dp.CapsAcked == 0 && Port.Dp.CapsSent <= 6);
    CHECK(Port.Map.UsbRxPad == 2);          /* flipped USB3 */
    Pt.Type = T_OPEN;
    RkPortPoll(&Port);
    RkPortPoll(&Port);
    CHECK(Port.State == RkPortIdle && S.Vbus == 0);
}

/* An I2C bus that fails for a while says nothing about the plug. */
static void TestI2cOutage(int Type, upd_u32 Mode, RK_PORT_STATE State)
{
    int cycles;

    Fresh(Type, 1, Mode);
    Pt.Pd = Mode != 0;
    if (Type == T_SOURCE) {
        RkPortInit(&Port, &Ops, 1500, 1, 0);
        RkPortStart(&Port);
    } else {
        StartIdle();
        (void)PollUntilAttached();
    }
    CHECK(Port.State == State);
    cycles = S.VbusCycles;

    S.I2cDead = 1;
    for (int i = 0; i < 20; i++)
        CHECK(!(RkPortPoll(&Port) & RK_PORT_EV_DETACHED));
    CHECK(Port.State == State && S.VbusCycles == cycles);
    S.I2cDead = 0;
    for (int i = 0; i < 5; i++)
        RkPortPoll(&Port);
    CHECK(Port.State == State && S.VbusCycles == cycles);

    /* one open reading, a failure, one more: still a detach */
    Pt.Type = T_OPEN;
    RkPortPoll(&Port);
    S.I2cDead = 1;
    RkPortPoll(&Port);
    S.I2cDead = 0;
    RkPortPoll(&Port);
    CHECK(Port.State == RkPortIdle && S.Vbus == 0);
}

/*
 * The driver starts again (an update, a sleep) with a USB disk on the port:
 * what it left in the chip looks like a PD session, and the disk must not
 * lose its power over that.
 */
static void TestRestartUsbDisk(void)
{
    UDP_TYPEC_MAP m;

    Fresh(T_SINK, 1, 0);
    Pt.Pd = 0;
    StartIdle();
    (void)PollUntilAttached();
    CHECK(Port.State == RkPortSinkUsb && S.Vbus == 1);

    (void)UdpTypecMap(0, 2, &m);
    RkPortInit(&Port, &Ops, 1500, 1, 0);
    RkPortSetPhyMap(&Port, &m, 1);
    (void)RkPortStart(&Port);
    CHECK(Port.State == RkPortSinkUsb);
    CHECK(S.VbusCycles == 0 && S.Vbus == 1);
    CHECK(Pt.HardResets == 0);
    Pt.Type = T_OPEN;
    RkPortPoll(&Port);
    RkPortPoll(&Port);
    CHECK(Port.State == RkPortIdle && S.Vbus == 0);
}

/* The RK3576 boards: 5 V for a sink, nothing else. */
static void StartUsbOnly(void)
{
    RkPortInit(&Port, &Ops, 500, 1, 0);
    RkPortSetUsbOnly(&Port);
}

static void TestUsbOnlyHotplug(void)
{
    /* A dock that would do DisplayPort: still only a USB device here. */
    for (int cc1 = 0; cc1 < 2; cc1++) {
        upd_u32 ev;

        Fresh(T_OPEN, cc1, MODE_DOCK);
        Pt.Ra = 1;
        StartUsbOnly();
        CHECK(!(RkPortStart(&Port) & RK_PORT_EV_MAP));
        CHECK(Port.State == RkPortIdle && S.Vbus == 0);
        for (int n = 1; n <= 3; n++) {
            Pt.Type = T_SINK;
            ev = PollUntilAttached();
            CHECK(Port.State == RkPortSinkUsb && S.Vbus == 1);
            CHECK(Port.Probe.Cc1 == cc1);
            CHECK(!(ev & RK_PORT_EV_MAP));
            CHECK(Pt.Caps == 0 && Pt.NVdm == 0 && Pt.SoftResets == 0 && Pt.HardResets == 0);
            CHECK(!(S.Reg[0x02] & 0x30));   /* no VCONN */
            CHECK(!(S.Reg[0x03] & 0x04));   /* no automatic GoodCRC */
            for (int i = 0; i < 50; i++)
                CHECK(RkPortPoll(&Port) == 0);
            CHECK(S.Vbus == 1 && S.VbusCycles == n - 1);
            Pt.Type = T_OPEN;
            ev = RkPortPoll(&Port);
            CHECK(ev == 0 && S.Vbus == 1);  /* one bad reading is not a detach */
            ev = RkPortPoll(&Port);
            CHECK((ev & RK_PORT_EV_DETACHED) && !(ev & RK_PORT_EV_MAP));
            CHECK(Port.State == RkPortIdle && S.Vbus == 0 && S.VbusCycles == n);
        }
    }
}

/* Windows may be running from this disk: its 5 V must never drop. */
static void TestUsbOnlyFirmwareSink(void)
{
    for (int cc1 = 0; cc1 < 2; cc1++) {
        Fresh(T_SINK, cc1, 0);
        Pt.Pd = 0;
        S.Vbus = Pt.Vbus = 1;
        S.Reg[0x0B] = 0x0F;                             /* POWER_ALL */
        S.Reg[0x02] = cc1 ? (0x40 | 0x04) : (0x80 | 0x08);  /* Rp, measure */
        StartUsbOnly();
        CHECK(!(RkPortStart(&Port) & RK_PORT_EV_MAP));
        CHECK(Port.State == RkPortSinkUsb && Port.Adoptions == 1 && Port.Probe.Cc1 == cc1);
        for (int i = 0; i < 50; i++)
            (void)RkPortPoll(&Port);
        CHECK(Port.State == RkPortSinkUsb && S.Vbus == 1 && S.VbusCycles == 0);
        CHECK(Pt.Caps == 0 && Pt.SoftResets == 0);
        Pt.Type = T_OPEN;
        (void)RkPortPoll(&Port);
        (void)RkPortPoll(&Port);
        CHECK(Port.State == RkPortIdle && S.Vbus == 0);
    }
}

/* A charger or a PC never meets our 5 V. */
static void TestUsbOnlySource(void)
{
    Fresh(T_SOURCE, 1, 0);
    StartUsbOnly();
    (void)RkPortStart(&Port);
    CHECK(Port.State == RkPortSource && S.Vbus == 0);
    for (int i = 0; i < 20; i++)
        (void)RkPortPoll(&Port);
    CHECK(Port.State == RkPortSource && S.Vbus == 0 && S.VbusCycles == 0);
    Pt.Type = T_OPEN;
    (void)RkPortPoll(&Port);
    (void)RkPortPoll(&Port);
    CHECK(Port.State == RkPortIdle);
    Pt.Type = T_SINK;
    (void)PollUntilAttached();
    CHECK(Port.State == RkPortSinkUsb && S.Vbus == 1);
}

static void TestCharger(void)
{
    Fresh(T_SOURCE, 1, 0);
    StartIdle();
    /* a source pulls no line low in watch mode: found at the start only */
    RkPortInit(&Port, &Ops, 1500, 1, 0);
    RkPortStart(&Port);
    CHECK(Port.State == RkPortSource && S.Vbus == 0);
    Pt.Type = T_OPEN;
    RkPortPoll(&Port);
    RkPortPoll(&Port);
    CHECK(Port.State == RkPortIdle);
}

/* The firmware entered the mode at boot and left the session running. */
static void FirmwareLeftDp(int IgnoreSoftReset)
{
    UDP_TYPEC_MAP m;

    Fresh(T_SINK, 1, MODE_ADAPTER);
    Pt.IgnoreSoftReset = IgnoreSoftReset;
    S.Vbus = Pt.Vbus = 1;
    Pt.Contract = Pt.Entered = 1;
    Pt.Pin = UPD_DP_PIN_C;
    Pt.LastRxId = 0;                        /* our next MessageID 0 would be a "retry" */
    Pt.TxId = 5;
    S.Reg[0x02] = 0x40 | 0x04;              /* PU_EN1, MEAS_CC1 */
    S.Reg[0x03] = 0x80 | 0x20 | 0x10 | 0x04 | 0x01;
    S.Reg[0x04] = 0x26;
    (void)UdpTypecMap(0, 4, &m);
    RkPortInit(&Port, &Ops, 1500, 1, 0);
    RkPortSetPhyMap(&Port, &m, 1);
}

static void TestAdopt(void)
{
    upd_u32 ev;

    FirmwareLeftDp(0);
    ev = RkPortStart(&Port);
    CHECK(Port.State == RkPortSinkDp && Port.Dp.Adopted);
    CHECK(Pt.SoftResets == 1 && Pt.HardResets == 0 && S.VbusCycles == 0);
    CHECK(Pt.Contract);
    CHECK(!SentVdm(0xFF018104u));           /* no Enter Mode */
    CHECK(!SentVdm(0xFF018111u));           /* no Configure: the PHY has 4 lanes */
    CHECK(SentVdm(0xFF018110u));
    CHECK(!(ev & RK_PORT_EV_MAP));
    CHECK(Port.Adoptions == 1);
}

static void TestAdoptNoSoftReset(void)
{
    FirmwareLeftDp(1);
    (void)RkPortStart(&Port);
    CHECK(Pt.HardResets == 1 && S.VbusCycles == 1);
    CHECK(Port.State == RkPortSinkDp && !Port.Dp.Adopted);
    CHECK(SentVdm(0xFF018104u) && SentVdm(0xFF018111u));
}

/* A DP adapter that stopped answering keeps its way back: VBUS off and on. */
static void TestAdoptSilent(void)
{
    FirmwareLeftDp(0);
    Port.PhyDpOn = 1;
    Pt.Pd = 0;
    (void)RkPortStart(&Port);
    CHECK(S.VbusCycles == 1 && S.Vbus == 1);
}

static void TestPartnerSoftAndHardReset(void)
{
    upd_u32 o = 0;

    Fresh(T_SINK, 1, MODE_ADAPTER);
    StartIdle();
    (void)PollUntilAttached();
    CHECK(Port.State == RkPortSinkDp);
    RkPortPhyApplied(&Port);

    /* the sink's Soft_Reset: Accept, then our caps and a new contract */
    Pt.Contract = 0;
    Pt.TxId = 0;
    RxMsg((upd_u16)(PD_CTRL_SOFT_RESET | (1u << 6)), NULL, 0);
    Pt.TxId = 1;
    int caps = Pt.Caps;
    (void)RkPortPoll(&Port);
    CHECK(Pt.Caps == caps + 1 && Pt.Contract && Port.State == RkPortSinkDp);

    /* a Hard Reset from the sink: VBUS cycled, everything again */
    S.IrqA |= 0x01;
    PartnerPdReset();
    (void)RkPortPoll(&Port);
    CHECK(Port.HardResets == 1 && S.VbusCycles >= 1);
    CHECK(Port.State == RkPortSinkDp && Pt.Entered);
    (void)o;
}

static void TestNoChip(void)
{
    Fresh(-1, 1, 0);
    RkPortInit(&Port, &Ops, 1500, 1, 0);
    RkPortStart(&Port);
    CHECK(Port.State == RkPortOff);
}

/* A FIFO that never reads empty: the worker still gets its turn back. */
static void TestStuckFifo(void)
{
    upd_u64 t0;

    Fresh(T_SINK, 1, MODE_ADAPTER);
    StartIdle();
    (void)PollUntilAttached();
    S.Stuck = 1;
    t0 = S.Now;
    for (int i = 0; i < 20; i++)
        (void)RkPortPoll(&Port);
    CHECK(S.Now - t0 < 120000000u);     /* it returned, within two minutes of the port's clock */
}

/* ---- the RK3576 boards with DisplayPort (two lanes) ---- */

static void StartTwoLanes(int Remap, int Flipped, int DpOn)
{
    UDP_TYPEC_MAP m;

    (void)UdpTypecMap(Flipped, 2, &m);
    RkPortInit(&Port, &Ops, 900, 1, 0);
    RkPortSetTwoLanes(&Port, Remap);
    RkPortSetPhyMap(&Port, &m, 1);
    Port.PhyDpOn = DpOn;
}

/* A monitor plugged in after boot: pin C or D, always two lanes; the PHY is
 * set up again only when the plug is the other way round. */
static void TestTwoLanesHotplug(void)
{
    static const upd_u32 Mode[2] = { MODE_ADAPTER, MODE_DOCK };

    for (int k = 0; k < 8; k++) {
        int cc1 = k & 1, flipped = (k >> 1) & 1, same = cc1 == !flipped;
        upd_u32 ev;

        Fresh(T_OPEN, cc1, Mode[k >> 2]);
        StartTwoLanes(RK_PORT_REMAP_DP, flipped, 0);
        CHECK(!(RkPortStart(&Port) & RK_PORT_EV_MAP));
        CHECK(Port.State == RkPortIdle && S.Vbus == 0);
        Pt.Type = T_SINK;
        ev = PollUntilAttached();
        CHECK(Port.State == RkPortSinkDp && S.Vbus == 1 && Pt.Entered);
        CHECK(Port.Dp.DpLanes == 2 && Port.Map.DpLanes == 2 && Port.Map.Usb);
        CHECK(Pt.Pin == ((k >> 2) ? UPD_DP_PIN_D : UPD_DP_PIN_C));
        CHECK(((ev & RK_PORT_EV_MAP) != 0) == !same);
        CHECK(Port.Map.AuxInvert == (cc1 ? 0u : 1u));
        RkPortPhyApplied(&Port);
        Pt.Type = T_OPEN;
        (void)RkPortPoll(&Port);
        CHECK(RkPortPoll(&Port) & RK_PORT_EV_DETACHED);
        CHECK(Port.State == RkPortIdle && S.Vbus == 0);
    }
}

/* Remap 0: the flipped monitor stays dark, the port goes on. */
static void TestTwoLanesNoRemap(void)
{
    Fresh(T_OPEN, 0, MODE_ADAPTER);
    StartTwoLanes(RK_PORT_REMAP_NEVER, 0, 0);
    (void)RkPortStart(&Port);
    Pt.Type = T_SINK;
    CHECK(!(PollUntilAttached() & RK_PORT_EV_MAP));
    CHECK(Port.State == RkPortSinkUsb && Port.WrongSide && S.Vbus == 1);
    Pt.Type = T_OPEN;
    (void)RkPortPoll(&Port);
    (void)RkPortPoll(&Port);
    CHECK(Port.State == RkPortIdle && !Port.WrongSide && S.Vbus == 0);
    Pt.Type = T_SINK;
    Pt.Cc1 = 1;
    PartnerPdReset();
    CHECK(!(PollUntilAttached() & RK_PORT_EV_MAP));
    CHECK(Port.State == RkPortSinkDp && !Port.WrongSide);
}

/* The PHY would not lock: no DisplayPort, no picture is promised, and the
 * next monitor asks for the PHY again. */
static void TestTwoLanesPhyFailed(void)
{
    upd_u32 gen;

    Fresh(T_OPEN, 0, MODE_ADAPTER);
    StartTwoLanes(RK_PORT_REMAP_DP, 0, 0);
    (void)RkPortStart(&Port);
    Pt.Type = T_SINK;
    CHECK(PollUntilAttached() & RK_PORT_EV_MAP);
    gen = Port.Generation;
    RkPortPhyFailed(&Port);
    CHECK(Port.State == RkPortSinkUsb && Port.Generation == gen + 1);
    CHECK(!(RkPortPoll(&Port) & RK_PORT_EV_MAP));
    Pt.Type = T_OPEN;
    (void)RkPortPoll(&Port);
    (void)RkPortPoll(&Port);
    Pt.Type = T_SINK;
    Pt.Cc1 = 1;
    PartnerPdReset();
    CHECK(PollUntilAttached() & RK_PORT_EV_MAP);
    CHECK(Port.State == RkPortSinkDp);
}

/* A USB disk that was there at boot, either way round, with or without PD:
 * its 5 V never drop and the PHY is left alone, also when the driver starts
 * again. The firmware leaves Rp alone on the line, without the measure block. */
static void TestTwoLanesFirmwareDisk(void)
{
    for (int k = 0; k < 8; k++) {
        int cc1 = k & 1, flipped = (k >> 1) & 1;

        Fresh(T_SINK, cc1, 0);
        Pt.Pd = k >> 2;
        S.Vbus = Pt.Vbus = 1;
        S.Reg[0x0B] = 0x0F;
        S.Reg[0x02] = cc1 ? 0x40 : 0x80;
        StartTwoLanes(RK_PORT_REMAP_DP, flipped, 0);
        CHECK(!(RkPortStart(&Port) & RK_PORT_EV_MAP));
        CHECK(Port.State == RkPortSinkUsb && S.Vbus == 1 && S.VbusCycles == 0);
        StartTwoLanes(RK_PORT_REMAP_DP, flipped, 0);
        CHECK(!(RkPortStart(&Port) & RK_PORT_EV_MAP));
        for (int i = 0; i < 20; i++)
            (void)RkPortPoll(&Port);
        CHECK(Port.State == RkPortSinkUsb && S.Vbus == 1 && S.VbusCycles == 0);
    }
}

/* The monitor the firmware lit, pin C on two lanes: kept as it is. */
static void TestTwoLanesAdopt(void)
{
    UDP_TYPEC_MAP m;

    FirmwareLeftDp(0);
    (void)UdpTypecMap(0, 2, &m);
    RkPortSetTwoLanes(&Port, RK_PORT_REMAP_DP);
    RkPortSetPhyMap(&Port, &m, 1);
    Port.PhyDpOn = 1;
    CHECK(!(RkPortStart(&Port) & RK_PORT_EV_MAP));
    CHECK(Port.State == RkPortSinkDp && Port.Dp.Adopted && Port.Dp.DpLanes == 2);
    CHECK(Pt.HardResets == 0 && S.VbusCycles == 0);
    CHECK(!SentVdm(0xFF018104u) && !SentVdm(0xFF018111u));  /* no Enter Mode, no Configure */
}

/* A charger or a PC at the start, and one plugged in where a monitor was. */
static void TestTwoLanesSource(void)
{
    Fresh(T_SOURCE, 1, 0);
    S.Vbus = 1;                             /* the CM5-IO without the option */
    StartTwoLanes(RK_PORT_REMAP_DP, 0, 0);
    (void)RkPortStart(&Port);
    CHECK(Port.State == RkPortSource && S.Vbus == 0);

    Fresh(T_OPEN, 1, MODE_ADAPTER);
    StartTwoLanes(RK_PORT_REMAP_DP, 0, 0);
    (void)RkPortStart(&Port);
    Pt.Type = T_SINK;
    (void)PollUntilAttached();
    CHECK(S.Vbus == 1);
    Pt.Type = T_SOURCE;
    (void)RkPortPoll(&Port);
    (void)RkPortPoll(&Port);
    CHECK(Port.State == RkPortIdle && S.Vbus == 0);
    for (int i = 0; i < 20; i++)
        (void)RkPortPoll(&Port);
    CHECK(S.Vbus == 0);
}

/* ---- the PHY against fake registers ---- */

typedef struct {
    unsigned int R[UDPHY_BLOCKS][0x2000];
    int PmaInResetAccess;
    int U3InReset, U3Lost;
    int PipeLive;       /* the clock switched or the PHY reset with the PIPE side out of reset */
} FAKEPHY;

static FAKEPHY F;

static unsigned int FRd(void *c, int b, unsigned int off)
{
    (void)c;
    if (b == UDPHY_PMA && (F.R[UDPHY_CRU][0xB20 / 4] & 4))
        F.PmaInResetAccess++;
    if (b == UDPHY_PMA && off == 0x350)
        return 0xC0;    /* LCPLL locked */
    return F.R[b][off / 4];
}

static void FWr(void *c, int b, unsigned int off, unsigned int v)
{
    (void)c;
    if (b == UDPHY_PMA) {
        if (F.R[UDPHY_CRU][0xB20 / 4] & 4)
            F.PmaInResetAccess++;
        F.R[b][off / 4] = v;
    } else if (b == UDPHY_DWC3) {
        CHECK(off == 0x2C0);
        F.R[b][off / 4] = v;
    } else {
        if (((b == UDPHY_USBGRF && off == 0x1c) || (b == UDPHY_CRU && (off == 0xA08 || off == 0xB20))) &&
            !(F.R[UDPHY_DWC3][0x2C0 / 4] >> 31))
            F.PipeLive++;
        /* hiword mask */
        unsigned int m = v >> 16;
        F.R[b][off / 4] = (F.R[b][off / 4] & ~m) | (v & m);
        /* PHY0's resets with the USB3 port enabled; a port count of 0 */
        if (b == UDPHY_CRU && off == 0xA08 && (m & v & 0xF00) && !(F.R[UDPHY_USBGRF][0x1c / 4] & 1))
            F.U3InReset++;
        if (b == UDPHY_USBGRF && off == 0x1c && !(F.R[b][off / 4] >> 12 & 0xF))
            F.U3Lost++;
    }
}

static void FDelay(void *c, unsigned int us) { (void)c; (void)us; }

static const UDPHY_OPS POps = { NULL, FRd, FWr, FDelay };

static unsigned int U3(void) { return F.R[UDPHY_USBGRF][0x1c / 4] & 0xFFFF; }

static void TestPhy(void)
{
    UDP_TYPEC_MAP m, r;
    int dp;

    memset(&F, 0, sizeof(F));
    F.R[UDPHY_DWC3][0x2C0 / 4] = 0x010E0002;
    F.R[UDPHY_CRU][0xB20 / 4] = 4;          /* PMA in reset */
    CHECK(!UdphyPmaAccessible(&POps));
    CHECK(!UdphyReadMap(&POps, &r, &dp));
    CHECK(F.PmaInResetAccess == 0);

    /* pin C, normal: all four pads DP, USB3 off */
    (void)UdpTypecMap(0, 4, &m);
    CHECK(UdphyApply(&POps, &m, 1, 1) == 0);
    CHECK(F.PmaInResetAccess == 0);
    CHECK((F.R[UDPHY_PMA][0x288 / 4] & 0xFF) == 0xFF);
    CHECK((F.R[UDPHY_VOGRF][0] & 0x3FF) == 0x04B);
    CHECK(U3() == 0x1189);
    CHECK(!UdphyUsb3Enabled(&POps));
    CHECK(F.R[UDPHY_PMA][0x38C / 4] & 8);
    CHECK(UdphyReadMap(&POps, &r, &dp) && dp && r.DpLanes == 4 && !r.AuxInvert);

    /* pin D, flipped: DP on pads 0/1, USB3 on 2/3 and enabled */
    (void)UdpTypecMap(1, 2, &m);
    CHECK(UdphyApply(&POps, &m, 1, 1) == 0);
    CHECK((F.R[UDPHY_PMA][0x288 / 4] & 0xFF) == 0x33);
    CHECK((F.R[UDPHY_VOGRF][0] & 0x3FF) == 0x304);
    CHECK(U3() == 0x1100);
    CHECK(UdphyReadMap(&POps, &r, &dp) && dp && r.DpLanes == 2 && r.AuxInvert && r.Usb);
    CHECK(UdphyUsb3Enabled(&POps));

    /* USB3 not allowed (setup option off): u3 port stays disabled */
    CHECK(UdphyApply(&POps, &m, 0, 0) == 0);
    CHECK(U3() == 0x1189);
    CHECK((F.R[UDPHY_PMA][0x288 / 4] & 0x0F) == 0);

    /* what the firmware leaves: 0x1100 with USB3, else either way off */
    F.R[UDPHY_USBGRF][0x1c / 4] = 0x1100;
    CHECK(UdphyUsb3Enabled(&POps));
    F.R[UDPHY_USBGRF][0x1c / 4] = 0x1189;
    CHECK(!UdphyUsb3Enabled(&POps));
    F.R[UDPHY_USBGRF][0x1c / 4] = 0x0188;
    CHECK(!UdphyUsb3Enabled(&POps));

    /* the port never runs while the PHY is in reset, and its count stays */
    CHECK(F.U3InReset == 0 && F.U3Lost == 0 && F.PipeLive == 0);
    CHECK(F.R[UDPHY_DWC3][0x2C0 / 4] == 0x010E0002);

    /* DP on a PHY that has the mapping already: lanes only, no reset */
    F.R[UDPHY_CRU][0xA08 / 4] = 0;
    CHECK(UdphyDpPower(&POps, &m) == 0);
    CHECK((F.R[UDPHY_PMA][0x288 / 4] & 0xFF) == 0x33);
    CHECK((F.R[UDPHY_CRU][0xA08 / 4] & 0xF00) == 0);
    F.R[UDPHY_CRU][0xB20 / 4] = 4;
    CHECK(UdphyDpPower(&POps, &m) == -1);
    F.R[UDPHY_CRU][0xB20 / 4] = 0;

    UdphySetHpd(&POps, UDPHY_HPD_HIGH);
    CHECK((F.R[UDPHY_VOGRF][0] & 0xC00) == 0xC00);
    UdphySetHpd(&POps, UDPHY_HPD_LOW);
    CHECK((F.R[UDPHY_VOGRF][0] & 0xC00) == 0x400);
    UdphySetHpd(&POps, UDPHY_HPD_RELEASED);
    CHECK((F.R[UDPHY_VOGRF][0] & 0xC00) == 0);
}

/* ---- the RK3576's PHY against fake registers ---- */

typedef struct {
    unsigned int R[UD76_BLOCKS][0x2000];
    int PmaInReset;         /* PMA accesses while its APB is held in reset */
    int U3NoClock;          /* the USB3 port enabled on the PHY's clock while the PHY is in reset or unlocked */
    int Unlocked;           /* LCPLL polls to answer "not locked" */
    int Resets;
    int Usb3Writes;
    int PipeLive;           /* the clock switched or the PHY reset with the PIPE side out of reset */
    int NoPma;              /* PMA writes do not take */
    unsigned int Us;
} FAKE76;

static FAKE76 G;

/* The pipe clock behind the USB3 port: cmn and lane out of reset. */
static void G3Check(void)
{
    unsigned int con1 = G.R[UD76_USBGRF][0x30 / 4] & 0xFFFF;
    int held = (con1 & 0x80) && (con1 & 1);         /* UTMI clock, port disabled */
    int phy = !(G.R[UD76_CRU][0xA00 / 4] & 0x9000) && !(G.R[UD76_CRU][0xA04 / 4] & 7);

    if (con1 >> 12 != 1)                            /* the port count never changes */
        G.U3NoClock++;
    if (!held && !phy)
        G.U3NoClock++;
}

static unsigned int GRd(void *c, int b, unsigned int off)
{
    (void)c;
    if (b == UD76_PMA && (G.R[UD76_CRU][0xA00 / 4] & 0x1000))
        G.PmaInReset++;
    if (b == UD76_PMA && off == 0x350) {
        if (G.Unlocked > 0) {
            G.Unlocked--;
            return 0x38;
        }
        return 0xC0;
    }
    return G.R[b][off / 4];
}

static void GWr(void *c, int b, unsigned int off, unsigned int v)
{
    unsigned int m = v >> 16, old = G.R[b][off / 4];

    (void)c;
    if (b == UD76_PMU || b == UD76_TOPCRU || b == UD76_OSCGRF)
        CHECK(!"written");                          /* read only */
    if (b == UD76_DWC3) {
        CHECK(off == 0x2C0);
        G.R[b][off / 4] = v;
        return;
    }
    if (((b == UD76_USBGRF && off == 0x30) || (b == UD76_CRU && (off == 0xA00 || off == 0xA04))) &&
        !(G.R[UD76_DWC3][0x2C0 / 4] >> 31))
        G.PipeLive++;
    if (b == UD76_PMA) {
        if (G.R[UD76_CRU][0xA00 / 4] & 0x1000)
            G.PmaInReset++;
        if (!G.NoPma)
            G.R[b][off / 4] = v;
        return;
    }
    G.R[b][off / 4] = (old & ~m) | (v & m);
    if (b == UD76_USBGRF)
        G.Usb3Writes++;
    if (b == UD76_CRU && off == 0xA00 && !(old & 0x1000) && (G.R[b][off / 4] & 0x1000))
        G.Resets++;
    G3Check();
}

static void GDelay(void *c, unsigned int us) { (void)c; G.Us += us; }

static const UDPHY_OPS GOps = { NULL, GRd, GWr, GDelay };

static void Phy76Boot(int Flip, unsigned int Usb3)
{
    memset(&G, 0, sizeof(G));
    G.R[UD76_PMU][0x570 / 4] = 1u << 14;
    G.R[UD76_PMA][0x288 / 4] = Flip ? 0x30 : 0xC0;
    G.R[UD76_PMA][0x38C / 4] = 8;
    G.R[UD76_USBGRF][0x30 / 4] = Usb3;
    G.R[UD76_CRU][0x800 / 4] = 0x9000;                      /* gated by someone */
    G.R[UD76_DWC3][0x2C0 / 4] = 0x010E0002;
}

/* Lock polls in one try: 50 in the first 10 ms, then every 10 ms to 1 s. */
#define LOCK_READS (50 + 99 + 1)

static void TestPhy76(void)
{
    UDP_TYPEC_MAP m, r;
    int dp;

    /* powered, or not */
    Phy76Boot(0, 0x1100);
    CHECK(Ud76Powered(&GOps));
    G.R[UD76_TOPCRU][0x90C / 4] = 1u << 3;
    CHECK(!Ud76Powered(&GOps));
    G.R[UD76_TOPCRU][0x90C / 4] = 0;
    G.R[UD76_TOPCRU][0x910 / 4] = 1u << 1;
    CHECK(!Ud76Powered(&GOps));
    G.R[UD76_TOPCRU][0x910 / 4] = 0;
    G.R[UD76_PMU][0x570 / 4] = 0;
    CHECK(!Ud76Powered(&GOps));

    for (int flip = 0; flip < 2; flip++) {
        unsigned int lanes = flip ? 0x33 : 0xCC, sel = flip ? 0x304 : 0x040;

        /* a monitor the way round the PHY has: no reset, USB3 untouched */
        Phy76Boot(flip, 0x1100);
        CHECK(Ud76ReadMap(&GOps, &r, &dp) && !dp && r.DpLanes == 2 && r.Usb && r.AuxInvert == (unsigned)flip);
        CHECK(Ud76Usb3Enabled(&GOps));
        (void)UdpTypecMap(flip, 2, &m);
        CHECK(Ud76DpPower(&GOps, &m) == 0);
        CHECK((G.R[UD76_PMA][0x288 / 4] & 0xFF) == lanes);
        CHECK((G.R[UD76_VOGRF][0] & 0x3FF) == sel);
        CHECK(G.Resets == 0 && G.Usb3Writes == 0);
        CHECK(Ud76ReadMap(&GOps, &r, &dp) && !dp);          /* not in use without HPD */
        Ud76SetHpd(&GOps, UDPHY_HPD_HIGH);
        CHECK((G.R[UD76_VOGRF][0] & 0xFFF) == (sel | 0xC00));
        CHECK(Ud76ReadMap(&GOps, &r, &dp) && dp);
        Ud76SetHpd(&GOps, UDPHY_HPD_LOW);
        CHECK((G.R[UD76_VOGRF][0] & 0xFFF) == (sel | 0x400));

        /* the other way round, with two failed locks on the way */
        Phy76Boot(!flip, 0x1100);
        G.Unlocked = LOCK_READS * 2;
        CHECK(Ud76Apply(&GOps, &m, 1, 1) == 0);
        CHECK(G.Resets == 3 && Ud76Last.Tries == 3 && Ud76Last.Step == UD76_STEP_DONE && Ud76Last.Lcpll == 0xC0);
        CHECK(G.PmaInReset == 0 && G.U3NoClock == 0 && G.PipeLive == 0);
        CHECK(G.R[UD76_DWC3][0x2C0 / 4] == 0x010E0002 && Ud76Last.Pipe == 0x010E0002);
        CHECK(!(G.R[UD76_CRU][0x800 / 4] & 0x9000) && Ud76Last.Gate == 0x9000 && Ud76Last.Usb3 == 0x1100);
        CHECK((G.R[UD76_USBGRF][0x30 / 4] & 0xFFFF) == 0x1100);
        CHECK((G.R[UD76_PMA][0x288 / 4] & 0xFF) == lanes && (G.R[UD76_PMA][0x38C / 4] & 8));
        CHECK((G.R[UD76_VOGRF][0] & 0x3FF) == sel);
        CHECK(Ud76ReadMap(&GOps, &r, &dp) && r.AuxInvert == (unsigned)flip);
    }

    /* it never locks: the port keeps its number and a clock */
    Phy76Boot(0, 0x1100);
    G.Unlocked = 1 << 30;
    (void)UdpTypecMap(1, 2, &m);
    CHECK(Ud76Apply(&GOps, &m, 1, 1) != 0);
    CHECK(G.Resets == 3 && G.U3NoClock == 0 && G.PipeLive == 0);
    CHECK(Ud76Last.Step == UD76_STEP_LOCK && Ud76Last.Lcpll == 0x38 && Ud76Last.LockUs == 1000000);
    CHECK((G.R[UD76_USBGRF][0x30 / 4] & 0xFFFF) == 0x1189);
    CHECK((G.R[UD76_PMA][0x288 / 4] & 0x0F) == 0);
    CHECK(!(G.R[UD76_DWC3][0x2C0 / 4] >> 31));
    /* a restart of the driver finds no mapping, but may use USB3 again; the
     * next monitor gets a new set-up, which works */
    CHECK(!Ud76ReadMap(&GOps, &r, &dp) && !dp && Ud76Usb3Enabled(&GOps));
    G.Unlocked = 0;
    CHECK(Ud76Apply(&GOps, &m, 1, 1) == 0 && G.U3NoClock == 0 && G.PipeLive == 0);
    CHECK((G.R[UD76_USBGRF][0x30 / 4] & 0xFFFF) == 0x1100 && Ud76ReadMap(&GOps, &r, &dp) && r.AuxInvert);

    /* a lock as slow as the slowest seen (471 ms): the first try waits for it */
    Phy76Boot(0, 0x1100);
    G.Unlocked = 50 + 47;
    CHECK(Ud76Apply(&GOps, &m, 1, 1) == 0 && G.Resets == 1 && Ud76Last.LockUs >= 471000);

    /* Usb3 0: the port goes off with the PHY and stays off */
    Phy76Boot(0, 0x1100);
    CHECK(Ud76Apply(&GOps, &m, 0, 1) == 0 && G.U3NoClock == 0);
    CHECK((G.R[UD76_USBGRF][0x30 / 4] & 0xFFFF) == 0x1189);

    /* the firmware's set-up failed: no USB3 port, and none is made */
    Phy76Boot(0, 0x0188);
    CHECK(!Ud76Usb3Enabled(&GOps));

    /* what else can stop it, once and by name */
    Phy76Boot(0, 0x1100);
    G.NoPma = 1;
    CHECK(Ud76Apply(&GOps, &m, 1, 1) != 0 && Ud76Last.Step == UD76_STEP_PMA && G.Resets == 1);
    Phy76Boot(0, 0x1100);
    G.R[UD76_OSCGRF][0x18 / 4] = 0x10;
    CHECK(Ud76Apply(&GOps, &m, 1, 1) != 0 && Ud76Last.Step == UD76_STEP_REFCLK && G.Resets == 0);

    /* PMA in reset: nothing is read or written there */
    Phy76Boot(0, 0x1100);
    G.R[UD76_CRU][0xA00 / 4] = 0x1000;
    CHECK(!Ud76ReadMap(&GOps, &r, &dp) && !dp && Ud76DpPower(&GOps, &m) != 0);
    CHECK(G.PmaInReset == 0);
}

int main(void)
{
    TestHeaders();
    TestHotplugAdapter(1);
    TestHotplugAdapter(0);
    TestDock();
    TestUsbDisk();
    TestI2cOutage(T_SINK, 0, RkPortSinkUsb);
    TestI2cOutage(T_SINK, MODE_ADAPTER, RkPortSinkDp);
    TestI2cOutage(T_SOURCE, 0, RkPortSource);
    TestRestartUsbDisk();
    TestCharger();
    TestUsbOnlyHotplug();
    TestUsbOnlyFirmwareSink();
    TestUsbOnlySource();
    TestAdopt();
    TestAdoptNoSoftReset();
    TestAdoptSilent();
    TestPartnerSoftAndHardReset();
    TestNoChip();
    TestStuckFifo();
    TestTwoLanesHotplug();
    TestTwoLanesNoRemap();
    TestTwoLanesPhyFailed();
    TestTwoLanesFirmwareDisk();
    TestTwoLanesAdopt();
    TestTwoLanesSource();
    TestPhy();
    TestPhy76();
    if (fails) {
        printf("%d check(s) failed\n", fails);
        return 1;
    }
    printf("rkusbcpd host test: all checks passed\n");
    return 0;
}
