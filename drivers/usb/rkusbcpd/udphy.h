/*
 * udphy.h - the RK3588 USBDP PHY0 lane mapping at runtime: read what the
 * firmware left, set the PHY up again for a new orientation or pin
 * assignment, power DP in it, and the DP controller's HPD input in the VO0
 * GRF. Plain C: driver.c gives it the register blocks through UDPHY_OPS,
 * test/ a fake.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#ifndef RKUSBCPD_UDPHY_H_
#define RKUSBCPD_UDPHY_H_

#include "typec_map.h"

/* Register blocks (physical bases in driver.c). */
enum {
    UDPHY_PMA = 0,      /* 0xFED88000: USBDP PHY0 + 0x8000 */
    UDPHY_PHYGRF,       /* 0xFD5C8000: USBDPPHY0_GRF */
    UDPHY_USBGRF,       /* 0xFD5AC000: USB_GRF */
    UDPHY_VOGRF,        /* 0xFD5A6000: VO0_GRF */
    UDPHY_CRU,          /* 0xFD7C0000 */
    UDPHY_DWC3,         /* 0xFC00C000: USB3OTG0's DWC3 global registers */
    UDPHY_BLOCKS
};

typedef struct {
    void *Ctx;
    unsigned int (*Rd)(void *Ctx, int Block, unsigned int Off);
    void (*Wr)(void *Ctx, int Block, unsigned int Off, unsigned int Val);
    void (*DelayUs)(void *Ctx, unsigned int Us);
} UDPHY_OPS;

#define UDPHY_HPD_RELEASED      0   /* VO0_GRF_CON0 bits 11:10 = 00 */
#define UDPHY_HPD_LOW           1   /* 01 */
#define UDPHY_HPD_HIGH          2   /* 11 */

/* A PMA access while pma_apb is held in reset never completes. */
int UdphyPmaAccessible(const UDPHY_OPS *o);

/* What the PHY carries now. 0 if the PMA is in reset or the registers
 * describe no Type-C mapping; *DpOn: DP lanes enabled and DP_INIT_RSTN set. */
int UdphyReadMap(const UDPHY_OPS *o, UDP_TYPEC_MAP *Map, int *DpOn);

/* The u3 port in USB_GRF: the register's low half; 1 enabled (the firmware's
 * USB3 state). */
unsigned int UdphyUsb3Port(const UDPHY_OPS *o);
int UdphyUsb3Enabled(const UDPHY_OPS *o);

/*
 * Set the PHY up again for Map (UsbDpPhyDxe.c UsbDpPhyTypecApply): resets,
 * init sequence, 24 MHz reference, lane mux, USB3 port as Map and Usb3Allowed
 * say, then DP lanes enabled and selected when DpOn. Returns 0 on success,
 * -1 when the LCPLL did not lock (USB3 then stays disabled).
 */
int UdphyApply(const UDPHY_OPS *o, const UDP_TYPEC_MAP *Map, int Usb3Allowed, int DpOn);

/* DP powered on a PHY that already carries Map (rockchip_dpphy_power_on
 * without a set-up): DP_INIT_RSTN, the lanes enabled, lane select and AUX
 * polarity. 0, or -1 when the PMA is held in reset. */
int UdphyDpPower(const UDPHY_OPS *o, const UDP_TYPEC_MAP *Map);

void UdphySetHpd(const UDPHY_OPS *o, int Hpd);

#endif /* RKUSBCPD_UDPHY_H_ */
