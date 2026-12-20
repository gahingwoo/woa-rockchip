/** @file
 *
 *  The USBDP PHY's lane mapping for a USB-C port, from the plug orientation
 *  and the DisplayPort pin assignment.  Plain C, so test/ checks it on the
 *  host.  Copied from edk2-rk3588 (gahingwoo fork)
 *  Silicon/Rockchip/RK3588/Drivers/UsbDpPhyDxe/UsbDpTypecMap.h.
 *
 *  Mainline phy-rockchip-usbdp.c, rk_udphy_set_typec_default_mapping and
 *  rk_udphy_set_typec_state, and the table in UsbDpPhyDxe.c:
 *
 *    Type-C pin    B11-B10     A2-A3      A11-A10     B2-B3
 *    PHY pad       ln0(tx/rx)  ln1(tx)    ln2(tx/rx)  ln3(tx)
 *    C/E normal    dpln3       dpln2      dpln0       dpln1
 *    C/E flipped   dpln0       dpln1      dpln3       dpln2
 *    D normal      usbrx       usbtx      dpln0       dpln1
 *    D flipped     dpln0       dpln1      usbrx       usbtx
 *
 *  With nothing attached, or a USB device, the port uses the pin D mapping
 *  (USB3 on two pads, two pads muxed to DP but not driven), as mainline
 *  does: "default to USB3 + DP as 4 lane USB is not supported".
 *
 *  Copyright (c) 2026, Ga Hing Woo <gahing@gahingwoo.com>
 *
 *  SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 **/

#ifndef USBDP_TYPEC_MAP_H_
#define USBDP_TYPEC_MAP_H_

#ifndef UDP_INLINE
#ifdef _MSC_VER
#define UDP_INLINE  static __inline
#else
#define UDP_INLINE  static inline
#endif
#endif

typedef struct {
  unsigned int    LaneMuxDp[4];  // 1: PHY pad n is muxed to DP (PMA 0x288 bit n + 4)
  unsigned int    DpLaneSel[4];  // DP lane i goes out on PHY pad DpLaneSel[i]
  unsigned int    DpLanes;       // 2 (pin D, USB3 beside) or 4 (pins C, E)
  unsigned int    Usb;           // 1: USB3 on the two other pads
  unsigned int    AuxInvert;     // VO0 GRF DP_AUX_DIN_SEL and DP_AUX_DOUT_SEL
  unsigned int    Sbu1Dc;        // AUX bias: sbu1-dc-gpios level
  unsigned int    Sbu2Dc;        //           sbu2-dc-gpios level
  unsigned int    UsbRxPad;      // the pad USB3 receives on (0 normal, 2 flipped)
} UDP_TYPEC_MAP;

/* 0 on success, -1 for a lane count other than 2 or 4. */
UDP_INLINE int UdpTypecMap (int Flip, unsigned int DpLanes, UDP_TYPEC_MAP *M)
{
  unsigned int  i;

  if ((DpLanes != 2) && (DpLanes != 4)) {
    return -1;
  }

  if (Flip) {
    M->DpLaneSel[0] = 0;
    M->DpLaneSel[1] = 1;
    M->DpLaneSel[2] = 3;
    M->DpLaneSel[3] = 2;
    M->AuxInvert    = 1;
    M->Sbu1Dc       = 1;
    M->Sbu2Dc       = 0;
    M->UsbRxPad     = 2;
  } else {
    M->DpLaneSel[0] = 2;
    M->DpLaneSel[1] = 3;
    M->DpLaneSel[2] = 1;
    M->DpLaneSel[3] = 0;
    M->AuxInvert    = 0;
    M->Sbu1Dc       = 0;
    M->Sbu2Dc       = 1;
    M->UsbRxPad     = 0;
  }

  M->DpLanes = DpLanes;
  M->Usb     = (DpLanes == 2);
  for (i = 0; i < 4; i++) {
    M->LaneMuxDp[i] = 0;
  }

  for (i = 0; i < DpLanes; i++) {
    M->LaneMuxDp[M->DpLaneSel[i]] = 1;
  }

  return 0;
}

/* VO0_GRF_CON0 (DP0) bits 7:0: the 2-bit field of pad n holds the DP lane
 * it carries, for the lanes in use (rk_udphy_dp_lane_select). */
UDP_INLINE unsigned int UdpGrfLaneSel (const UDP_TYPEC_MAP *M)
{
  unsigned int  i;
  unsigned int  V = 0;

  for (i = 0; i < M->DpLanes; i++) {
    V |= i << (2 * M->DpLaneSel[i]);
  }

  return V;
}

/* PMA CMN_LANE_MUX_AND_EN (0x288): bits 7:4 the DP mux per pad, bits 3:0
 * the DP lane enables once DP is powered (rk_udphy_dp_lane_enable). */
UDP_INLINE unsigned int UdpPmaLaneMuxEn (const UDP_TYPEC_MAP *M, int DpOn)
{
  unsigned int  i;
  unsigned int  V = 0;

  for (i = 0; i < 4; i++) {
    V |= M->LaneMuxDp[i] << (i + 4);
  }

  if (DpOn) {
    for (i = 0; i < M->DpLanes; i++) {
      V |= 1u << M->DpLaneSel[i];
    }
  }

  return V;
}

#endif // USBDP_TYPEC_MAP_H_
