/*
 * udphy76.h - the RK3576's USBDP PHY and DP power, as udphy.h has the
 * RK3588's: read what the firmware left, power DP in the PHY for a monitor,
 * and set the PHY up again for the other plug orientation. Plain C: driver.c
 * gives it the registers through UDPHY_OPS, test/ a fake.
 *
 * What differs from the RK3588, besides the addresses:
 *   - Always two DP lanes, with USB3 on the other two pads, for pins C and E
 *     as well (edk2-rk3576 docs/usbc-dp.md), so the only thing a new plug can
 *     change is the orientation.
 *   - The firmware releases DP_INIT_RSTN whatever is plugged in, so with the
 *     orientation the PHY already has, a monitor needs no PHY reset.
 *   - PD_VO1 (DP0 and the VO1 GRF) is on only if the firmware says so.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#ifndef RKUSBCPD_UDPHY76_H_
#define RKUSBCPD_UDPHY76_H_

#include "udphy.h"

/* Register blocks; the first five are udphy.h's kinds. */
enum {
    UD76_PMA = UDPHY_PMA,           /* 0x2B018000: USBDP PHY + 0x8000 */
    UD76_PHYGRF = UDPHY_PHYGRF,     /* 0x2602C000: USBDPPHY_GRF */
    UD76_USBGRF = UDPHY_USBGRF,     /* 0x2601E000: USB_GRF */
    UD76_VOGRF = UDPHY_VOGRF,       /* 0x26036000: VO1_GRF, in PD_VO1 */
    UD76_CRU = UDPHY_CRU,           /* 0x27220000: PMU1CRU, the PHY's resets */
    UD76_PMU,                       /* 0x27380000: power domain states */
    UD76_TOPCRU,                    /* 0x27200000: CRU, DP0's clock gates */
    UD76_DWC3,                      /* 0x2300C000: DRD0's DWC3 global registers */
    UD76_OSCGRF,                    /* 0x26024000: PMU0_GRF, the PHY's reference clock */
    UD76_BLOCKS
};

/* PD_VO1 on and pclk_vo1_root, pclk_dp0 and the VO1 GRF's clock open:
 * without it a VO1 GRF access never completes. Nothing below may be called
 * then. Reads only. */
int Ud76Powered(const UDPHY_OPS *o);

/* What the last Ud76Apply did, for the trace: the step it stopped at, tries,
 * the lock's time (at least; in steps of 10 ms after the first 10 ms) and
 * CMN_ANA_LCPLL_DONE (0xC0: locked), and what it found: the PHY's clock gates
 * (PMU1CRU GATE_CON0), the USB3 port (USB3OTG0_CON1) and GUSB3PIPECTL. */
enum {
    UD76_STEP_DONE = 0,
    UD76_STEP_REFCLK = 1,           /* the reference clock is not the crystal */
    UD76_STEP_APB = 2,              /* the PMA's APB reset does not come off */
    UD76_STEP_PMA = 3,              /* PMA writes do not take */
    UD76_STEP_LOCK = 4              /* the LCPLL does not lock */
};
typedef struct {
    unsigned int Step, Tries, LockUs, Lcpll, Gate, Usb3, Pipe;
} UD76_LAST;
extern UD76_LAST Ud76Last;

/* What the PHY carries now, as UdphyReadMap; 0 too after a set-up that
 * failed, so that the next monitor gets a new one; *DpOn: a monitor has the DP
 * lanes (HPD forced high too). */
int Ud76ReadMap(const UDPHY_OPS *o, UDP_TYPEC_MAP *Map, int *DpOn);

/* The USB3 port in USB_GRF: 1 there, 0 taken away: the firmware's PHY set-up
 * failed. */
int Ud76Usb3Enabled(const UDPHY_OPS *o);

/*
 * Set the PHY up again for Map: the running xHC's PIPE side in reset, its USB3
 * port switched to the UTMI clock and disabled (its port count stays), PHY
 * resets, init sequence, 24 MHz reference, lane mux, LCPLL lock (1 s, up to
 * three tries), the USB3 port and the PIPE side back, then DP lanes, lane
 * select and AUX polarity when DpOn. 0, or -1 (Ud76Last.Step): the USB3 port
 * then stays off and the xHC keeps its USB2 port; the next call starts over.
 * With Usb3Allowed 0 the USB3 port is not enabled again.
 */
int Ud76Apply(const UDPHY_OPS *o, const UDP_TYPEC_MAP *Map, int Usb3Allowed, int DpOn);

/* DP lanes enabled, lane select and AUX polarity on a PHY that already
 * carries Map. No reset. 0, or -1 when the PMA is held in reset. */
int Ud76DpPower(const UDPHY_OPS *o, const UDP_TYPEC_MAP *Map);

void Ud76SetHpd(const UDPHY_OPS *o, int Hpd);

#endif /* RKUSBCPD_UDPHY76_H_ */
