/*
 * rtwpci.c - the RTL8852BE PCIe host interface: ring registers, the HCI
 * setup around the firmware download (mac_pre_init / mac_post_init), MDIO
 * and DBI access, and the CH12 firmware command queue.
 *
 * Ported from Linux rtw89 pci.c (rtw89_pci_ops_mac_pre_init_ax,
 * rtw89_pci_ops_mac_post_init_ax, rtw89_pci_reset_trx_rings,
 * rtw89_pci_fwcmd_submit, ...) with rtw8852b_pci_info's settings.
 * rtw89 is Copyright(c) 2019-2022 Realtek Corporation,
 * GPL-2.0 OR BSD-3-Clause.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "rtwcore.h"
#include "rtw89_reg_ax.h"

/* ------------------------------------------------------------- rings */

typedef struct rtw_ch_regs { u32 num, idx, bdram, desa; } rtw_ch_regs;

/* rtw89_pci_ch_dma_addr_set (AX, not _v1) */
static const rtw_ch_regs tx_regs[RTW89_TXCH_NUM] = {
    { R_AX_ACH0_TXBD_NUM, R_AX_ACH0_TXBD_IDX, R_AX_ACH0_BDRAM_CTRL, R_AX_ACH0_TXBD_DESA_L },
    { R_AX_ACH1_TXBD_NUM, R_AX_ACH1_TXBD_IDX, R_AX_ACH1_BDRAM_CTRL, R_AX_ACH1_TXBD_DESA_L },
    { R_AX_ACH2_TXBD_NUM, R_AX_ACH2_TXBD_IDX, R_AX_ACH2_BDRAM_CTRL, R_AX_ACH2_TXBD_DESA_L },
    { R_AX_ACH3_TXBD_NUM, R_AX_ACH3_TXBD_IDX, R_AX_ACH3_BDRAM_CTRL, R_AX_ACH3_TXBD_DESA_L },
    { 0, 0, 0, 0 }, { 0, 0, 0, 0 }, { 0, 0, 0, 0 }, { 0, 0, 0, 0 },   /* ACH4..7: masked */
    { R_AX_CH8_TXBD_NUM, R_AX_CH8_TXBD_IDX, R_AX_CH8_BDRAM_CTRL, R_AX_CH8_TXBD_DESA_L },
    { R_AX_CH9_TXBD_NUM, R_AX_CH9_TXBD_IDX, R_AX_CH9_BDRAM_CTRL, R_AX_CH9_TXBD_DESA_L },
    { 0, 0, 0, 0 }, { 0, 0, 0, 0 },                                   /* CH10, CH11: masked */
    { R_AX_CH12_TXBD_NUM, R_AX_CH12_TXBD_IDX, R_AX_CH12_BDRAM_CTRL, R_AX_CH12_TXBD_DESA_L },
};

static const rtw_ch_regs rx_regs[RTW89_RXCH_NUM] = {
    { R_AX_RXQ_RXBD_NUM, R_AX_RXQ_RXBD_IDX, 0, R_AX_RXQ_RXBD_DESA_L },
    { R_AX_RPQ_RXBD_NUM, R_AX_RPQ_RXBD_IDX, 0, R_AX_RPQ_RXBD_DESA_L },
};

/* rtw89_bd_ram_table_single: start index, max, min */
static const u8 bd_ram[RTW89_TXCH_NUM][3] = {
    { 0, 5, 2 }, { 5, 5, 2 }, { 10, 5, 2 }, { 15, 5, 2 },
    { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 },
    { 20, 4, 1 }, { 24, 4, 1 }, { 0, 0, 0 }, { 0, 0, 0 }, { 28, 4, 1 },
};

void
rtw_pci_setup_ring_regs(rtw_dev *d)
{
    u32 i;

    for (i = 0; i < RTW89_TXCH_NUM; i++) {
        d->tx[i].reg_num = tx_regs[i].num;
        d->tx[i].reg_idx = tx_regs[i].idx;
        d->tx[i].reg_bdram = tx_regs[i].bdram;
        d->tx[i].reg_desa = tx_regs[i].desa;
    }
    for (i = 0; i < RTW89_RXCH_NUM; i++) {
        d->rx[i].reg_num = rx_regs[i].num;
        d->rx[i].reg_idx = rx_regs[i].idx;
        d->rx[i].reg_desa = rx_regs[i].desa;
    }
}

/* rtw89_pci_init_rx_bd: every RX BD points at its buffer before RX DMA runs */
void
rtw_pci_init_rx_bds(rtw_dev *d)
{
    u32 ch, i;

    for (ch = 0; ch < RTW89_RXCH_NUM; ch++) {
        rtw_ring *r = &d->rx[ch];

        for (i = 0; i < r->len; i++) {
            u8 *bd = r->va + i * RTW_BD_SIZE;
            u64 dma = r->rx_dma[i];

            rtw_put_le16(bd + 0, r->rx_buf_size);
            rtw_put_le16(bd + 2, (u16)FIELD_PREP32(RTW89_PCI_RXBD_OPT_DMA_HI, (u32)(dma >> 32)));
            rtw_put_le32(bd + 4, (u32)dma);
            /* the chip writes rtw89_pci_rxbd_info here; start from zero */
            rtw_put_le32(r->rx_va[i], 0);
        }
    }
}

/* rtw89_pci_reset_trx_rings (group_bd_addr false, rx_ring_eq_is_full false) */
static void
rtw_pci_reset_trx_rings(rtw_dev *d)
{
    u32 i;

    for (i = 0; i < RTW89_TXCH_NUM; i++) {
        rtw_ring *r = &d->tx[i];

        if (!(RTW_TXCH_USED_MASK & BIT(i))) {
            continue;
        }
        r->wp = 0;
        r->rp = 0;
        rtw_wr16(d, r->reg_num, r->len);
        rtw_wr32(d, r->reg_bdram, FIELD_PREP32(BDRAM_SIDX_MASK, bd_ram[i][0]) |
                                  FIELD_PREP32(BDRAM_MAX_MASK, bd_ram[i][1]) |
                                  FIELD_PREP32(BDRAM_MIN_MASK, bd_ram[i][2]));
        rtw_wr32(d, r->reg_desa, (u32)r->dma);
        rtw_wr32(d, r->reg_desa + 4, (u32)(r->dma >> 32));
    }
    for (i = 0; i < RTW89_RXCH_NUM; i++) {
        rtw_ring *r = &d->rx[i];

        r->wp = 0;
        r->rp = 0;
        rtw_wr16(d, r->reg_num, r->len);
        rtw_wr32(d, r->reg_desa, (u32)r->dma);
        rtw_wr32(d, r->reg_desa + 4, (u32)(r->dma >> 32));
    }
}

/* ---------------------------------------------------- MDIO, DBI, config */

static int
rtw_pci_check_mdio(rtw_dev *d, u8 addr, u8 speed, u16 rw_bit)
{
    u16 v;
    int ret;

    rtw_wr8(d, R_AX_MDIO_CFG, (u8)(addr & 0x1F));
    v = rtw_rd16(d, R_AX_MDIO_CFG);
    if (speed == PCIE_PHY_GEN1) {
        v = (u16)rtw_replace32(v, addr < 0x20 ? MDIO_PG0_G1 : MDIO_PG1_G1, B_AX_MDIO_PHY_ADDR_MASK);
    } else {
        v = (u16)rtw_replace32(v, addr < 0x20 ? MDIO_PG0_G2 : MDIO_PG1_G2, B_AX_MDIO_PHY_ADDR_MASK);
    }
    rtw_wr16(d, R_AX_MDIO_CFG, v);
    rtw_set16(d, R_AX_MDIO_CFG, rw_bit);
    RTW_POLL(ret, d, v, rtw_rd16(d, R_AX_MDIO_CFG), !(v & rw_bit), 10, 2000);
    return ret;
}

static int
rtw_read16_mdio(rtw_dev *d, u8 addr, u8 speed, u16 *val)
{
    int ret = rtw_pci_check_mdio(d, addr, speed, B_AX_MDIO_RFLAG);

    if (ret) {
        rtw_err(d, "MDIO R16 0x%x fail", addr);
        return ret;
    }
    *val = rtw_rd16(d, R_AX_MDIO_RDATA);
    return RTW_OK;
}

static int
rtw_write16_mdio(rtw_dev *d, u8 addr, u16 data, u8 speed)
{
    int ret;

    rtw_wr16(d, R_AX_MDIO_WDATA, data);
    ret = rtw_pci_check_mdio(d, addr, speed, B_AX_MDIO_WFLAG);
    if (ret) {
        rtw_err(d, "MDIO W16 0x%x = 0x%x fail", addr, data);
    }
    return ret;
}

static int
rtw_write16_mdio_mask(rtw_dev *d, u8 addr, u16 mask, u16 data, u8 speed)
{
    u16 v;
    int ret = rtw_read16_mdio(d, addr, speed, &v);

    if (ret) {
        return ret;
    }
    v = (u16)rtw_replace32(v, data, mask);
    return rtw_write16_mdio(d, addr, v, speed);
}

static int
rtw_dbi_write8(rtw_dev *d, u16 addr, u8 data)
{
    u16 lsb = (u16)(addr & B_AX_DBI_2LSB), wa;
    u8 flag;
    int ret;

    wa = (u16)(addr & B_AX_DBI_ADDR_MSK);
    wa |= (u16)FIELD_PREP32(B_AX_DBI_WREN_MSK, BIT(lsb));
    rtw_wr8(d, R_AX_DBI_WDATA + lsb, data);
    rtw_wr16(d, R_AX_DBI_FLAG, wa);
    rtw_wr8(d, R_AX_DBI_FLAG + 2, (u8)(B_AX_DBI_WFLAG >> 16));
    RTW_POLL(ret, d, flag, rtw_rd8(d, R_AX_DBI_FLAG + 2), !flag, 10, 10 * RTW89_PCI_WR_RETRY_CNT);
    if (ret) {
        rtw_err(d, "DBI write 0x%x failed", addr);
    }
    return ret;
}

static int
rtw_dbi_read8(rtw_dev *d, u16 addr, u8 *value)
{
    u8 flag;
    int ret;

    rtw_wr16(d, R_AX_DBI_FLAG, (u16)(addr & B_AX_DBI_ADDR_MSK));
    rtw_wr8(d, R_AX_DBI_FLAG + 2, (u8)(B_AX_DBI_RFLAG >> 16));
    RTW_POLL(ret, d, flag, rtw_rd8(d, R_AX_DBI_FLAG + 2), !flag, 10, 10 * RTW89_PCI_WR_RETRY_CNT);
    if (ret) {
        rtw_err(d, "DBI read 0x%x failed", addr);
        return ret;
    }
    *value = rtw_rd8(d, R_AX_DBI_RDATA + (addr & 3));
    return RTW_OK;
}

/* rtw89_pci_read/write_config_byte: config space first, DBI as fallback */
static int
rtw_pci_read_config_byte(rtw_dev *d, u16 addr, u8 *value)
{
    if (d->ops->cfg_rd8 != 0 && d->ops->cfg_rd8(d->ctx, addr, value) == 0) {
        return RTW_OK;
    }
    return rtw_dbi_read8(d, addr, value);
}

static int
rtw_pci_write_config_byte(rtw_dev *d, u16 addr, u8 data)
{
    if (d->ops->cfg_wr8 != 0 && d->ops->cfg_wr8(d->ctx, addr, data) == 0) {
        return RTW_OK;
    }
    return rtw_dbi_write8(d, addr, data);
}

/* rtw89_pci_auto_refclk_cal(autook_en false): clear CALIB_EN, nothing else */
static int
rtw_pci_auto_refclk_cal(rtw_dev *d)
{
    u8 v8 = 0, bdr_ori = 0, phy_rate;
    u16 v16 = 0;
    int ret, l1_flag = 0, r2;

    ret = rtw_pci_read_config_byte(d, RTW89_PCIE_PHY_RATE, &v8);
    if (ret) {
        rtw_err(d, "pci config read 0x%x", RTW89_PCIE_PHY_RATE);
        return ret;
    }
    if (FIELD_GET32(RTW89_PCIE_PHY_RATE_MASK, v8) == 1) {
        phy_rate = PCIE_PHY_GEN1;
    } else if (FIELD_GET32(RTW89_PCIE_PHY_RATE_MASK, v8) == 2) {
        phy_rate = PCIE_PHY_GEN2;
    } else {
        rtw_err(d, "PCIe PHY rate 0x%x not supported", v8);
        return RTW_ENOTSUP;
    }

    ret = rtw_pci_read_config_byte(d, RTW89_PCIE_L1_CTRL, &bdr_ori);
    if (ret) {
        return ret;
    }
    if (bdr_ori & RTW89_PCIE_BIT_L1) {
        ret = rtw_pci_write_config_byte(d, RTW89_PCIE_L1_CTRL, (u8)(bdr_ori & ~RTW89_PCIE_BIT_L1));
        if (ret) {
            return ret;
        }
        l1_flag = 1;
    }

    ret = rtw_read16_mdio(d, RAC_CTRL_PPR_V1, phy_rate, &v16);
    if (!ret && (v16 & B_AX_CALIB_EN)) {
        ret = rtw_write16_mdio(d, RAC_CTRL_PPR_V1, (u16)(v16 & ~B_AX_CALIB_EN), phy_rate);
    }

    if (l1_flag) {
        r2 = rtw_pci_write_config_byte(d, RTW89_PCIE_L1_CTRL, bdr_ori);
        if (r2) {
            return r2;
        }
    }
    return ret;
}

/* ------------------------------------------------------- DMA control */

static void
rtw_pci_ctrl_dma_all(rtw_dev *d, int enable)
{
    /* rtw89_pci_ctrl_dma_io, then _trx */
    if (enable) {
        rtw_clr32(d, R_AX_PCIE_DMA_STOP1, B_AX_STOP_PCIEIO);
        rtw_set32(d, R_AX_PCIE_INIT_CFG1, B_AX_RXHCI_EN | B_AX_TXHCI_EN);
    } else {
        rtw_set32(d, R_AX_PCIE_DMA_STOP1, B_AX_STOP_PCIEIO);
        rtw_clr32(d, R_AX_PCIE_INIT_CFG1, B_AX_RXHCI_EN | B_AX_TXHCI_EN);
    }
}

static void
rtw_pci_clr_idx_all(rtw_dev *d)
{
    rtw_set32(d, R_AX_TXBD_RWPTR_CLR1,
              B_AX_CLR_ACH0_IDX | B_AX_CLR_ACH1_IDX | B_AX_CLR_ACH2_IDX | B_AX_CLR_ACH3_IDX | B_AX_CLR_CH8_IDX |
              B_AX_CLR_CH9_IDX | B_AX_CLR_CH12_IDX);
    rtw_set32(d, R_AX_RXBD_RWPTR_CLR, B_AX_CLR_RXQ_IDX | B_AX_CLR_RPQ_IDX);
}

static int
rtw_pci_poll_dma_all_idle(rtw_dev *d)
{
    u32 v;
    int ret;

    RTW_POLL(ret, d, v, rtw_rd32(d, R_AX_PCIE_DMA_BUSY1), (v & DMA_BUSY1_CHECK_V1) == 0, 10, 100);
    if (ret) {
        rtw_err(d, "txdma ch busy (0x%08x)", v);
        return ret;
    }
    RTW_POLL(ret, d, v, rtw_rd32(d, R_AX_PCIE_DMA_BUSY1), (v & (B_AX_RXQ_BUSY | B_AX_RPQ_BUSY)) == 0, 10, 100);
    if (ret) {
        rtw_err(d, "rxdma ch busy (0x%08x)", v);
    }
    return ret;
}

/* rtw89_pci_mode_op with rtw8852b_pci_info */
static void
rtw_pci_mode_op(rtw_dev *d)
{
    /* BD truncation mode: nothing to write for RTL8852B */
    rtw_clr32(d, R_AX_PCIE_INIT_CFG1, B_AX_RXBD_MODE);                     /* MAC_AX_RXBD_PKT */
    rtw_mask32(d, R_AX_PCIE_INIT_CFG1, B_AX_PCIE_MAX_TXDMA_MASK, MAC_AX_TX_BURST_2048B);
    rtw_mask32(d, R_AX_PCIE_INIT_CFG1, B_AX_PCIE_MAX_RXDMA_MASK, MAC_AX_RX_BURST_128B);
    rtw_wr32(d, R_AX_PCIE_INIT_CFG1, rtw_rd32(d, R_AX_PCIE_INIT_CFG1) | B_AX_LATENCY_CONTROL); /* TAG_MULTI */
    rtw_mask32(d, R_AX_PCIE_EXP_CTRL, B_AX_MAX_TAG_NUM, MAC_AX_TAG_NUM_8);
    rtw_mask32(d, R_AX_PCIE_INIT_CFG2, B_AX_WD_ITVL_IDLE, MAC_AX_WD_DMA_INTVL_256NS);
    rtw_mask32(d, R_AX_PCIE_INIT_CFG2, B_AX_WD_ITVL_ACT, MAC_AX_WD_DMA_INTVL_256NS);
    rtw_set32(d, R_AX_TX_ADDRESS_INFO_MODE_SETTING, B_AX_HOST_ADDR_INFO_8B_SEL);   /* MAC_AX_BD_TRUNC */
    rtw_clr32(d, R_AX_PKTIN_SETTING, B_AX_WD_ADDR_INFO_LENGTH);
}

/* rtw89_pci_ops_mac_pre_init_ax */
int
rtw_pci_mac_pre_init(rtw_dev *d)
{
    u32 v;
    int ret;

    /* l1off_pwroff, aphy_pwrcut, hci_ldo (RTL885xB) */
    rtw_clr32(d, R_AX_PCIE_PS_CTRL, B_AX_L1OFF_PWR_OFF_EN);
    rtw_clr32(d, R_AX_SYS_PW_CTRL, B_AX_PSUS_OFF_CAPC_EN);
    rtw_set32(d, R_AX_SYS_SDIO_CTRL, B_AX_PCIE_DIS_L2_CTRL_LDO_HCI);
    rtw_clr32(d, R_AX_SYS_SDIO_CTRL, B_AX_PCIE_DIS_WLSUS_AFT_PDN);

    /* dphy_delay: its return value is ignored by rtw89 too */
    (void)rtw_write16_mdio_mask(d, RAC_REG_REV2, BAC_CMU_EN_DLY_MASK, PCIE_DPHY_DLY_25US, PCIE_PHY_GEN1);

    ret = rtw_write16_mdio_mask(d, RAC_REG_FLD_0, BAC_AUTOK_N_MASK, PCIE_AUTOK_4, PCIE_PHY_GEN1);
    if (ret) {
        rtw_err(d, "pcie autok_x fail");
        return ret;
    }
    ret = rtw_pci_auto_refclk_cal(d);
    if (ret) {
        rtw_err(d, "pcie autok fail");
        return ret;
    }

    rtw_set32(d, R_AX_HCI_OPT_CTRL, BIT_WAKE_CTRL);         /* power_wake_ax(true) */
    rtw_clr32(d, R_AX_PCIE_EXP_CTRL, B_AX_SIC_EN_FORCE_CLKREQ);  /* set_sic */

    /* set_lbc: lbc_en, MAC_AX_LBC_TMR_2MS */
    v = rtw_rd32(d, R_AX_LBC_WATCHDOG);
    v = rtw_replace32(v, MAC_AX_LBC_TMR_2MS, B_AX_LBC_TIMER);
    v |= B_AX_LBC_FLAG | B_AX_LBC_EN;
    rtw_wr32(d, R_AX_LBC_WATCHDOG, v);
    rtw_set32(d, R_AX_LBC_WATCHDOG, v);

    /* set_dbg, set_keep_reg */
    rtw_set32(d, R_AX_PCIE_DBG_CTRL, B_AX_ASFF_FULL_NO_STK | B_AX_EN_STUCK_DBG);
    rtw_mask32(d, R_AX_PCIE_EXP_CTRL, B_AX_EN_STUCK_DBG | B_AX_ASFF_FULL_NO_STK, B_AX_EN_STUCK_DBG);
    rtw_set32(d, R_AX_PCIE_INIT_CFG1, B_AX_PCIE_TXRST_KEEP_REG | B_AX_PCIE_RXRST_KEEP_REG);

    rtw_set32(d, R_AX_PCIE_DMA_STOP1, B_AX_STOP_WPDMA);

    /* stop DMA activities */
    rtw_pci_ctrl_dma_all(d, 0);
    ret = rtw_pci_poll_dma_all_idle(d);
    if (ret) {
        rtw_err(d, "poll pcie dma all idle");
        return ret;
    }
    rtw_pci_clr_idx_all(d);
    rtw_pci_mode_op(d);

    /* fill TRX BD indexes (rtw89_pci_ops_reset) */
    rtw_pci_reset_trx_rings(d);

    /* rtw89_pci_rst_bdram_ax */
    rtw_set32(d, R_AX_PCIE_INIT_CFG1, B_AX_RST_BDRAM);
    RTW_POLL(ret, d, v, rtw_rd32(d, R_AX_PCIE_INIT_CFG1), !(v & B_AX_RST_BDRAM), 1, RTW89_PCI_POLL_BDRAM_RST_CNT);
    if (ret) {
        rtw_err(d, "reset bdram busy");
        return ret;
    }

    /* every channel off except the firmware command channel */
    rtw_set32(d, R_AX_PCIE_DMA_STOP1, B_AX_TX_STOP1_MASK_V1);
    rtw_clr32(d, R_AX_PCIE_DMA_STOP1, B_AX_STOP_CH12);

    rtw_pci_ctrl_dma_all(d, 1);
    return RTW_OK;
}

/* rtw89_pci_ops_mac_pre_deinit_ax */
void
rtw_pci_mac_pre_deinit(rtw_dev *d)
{
    rtw_clr32(d, R_AX_HCI_OPT_CTRL, BIT_WAKE_CTRL);
}

/*
 * rtw89_pci_ops_mac_post_init_ax. LTR stays as the firmware left it:
 * rtw89 enables it only when the root port has LTR enabled (DEVCTL2),
 * which the TaishanPi 4M's Windows does not report; see DESIGN.md.
 */
int
rtw_pci_mac_post_init(rtw_dev *d)
{
    rtw_set32(d, R_AX_TX_ADDRESS_INFO_MODE_SETTING, B_AX_HOST_ADDR_INFO_8B_SEL);
    rtw_clr32(d, R_AX_PKTIN_SETTING, B_AX_WD_ADDR_INFO_LENGTH);
    rtw_clr32(d, R_AX_PCIE_DMA_STOP1, B_AX_TX_STOP1_MASK_V1);       /* every TX channel */
    rtw_clr32(d, R_AX_PCIE_DMA_STOP1, B_AX_STOP_WPDMA | B_AX_STOP_PCIEIO);
    return RTW_OK;
}

/* rtw89_pci_ops_deinit: stop DMA, clear the indexes (before power off) */
void
rtw_pci_deinit(rtw_dev *d)
{
    rtw_clr32(d, R_AX_HCI_OPT_CTRL, BIT_WAKE_CTRL);
    rtw_pci_ctrl_dma_all(d, 0);
    rtw_pci_clr_idx_all(d);
}

/* --------------------------------------------------- CH12 (H2C) queue */

u32
rtw_pci_txbd_hw_idx(rtw_dev *d, u32 ch)
{
    return FIELD_GET32(TXBD_HW_IDX_MASK, rtw_rd32(d, d->tx[ch].reg_idx));
}

/*
 * BDs the hardware has not read yet. The H2C slots are reused in ring
 * order, RTW_H2C_SLOTS of them for RTW_TXBD_NUM BDs, so a slot is free
 * once fewer than RTW_H2C_SLOTS BDs are outstanding.
 */
static u32
rtw_pci_h2c_outstanding(rtw_dev *d)
{
    rtw_ring *r = &d->tx[RTW89_TXCH_CH12];
    u32 hw = rtw_pci_txbd_hw_idx(d, RTW89_TXCH_CH12);

    if (hw >= r->len) {
        return 0xFFFF;  /* dead register window */
    }
    r->rp = (u16)hw;
    return r->wp >= hw ? (u32)r->wp - hw : (u32)r->len - (hw - r->wp);
}

/* rtw89_h2c_tx + rtw89_pci_fwcmd_submit + rtw89_pci_ops_tx_kick_off */
int
rtw_pci_h2c_send(rtw_dev *d, const u8 *payload, u32 len, int with_hdr, int fwdl, u8 cat, u8 cls, u8 func,
                 u32 ack)
{
    rtw_ring *r = &d->tx[RTW89_TXCH_CH12];
    u32 n, slot, total;
    u8 *buf, *bd;
    u64 dma;
    int ret;

    if (r->len == 0 || d->h2c_va == 0 || !d->powered) {
        return RTW_EINVAL;
    }
    if (len + RTW_TXWD_BODY_SIZE + RTW_H2C_HDR_LEN > RTW_H2C_SLOT_SIZE) {
        return RTW_EINVAL;
    }
    /* rtw89 fails at once when CH12 has no BD; with fewer slots than BDs, wait (100 ms) */
    RTW_POLL(ret, d, n, rtw_pci_h2c_outstanding(d), n < RTW_H2C_SLOTS - 1, 10, 100000);
    if (ret) {
        rtw_err(d, "no tx fwcmd resource (wp %u, hw %u)", r->wp, r->rp);
        return RTW_ENOSPC;
    }

    slot = r->wp % RTW_H2C_SLOTS;
    buf = d->h2c_va + slot * RTW_H2C_SLOT_SIZE;
    dma = d->h2c_dma + (u64)slot * RTW_H2C_SLOT_SIZE;
    total = rtw_h2c_build(buf, payload, len, with_hdr, fwdl, cat, cls, func, d->h2c_seq, ack);

    bd = r->va + (u32)r->wp * RTW_BD_SIZE;
    rtw_put_le16(bd + 0, (u16)total);
    rtw_put_le16(bd + 2, (u16)(RTW89_PCI_TXBD_OPT_LS | FIELD_PREP32(RTW89_PCI_TXBD_OPT_DMA_HI, (u32)(dma >> 32))));
    rtw_put_le32(bd + 4, (u32)dma);

    r->wp = (u16)((r->wp + 1u) % r->len);
    rtw_wmb(d);
    rtw_wr16(d, r->reg_idx, r->wp);
    d->h2c_sent++;
    return RTW_OK;
}

/* ------------------------------------------------- interrupts, RX (W2) */

/* rtw89_pci_config_intr_mask, not under recovery */
#define RTW_HALT_INTRS  B_AX_HALT_C2H_INT_EN
#define RTW_INTRS0      (B_AX_TXDMA_STUCK_INT_EN | B_AX_RXDMA_INT_EN | B_AX_RXP1DMA_INT_EN | B_AX_RPQDMA_INT_EN | \
                         B_AX_RXDMA_STUCK_INT_EN | B_AX_RDU_INT_EN | B_AX_RPQBD_FULL_INT_EN | B_AX_HS0ISR_IND_INT_EN)
#define RTW_INTRS1      B_AX_HC10ISR_IND_INT_EN

void
rtw_pci_enable_intr(rtw_dev *d)
{
    rtw_wr32(d, R_AX_HIMR0, RTW_HALT_INTRS);
    rtw_wr32(d, R_AX_PCIE_HIMR00, RTW_INTRS0);
    rtw_wr32(d, R_AX_PCIE_HIMR10, RTW_INTRS1);
}

void
rtw_pci_disable_intr(rtw_dev *d)
{
    rtw_wr32(d, R_AX_HIMR0, 0);
    rtw_wr32(d, R_AX_PCIE_HIMR00, 0);
    rtw_wr32(d, R_AX_PCIE_HIMR10, 0);
}

/*
 * rtw89_pci_interrupt_handler: mask everything so a level INTx line drops
 * until the DPC has run. Unlike rtw89 (MSI or an exclusive line) it first
 * checks that one of its sources is pending, so a shared line is passed on.
 */
int
rtw_pci_isr(rtw_dev *d)
{
    u32 h0, i0, i1;

    if (!d->powered) {
        d->irq.isr_not_ours++;
        return 0;
    }
    i0 = rtw_rd32(d, R_AX_PCIE_HISR00);
    if (i0 == 0xFFFFFFFFu) {
        d->irq.isr_not_ours++;      /* surprise removal: nothing to service */
        return 0;
    }
    h0 = rtw_rd32(d, R_AX_HISR0) & RTW_HALT_INTRS;
    i1 = rtw_rd32(d, R_AX_PCIE_HISR10) & RTW_INTRS1;
    i0 &= RTW_INTRS0;
    if (!(h0 | i0 | i1)) {
        d->irq.isr_not_ours++;
        return 0;
    }
    rtw_pci_disable_intr(d);
    d->isr_pending[0] = h0;
    d->isr_pending[1] = i0;
    d->isr_pending[2] = i1;
    d->irq.isr_ours++;
    return 1;
}

/* rtw89_pci_rxbd_recalc: BDs the chip has filled since the host index */
static u32
rtw_pci_rxbd_recalc(rtw_dev *d, rtw_ring *r)
{
    u32 hw = FIELD_GET32(TXBD_HW_IDX_MASK, rtw_rd32(d, r->reg_idx));

    if (hw >= r->len) {
        return 0;   /* dead window or a corrupt index: touch nothing */
    }
    r->rp = (u16)hw;
    return hw >= r->wp ? hw - r->wp : (u32)r->len - (r->wp - hw);
}

/* rtw89_pci_poll_rxq_dma / poll_rpq_dma without the skb handling */
static u32
rtw_pci_poll_ring(rtw_dev *d, u32 ch, rtw_rx_fn fn, void *ctx, u32 budget)
{
    rtw_ring *r = &d->rx[ch];
    u32 cnt = rtw_pci_rxbd_recalc(d, r), n;

    if (cnt > budget) {
        cnt = budget;
    }
    for (n = 0; n < cnt; n++) {
        if (fn != 0) {
            fn(ctx, ch, r->rx_va[r->wp], r->rx_buf_size);
        }
        rtw_put_le32(r->rx_va[r->wp], 0);   /* stale info must not parse as a packet */
        r->wp = (u16)((r->wp + 1u) % r->len);
    }
    if (cnt) {
        rtw_wmb(d);
        rtw_wr16(d, r->reg_idx, r->wp);
    }
    return cnt;
}

/* rtw89_pci_interrupt_threadfn + rtw89_pci_napi_poll */
u32
rtw_pci_service(rtw_dev *d, rtw_rx_fn fn, void *ctx, u32 budget)
{
    u32 h0, i0, i1, done;

    d->irq.dpc++;
    if (!d->powered) {
        return 0;
    }
    /* rtw89_pci_recognize_intrs: read and clear what is enabled */
    h0 = rtw_rd32(d, R_AX_HISR0) & RTW_HALT_INTRS;
    i0 = rtw_rd32(d, R_AX_PCIE_HISR00) & RTW_INTRS0;
    i1 = rtw_rd32(d, R_AX_PCIE_HISR10) & RTW_INTRS1;
    rtw_wr32(d, R_AX_HISR0, h0);
    rtw_wr32(d, R_AX_PCIE_HISR00, i0);
    rtw_wr32(d, R_AX_PCIE_HISR10, i1);
    d->irq.last_hisr0 = h0 | d->isr_pending[0];
    d->irq.last_isr0 = i0 | d->isr_pending[1];
    d->irq.last_isr10 = i1 | d->isr_pending[2];

    if (i0 & B_AX_RDU_INT) {
        d->irq.rdu++;
    }
    if (i0 & B_AX_TXDMA_STUCK_INT_EN) {
        d->irq.txdma_stuck++;
    }
    if (i0 & B_AX_RXDMA_STUCK_INT_EN) {
        d->irq.rxdma_stuck++;
    }
    if (h0 & B_AX_HALT_C2H_INT_EN) {
        d->irq.halt_c2h++;  /* firmware error report (SER): counted, not recovered */
    }

    rtw_wr32(d, R_AX_PCIE_HISR00, B_AX_RPQDMA_INT | B_AX_RPQBD_FULL_INT);
    done = rtw_pci_poll_ring(d, RTW89_RXCH_RPQ, fn, ctx, budget);
    d->irq.rpq_pkts += done;
    rtw_wr32(d, R_AX_PCIE_HISR00, B_AX_RXP1DMA_INT | B_AX_RXDMA_INT | B_AX_RDU_INT);
    i0 = rtw_pci_poll_ring(d, RTW89_RXCH_RXQ, fn, ctx, budget);
    d->irq.rxq_pkts += i0;
    done += i0;

    if (d->powered) {
        rtw_pci_enable_intr(d);
    }
    return done;
}
