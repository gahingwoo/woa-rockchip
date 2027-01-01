/*
 * udphy.c - RK3588 USBDP PHY0 runtime remap (udphy.h).
 *
 * From edk2-rk3588 Silicon/Rockchip/RK3588/Drivers/UsbDpPhyDxe/UsbDpPhyDxe.c
 * (ported from U-Boot drivers/phy/rockchip/phy-rockchip-usbdp.c;
 * Copyright (C) 2021 Rockchip Electronics Co., Ltd, (c) 2023 Mario
 * Bălănică; GPL-2.0-or-later), cut down to PHY0 and the steps a lane
 * mapping change needs: udphy_disable, rk3588_udphy_init,
 * udphy_u3_port_disable, rk3588_udphy_dplane_enable/select.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "udphy.h"

/* PMA (UsbDpPhy.h) */
#define CMN_LANE_MUX_AND_EN     0x0288
#define CMN_DP_LANE_MUX_ALL     0xF0u
#define CMN_DP_LANE_EN_ALL      0x0Fu
#define CMN_DP_RSTN             0x038c
#define CMN_DP_INIT_RSTN        (1u << 3)
#define CMN_DP_CMN_RSTN         (1u << 2)
#define CMN_ANA_LCPLL_DONE      0x0350
#define CMN_ANA_LCPLL_LOCK_DONE (1u << 7)
#define CMN_ANA_LCPLL_AFC_DONE  (1u << 6)

/* VO0_GRF_CON0 */
#define VO0_GRF_CON0            0x0000
#define DP_SINK_HPD_CFG         (1u << 11)
#define DP_SINK_HPD_SEL         (1u << 10)
#define DP_AUX_DIN_SEL          (1u << 9)
#define DP_AUX_DOUT_SEL         (1u << 8)
#define DP_LANE_SEL_ALL         0xFFu

/* USBDPPHY0_GRF CON1 (0x0004): low_pwrn bit 13, rx_lfps bit 14 */
#define PHYGRF_CON1             0x0004
#define PHYGRF_LOW_PWRN         13
#define PHYGRF_RX_LFPS          14

/*
 * USB_GRF_USB3OTG0_CON1, bits 15:0 in the RK3576 TRM's names: 15:12
 * host_num_u3_port, 11:8 host_num_u2_port, 7 pipe_clk_sel (1: the UTMI clock
 * in place of the PHY's), 3:2 phystatus_con (2: PhyStatus held at 0),
 * 0 host_u3_port_disable.
 *
 * 0x1100 is the port with USB3. Mainline's rk_udphy_u3_port_disable writes
 * 0x0188 to disable it (its register table names the two values the other
 * way round): no USB3 port, and Windows gives up an xHC whose port count drops
 * under its USB3 capability. HELD keeps the count and disables the port with
 * its own bit; it is what the firmware writes (UsbDpPhyDxe.c
 * U3_PORT_DISABLED_KEPT).
 */
#define USBGRF_U3OTG0           0x001c
#define U3OTG_ENABLED           0x1100u
#define U3OTG_HELD              0x1189u

/* USB3OTG0's DWC3: GUSB3PIPECTL, bit 31 the soft reset of its PIPE side */
#define GUSB3PIPECTL            0x02C0
#define PHYSOFTRST              (1u << 31)

/* CRU soft resets of PHY0 (UsbDpPhyDxe.c usbdp_phy[0]) */
#define RST_INIT                0xA08, 8
#define RST_CMN                 0xA08, 9
#define RST_LANE                0xA08, 10
#define RST_PCS_APB             0xA08, 11
#define RST_PMA_APB_OFF         0xB20
#define RST_PMA_APB_BIT         2
#define RST_PMA_APB             RST_PMA_APB_OFF, RST_PMA_APB_BIT

typedef struct {
    unsigned short Reg;
    unsigned char Val;
} REG_SEQ;

static const REG_SEQ Rk3588RefClk24m[] = {
    {0x0090, 0x68}, {0x0094, 0x68}, {0x0128, 0x24}, {0x012c, 0x44},
    {0x0130, 0x3f}, {0x0134, 0x44}, {0x015c, 0xa9}, {0x0160, 0x71},
    {0x0164, 0x71}, {0x0168, 0xa9}, {0x0174, 0xa9}, {0x0178, 0x71},
    {0x017c, 0x71}, {0x0180, 0xa9}, {0x018c, 0x41}, {0x0190, 0x00},
    {0x0194, 0x05}, {0x01ac, 0x2a}, {0x01b0, 0x17}, {0x01b4, 0x17},
    {0x01b8, 0x2a}, {0x01c8, 0x04}, {0x01cc, 0x08}, {0x01d0, 0x08},
    {0x01d4, 0x04}, {0x01d8, 0x20}, {0x01dc, 0x01}, {0x01e0, 0x09},
    {0x01e4, 0x03}, {0x01f0, 0x29}, {0x01f4, 0x02}, {0x01f8, 0x02},
    {0x01fc, 0x29}, {0x0208, 0x2a}, {0x020c, 0x17}, {0x0210, 0x17},
    {0x0214, 0x2a}, {0x0224, 0x20}, {0x03f0, 0x0d}, {0x03f4, 0x09},
    {0x03f8, 0x09}, {0x03fc, 0x0d}, {0x0404, 0x0e}, {0x0408, 0x14},
    {0x040c, 0x14}, {0x0410, 0x3b}, {0x0ce0, 0x68}, {0x0ce8, 0xd0},
    {0x0cf0, 0x87}, {0x0cf8, 0x70}, {0x0d00, 0x70}, {0x0d08, 0xa9},
    {0x1ce0, 0x68}, {0x1ce8, 0xd0}, {0x1cf0, 0x87}, {0x1cf8, 0x70},
    {0x1d00, 0x70}, {0x1d08, 0xa9}, {0x0a3c, 0xd0}, {0x0a44, 0xd0},
    {0x0a48, 0x01}, {0x0a4c, 0x0d}, {0x0a54, 0xe0}, {0x0a5c, 0xe0},
    {0x0a64, 0xa8}, {0x1a3c, 0xd0}, {0x1a44, 0xd0}, {0x1a48, 0x01},
    {0x1a4c, 0x0d}, {0x1a54, 0xe0}, {0x1a5c, 0xe0}, {0x1a64, 0xa8},
};

static const REG_SEQ Rk3588InitSeq[] = {
    {0x0104, 0x44}, {0x0234, 0xE8}, {0x0248, 0x44}, {0x028C, 0x18},
    {0x081C, 0xE5}, {0x0878, 0x00}, {0x0994, 0x1C}, {0x0AF0, 0x00},
    {0x181C, 0xE5}, {0x1878, 0x00}, {0x1994, 0x1C}, {0x1AF0, 0x00},
    {0x0428, 0x60}, {0x0D58, 0x33}, {0x1D58, 0x33}, {0x0990, 0x74},
    {0x0D64, 0x17}, {0x08C8, 0x13}, {0x1990, 0x74}, {0x1D64, 0x17},
    {0x18C8, 0x13}, {0x0D90, 0x40}, {0x0DA8, 0x40}, {0x0DC0, 0x40},
    {0x0DD8, 0x40}, {0x1D90, 0x40}, {0x1DA8, 0x40}, {0x1DC0, 0x40},
    {0x1DD8, 0x40}, {0x03C0, 0x30}, {0x03C4, 0x06}, {0x0E10, 0x00},
    {0x1E10, 0x00}, {0x043C, 0x0F}, {0x0D2C, 0xFF}, {0x1D2C, 0xFF},
    {0x0D34, 0x0F}, {0x1D34, 0x0F}, {0x08FC, 0x2A}, {0x0914, 0x28},
    {0x0A30, 0x03}, {0x0E38, 0x05}, {0x0ECC, 0x27}, {0x0ED0, 0x22},
    {0x0ED4, 0x26}, {0x18FC, 0x2A}, {0x1914, 0x28}, {0x1A30, 0x03},
    {0x1E38, 0x05}, {0x1ECC, 0x27}, {0x1ED0, 0x22}, {0x1ED4, 0x26},
    {0x0048, 0x0F}, {0x0060, 0x3C}, {0x0064, 0xF7}, {0x006C, 0x20},
    {0x0070, 0x7D}, {0x0074, 0x68}, {0x0AF4, 0x1A}, {0x1AF4, 0x1A},
    {0x0440, 0x3F}, {0x10D4, 0x08}, {0x20D4, 0x08}, {0x00D4, 0x30},
    {0x0024, 0x6e},
};

#define ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))

static unsigned int Rd(const UDPHY_OPS *o, int b, unsigned int off) { return o->Rd(o->Ctx, b, off); }
static void Wr(const UDPHY_OPS *o, int b, unsigned int off, unsigned int v) { o->Wr(o->Ctx, b, off, v); }

/* A hiword-masked field write (GRF, CRU). */
static void Hw(const UDPHY_OPS *o, int b, unsigned int off, unsigned int lo, unsigned int hi, unsigned int v)
{
    unsigned int mask = ((hi - lo == 31) ? 0xFFFFFFFFu : ((1u << (hi - lo + 1)) - 1)) << lo;
    Wr(o, b, off, (mask << 16) | ((v << lo) & mask));
}

static void Reset(const UDPHY_OPS *o, unsigned int off, unsigned int bit, int Assert)
{
    Hw(o, UDPHY_CRU, off, bit, bit, Assert ? 1 : 0);
}

static void Pmaw(const UDPHY_OPS *o, unsigned int off, unsigned int mask, unsigned int v)
{
    Wr(o, UDPHY_PMA, off, (Rd(o, UDPHY_PMA, off) & ~mask) | (v & mask));
}

int UdphyPmaAccessible(const UDPHY_OPS *o)
{
    return !(Rd(o, UDPHY_CRU, RST_PMA_APB_OFF) & (1u << RST_PMA_APB_BIT));
}

int UdphyReadMap(const UDPHY_OPS *o, UDP_TYPEC_MAP *Map, int *DpOn)
{
    unsigned int mux, grf, rstn, lanes = 0, i;
    UDP_TYPEC_MAP m;

    *DpOn = 0;
    if (!UdphyPmaAccessible(o))
        return 0;
    mux = Rd(o, UDPHY_PMA, CMN_LANE_MUX_AND_EN);
    rstn = Rd(o, UDPHY_PMA, CMN_DP_RSTN);
    grf = Rd(o, UDPHY_VOGRF, VO0_GRF_CON0);
    for (i = 0; i < 4; i++)
        lanes += (mux >> (4 + i)) & 1;
    if (UdpTypecMap((grf & DP_AUX_DIN_SEL) != 0, lanes, &m) != 0)
        return 0;
    for (i = 0; i < 4; i++)
        if (m.LaneMuxDp[i] != ((mux >> (4 + i)) & 1))
            return 0;
    *Map = m;
    *DpOn = (mux & CMN_DP_LANE_EN_ALL) != 0 && (rstn & CMN_DP_INIT_RSTN) != 0;
    return 1;
}

unsigned int UdphyUsb3Port(const UDPHY_OPS *o)
{
    return Rd(o, UDPHY_USBGRF, USBGRF_U3OTG0) & 0xFFFFu;
}

int UdphyUsb3Enabled(const UDPHY_OPS *o)
{
    return UdphyUsb3Port(o) == U3OTG_ENABLED;
}

static void U3Port(const UDPHY_OPS *o, int Disable)
{
    Hw(o, UDPHY_USBGRF, USBGRF_U3OTG0, 0, 15, Disable ? U3OTG_HELD : U3OTG_ENABLED);
}

static void DplaneSelect(const UDPHY_OPS *o, const UDP_TYPEC_MAP *m)
{
    unsigned int v = UdpGrfLaneSel(m);
    unsigned int pol = m->AuxInvert ? (DP_AUX_DIN_SEL | DP_AUX_DOUT_SEL) : 0;

    Wr(o, UDPHY_VOGRF, VO0_GRF_CON0,
       ((DP_AUX_DIN_SEL | DP_AUX_DOUT_SEL | DP_LANE_SEL_ALL) << 16) | pol | v);
}

int UdphyApply(const UDPHY_OPS *o, const UDP_TYPEC_MAP *m, int Usb3Allowed, int DpOn)
{
    unsigned int i, v = 0;
    int usb = m->Usb && Usb3Allowed, ok = 0;

    /* udphy_disable, the u3 port off while the PHY is down. The controller's
     * PIPE side goes into reset before its clock is switched and stays there
     * until the PHY is up: mainline dwc3-rockchip.c, phy-rockchip-usbdp.c
     * commit e5c12726d481 (else the LCPLL sometimes does not lock again). */
    Wr(o, UDPHY_DWC3, GUSB3PIPECTL, Rd(o, UDPHY_DWC3, GUSB3PIPECTL) | PHYSOFTRST);
    U3Port(o, 1);
    o->DelayUs(o->Ctx, 10);
    Reset(o, RST_INIT, 1);
    Reset(o, RST_CMN, 1);
    Reset(o, RST_LANE, 1);
    Reset(o, RST_PCS_APB, 1);
    Reset(o, RST_PMA_APB, 1);
    o->DelayUs(o->Ctx, 10);

    /* rk3588_udphy_init */
    if (m->Usb)
        Hw(o, UDPHY_PHYGRF, PHYGRF_CON1, PHYGRF_RX_LFPS, PHYGRF_RX_LFPS, 1);
    Hw(o, UDPHY_PHYGRF, PHYGRF_CON1, PHYGRF_LOW_PWRN, PHYGRF_LOW_PWRN, 1);
    Reset(o, RST_PMA_APB, 0);
    Reset(o, RST_PCS_APB, 0);
    for (i = 0; i < ARRAY_LEN(Rk3588InitSeq); i++)
        Wr(o, UDPHY_PMA, Rk3588InitSeq[i].Reg, Rk3588InitSeq[i].Val);
    for (i = 0; i < ARRAY_LEN(Rk3588RefClk24m); i++)
        Wr(o, UDPHY_PMA, Rk3588RefClk24m[i].Reg, Rk3588RefClk24m[i].Val);
    Pmaw(o, CMN_LANE_MUX_AND_EN, CMN_DP_LANE_MUX_ALL | CMN_DP_LANE_EN_ALL, UdpPmaLaneMuxEn(m, 0));
    if (m->Usb)
        Reset(o, RST_INIT, 0);
    Pmaw(o, CMN_DP_RSTN, CMN_DP_INIT_RSTN, CMN_DP_INIT_RSTN);
    o->DelayUs(o->Ctx, 1);
    if (m->Usb) {
        Reset(o, RST_CMN, 0);
        Reset(o, RST_LANE, 0);
        /* LCPLL lock, 500 x 200 us (rk_udphy_status_check) */
        for (i = 0; i < 500; i++) {
            unsigned int s = Rd(o, UDPHY_PMA, CMN_ANA_LCPLL_DONE);
            if ((s & CMN_ANA_LCPLL_AFC_DONE) && (s & CMN_ANA_LCPLL_LOCK_DONE)) {
                ok = 1;
                break;
            }
            o->DelayUs(o->Ctx, 200);
        }
        if (!ok)
            usb = 0;
    } else {
        ok = 1;
    }
    if (usb)
        U3Port(o, 0);
    Wr(o, UDPHY_DWC3, GUSB3PIPECTL, Rd(o, UDPHY_DWC3, GUSB3PIPECTL) & ~PHYSOFTRST);

    /* rockchip_dpphy_power_on: lanes enabled, lane select and AUX polarity */
    if (DpOn) {
        for (i = 0; i < m->DpLanes; i++)
            v |= 1u << m->DpLaneSel[i];
        Pmaw(o, CMN_LANE_MUX_AND_EN, CMN_DP_LANE_EN_ALL, v);
    }
    DplaneSelect(o, m);
    return ok ? 0 : -1;
}

int UdphyDpPower(const UDPHY_OPS *o, const UDP_TYPEC_MAP *m)
{
    unsigned int i, v = 0;

    if (!UdphyPmaAccessible(o))
        return -1;
    Pmaw(o, CMN_DP_RSTN, CMN_DP_INIT_RSTN, CMN_DP_INIT_RSTN);
    for (i = 0; i < m->DpLanes; i++)
        v |= 1u << m->DpLaneSel[i];
    Pmaw(o, CMN_LANE_MUX_AND_EN, CMN_DP_LANE_EN_ALL, v);
    DplaneSelect(o, m);
    return 0;
}

void UdphySetHpd(const UDPHY_OPS *o, int Hpd)
{
    unsigned int v = Hpd == UDPHY_HPD_HIGH ? (DP_SINK_HPD_SEL | DP_SINK_HPD_CFG) :
                     Hpd == UDPHY_HPD_LOW ? DP_SINK_HPD_SEL : 0;

    Wr(o, UDPHY_VOGRF, VO0_GRF_CON0, ((DP_SINK_HPD_SEL | DP_SINK_HPD_CFG) << 16) | v);
}
