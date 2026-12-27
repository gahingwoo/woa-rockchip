/*
 * udphy76.c - the RK3576's USBDP PHY at runtime (udphy76.h).
 *
 * From the firmware (edk2-rk3576 Silicon/Rockchip/RK3576/Library/
 * Rk3576UsbDpPhyLib, same author), which follows mainline Linux
 * drivers/phy/rockchip/phy-rockchip-usbdp.c: rk_udphy_init, rk_udphy_disable,
 * rk_udphy_dplane_enable/select and rk3576_udphy_cfgs.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "udphy76.h"

/* PMA */
#define LANE_MUX_EN         0x0288
#define LANE_EN_ALL         0x0Fu
#define LANE_ALL            0xFFu
#define DP_RSTN             0x038C
#define DP_INIT_RSTN        (1u << 3)
#define LCPLL_DONE          0x0350
#define LCPLL_LOCKED        ((1u << 7) | (1u << 6))     /* lock done, AFC done */

/* VO1_GRF_SOC_CON0 */
#define VO1_CON0            0x0000
#define HPD_CFG             (1u << 11)
#define HPD_SEL             (1u << 10)
#define AUX_INVERT          ((1u << 9) | (1u << 8))
#define DP_LANE_SEL_ALL     0xFFu

/* USBDPPHY_GRF CON1 */
#define PHYGRF_CON1         0x0004
#define PHYGRF_LOW_PWRN     (1u << 13)
#define PHYGRF_RX_LFPS      (1u << 14)

/*
 * USB_GRF_USB3OTG0_CON1 (TRM): 15:12 host_num_u3_port, 11:8 host_num_u2_port,
 * 7 pipe_clk_sel (1: the UTMI clock in place of the PHY's), 3:2 phystatus_con
 * (2: PhyStatus held at 0), 0 host_u3_port_disable.
 *
 * HELD is the state while the PHY is in reset: the xHC keeps its port count
 * and a running clock, so that Windows can read the port's registers all the
 * time. A USB3 port enabled with no PHY clock behind it answers PORTSC with a
 * bus error (WHEA 0x11, edk2-rk3576 UsbHcd.c). The same value is what the
 * TaishanPi 4M's firmware uses for a port without USB3 lanes.
 */
#define USB3OTG0_CON1       0x0030
#define U3_ENABLED          0x1100u
#define U3_HELD             0x1189u

/* DRD0's DWC3: GUSB3PIPECTL, bit 31 the soft reset of its PIPE side */
#define GUSB3PIPECTL        0x02C0
#define PHYSOFTRST          (1u << 31)

/* PMU0_GRF_OSC_CON6: the PHY's reference clock, 0 the 24 MHz crystal */
#define OSC_CON6            0x0018
#define PHY_REF_SRC_SEL     (1u << 4)

/* PMU1CRU gates (1 is gated): pclk_usbdpphy, clk_usbdp_combo_phy_immortal */
#define GATE0               0x0800
#define GATE0_PHY           ((1u << 12) | (1u << 15))

/* PMU1CRU soft resets */
#define RST0                0x0A00
#define RST0_PMA_APB        (1u << 12)
#define RST0_INIT           (1u << 15)
#define RST1                0x0A04
#define RST1_CMN            (1u << 0)
#define RST1_LANE           (1u << 1)
#define RST1_PCS_APB        (1u << 2)

/* PMU repair status: 1 the domain is on. CRU gates: 1 is gated. */
#define PMU_REPAIR_STATUS   0x0570
#define PD_VO1              (1u << 14)
#define GATE67              0x090C
#define GATE67_PCLK_VO1     (1u << 3)
#define GATE68              0x0910
#define GATE68_DP0_GRF      ((1u << 1) | (1u << 2))     /* pclk_dp0, the VO1 GRF */

/* At least 1 s, as the firmware: of 460 locks on a TaishanPi 3M most took
 * 0.2 ms, twelve 257 to 471 ms. The first 10 ms in short steps, then sleeping. */
#define LOCK_FINE_US        200
#define LOCK_COARSE_US      10000
#define LOCK_WAIT_US        1000000
#define LOCK_TRIES          3

typedef struct {
    unsigned short Reg;
    unsigned char Val;
} REG_SEQ;

static const REG_SEQ InitSeq[] = {
    {0x0104, 0x44}, {0x0234, 0xe8}, {0x0248, 0x44}, {0x028c, 0x18},
    {0x081c, 0xe5}, {0x0878, 0x00}, {0x0994, 0x1c}, {0x0af0, 0x00},
    {0x181c, 0xe5}, {0x1878, 0x00}, {0x1994, 0x1c}, {0x1af0, 0x00},
    {0x0428, 0x60}, {0x0d58, 0x33}, {0x1d58, 0x33}, {0x0990, 0x74},
    {0x0d64, 0x17}, {0x08c8, 0x13}, {0x1990, 0x74}, {0x1d64, 0x17},
    {0x18c8, 0x13}, {0x0d90, 0x40}, {0x0da8, 0x40}, {0x0dc0, 0x40},
    {0x0dd8, 0x40}, {0x1d90, 0x40}, {0x1da8, 0x40}, {0x1dc0, 0x40},
    {0x1dd8, 0x40}, {0x03c0, 0x30}, {0x03c4, 0x06}, {0x0e10, 0x00},
    {0x1e10, 0x00}, {0x043c, 0x0f}, {0x0d2c, 0xff}, {0x1d2c, 0xff},
    {0x0d34, 0x0f}, {0x1d34, 0x0f}, {0x08fc, 0x2a}, {0x0914, 0x28},
    {0x0a30, 0x03}, {0x0e38, 0x03}, {0x0ecc, 0x27}, {0x0ed0, 0x22},
    {0x0ed4, 0x26}, {0x18fc, 0x2a}, {0x1914, 0x28}, {0x1a30, 0x03},
    {0x1e38, 0x03}, {0x1ecc, 0x27}, {0x1ed0, 0x22}, {0x1ed4, 0x26},
    {0x0048, 0x0f}, {0x0060, 0x3c}, {0x0064, 0xf7}, {0x006c, 0x20},
    {0x0070, 0x7d}, {0x0074, 0x68}, {0x0af4, 0x1a}, {0x1af4, 0x1a},
    {0x0440, 0x3f}, {0x10d4, 0x08}, {0x20d4, 0x08}, {0x00d4, 0x30},
    {0x0024, 0x6e},
};

static const REG_SEQ RefClk24m[] = {
    {0x0090, 0x68}, {0x0094, 0x68}, {0x0128, 0x24}, {0x012c, 0x44},
    {0x0130, 0x3f}, {0x0134, 0x44}, {0x015c, 0xa9}, {0x0160, 0x71},
    {0x0164, 0x71}, {0x0168, 0xa9}, {0x0174, 0xa9}, {0x0178, 0x71},
    {0x017c, 0x71}, {0x0180, 0xa9}, {0x018c, 0x41}, {0x0190, 0x00},
    {0x0194, 0x05}, {0x01ac, 0x2a}, {0x01b0, 0x17}, {0x01b4, 0x17},
    {0x01b8, 0x2a}, {0x01c8, 0x04}, {0x01cc, 0x08}, {0x01d0, 0x08},
    {0x01d4, 0x04}, {0x01d8, 0x20}, {0x01dc, 0x01}, {0x01e0, 0x09},
    {0x01e4, 0x03}, {0x01f0, 0x29}, {0x01f4, 0x02}, {0x01f8, 0x02},
    {0x01fc, 0x29}, {0x0208, 0x2a}, {0x020c, 0x17}, {0x0210, 0x17},
    {0x0214, 0x2a}, {0x0224, 0x20}, {0x03f0, 0x0a}, {0x03f4, 0x07},
    {0x03f8, 0x07}, {0x03fc, 0x0c}, {0x0404, 0x12}, {0x0408, 0x1a},
    {0x040c, 0x1a}, {0x0410, 0x3f}, {0x0ce0, 0x68}, {0x0ce8, 0xd0},
    {0x0cf0, 0x87}, {0x0cf8, 0x70}, {0x0d00, 0x70}, {0x0d08, 0xa9},
    {0x1ce0, 0x68}, {0x1ce8, 0xd0}, {0x1cf0, 0x87}, {0x1cf8, 0x70},
    {0x1d00, 0x70}, {0x1d08, 0xa9}, {0x0a3c, 0xd0}, {0x0a44, 0xd0},
    {0x0a48, 0x01}, {0x0a4c, 0x0d}, {0x0a54, 0xe0}, {0x0a5c, 0xe0},
    {0x0a64, 0xa8}, {0x1a3c, 0xd0}, {0x1a44, 0xd0}, {0x1a48, 0x01},
    {0x1a4c, 0x0d}, {0x1a54, 0xe0}, {0x1a5c, 0xe0}, {0x1a64, 0xa8},
};

UD76_LAST Ud76Last;

#define ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))

static unsigned int Rd(const UDPHY_OPS *o, int b, unsigned int off) { return o->Rd(o->Ctx, b, off); }
static void Wr(const UDPHY_OPS *o, int b, unsigned int off, unsigned int v) { o->Wr(o->Ctx, b, off, v); }

/* A hiword-masked write (GRF, CRU). */
static void Hw(const UDPHY_OPS *o, int b, unsigned int off, unsigned int mask, unsigned int v)
{
    Wr(o, b, off, mask << 16 | (v & mask));
}

static void Pmaw(const UDPHY_OPS *o, unsigned int off, unsigned int mask, unsigned int v)
{
    Wr(o, UD76_PMA, off, (Rd(o, UD76_PMA, off) & ~mask) | (v & mask));
}

static int PmaAccessible(const UDPHY_OPS *o)
{
    return !(Rd(o, UD76_CRU, RST0) & RST0_PMA_APB);
}

int Ud76Powered(const UDPHY_OPS *o)
{
    return (Rd(o, UD76_PMU, PMU_REPAIR_STATUS) & PD_VO1) != 0 &&
           !(Rd(o, UD76_TOPCRU, GATE67) & GATE67_PCLK_VO1) &&
           !(Rd(o, UD76_TOPCRU, GATE68) & GATE68_DP0_GRF);
}

int Ud76ReadMap(const UDPHY_OPS *o, UDP_TYPEC_MAP *Map, int *DpOn)
{
    unsigned int mux;
    UDP_TYPEC_MAP m;

    *DpOn = 0;
    if (!PmaAccessible(o))
        return 0;
    mux = Rd(o, UD76_PMA, LANE_MUX_EN);
    /* Which two pads are DP's says the orientation; the GRF's AUX polarity is
     * only written once DP is on. */
    if (UdpTypecMap((mux & 0x10u) != 0, 2, &m) != 0 || (mux & 0xF0u) != UdpPmaLaneMuxEn(&m, 0))
        return 0;
    *Map = m;
    /* HPD high is what says that a monitor has them: after an unplug the
     * lanes stay enabled. */
    *DpOn = (mux & LANE_EN_ALL) != 0 && (Rd(o, UD76_PMA, DP_RSTN) & DP_INIT_RSTN) != 0 &&
            (Rd(o, UD76_VOGRF, VO1_CON0) & (HPD_SEL | HPD_CFG)) == (HPD_SEL | HPD_CFG);
    /* A set-up here that failed: the lanes are muxed, but nothing runs. */
    return *DpOn || (Rd(o, UD76_USBGRF, USB3OTG0_CON1) & 0xFFFFu) != U3_HELD;
}

int Ud76Usb3Enabled(const UDPHY_OPS *o)
{
    return (Rd(o, UD76_USBGRF, USB3OTG0_CON1) & 0xF000u) != 0;
}

static void LaneSelect(const UDPHY_OPS *o, const UDP_TYPEC_MAP *m)
{
    Hw(o, UD76_VOGRF, VO1_CON0, AUX_INVERT | DP_LANE_SEL_ALL, (m->AuxInvert ? AUX_INVERT : 0) | UdpGrfLaneSel(m));
}

/* UD76_STEP_DONE, or the step that failed. */
static unsigned int SetUp(const UDPHY_OPS *o, const UDP_TYPEC_MAP *m)
{
    unsigned int i, us, step;

    if (Rd(o, UD76_OSCGRF, OSC_CON6) & PHY_REF_SRC_SEL)
        return UD76_STEP_REFCLK;        /* only the 24 MHz table is here */
    Hw(o, UD76_CRU, GATE0, GATE0_PHY, 0);

    /* rk_udphy_reset_assert_all, 10 ms */
    Hw(o, UD76_CRU, RST0, RST0_PMA_APB | RST0_INIT, RST0_PMA_APB | RST0_INIT);
    Hw(o, UD76_CRU, RST1, RST1_CMN | RST1_LANE | RST1_PCS_APB, RST1_CMN | RST1_LANE | RST1_PCS_APB);
    o->DelayUs(o->Ctx, 10000);

    /* power on the PMA, its registers out of reset */
    Hw(o, UD76_PHYGRF, PHYGRF_CON1, PHYGRF_RX_LFPS, PHYGRF_RX_LFPS);
    Hw(o, UD76_PHYGRF, PHYGRF_CON1, PHYGRF_LOW_PWRN, PHYGRF_LOW_PWRN);
    Hw(o, UD76_CRU, RST0, RST0_PMA_APB, 0);
    Hw(o, UD76_CRU, RST1, RST1_PCS_APB, 0);
    if (!PmaAccessible(o))
        return UD76_STEP_APB;
    for (i = 0; i < ARRAY_LEN(InitSeq); i++)
        Wr(o, UD76_PMA, InitSeq[i].Reg, InitSeq[i].Val);
    for (i = 0; i < ARRAY_LEN(RefClk24m); i++)
        Wr(o, UD76_PMA, RefClk24m[i].Reg, RefClk24m[i].Val);
    if ((Rd(o, UD76_PMA, InitSeq[0].Reg) & 0xFFu) != InitSeq[0].Val)
        return UD76_STEP_PMA;
    Pmaw(o, LANE_MUX_EN, LANE_ALL, UdpPmaLaneMuxEn(m, 0));
    Pmaw(o, DP_RSTN, DP_INIT_RSTN, DP_INIT_RSTN);
    Hw(o, UD76_CRU, RST0, RST0_INIT, 0);
    o->DelayUs(o->Ctx, 1);
    Hw(o, UD76_CRU, RST1, RST1_CMN | RST1_LANE, 0);
    for (us = 0;; us += step) {
        Ud76Last.Lcpll = Rd(o, UD76_PMA, LCPLL_DONE) & 0xFFu;
        Ud76Last.LockUs = us;
        if ((Ud76Last.Lcpll & LCPLL_LOCKED) == LCPLL_LOCKED)
            return UD76_STEP_DONE;
        if (us >= LOCK_WAIT_US)
            return UD76_STEP_LOCK;
        step = us < LOCK_COARSE_US ? LOCK_FINE_US : LOCK_COARSE_US;
        o->DelayUs(o->Ctx, step);
    }
}

int Ud76Apply(const UDPHY_OPS *o, const UDP_TYPEC_MAP *m, int Usb3Allowed, int DpOn)
{
    unsigned int step;

    Ud76Last.Gate = Rd(o, UD76_CRU, GATE0) & 0xFFFFu;
    Ud76Last.Usb3 = Rd(o, UD76_USBGRF, USB3OTG0_CON1) & 0xFFFFu;
    Ud76Last.Pipe = Rd(o, UD76_DWC3, GUSB3PIPECTL);
    Ud76Last.Lcpll = Ud76Last.LockUs = 0;
    /*
     * The controller's PIPE side in reset before its clock is switched, until
     * the PHY runs again: mainline dwc3-rockchip.c dwc3_rockchip_phy_pre_reset
     * and _post_reset. Without it "the USB PHY sometimes does not succeed to
     * lock" its LCPLL (commit e5c12726d481).
     */
    Wr(o, UD76_DWC3, GUSB3PIPECTL, Ud76Last.Pipe | PHYSOFTRST);
    if (Usb3Allowed || Ud76Last.Usb3 == U3_ENABLED) {
        Hw(o, UD76_USBGRF, USB3OTG0_CON1, 0xFFFFu, U3_HELD);
        o->DelayUs(o->Ctx, 10);
    }
    for (Ud76Last.Tries = 1;; Ud76Last.Tries++) {
        step = SetUp(o, m);
        if (step != UD76_STEP_LOCK || Ud76Last.Tries == LOCK_TRIES)
            break;
    }
    Ud76Last.Step = step;
    if (step == UD76_STEP_DONE && Usb3Allowed)
        Hw(o, UD76_USBGRF, USB3OTG0_CON1, 0xFFFFu, U3_ENABLED);
    Wr(o, UD76_DWC3, GUSB3PIPECTL, Rd(o, UD76_DWC3, GUSB3PIPECTL) & ~PHYSOFTRST);
    if (step != UD76_STEP_DONE)
        return -1;
    if (DpOn)
        (void)Ud76DpPower(o, m);
    return 0;
}

int Ud76DpPower(const UDPHY_OPS *o, const UDP_TYPEC_MAP *m)
{
    if (!PmaAccessible(o))
        return -1;
    Pmaw(o, DP_RSTN, DP_INIT_RSTN, DP_INIT_RSTN);
    Pmaw(o, LANE_MUX_EN, LANE_EN_ALL, UdpPmaLaneMuxEn(m, 1));
    LaneSelect(o, m);
    return 0;
}

void Ud76SetHpd(const UDPHY_OPS *o, int Hpd)
{
    Hw(o, UD76_VOGRF, VO1_CON0, HPD_SEL | HPD_CFG,
       Hpd == UDPHY_HPD_HIGH ? HPD_SEL | HPD_CFG : Hpd == UDPHY_HPD_LOW ? HPD_SEL : 0);
}
