/*
 * fusb302.h - the USB-C port behind an FCS FUSB302: CC detection, a PD 2.0
 * contract as a 5 V source and DFP, DisplayPort Alt Mode, and the port
 * state machine that turns those into a lane mapping for the USBDP PHY.
 *
 * Plain C with no WDK header: driver.c gives it the chip (I2C), a clock,
 * delays and the VBUS switch through FUSB_OPS; test/ runs it against a
 * simulated chip and partner on the host.
 *
 * The PD and alt mode code is the firmware's (edk2-rk3588 gahingwoo fork,
 * Silicon/Rockchip/Library/Fusb302Lib), which follows mainline Linux
 * tcpm/fusb302.c, tcpm/tcpm.c and typec/altmodes/displayport.c. What is
 * new here: the PD state lives across calls (IrqA too), VBUS goes off when
 * a sink leaves, and a PD session the firmware left running is adopted
 * with Soft_Reset instead of a reset of the chip.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#ifndef RKUSBCPD_FUSB302_H_
#define RKUSBCPD_FUSB302_H_

#include "usbpd_dp.h"
#include "typec_map.h"

typedef unsigned long long upd_u64;

typedef struct {
    void *Ctx;
    /* One register, or a burst on the FIFO register; nonzero on success. */
    int (*Read)(void *Ctx, upd_u8 Reg, upd_u8 *Val);
    int (*Write)(void *Ctx, upd_u8 Reg, upd_u8 Val);
    int (*ReadBurst)(void *Ctx, upd_u8 Reg, upd_u8 *Buf, upd_u32 Len);
    int (*WriteBurst)(void *Ctx, upd_u8 Reg, const upd_u8 *Buf, upd_u32 Len);
    void (*DelayUs)(void *Ctx, upd_u32 Us);
    upd_u64 (*NowUs)(void *Ctx);
    /* The port's 5 V switch. */
    void (*Vbus)(void *Ctx, int On);
    /* Optional. */
    void (*Log)(void *Ctx, const char *Fmt, ...);
} FUSB_OPS;

typedef enum {
    FusbNoChip = 0,     /* DEVICE_ID not acknowledged */
    FusbI2cError,       /* answered, a later transfer failed */
    FusbOpen,           /* nothing attached */
    FusbSource,         /* the far end shows Rp: a PC, a charger */
    FusbSink,           /* Rd on exactly one line */
    FusbRdBoth          /* Rd on both lines: an accessory */
} FUSB_PARTNER;

typedef struct {
    FUSB_PARTNER Partner;
    int Cc1;            /* sink on CC1 (normal); 0: on CC2 (flipped) */
    int RpPresented;    /* left with Rp on the attached line */
    upd_u8 DeviceId;
} FUSB_PROBE;

typedef enum {
    FusbDpNone = 0,
    FusbDpPdInit,
    FusbDpContract,
    FusbDpIdentity,
    FusbDpSvid,
    FusbDpModes,
    FusbDpEntered,
    FusbDpStatus,
    FusbDpConfigured
} FUSB_DP_STEP;

typedef struct {
    FUSB_DP_STEP Step;
    int Configured;
    upd_u32 Pin;            /* UPD_DP_PIN_C/D/E, 0 if none */
    upd_u32 DpLanes;        /* 2 (D), 4 (C, E), 0 */
    int Hpd;                /* the partner's HPD_State */
    int Vconn;
    int VbusCycled;
    int Adopted;            /* the mode was found entered (Soft_Reset path) */
    upd_u32 CapsSent, CapsAcked;
    upd_u32 IdHeader, ModeVdo, StatusVdo, ConfigVdo;
    upd_u32 ObjPos;
    upd_u32 Attentions, IrqHpds;
    /* PD state kept between calls */
    int Cc1;
    int Contract;
    upd_u8 TxId;
    signed char RxId;
    upd_u8 IrqA;            /* INTERRUPTA bits read and not yet used */
    upd_u8 DetachCount;
} FUSB_DP;

/* Chip-level steps, exposed for the tests. */
void FusbProbe(const FUSB_OPS *Ops, FUSB_PROBE *P);
int FusbReset(const FUSB_OPS *Ops);
int FusbWatchStart(const FUSB_OPS *Ops);
int FusbWatchPoll(const FUSB_OPS *Ops, upd_u8 *Lines);
/* 1 there, 0 gone, -1 the chip did not answer */
int FusbSinkPresent(const FUSB_OPS *Ops);
int FusbSourcePresent(const FUSB_OPS *Ops);

/*
 * PD contract and the alt mode for a sink FusbProbe found (Rp presented,
 * VBUS on). AdoptLanes: 0 for a fresh attach; otherwise the PD session was
 * left running by the firmware: Soft_Reset first, and DP Status before
 * Enter Mode; AdoptLanes is what the PHY carries (2 or 4), so Configure is
 * skipped when the pin needs the same; FUSB_ADOPT_ANY: whatever the pin, the
 * firmware makes the same choice (the RK3576's two lanes). MayCycleVbus: one VBUS off/on is
 * allowed for a partner that gave up on PD; when adopting, also for one
 * that does not even answer (always for one that does).
 */
#define FUSB_ADOPT_ANY  0xFFu
void FusbDpAltMode(const FUSB_OPS *Ops, const FUSB_PROBE *P, upd_u32 VbusMilliAmps,
                   int VconnSupply, int MayCycleVbus, upd_u32 AdoptLanes, FUSB_DP *Dp);

#define FUSB_EV_HPD_CHANGED     0x01u
#define FUSB_EV_IRQ_HPD         0x02u
#define FUSB_EV_DETACHED        0x04u
#define FUSB_EV_HARD_RESET      0x08u
#define FUSB_EV_I2C_ERROR       0x10u
#define FUSB_EV_SOFT_RESET      0x20u

/* After FusbDpAltMode: answer what came in, take Attentions, check attach. */
upd_u32 FusbDpService(const FUSB_OPS *Ops, upd_u32 VbusMilliAmps, FUSB_DP *Dp);

/* The INT pin: unmask what wakes the worker (a received message, a hard
 * reset, the comparator), or mask it all again. */
int FusbIrqEnable(const FUSB_OPS *Ops, int On);

/* ---- the port ---- */

typedef enum {
    RkPortOff = 0,      /* no chip, or it stopped answering */
    RkPortIdle,         /* nothing attached, watching */
    RkPortSource,       /* a source attached (we give no VBUS) */
    RkPortSinkUsb,      /* a sink without DisplayPort */
    RkPortSinkDp        /* DisplayPort Alt Mode entered */
} RK_PORT_STATE;

typedef struct {
    const FUSB_OPS *Ops;
    upd_u32 VbusMilliAmps;
    int VconnSupply;
    int UseIrq;
    int UsbOnly;            /* set after RkPortInit: see RkPortSetUsbOnly */
    int TwoLanes;           /* set after RkPortInit: see RkPortSetTwoLanes */
    int Remap;              /* RK_PORT_REMAP_* */
    int WrongSide;          /* a DisplayPort partner whose plug the PHY's lanes do not fit, and Remap forbids */
    RK_PORT_STATE State;
    FUSB_PROBE Probe;
    FUSB_DP Dp;
    UDP_TYPEC_MAP Map;      /* what the port wants (valid for a sink) */
    UDP_TYPEC_MAP PhyMap;   /* what the PHY has (RkPortPhyApplied) */
    int PhyMapValid;
    int PhyDpOn;            /* DP powered in the PHY at the start: a session that had a picture */
    int VbusOn;
    upd_u8 IgnoreLines;
    upd_u8 GoneCount;
    upd_u32 Generation;     /* +1 on every change a display driver cares about */
    upd_u32 Attaches, Detaches, Adoptions, HardResets;
} RK_PORT;

#define RK_PORT_EV_CHANGED      0x01u   /* State, Dp or HPD changed: tell the display driver */
#define RK_PORT_EV_MAP          0x02u   /* Map differs from PhyMap: remap the PHY, then RkPortPhyApplied */
#define RK_PORT_EV_HPD          0x04u   /* HPD (DP configured) changed */
#define RK_PORT_EV_IRQ_HPD      0x08u
#define RK_PORT_EV_DETACHED     0x10u

void RkPortInit(RK_PORT *Port, const FUSB_OPS *Ops, upd_u32 VbusMilliAmps, int VconnSupply, int UseIrq);
/*
 * A host port with no DisplayPort (the RK3576 boards): 5 V for a sink, off
 * again when it leaves, and nothing else. No PD message is sent, no lane
 * mapping is asked for, and a sink the firmware already powers keeps its
 * 5 V without being probed again. Call between RkPortInit and RkPortStart.
 */
void RkPortSetUsbOnly(RK_PORT *Port);
/*
 * The RK3576 boards: DP on two lanes for every pin assignment, USB3 always on
 * the other two, so only the plug's orientation can ask for a remap. A sink
 * the firmware already powers is never switched off and on at the start (it
 * may be the system disk). Remap: when the PHY may be set up again.
 * Call between RkPortInit and RkPortStart.
 */
#define RK_PORT_REMAP_NEVER     0   /* a flipped DisplayPort partner stays dark (WrongSide) */
#define RK_PORT_REMAP_DP        1   /* only for DisplayPort */
#define RK_PORT_REMAP_ALWAYS    2   /* for a USB device too; RkPortInit's value */
void RkPortSetTwoLanes(RK_PORT *Port, int Remap);
/* The PHY could not be set up for a DisplayPort partner: a USB device from
 * now on, and nothing is known of the lanes. */
void RkPortPhyFailed(RK_PORT *Port);
/* What the PHY carries now (read from the hardware by the driver); Valid 0
 * when it could not be read (the PMA held in reset). */
void RkPortSetPhyMap(RK_PORT *Port, const UDP_TYPEC_MAP *Map, int Valid);
/* First look: adopt the firmware's PD session, or probe as at boot. */
upd_u32 RkPortStart(RK_PORT *Port);
/* One step of the worker: about every 50..250 ms (RkPortPollMs). */
upd_u32 RkPortPoll(RK_PORT *Port);
upd_u32 RkPortPollMs(const RK_PORT *Port);
void RkPortPhyApplied(RK_PORT *Port);
const char *RkPortStateName(RK_PORT_STATE S);

#endif /* RKUSBCPD_FUSB302_H_ */
