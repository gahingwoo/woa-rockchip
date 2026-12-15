/*
 * rtw89_regs.h - the RTL8852B (802.11ax "AX" generation) registers the probe
 * reads, with the names Linux rtw89 uses (drivers/net/wireless/realtek/rtw89/
 * reg.h, mac.h, core.h, pci.c). rtw89 is Copyright(c) 2019-2022 Realtek
 * Corporation, GPL-2.0 OR BSD-3-Clause.
 *
 * All of these are readable before the MAC is powered on: rtw89 reads
 * R_AX_SYS_CFG1 and the XTAL SI chip cut in rtw89_chip_info_setup(), right
 * after mapping BAR 2 and before rtw89_mac_pwr_on().
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#pragma once

/* PCI */
#define RTW_PCI_VENDOR_REALTEK          0x10EC
#define RTW_PCI_DEVICE_8852BE           0xB852
#define RTW_PCI_MMIO_BAR                2           /* rtw89_pci_setup_mapping: bar_id = 2 */
#define RTW_DMA_ADDRESS_BITS            36          /* dma_set_mask_and_coherent(36), else 32 */

/* MAC registers (BAR 2) */
#define R_AX_SYS_ISO_CTRL               0x0000
#define R_AX_SYS_PW_CTRL                0x0004
#define R_AX_PLATFORM_ENABLE            0x0088
#define R_AX_SYS_CFG1                   0x00F0
#define   B_AX_CHIP_VER_SHIFT           12          /* B_AX_CHIP_VER_MASK GENMASK(15, 12) */
#define   B_AX_CHIP_VER_MASK            0xF000u
#define R_AX_SYS_STATUS1                0x00F4
#define   B_AX_PAD_HCI_SEL_V2_SHIFT     3           /* GENMASK(5, 3) */
#define   B_AX_PAD_HCI_SEL_V2_MASK      0x0038u     /* 2: PCIE_UART, 3: PCIE_USB */
#define R_AX_WCPU_FW_CTRL               0x01E0
#define   B_AX_WCPU_FWDL_STS_SHIFT      5           /* GENMASK(7, 5) */
#define   B_AX_WCPU_FWDL_STS_MASK       0x00E0u
#define R_AX_BOOT_REASON                0x01E6      /* 16-bit, bits 2:0 */
#define R_AX_WLAN_XTAL_SI_CTRL          0x0270
#define   B_AX_WL_XTAL_SI_CMD_POLL      0x80000000u
#define   B_AX_WL_XTAL_SI_MODE_SHIFT    24          /* GENMASK(25, 24) */
#define   XTAL_SI_NORMAL_READ           0x01
#define   B_AX_WL_XTAL_SI_DATA_SHIFT    8           /* GENMASK(15, 8) */
#define   B_AX_WL_XTAL_SI_ADDR_MASK     0x000000FFu
#define R_AX_HCI_FUNC_EN                0x8380

/* XTAL SI (indirect) offsets */
#define XTAL_SI_CV                      0x41
#define   XTAL_SI_ACV_MASK              0x0F

/* rtw89 reads this from a dead or unpowered register window */
#define RTW89_R32_DEAD                  0xDEADBEEFu

/* enum rtw89_core_chip_cut */
#define CHIP_CAV                        0
#define CHIP_CBV                        1
#define CHIP_CCV                        2
#define CHIP_CDV                        3

/*
 * Buffer descriptor sizes for the DMA rings (pci.h): struct rtw89_pci_tx_bd_32
 * and struct rtw89_pci_rx_bd_32 are both 8 bytes. rtw89 uses 256 TX BDs per
 * channel (RTW89_PCI_TXBD_NUM_MAX) and 256 RX BDs (RTW89_PCI_RXBD_NUM_MAX).
 */
#define RTW_BD_SIZE                     8
#define RTW_TXBD_NUM                    256
#define RTW_RXBD_NUM                    256
