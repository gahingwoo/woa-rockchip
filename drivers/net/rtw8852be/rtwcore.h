/*
 * rtwcore.h - internal interface of the portable rtw8852be core (rtwmac.c,
 * rtwpci.c, rtwh2c.c, rtwcore.c) and the rtw89 enum values it uses.
 * rtw89 (drivers/net/wireless/realtek/rtw89) is Copyright(c) 2019-2022
 * Realtek Corporation, GPL-2.0 OR BSD-3-Clause.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#pragma once

#include "rtwhal.h"

/* enum rtw89_fwdl_status */
#define RTW89_FWDL_INITIAL_STATE        0
#define RTW89_FWDL_FWDL_ONGOING         1
#define RTW89_FWDL_CHECKSUM_FAIL        2
#define RTW89_FWDL_SECURITY_FAIL        3
#define RTW89_FWDL_CV_NOT_MATCH         4
#define RTW89_FWDL_WCPU_FWDL_RDY        6
#define RTW89_FWDL_WCPU_FW_INIT_RDY     7

/* enum rtw89_xtal_si_offset (mac.h); the bit masks are in rtw89_reg_ax.h */
#define XTAL_SI_XTAL_XMD_2              0x24
#define XTAL_SI_XTAL_XMD_4              0x26
#define XTAL_SI_WL_RFC_S0               0x80
#define XTAL_SI_WL_RFC_S1               0x81
#define XTAL_SI_ANAPAR_WL               0x90
#define XTAL_SI_SRAM_CTRL               0xA1

/* enum rtw89_hcifc_mode, rtw89_rpr_mode */
#define RTW89_HCIFC_POH                 0
#define RTW89_RPR_MODE_POH              0

/* enum rtw89_pcie_phy */
#define PCIE_PHY_GEN1                   0
#define PCIE_PHY_GEN2                   1

/* rtw8852b_pci_info */
#define MAC_AX_TX_BURST_2048B           7
#define MAC_AX_RX_BURST_128B            3
#define MAC_AX_WD_DMA_INTVL_256NS       1
#define MAC_AX_TAG_NUM_8                7
#define MAC_AX_LBC_TMR_2MS              8

/* H2C header (fw.h) */
#define H2C_HDR_CAT_MASK                GENMASK(1, 0)
#define H2C_HDR_CLASS_MASK              GENMASK(7, 2)
#define H2C_HDR_FUNC_MASK               GENMASK(15, 8)
#define H2C_HDR_DEL_TYPE_MASK           GENMASK(19, 16)
#define H2C_HDR_H2C_SEQ_MASK            GENMASK(31, 24)
#define H2C_HDR_TOTAL_LEN_MASK          GENMASK(13, 0)
#define H2C_HDR_REC_ACK                 BIT(14)
#define H2C_HDR_DONE_ACK                BIT(15)
#define FWCMD_TYPE_H2C                  0
#define H2C_CAT_MAC                     0x1
#define H2C_CL_MAC_FWDL                 0x3
#define H2C_FUNC_MAC_FWHDR_DL           0x0
#define H2C_CL_MAC_FW_OFLD              0x9
#define H2C_FUNC_OFLD_CFG               0x14
#define FWDL_WAIT_CNT                   400000  /* us */

/* struct rtw89_txwd_body dword 0 and 2 (txrx.h) */
#define RTW89_TXWD_BODY0_WD_INFO_EN     BIT(22)
#define RTW89_TXWD_BODY0_FW_DL          BIT(20)
#define RTW89_TXWD_BODY0_CHANNEL_DMA    GENMASK(19, 16)
#define RTW89_TXWD_BODY0_WD_PAGE        BIT(7)
#define RTW89_TXWD_BODY2_TXPKT_SIZE     GENMASK(13, 0)

/* struct rtw89_pci_tx_bd_32 / rx_bd_32 (pci.h) */
#define RTW89_PCI_TXBD_OPT_LS           BIT(14)
#define RTW89_PCI_TXBD_OPT_DMA_HI       GENMASK(13, 6)
#define RTW89_PCI_RXBD_OPT_DMA_HI       GENMASK(13, 6)
#define TXBD_HW_IDX_MASK                GENMASK(27, 16)

/* ---------------------------------------------------------- rtwh2c.c */

/*
 * Build one CH12 packet into Buf (at least RTW_TXWD_BODY_SIZE +
 * RTW_H2C_HDR_LEN + Len bytes): the TX WD body rtw89_core_fill_txdesc
 * writes for a firmware command, an optional H2C header with Ack
 * (H2C_HDR_REC_ACK, H2C_HDR_DONE_ACK; 0 for the download header) and the
 * payload. Returns the packet length.
 */
u32 rtw_h2c_build(u8 *buf, const u8 *payload, u32 len, int with_hdr, int fwdl, u8 cat, u8 cls, u8 func,
                  u8 seq, u32 ack);
void rtw_put_le32(u8 *p, u32 v);
void rtw_put_le16(u8 *p, u16 v);
u32 rtw_get_le32(const u8 *p);
u16 rtw_get_le16(const u8 *p);

/* ---------------------------------------------------------- rtwmac.c */

int rtw_mac_write_xtal_si(rtw_dev *d, u8 offset, u8 val, u8 mask);
int rtw_mac_read_xtal_si(rtw_dev *d, u8 offset, u8 *val);
int rtw_dump_physical_efuse(rtw_dev *d, u8 *map, u32 addr, u32 size);
int rtw_parse_efuse(rtw_dev *d, int *power_k_valid);
int rtw_mac_pwr_on(rtw_dev *d, int power_k_valid);
int rtw_mac_pwr_off(rtw_dev *d);
int rtw_mac_check_mac_en(rtw_dev *d, int cmac);
int rtw_mac_partial_init(rtw_dev *d);
int rtw_mac_init(rtw_dev *d);

/* ---------------------------------------------------------- rtwpci.c */

void rtw_pci_setup_ring_regs(rtw_dev *d);
void rtw_pci_init_rx_bds(rtw_dev *d);
int rtw_pci_mac_pre_init(rtw_dev *d);
void rtw_pci_mac_pre_deinit(rtw_dev *d);
int rtw_pci_mac_post_init(rtw_dev *d);
void rtw_pci_deinit(rtw_dev *d);
int rtw_pci_h2c_send(rtw_dev *d, const u8 *payload, u32 len, int with_hdr, int fwdl, u8 cat, u8 cls, u8 func,
                     u32 ack);
u32 rtw_pci_txbd_hw_idx(rtw_dev *d, u32 ch);

/* ------------------------------------------------- BB registers (W3) */

/* rtw89_phy_gen_ax.cr_base: BB registers sit 0x10000 above the MAC */
#define RTW_PHY_CR_BASE                 0x10000u
#define MASKDWORD                       0xFFFFFFFFu
#define RFREG_MASK                      0xFFFFFu
#define INV_RF_DATA                     0xFFFFFFFFu
#define BYPASS_CR_DATA                  0xBABECAFEu
#define RTW89_RF_ADDR_ADSEL_MASK        BIT(16)
#define RF_PATH_A                       0
#define RF_PATH_B                       1

RTW_INLINE u32 rtw_phy_rd32(rtw_dev *d, u32 a) { return rtw_rd32(d, a + RTW_PHY_CR_BASE); }
RTW_INLINE void rtw_phy_wr32(rtw_dev *d, u32 a, u32 v) { rtw_wr32(d, a + RTW_PHY_CR_BASE, v); }

RTW_INLINE u32 rtw_phy_rd32_mask(rtw_dev *d, u32 a, u32 mask)
{
    return FIELD_GET32(mask, rtw_phy_rd32(d, a));
}

/* rtw89_phy_write32_mask (rtw89_write32_mask: read, replace, write) */
RTW_INLINE void rtw_phy_wr32_mask(rtw_dev *d, u32 a, u32 mask, u32 v)
{
    if (mask == MASKDWORD) {
        rtw_phy_wr32(d, a, v);
    } else {
        rtw_mask32(d, a + RTW_PHY_CR_BASE, mask, v);
    }
}

RTW_INLINE void rtw_phy_set32(rtw_dev *d, u32 a, u32 bits) { rtw_set32(d, a + RTW_PHY_CR_BASE, bits); }
RTW_INLINE void rtw_phy_clr32(rtw_dev *d, u32 a, u32 bits) { rtw_clr32(d, a + RTW_PHY_CR_BASE, bits); }

/* rtwmac.c, for rtw89_chip_reset_bb_rf */
int rtw8852b_mac_enable_bb_rf(rtw_dev *d);
int rtw8852b_mac_disable_bb_rf(rtw_dev *d);

/* rtwrfk.c: struct rtw89_reg5_def and rtw89_rfk_parser */
#define RTW89_RFK_F_WRF                 0
#define RTW89_RFK_F_WM                  1
#define RTW89_RFK_F_WS                  2
#define RTW89_RFK_F_WC                  3
#define RTW89_RFK_F_DELAY               4

typedef struct rtw_reg5_def {
    u8 flag, path;
    u32 addr, mask, data;
} rtw_reg5_def;

void rtw_rfk_parser(rtw_dev *d, const rtw_reg5_def *defs, u32 n);
