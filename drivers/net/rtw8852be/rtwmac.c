/*
 * rtwmac.c - RTL8852B MAC bring-up: power on and off, XTAL SI, efuse,
 * DLE and HCI flow control quotas, firmware download over H2C, and MAC
 * init (DMAC, CMAC, error interrupt masks).
 *
 * Ported from Linux rtw89 (mac.c, fw.c, efuse.c, rtw8852b.c,
 * rtw8852b_common.c), specialised for RTL8852B on PCIe: chip_id RTL8852B,
 * one MAC (no DBCC), PCIe quota tables, no secure boot. Function names
 * follow rtw89 so the two can be read side by side. rtw89 is
 * Copyright(c) 2019-2022 Realtek Corporation, GPL-2.0 OR BSD-3-Clause.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "rtwcore.h"
#include "rtw89_reg_ax.h"

/* --------------------------------------------------------------- XTAL SI */

int
rtw_mac_write_xtal_si(rtw_dev *d, u8 offset, u8 val, u8 mask)
{
    u32 v;
    int ret;

    v = FIELD_PREP32(B_AX_WL_XTAL_SI_ADDR_MASK, offset) | FIELD_PREP32(B_AX_WL_XTAL_SI_DATA_MASK, val) |
        FIELD_PREP32(B_AX_WL_XTAL_SI_BITMASK_MASK, mask) |
        FIELD_PREP32(B_AX_WL_XTAL_SI_MODE_MASK, XTAL_SI_NORMAL_WRITE) | B_AX_WL_XTAL_SI_CMD_POLL;
    rtw_wr32(d, R_AX_WLAN_XTAL_SI_CTRL, v);
    RTW_POLL(ret, d, v, rtw_rd32(d, R_AX_WLAN_XTAL_SI_CTRL), !(v & B_AX_WL_XTAL_SI_CMD_POLL), 50, 50000);
    if (ret) {
        rtw_err(d, "xtal si not ready (W) offset 0x%x", offset);
    }
    return ret;
}

int
rtw_mac_read_xtal_si(rtw_dev *d, u8 offset, u8 *val)
{
    u32 v;
    int ret;

    v = FIELD_PREP32(B_AX_WL_XTAL_SI_ADDR_MASK, offset) |
        FIELD_PREP32(B_AX_WL_XTAL_SI_MODE_MASK, XTAL_SI_NORMAL_READ) | B_AX_WL_XTAL_SI_CMD_POLL;
    rtw_wr32(d, R_AX_WLAN_XTAL_SI_CTRL, v);
    RTW_POLL(ret, d, v, rtw_rd32(d, R_AX_WLAN_XTAL_SI_CTRL), !(v & B_AX_WL_XTAL_SI_CMD_POLL), 50, 50000);
    if (ret) {
        rtw_err(d, "xtal si not ready (R) offset 0x%x", offset);
        return ret;
    }
    *val = (u8)FIELD_GET32(B_AX_WL_XTAL_SI_DATA_MASK, v);
    return RTW_OK;
}

/* ----------------------------------------------------------------- efuse */

static void
rtw_enable_efuse_pwr_cut_ddv(rtw_dev *d)
{
    rtw_set8(d, R_AX_PMC_DBG_CTRL2, B_AX_SYSON_DIS_PMCR_AX_WRMSK);
    rtw_set16(d, R_AX_SYS_ISO_CTRL, B_AX_PWC_EV2EF_B14);
    rtw_delay(d, 1000);
    rtw_set16(d, R_AX_SYS_ISO_CTRL, B_AX_PWC_EV2EF_B15);
    rtw_clr16(d, R_AX_SYS_ISO_CTRL, B_AX_ISO_EB2CORE);
    if (d->cv == CHIP_CAV) {
        rtw_set32(d, R_AX_EFUSE_CTRL_1_V1, B_AX_EF_BURST);
    }
}

static void
rtw_disable_efuse_pwr_cut_ddv(rtw_dev *d)
{
    if (d->cv == CHIP_CAV) {
        rtw_clr32(d, R_AX_EFUSE_CTRL_1_V1, B_AX_EF_BURST);
    }
    rtw_set16(d, R_AX_SYS_ISO_CTRL, B_AX_ISO_EB2CORE);
    rtw_clr16(d, R_AX_SYS_ISO_CTRL, B_AX_PWC_EV2EF_B15);
    rtw_delay(d, 1000);
    rtw_clr16(d, R_AX_SYS_ISO_CTRL, B_AX_PWC_EV2EF_B14);
    rtw_clr8(d, R_AX_PMC_DBG_CTRL2, B_AX_SYSON_DIS_PMCR_AX_WRMSK);
}

/* rtw89_dump_physical_efuse_map_ddv, with rtw89's five retries */
int
rtw_dump_physical_efuse(rtw_dev *d, u8 *map, u32 addr, u32 size)
{
    u32 a, ctl;
    int ret = RTW_OK, retry;

    for (retry = 0; retry < 5; retry++) {
        u8 *p = map;

        rtw_enable_efuse_pwr_cut_ddv(d);
        for (a = addr; a < addr + size; a++) {
            ctl = FIELD_PREP32(B_AX_EF_ADDR_MASK, a);
            rtw_wr32(d, R_AX_EFUSE_CTRL, ctl & ~B_AX_EF_RDY);
            /* rtw89 polls 1 s; 10 ms per byte is ample and bounds the whole dump */
            RTW_POLL(ret, d, ctl, rtw_rd32(d, R_AX_EFUSE_CTRL), ctl & B_AX_EF_RDY, 1, 10000);
            if (ret) {
                break;
            }
            *p++ = (u8)(ctl & 0xFF);
        }
        rtw_disable_efuse_pwr_cut_ddv(d);
        if (!ret) {
            return RTW_OK;
        }
        rtw_err(d, "efuse dump at 0x%x failed, retry %d", a, retry);
    }
    return ret;
}

/* rtw89_dump_logical_efuse_map */
static int
rtw_logical_efuse(const u8 *phy, u8 *log)
{
    const u32 phy_size = RTW_EFUSE_PHY_SIZE, sec = 4;   /* sec_ctrl_efuse_size */
    u32 phy_idx = sec, log_idx, i;
    u8 hdr1, hdr2, blk, word_en;

    for (i = 0; i < RTW_EFUSE_LOG_SIZE; i++) {
        log[i] = 0xFF;
    }
    while (phy_idx < phy_size - sec) {
        hdr1 = phy[phy_idx];
        hdr2 = phy[phy_idx + 1];
        if (hdr1 == 0xFF || hdr2 == 0xFF) {
            break;
        }
        blk = (u8)(((hdr2 & 0xF0) >> 4) | ((hdr1 & 0x0F) << 4));
        word_en = hdr2 & 0xF;
        phy_idx += 2;
        for (i = 0; i < 4; i++) {
            if (word_en & BIT(i)) {
                continue;
            }
            log_idx = ((u32)blk << 3) + (i << 1);
            if (phy_idx + 1 > phy_size - sec - 1 || log_idx + 1 > RTW_EFUSE_LOG_SIZE) {
                return RTW_EINVAL;
            }
            log[log_idx] = phy[phy_idx];
            log[log_idx + 1] = phy[phy_idx + 1];
            phy_idx += 2;
        }
    }
    return RTW_OK;
}

/* struct rtw8852bx_efuse offsets (logical map) */
#define EF8852B_XTAL_K          0x2B9
#define EF8852B_RFE_TYPE        0x2CA
#define EF8852B_COUNTRY         0x2CB
#define EF8852B_PCIE_MAC_ADDR   0x400
#define EFUSE_EXTERNALPN_ADDR_AX 0x5EC
#define PWR_K_CHK_OFFSET        0x5E9
#define PWR_K_CHK_VALUE         0xAA
#define RTW_EFUSE_DUMP_SIZE     0x600   /* physical map, phycap (0x580..0x5FF) included */

/*
 * rtw89_parse_efuse_map_ax + rtw8852bx_read_efuse + the phycap power
 * calibration check, for what MAC init and the report need. Needs the
 * caller's buffers (efuse_phy of RTW_EFUSE_DUMP_SIZE, efuse_log).
 */
int
rtw_parse_efuse(rtw_dev *d, int *power_k_valid)
{
    int ret, i;

    *power_k_valid = 0;
    if (d->efuse_phy == 0 || d->efuse_log == 0) {
        return RTW_EINVAL;
    }
    d->efuse_valid = (rtw_rd16(d, R_AX_SYS_WL_EFUSE_CTRL) & B_AX_AUTOLOAD_SUS) != 0;
    ret = rtw_dump_physical_efuse(d, d->efuse_phy, 0, RTW_EFUSE_DUMP_SIZE);
    if (ret) {
        return ret;
    }
    ret = rtw_logical_efuse(d->efuse_phy, d->efuse_log);
    if (ret) {
        rtw_err(d, "efuse logical map overflow");
        return ret;
    }
    for (i = 0; i < 6; i++) {
        d->mac_addr[i] = d->efuse_log[EF8852B_PCIE_MAC_ADDR + i];
    }
    d->rfe_type = d->efuse_log[EF8852B_RFE_TYPE];
    d->xtal_cap = d->efuse_log[EF8852B_XTAL_K];
    d->country[0] = d->efuse_log[EF8852B_COUNTRY];
    d->country[1] = d->efuse_log[EF8852B_COUNTRY + 1];
    *power_k_valid = d->efuse_phy[PWR_K_CHK_OFFSET] == PWR_K_CHK_VALUE;
    return RTW_OK;
}

/*
 * rtw89_efuse_read_fw_secure_ax: 0xFF 0xFF means no secure boot. Anything
 * else needs the MSS key selection, which is not ported: the caller stops.
 */
static int
rtw_efuse_read_fw_secure(rtw_dev *d)
{
    int ret = rtw_dump_physical_efuse(d, d->efuse_sec, EFUSE_EXTERNALPN_ADDR_AX, 2);

    if (ret) {
        return ret;
    }
    d->secure_boot = !(d->efuse_sec[0] == 0xFF && d->efuse_sec[1] == 0xFF);
    return RTW_OK;
}

/* ----------------------------------------------------------- power on/off */

static void
rtw8852b_pwr_sps_ana(rtw_dev *d)
{
    rtw_wr16(d, R_AX_SPS_ANA_ON_CTRL2, RTL8852B_DEFAULT_SPS_ANA);
}

static void
rtw8852b_pwr_sps_dig_off(rtw_dev *d)
{
    if (d->rfe_type == 0x5) {
        rtw_mask32(d, R_AX_SPS_DIG_OFF_CTRL0, B_AX_C1_L1_MASK, 0x1);
        rtw_mask32(d, R_AX_SPS_DIG_OFF_CTRL0, B_AX_C2_L1_MASK, 0x1);
        rtw_mask32(d, R_AX_SPS_DIG_OFF_CTRL0, B_AX_C3_L1_MASK, 0x2);
        rtw_mask32(d, R_AX_SPS_DIG_OFF_CTRL0, B_AX_R1_L1_MASK, 0x1);
    } else {
        rtw_mask32(d, R_AX_SPS_DIG_OFF_CTRL0, B_AX_C1_L1_MASK, 0x1);
        rtw_mask32(d, R_AX_SPS_DIG_OFF_CTRL0, B_AX_C3_L1_MASK, 0x3);
    }
}

#define XSI(off, val, mask)                                         \
    do {                                                            \
        ret = rtw_mac_write_xtal_si(d, (off), (val), (mask));       \
        if (ret) {                                                  \
            return ret;                                             \
        }                                                           \
    } while (RTW_ONCE)

static int
rtw8852b_pwr_on_func(rtw_dev *d, int power_k_valid)
{
    u32 v;
    int ret;

    d->step = "pwr_on: sys power";
    rtw8852b_pwr_sps_ana(d);

    rtw_clr32(d, R_AX_SYS_PW_CTRL, B_AX_AFSM_WLSUS_EN | B_AX_AFSM_PCIE_SUS_EN);
    rtw_set32(d, R_AX_SYS_PW_CTRL, B_AX_DIS_WLBT_PDNSUSEN_SOPC);
    rtw_set32(d, R_AX_WLLPS_CTRL, B_AX_DIS_WLBT_LPSEN_LOPC);
    rtw_clr32(d, R_AX_SYS_PW_CTRL, B_AX_APDM_HPDN);
    rtw_clr32(d, R_AX_SYS_PW_CTRL, B_AX_APFM_SWLPS);

    RTW_POLL(ret, d, v, rtw_rd32(d, R_AX_SYS_PW_CTRL), v & B_AX_RDY_SYSPWR, 1000, 20000);
    if (ret) {
        rtw_err(d, "pwr_on: RDY_SYSPWR not set (0x%08x)", v);
        return ret;
    }

    rtw_set32(d, R_AX_AFE_LDO_CTRL, B_AX_AON_OFF_PC_EN);
    RTW_POLL(ret, d, v, rtw_rd32(d, R_AX_AFE_LDO_CTRL), v & B_AX_AON_OFF_PC_EN, 1000, 20000);
    if (ret) {
        rtw_err(d, "pwr_on: AON_OFF_PC_EN not set");
        return ret;
    }

    rtw8852b_pwr_sps_dig_off(d);
    rtw_set32(d, R_AX_SYS_PW_CTRL, B_AX_EN_WLON);
    rtw_set32(d, R_AX_SYS_PW_CTRL, B_AX_APFN_ONMAC);

    RTW_POLL(ret, d, v, rtw_rd32(d, R_AX_SYS_PW_CTRL), !(v & B_AX_APFN_ONMAC), 1000, 20000);
    if (ret) {
        rtw_err(d, "pwr_on: APFN_ONMAC did not clear (0x%08x)", v);
        return ret;
    }

    rtw_set8(d, R_AX_PLATFORM_ENABLE, B_AX_PLATFORM_EN);
    rtw_clr8(d, R_AX_PLATFORM_ENABLE, B_AX_PLATFORM_EN);
    rtw_set8(d, R_AX_PLATFORM_ENABLE, B_AX_PLATFORM_EN);
    rtw_clr8(d, R_AX_PLATFORM_ENABLE, B_AX_PLATFORM_EN);

    rtw_set8(d, R_AX_PLATFORM_ENABLE, B_AX_PLATFORM_EN);
    rtw_clr32(d, R_AX_SYS_SDIO_CTRL, B_AX_PCIE_CALIB_EN_V1);

    d->step = "pwr_on: xtal si";
    rtw_set32(d, R_AX_SYS_ADIE_PAD_PWR_CTRL, B_AX_SYM_PADPDN_WL_PTA_1P3);
    XSI(XTAL_SI_ANAPAR_WL, XTAL_SI_GND_SHDN_WL, XTAL_SI_GND_SHDN_WL);
    rtw_set32(d, R_AX_SYS_ADIE_PAD_PWR_CTRL, B_AX_SYM_PADPDN_WL_RFC_1P3);
    XSI(XTAL_SI_ANAPAR_WL, XTAL_SI_SHDN_WL, XTAL_SI_SHDN_WL);
    XSI(XTAL_SI_ANAPAR_WL, XTAL_SI_OFF_WEI, XTAL_SI_OFF_WEI);
    XSI(XTAL_SI_ANAPAR_WL, XTAL_SI_OFF_EI, XTAL_SI_OFF_EI);
    XSI(XTAL_SI_ANAPAR_WL, 0, XTAL_SI_RFC2RF);
    XSI(XTAL_SI_ANAPAR_WL, XTAL_SI_PON_WEI, XTAL_SI_PON_WEI);
    XSI(XTAL_SI_ANAPAR_WL, XTAL_SI_PON_EI, XTAL_SI_PON_EI);
    XSI(XTAL_SI_ANAPAR_WL, 0, XTAL_SI_SRAM2RFC);
    XSI(XTAL_SI_SRAM_CTRL, 0, XTAL_SI_SRAM_DIS);
    XSI(XTAL_SI_XTAL_XMD_2, 0, XTAL_SI_LDO_LPS);
    XSI(XTAL_SI_XTAL_XMD_4, 0, XTAL_SI_LPS_CAP);

    rtw_set32(d, R_AX_PMC_DBG_CTRL2, B_AX_SYSON_DIS_PMCR_AX_WRMSK);
    rtw_set32(d, R_AX_SYS_ISO_CTRL, B_AX_ISO_EB2CORE);
    rtw_clr32(d, R_AX_SYS_ISO_CTRL, B_AX_PWC_EV2EF_B15);
    rtw_delay(d, 1000);
    rtw_clr32(d, R_AX_SYS_ISO_CTRL, B_AX_PWC_EV2EF_B14);
    rtw_clr32(d, R_AX_PMC_DBG_CTRL2, B_AX_SYSON_DIS_PMCR_AX_WRMSK);

    if (d->efuse_valid && !power_k_valid) {
        rtw_mask32(d, R_AX_SPS_DIG_ON_CTRL0, B_AX_VOL_L1_MASK, 0x9);
        rtw_mask32(d, R_AX_SPS_DIG_ON_CTRL0, B_AX_VREFPFM_L_MASK, 0xA);
        if (d->cv == CHIP_CBV) {
            rtw_set32(d, R_AX_PMC_DBG_CTRL2, B_AX_SYSON_DIS_PMCR_AX_WRMSK);
            rtw_mask16(d, R_AX_HCI_LDO_CTRL, B_AX_R_AX_VADJ_MASK, 0xA);
            rtw_clr32(d, R_AX_PMC_DBG_CTRL2, B_AX_SYSON_DIS_PMCR_AX_WRMSK);
        }
    }

    rtw_set32(d, R_AX_DMAC_FUNC_EN,
              B_AX_MAC_FUNC_EN | B_AX_DMAC_FUNC_EN | B_AX_MPDU_PROC_EN | B_AX_WD_RLS_EN | B_AX_DLE_WDE_EN |
              B_AX_TXPKT_CTRL_EN | B_AX_STA_SCH_EN | B_AX_DLE_PLE_EN | B_AX_PKT_BUF_EN | B_AX_DMAC_TBL_EN |
              B_AX_PKT_IN_EN | B_AX_DLE_CPUIO_EN | B_AX_DISPATCHER_EN | B_AX_BBRPT_EN | B_AX_MAC_SEC_EN |
              B_AX_DMACREG_GCKEN);
    rtw_set32(d, R_AX_CMAC_FUNC_EN,
              B_AX_CMAC_EN | B_AX_CMAC_TXEN | B_AX_CMAC_RXEN | B_AX_FORCE_CMACREG_GCKEN | B_AX_PHYINTF_EN |
              B_AX_CMAC_DMA_EN | B_AX_PTCLTOP_EN | B_AX_SCHEDULER_EN | B_AX_TMAC_EN | B_AX_RMAC_EN);
    rtw_mask32(d, R_AX_EECS_EESK_FUNC_SEL, B_AX_PINMUX_EESK_FUNC_SEL_MASK, PINMUX_EESK_FUNC_SEL_BT_LOG);
    return RTW_OK;
}

static int
rtw8852b_pwr_off_func(rtw_dev *d)
{
    u32 v;
    int ret;

    rtw8852b_pwr_sps_ana(d);

    XSI(XTAL_SI_ANAPAR_WL, XTAL_SI_RFC2RF, XTAL_SI_RFC2RF);
    XSI(XTAL_SI_ANAPAR_WL, 0, XTAL_SI_OFF_EI);
    XSI(XTAL_SI_ANAPAR_WL, 0, XTAL_SI_OFF_WEI);
    XSI(XTAL_SI_WL_RFC_S0, 0, XTAL_SI_RF00);
    XSI(XTAL_SI_WL_RFC_S1, 0, XTAL_SI_RF10);
    XSI(XTAL_SI_ANAPAR_WL, XTAL_SI_SRAM2RFC, XTAL_SI_SRAM2RFC);
    XSI(XTAL_SI_ANAPAR_WL, 0, XTAL_SI_PON_EI);
    XSI(XTAL_SI_ANAPAR_WL, 0, XTAL_SI_PON_WEI);

    rtw_set32(d, R_AX_SYS_PW_CTRL, B_AX_EN_WLON);
    rtw_clr32(d, R_AX_WLRF_CTRL, B_AX_AFC_AFEDIG);
    rtw_clr8(d, R_AX_SYS_FUNC_EN, B_AX_FEN_BB_GLB_RSTN | B_AX_FEN_BBRSTB);
    rtw_clr32(d, R_AX_SYS_ADIE_PAD_PWR_CTRL, B_AX_SYM_PADPDN_WL_RFC_1P3);

    XSI(XTAL_SI_ANAPAR_WL, 0, XTAL_SI_SHDN_WL);
    rtw_clr32(d, R_AX_SYS_ADIE_PAD_PWR_CTRL, B_AX_SYM_PADPDN_WL_PTA_1P3);
    XSI(XTAL_SI_ANAPAR_WL, 0, XTAL_SI_GND_SHDN_WL);

    rtw_set32(d, R_AX_SYS_PW_CTRL, B_AX_APFM_OFFMAC);
    RTW_POLL(ret, d, v, rtw_rd32(d, R_AX_SYS_PW_CTRL), !(v & B_AX_APFM_OFFMAC), 1000, 20000);
    if (ret) {
        rtw_err(d, "pwr_off: APFM_OFFMAC did not clear");
        return ret;
    }

    rtw_wr32(d, R_AX_WLLPS_CTRL, SW_LPS_OPTION);
    rtw_set32(d, R_AX_SYS_SWR_CTRL1, B_AX_SYM_CTRL_SPS_PWMFREQ);
    rtw_mask32(d, R_AX_SPS_DIG_ON_CTRL0, B_AX_REG_ZCDC_H_MASK, 0x3);
    rtw_set32(d, R_AX_SYS_PW_CTRL, B_AX_APFM_SWLPS);
    return RTW_OK;
}

#undef XSI

/* rtw89_mac_reset_pwr_state_ax */
static int
rtw_mac_reset_pwr_state(rtw_dev *d)
{
    if (rtw_rd32_mask(d, R_AX_IC_PWR_STATE, B_AX_WLMAC_PWR_STE_MASK) == MAC_AX_MAC_ON) {
        rtw_err(d, "MAC has already powered on");
        return RTW_EBUSY;
    }
    return RTW_OK;
}

/* rtw89_mac_power_switch */
static int
rtw_mac_power_switch(rtw_dev *d, int on, int power_k_valid)
{
    int ret;

    if (on) {
        ret = rtw_mac_reset_pwr_state(d);
        if (ret) {
            return ret;
        }
        ret = rtw8852b_pwr_on_func(d, power_k_valid);
        if (ret) {
            return ret;
        }
        if (!d->powered) {
            /* rtw89 reads this once at probe; it decides the download format */
            d->step = "pwr_on: efuse secure";
            ret = rtw_efuse_read_fw_secure(d);
            if (ret) {
                return ret;
            }
        }
        d->powered = 1;
        rtw_wr8(d, R_AX_SCOREBOARD + 3, MAC_AX_NOTIFY_TP_MAJOR);
    } else {
        ret = rtw8852b_pwr_off_func(d);
        d->powered = 0;
        d->fw_ready = 0;
        rtw_wr8(d, R_AX_SCOREBOARD + 3, MAC_AX_NOTIFY_PWR_MAJOR);
    }
    return ret;
}

/* rtw89_mac_pwr_on: one retry after a power off, as rtw89 */
int
rtw_mac_pwr_on(rtw_dev *d, int power_k_valid)
{
    int ret = rtw_mac_power_switch(d, 1, power_k_valid);

    if (ret) {
        (void)rtw_mac_power_switch(d, 0, 0);
        ret = rtw_mac_power_switch(d, 1, power_k_valid);
    }
    return ret;
}

int
rtw_mac_pwr_off(rtw_dev *d)
{
    return rtw_mac_power_switch(d, 0, 0);
}

/* ------------------------------------------------------------ DLE quotas */

typedef struct rtw_dle_size { u16 pge_size, lnk_pge_num, unlnk_pge_num; } rtw_dle_size;
typedef struct rtw_wde_quota { u16 hif, wcpu, pkt_in, cpu_io; } rtw_wde_quota;
typedef struct rtw_ple_quota {
    u16 cma0_tx, cma1_tx, c2h, h2c, wcpu, mpdu_proc, cma0_dma, cma1_dma, bb_rpt, wd_rel, cpu_io, tx_rpt;
} rtw_ple_quota;
typedef struct rtw_dle_mem {
    const rtw_dle_size *wde_size, *ple_size;
    const rtw_wde_quota *wde_min_qt, *wde_max_qt;
    const rtw_ple_quota *ple_min_qt, *ple_max_qt;
} rtw_dle_mem;

/* rtw89_mac_size entries named in rtw8852b_dle_mem_pcie */
static const rtw_dle_size wde_size7 = { RTW89_WDE_PG_64, 510, 2 };     /* 8852B PCIE SCC */
static const rtw_dle_size wde_size9 = { RTW89_WDE_PG_64, 0, 1024 };    /* DLFW */
static const rtw_dle_size ple_size6 = { RTW89_PLE_PG_128, 496, 16 };   /* PCIE 64 */
static const rtw_dle_size ple_size8 = { RTW89_PLE_PG_128, 64, 960 };   /* DLFW */
static const rtw_wde_quota wde_qt4 = { 0, 0, 0, 0 };
static const rtw_wde_quota wde_qt7 = { 446, 48, 0, 16 };
static const rtw_ple_quota ple_qt13 = { 0, 0, 16, 48, 0, 0, 0, 0, 0, 0, 0, 0 };
static const rtw_ple_quota ple_qt18 = { 147, 0, 16, 20, 17, 13, 89, 0, 32, 14, 8, 0 };
static const rtw_ple_quota ple_qt58 = { 147, 0, 16, 20, 157, 13, 229, 0, 172, 14, 24, 0 };

static const rtw_dle_mem dle_mem_scc = { &wde_size7, &ple_size6, &wde_qt7, &wde_qt7, &ple_qt18, &ple_qt58 };
static const rtw_dle_mem dle_mem_dlfw = { &wde_size9, &ple_size8, &wde_qt4, &wde_qt4, &ple_qt13, &ple_qt13 };

#define RTW8852B_FIFO_SIZE          196608
#define RTW8852B_DLE_SCC_RSVD_SIZE  98304

/* rtw89_mac_check_mac_en_ax, MAC 0 only */
int
rtw_mac_check_mac_en(rtw_dev *d, int cmac)
{
    u32 r, want;

    if (cmac) {
        r = rtw_rd32(d, R_AX_CMAC_FUNC_EN);
        want = B_AX_CMAC_EN;
    } else {
        r = rtw_rd32(d, R_AX_DMAC_FUNC_EN);
        want = B_AX_MAC_FUNC_EN | B_AX_DMAC_FUNC_EN;
    }
    if (r == RTW89_R32_EA || r == RTW89_R32_DEAD || (r & want) != want) {
        rtw_err(d, "%s not enabled (0x%08x)", cmac ? "CMAC" : "DMAC", r);
        return RTW_EFAULT;
    }
    return RTW_OK;
}

static const rtw_dle_mem *
get_dle_mem_cfg(rtw_dev *d, u32 mode)
{
    const rtw_dle_mem *cfg = mode == RTW89_QTA_DLFW ? &dle_mem_dlfw : &dle_mem_scc;

    d->qta_mode = mode;     /* dle_info.qta_mode, which hfc_reset_param reads */
    d->ple_pg_size = cfg->ple_size->pge_size;
    d->c0_rx_qta = cfg->ple_min_qt->cma0_dma;
    d->c1_rx_qta = cfg->ple_min_qt->cma1_dma;
    return cfg;
}

static u32
dle_used_size(const rtw_dle_mem *cfg)
{
    return (u32)cfg->wde_size->pge_size * (cfg->wde_size->lnk_pge_num + cfg->wde_size->unlnk_pge_num) +
           (u32)cfg->ple_size->pge_size * (cfg->ple_size->lnk_pge_num + cfg->ple_size->unlnk_pge_num);
}

static void
dle_func_en_ax(rtw_dev *d, int en)
{
    if (en) {
        rtw_set32(d, R_AX_DMAC_FUNC_EN, B_AX_DLE_WDE_EN | B_AX_DLE_PLE_EN);
    } else {
        rtw_clr32(d, R_AX_DMAC_FUNC_EN, B_AX_DLE_WDE_EN | B_AX_DLE_PLE_EN);
    }
}

static void
dle_mix_cfg_ax(rtw_dev *d, const rtw_dle_mem *cfg)
{
    const rtw_dle_size *w = cfg->wde_size, *p = cfg->ple_size;
    u32 v, bound;

    v = rtw_rd32(d, R_AX_WDE_PKTBUF_CFG);
    v = rtw_replace32(v, S_AX_WDE_PAGE_SEL_64, B_AX_WDE_PAGE_SEL_MASK);
    v = rtw_replace32(v, 0, B_AX_WDE_START_BOUND_MASK);
    v = rtw_replace32(v, w->lnk_pge_num, B_AX_WDE_FREE_PAGE_NUM_MASK);
    rtw_wr32(d, R_AX_WDE_PKTBUF_CFG, v);

    v = rtw_rd32(d, R_AX_PLE_PKTBUF_CFG);
    bound = ((u32)w->lnk_pge_num + w->unlnk_pge_num) * w->pge_size / DLE_BOUND_UNIT;
    v = rtw_replace32(v, S_AX_PLE_PAGE_SEL_128, B_AX_PLE_PAGE_SEL_MASK);
    v = rtw_replace32(v, bound, B_AX_PLE_START_BOUND_MASK);
    v = rtw_replace32(v, p->lnk_pge_num, B_AX_PLE_FREE_PAGE_NUM_MASK);
    rtw_wr32(d, R_AX_PLE_PKTBUF_CFG, v);
}

static void
set_quota(rtw_dev *d, u32 reg, u32 min_mask, u32 max_mask, u16 min, u16 max)
{
    rtw_wr32(d, reg, FIELD_PREP32(min_mask, min) | FIELD_PREP32(max_mask, max));
}

static void
dle_quota_cfg(rtw_dev *d, const rtw_dle_mem *cfg, int ext_wcpu_valid, u16 ext_wcpu)
{
    const rtw_wde_quota *wn = cfg->wde_min_qt, *wx = cfg->wde_max_qt;
    const rtw_ple_quota *mn = cfg->ple_min_qt, *mx = cfg->ple_max_qt;
    const u32 wmin = B_AX_WDE_MIN_SIZE_MASK, wmax = B_AX_WDE_MAX_SIZE_MASK;
    const u32 pmin = B_AX_PLE_MIN_SIZE_MASK, pmax = B_AX_PLE_MAX_SIZE_MASK;

    /* wde_quota_cfg_ax */
    set_quota(d, R_AX_WDE_QTA0_CFG, wmin, wmax, wn->hif, wx->hif);
    set_quota(d, R_AX_WDE_QTA1_CFG, wmin, wmax, ext_wcpu_valid ? ext_wcpu : wn->wcpu, wx->wcpu);
    set_quota(d, R_AX_WDE_QTA3_CFG, wmin, wmax, wn->pkt_in, wx->pkt_in);
    set_quota(d, R_AX_WDE_QTA4_CFG, wmin, wmax, wn->cpu_io, wx->cpu_io);
    /* ple_quota_cfg_ax */
    set_quota(d, R_AX_PLE_QTA0_CFG, pmin, pmax, mn->cma0_tx, mx->cma0_tx);
    set_quota(d, R_AX_PLE_QTA1_CFG, pmin, pmax, mn->cma1_tx, mx->cma1_tx);
    set_quota(d, R_AX_PLE_QTA2_CFG, pmin, pmax, mn->c2h, mx->c2h);
    set_quota(d, R_AX_PLE_QTA3_CFG, pmin, pmax, mn->h2c, mx->h2c);
    set_quota(d, R_AX_PLE_QTA4_CFG, pmin, pmax, mn->wcpu, mx->wcpu);
    set_quota(d, R_AX_PLE_QTA5_CFG, pmin, pmax, mn->mpdu_proc, mx->mpdu_proc);
    set_quota(d, R_AX_PLE_QTA6_CFG, pmin, pmax, mn->cma0_dma, mx->cma0_dma);
    set_quota(d, R_AX_PLE_QTA7_CFG, pmin, pmax, mn->cma1_dma, mx->cma1_dma);
    set_quota(d, R_AX_PLE_QTA8_CFG, pmin, pmax, mn->bb_rpt, mx->bb_rpt);
    set_quota(d, R_AX_PLE_QTA9_CFG, pmin, pmax, mn->wd_rel, mx->wd_rel);
    set_quota(d, R_AX_PLE_QTA10_CFG, pmin, pmax, mn->cpu_io, mx->cpu_io);
}

/* rtw89_mac_dle_init */
static int
rtw_mac_dle_init(rtw_dev *d, u32 mode, u32 ext_mode)
{
    const rtw_dle_mem *cfg;
    u32 expected, v;
    u16 ext_wcpu = 0;
    int ret;

    ret = rtw_mac_check_mac_en(d, 0);
    if (ret) {
        return ret;
    }
    /* in rtw89's order: the last lookup leaves its values in dle_info */
    cfg = get_dle_mem_cfg(d, mode);
    if (mode == RTW89_QTA_DLFW) {
        ext_wcpu = get_dle_mem_cfg(d, ext_mode)->wde_min_qt->wcpu;
    }

    expected = RTW8852B_FIFO_SIZE - (mode == RTW89_QTA_SCC ? RTW8852B_DLE_SCC_RSVD_SIZE : 0);
    if (dle_used_size(cfg) != expected) {
        rtw_err(d, "wd/dle mem cfg");
        return RTW_EINVAL;
    }

    dle_func_en_ax(d, 0);
    rtw_set32(d, R_AX_DMAC_CLK_EN, B_AX_DLE_WDE_CLK_EN | B_AX_DLE_PLE_CLK_EN);
    dle_mix_cfg_ax(d, cfg);
    dle_quota_cfg(d, cfg, mode == RTW89_QTA_DLFW, ext_wcpu);
    dle_func_en_ax(d, 1);

    RTW_POLL(ret, d, v, rtw_rd32(d, R_AX_WDE_INI_STATUS), (v & WDE_MGN_INI_RDY) == WDE_MGN_INI_RDY, 1, 2000);
    if (ret) {
        rtw_err(d, "WDE cfg ready (0x%08x)", v);
        return ret;
    }
    RTW_POLL(ret, d, v, rtw_rd32(d, R_AX_PLE_INI_STATUS), (v & PLE_MGN_INI_RDY) == PLE_MGN_INI_RDY, 1, 2000);
    if (ret) {
        rtw_err(d, "PLE cfg ready (0x%08x)", v);
        return ret;
    }
    return RTW_OK;
}

/* ---------------------------------------------------- HCI flow control */

static const rtw_hfc_ch_cfg rtw8852b_hfc_chcfg_pcie[RTW89_DMA_CH_NUM] = {
    { 5, 341, 0 },  /* ACH 0 */
    { 5, 341, 0 },  /* ACH 1 */
    { 4, 342, 0 },  /* ACH 2 */
    { 4, 342, 0 },  /* ACH 3 */
    { 0, 0, 0 },    /* ACH 4 */
    { 0, 0, 0 },    /* ACH 5 */
    { 0, 0, 0 },    /* ACH 6 */
    { 0, 0, 0 },    /* ACH 7 */
    { 4, 342, 0 },  /* B0MGQ */
    { 4, 342, 0 },  /* B0HIQ */
    { 0, 0, 0 },    /* B1MGQ */
    { 0, 0, 0 },    /* B1HIQ */
    { 40, 0, 0 },   /* FWCMDQ */
};
static const rtw_hfc_pub_cfg rtw8852b_hfc_pubcfg_pcie = { 446, 0, 446, 0 };
static const rtw_hfc_prec_cfg hfc_preccfg_pcie = { 2, 40, 0, 0, 1, 0, 0, 0 };

/* rtw8852b chip_info.dma_ch_mask: ACH4..7, B1MG, B1HI */
#define RTW8852B_DMA_CH_MASK (BIT(4) | BIT(5) | BIT(6) | BIT(7) | BIT(10) | BIT(11))

static void
hfc_reset_param(rtw_dev *d)
{
    rtw_hfc_param *p = &d->hfc;
    u32 i;

    p->en = 0;
    if (d->qta_mode == RTW89_QTA_SCC) {
        p->pub_cfg = rtw8852b_hfc_pubcfg_pcie;
        p->ch_cfg = rtw8852b_hfc_chcfg_pcie;
    }
    p->prec_cfg = hfc_preccfg_pcie;
    for (i = 0; i < RTW89_DMA_CH_NUM; i++) {
        p->ch_aval[i] = 0;
        p->ch_used[i] = 0;
    }
    p->g0_used = p->g1_used = p->g0_aval = p->g1_aval = p->pub_aval = p->wp_aval = 0;
    p->mode = RTW89_HCIFC_POH;
}

static void
hfc_func_en_ax(rtw_dev *d, int en, int h2c_en)
{
    u32 v = rtw_rd32(d, R_AX_HCI_FC_CTRL);

    d->hfc.en = en;
    d->hfc.h2c_en = h2c_en;
    v = en ? (v | B_AX_HCI_FC_EN) : (v & ~B_AX_HCI_FC_EN);
    v = h2c_en ? (v | B_AX_HCI_FC_CH12_EN) : (v & ~B_AX_HCI_FC_CH12_EN);
    rtw_wr32(d, R_AX_HCI_FC_CTRL, v);
}

static void
hfc_h2c_cfg_ax(rtw_dev *d)
{
    rtw_wr32(d, R_AX_CH_PAGE_CTRL, FIELD_PREP32(B_AX_PREC_PAGE_CH12_MASK, d->hfc.prec_cfg.h2c_prec));
    rtw_mask32(d, R_AX_HCI_FC_CTRL, B_AX_HCI_FC_CH12_FULL_COND_MASK, d->hfc.prec_cfg.h2c_full_cond);
}

static void
hfc_mix_cfg_ax(rtw_dev *d)
{
    const rtw_hfc_pub_cfg *pub = &d->hfc.pub_cfg;
    const rtw_hfc_prec_cfg *prec = &d->hfc.prec_cfg;
    u32 v;

    rtw_wr32(d, R_AX_CH_PAGE_CTRL,
             FIELD_PREP32(B_AX_PREC_PAGE_CH011_MASK, prec->ch011_prec) |
             FIELD_PREP32(B_AX_PREC_PAGE_CH12_MASK, prec->h2c_prec));
    rtw_wr32(d, R_AX_PUB_PAGE_CTRL2, FIELD_PREP32(B_AX_PUBPG_ALL_MASK, pub->pub_max));
    rtw_wr32(d, R_AX_WP_PAGE_CTRL1,
             FIELD_PREP32(B_AX_PREC_PAGE_WP_CH07_MASK, prec->wp_ch07_prec) |
             FIELD_PREP32(B_AX_PREC_PAGE_WP_CH811_MASK, prec->wp_ch811_prec));
    v = rtw_rd32(d, R_AX_HCI_FC_CTRL);
    v = rtw_replace32(v, d->hfc.mode, B_AX_HCI_FC_MODE_MASK);
    v = rtw_replace32(v, prec->ch011_full_cond, B_AX_HCI_FC_WD_FULL_COND_MASK);
    v = rtw_replace32(v, prec->h2c_full_cond, B_AX_HCI_FC_CH12_FULL_COND_MASK);
    v = rtw_replace32(v, prec->wp_ch07_full_cond, B_AX_HCI_FC_WP_CH07_FULL_COND_MASK);
    v = rtw_replace32(v, prec->wp_ch811_full_cond, B_AX_HCI_FC_WP_CH811_FULL_COND_MASK);
    rtw_wr32(d, R_AX_HCI_FC_CTRL, v);
}

/* rtw89_mac_hfc_init */
static int
rtw_mac_hfc_init(rtw_dev *d, int reset, int en, int h2c_en)
{
    rtw_hfc_param *p = &d->hfc;
    u32 ch, v;
    int ret;

    if (reset) {
        hfc_reset_param(d);
    }
    ret = rtw_mac_check_mac_en(d, 0);
    if (ret) {
        return ret;
    }
    hfc_func_en_ax(d, 0, 0);
    if (!en && h2c_en) {
        hfc_h2c_cfg_ax(d);
        hfc_func_en_ax(d, en, h2c_en);
        return RTW_OK;
    }
    if (p->ch_cfg == 0) {
        return RTW_EINVAL;
    }

    for (ch = 0; ch < RTW89_DMA_H2C; ch++) {
        const rtw_hfc_ch_cfg *c = &p->ch_cfg[ch];

        if (RTW8852B_DMA_CH_MASK & BIT(ch)) {
            continue;
        }
        if ((c->min && c->min < p->prec_cfg.ch011_prec) || c->max > p->pub_cfg.pub_max) {
            return RTW_EINVAL;
        }
        rtw_wr32(d, R_AX_ACH0_PAGE_CTRL + ch * 4,
                 FIELD_PREP32(B_AX_MIN_PG_MASK, c->min) | FIELD_PREP32(B_AX_MAX_PG_MASK, c->max) |
                 (c->grp ? B_AX_GRP : 0));
    }

    /* hfc_pub_ctrl */
    if (p->pub_cfg.grp0 + p->pub_cfg.grp1 != p->pub_cfg.pub_max) {
        return RTW_EFAULT;
    }
    rtw_wr32(d, R_AX_PUB_PAGE_CTRL1,
             FIELD_PREP32(B_AX_PUBPG_G0_MASK, p->pub_cfg.grp0) | FIELD_PREP32(B_AX_PUBPG_G1_MASK, p->pub_cfg.grp1));
    rtw_wr32(d, R_AX_WP_PAGE_CTRL2, FIELD_PREP32(B_AX_WP_THRD_MASK, p->pub_cfg.wp_thrd));

    hfc_mix_cfg_ax(d);
    if (en || h2c_en) {
        hfc_func_en_ax(d, en, h2c_en);
        rtw_delay(d, 10);
    }
    for (ch = 0; ch < RTW89_DMA_H2C; ch++) {
        if (RTW8852B_DMA_CH_MASK & BIT(ch)) {
            continue;
        }
        v = rtw_rd32(d, R_AX_ACH0_PAGE_INFO + ch * 4);
        p->ch_aval[ch] = (u16)FIELD_GET32(B_AX_AVAL_PG_MASK, v);
        p->ch_used[ch] = (u16)FIELD_GET32(B_AX_USE_PG_MASK, v);
    }

    /* hfc_upd_mix_info, then hfc_pub_info_chk */
    v = rtw_rd32(d, R_AX_PUB_PAGE_INFO1);
    p->g0_used = (u16)FIELD_GET32(B_AX_G0_USE_PG_MASK, v);
    p->g1_used = (u16)FIELD_GET32(B_AX_G1_USE_PG_MASK, v);
    v = rtw_rd32(d, R_AX_PUB_PAGE_INFO3);
    p->g0_aval = (u16)FIELD_GET32(B_AX_G0_AVAL_PG_MASK, v);
    p->g1_aval = (u16)FIELD_GET32(B_AX_G1_AVAL_PG_MASK, v);
    p->pub_aval = (u16)FIELD_GET32(B_AX_PUB_AVAL_PG_MASK, rtw_rd32(d, R_AX_PUB_PAGE_INFO2));
    p->wp_aval = (u16)FIELD_GET32(B_AX_WP_AVAL_PG_MASK, rtw_rd32(d, R_AX_WP_PAGE_INFO1));
    if (p->en && (u32)p->g0_used + p->g1_used + p->pub_aval != p->pub_cfg.pub_max) {
        rtw_err(d, "HFC pages: g0 used %u + g1 used %u + public %u != %u", p->g0_used, p->g1_used,
                p->pub_aval, p->pub_cfg.pub_max);
        return RTW_EFAULT;
    }
    return RTW_OK;
}

/* -------------------------------------------------- before the download */

/* rtw89_mac_dmac_pre_init: hci_func_en_ax, dmac_func_pre_en_ax, DLE, HFC */
static int
rtw_mac_dmac_pre_init(rtw_dev *d)
{
    int ret;

    rtw_wr32(d, R_AX_DMAC_FUNC_EN, B_AX_MAC_FUNC_EN | B_AX_DMAC_FUNC_EN | B_AX_DISPATCHER_EN | B_AX_PKT_BUF_EN);
    rtw_wr32(d, R_AX_DMAC_CLK_EN, B_AX_DISPATCHER_CLK_EN);

    d->step = "dle init (download quota)";
    ret = rtw_mac_dle_init(d, RTW89_QTA_DLFW, RTW89_QTA_SCC);
    if (ret) {
        return ret;
    }
    d->step = "hfc init (download)";
    return rtw_mac_hfc_init(d, 1, 0, 1);
}

/* ------------------------------------------------------ firmware download */

static void
rtw_mac_disable_cpu(rtw_dev *d)
{
    d->fw_ready = 0;
    rtw_clr32(d, R_AX_PLATFORM_ENABLE, B_AX_WCPU_EN);
    rtw_clr32(d, R_AX_WCPU_FW_CTRL, B_AX_WCPU_FWDL_EN | B_AX_H2C_PATH_RDY | B_AX_FWDL_PATH_RDY);
    rtw_clr32(d, R_AX_SYS_CLK_CTRL, B_AX_CPU_CLK_EN);
    /* rtw89_disable_fw_watchdog, RTL885xB form */
    rtw_clr32(d, R_AX_PLATFORM_ENABLE, B_AX_APB_WRAP_EN);
    rtw_set32(d, R_AX_PLATFORM_ENABLE, B_AX_APB_WRAP_EN);
    rtw_clr32(d, R_AX_PLATFORM_ENABLE, B_AX_PLATFORM_EN);
    rtw_set32(d, R_AX_PLATFORM_ENABLE, B_AX_PLATFORM_EN);
}

/* rtw89_mac_enable_cpu_ax(boot_reason 0, dlfw true) */
static int
rtw_mac_enable_cpu(rtw_dev *d)
{
    u32 v;

    if (rtw_rd32(d, R_AX_PLATFORM_ENABLE) & B_AX_WCPU_EN) {
        return RTW_EFAULT;
    }
    rtw_wr32(d, R_AX_UDM1, 0);
    rtw_wr32(d, R_AX_UDM2, 0);
    rtw_wr32(d, R_AX_HALT_H2C_CTRL, 0);
    rtw_wr32(d, R_AX_HALT_C2H_CTRL, 0);
    rtw_wr32(d, R_AX_HALT_H2C, 0);
    rtw_wr32(d, R_AX_HALT_C2H, 0);

    rtw_set32(d, R_AX_SYS_CLK_CTRL, B_AX_CPU_CLK_EN);

    v = rtw_rd32(d, R_AX_WCPU_FW_CTRL);
    v &= ~(B_AX_WCPU_FWDL_EN | B_AX_H2C_PATH_RDY | B_AX_FWDL_PATH_RDY);
    v = rtw_replace32(v, RTW89_FWDL_INITIAL_STATE, B_AX_WCPU_FWDL_STS_MASK);
    v |= B_AX_WCPU_FWDL_EN;
    rtw_wr32(d, R_AX_WCPU_FW_CTRL, v);

    rtw_mask32(d, R_AX_SEC_CTRL, B_AX_SEC_IDMEM_SIZE_CONFIG_MASK, 0x2);
    rtw_mask16(d, R_AX_BOOT_REASON, B_AX_BOOT_REASON_MASK, 0);
    rtw_set32(d, R_AX_PLATFORM_ENABLE, B_AX_WCPU_EN);
    return RTW_OK;
}

/* rtw89_fwdl_check_path_ready_ax */
static int
rtw_fwdl_check_path_ready(rtw_dev *d, int h2c)
{
    u8 check = h2c ? B_AX_H2C_PATH_RDY : B_AX_FWDL_PATH_RDY, v;
    int ret;

    RTW_POLL(ret, d, v, rtw_rd8(d, R_AX_WCPU_FW_CTRL), v & check, 1, FWDL_WAIT_CNT);
    if (ret) {
        rtw_err(d, "%s path not ready (fw ctrl 0x%02x)", h2c ? "H2C" : "FWDL", v);
    }
    return ret;
}

/* rtw89_fw_check_rdy(FREERTOS_DONE) */
static int
rtw_fw_check_rdy(rtw_dev *d)
{
    u8 v;
    int ret;

    RTW_POLL(ret, d, v, (u8)FIELD_GET32(B_AX_WCPU_FWDL_STS_MASK, rtw_rd8(d, R_AX_WCPU_FW_CTRL)),
             v == RTW89_FWDL_WCPU_FW_INIT_RDY, 1, FWDL_WAIT_CNT);
    d->fwdl_status = v;
    if (ret) {
        switch (v) {
        case RTW89_FWDL_CHECKSUM_FAIL: rtw_err(d, "fw checksum fail"); return RTW_EINVAL;
        case RTW89_FWDL_SECURITY_FAIL: rtw_err(d, "fw security fail"); return RTW_EINVAL;
        case RTW89_FWDL_CV_NOT_MATCH: rtw_err(d, "fw cv not match"); return RTW_EINVAL;
        default: rtw_err(d, "fw unexpected status %u", v); return RTW_EBUSY;
        }
    }
    d->fw_ready = 1;
    return RTW_OK;
}

/* rtw89_fw_prog_cnt_dump, the first readings */
static void
rtw_fw_dl_fail_dump(rtw_dev *d)
{
    u32 i;

    rtw_err(d, "fwdl 0x1E0 = 0x%x, boot dbg 0x%x", rtw_rd32(d, R_AX_WCPU_FW_CTRL), rtw_rd32(d, R_AX_BOOT_DBG));
    rtw_wr32(d, R_AX_DBG_CTRL,
             FIELD_PREP32(B_AX_DBG_SEL0, FW_PROG_CNTR_DBG_SEL) | FIELD_PREP32(B_AX_DBG_SEL1, FW_PROG_CNTR_DBG_SEL));
    rtw_mask32(d, R_AX_SYS_STATUS1, B_AX_SEL_0XC0_MASK, MAC_DBG_SEL);
    for (i = 0; i < 4; i++) {
        d->fw_pc[i] = rtw_rd32(d, R_AX_DBG_PORT_SEL);
        rtw_delay(d, 10);
    }
}

/* __rtw89_fw_download for the normal firmware, no BB MCU */
static int
rtw_fw_download_once(rtw_dev *d)
{
    const rtwfw_bin *b = &d->fw;
    u32 i, off, n;
    int ret;

    rtw_mac_disable_cpu(d);
    ret = rtw_mac_enable_cpu(d);
    if (ret) {
        return ret;
    }

    /* rtw89_fw_download_suit */
    d->step = "fwdl: H2C path";
    ret = rtw_fwdl_check_path_ready(d, 1);
    if (ret) {
        goto fail;
    }

    /* rtw89_fw_download_hdr: H2C_CAT_MAC, H2C_CL_MAC_FWDL, H2C_FUNC_MAC_FWHDR_DL */
    d->step = "fwdl: header";
    ret = rtw_pci_h2c_send(d, b->hdr, b->send_hdr_len, 1, 0, H2C_CAT_MAC, H2C_CL_MAC_FWDL,
                           H2C_FUNC_MAC_FWHDR_DL, 0);
    if (ret) {
        goto fail;
    }
    ret = rtw_fwdl_check_path_ready(d, 0);
    if (ret) {
        goto fail;
    }
    rtw_wr32(d, R_AX_HALT_H2C_CTRL, 0);
    rtw_wr32(d, R_AX_HALT_C2H_CTRL, 0);

    /* rtw89_fw_download_main: each section in 2020-byte packets, no H2C header */
    d->step = "fwdl: sections";
    for (i = 0; i < b->sections; i++) {
        const rtwfw_section *s = &b->section[i];

        for (off = 0; off < s->len; off += n) {
            n = s->len - off < RTWFW_PART_SIZE ? s->len - off : RTWFW_PART_SIZE;
            ret = rtw_pci_h2c_send(d, d->fw_image + s->offset + off, n, 0, 1, 0, 0, 0, 0);
            if (ret) {
                goto fail;
            }
        }
    }
    d->h2c_seq = 0;

    d->step = "fwdl: wait for firmware ready";
    rtw_delay(d, 5000);
    ret = rtw_fw_check_rdy(d);
    if (ret) {
        goto fail;
    }
    return RTW_OK;

fail:
    rtw_fw_dl_fail_dump(d);
    return ret;
}

/* rtw89_fw_download: five tries */
static int
rtw_fw_download(rtw_dev *d)
{
    int ret = RTW_EINVAL;
    u32 retry;

    if (d->fw_image == 0 || d->fw.err != RTWFW_OK || d->fw.sections == 0) {
        rtw_err(d, "no firmware image to download");
        return RTW_ENOENT;
    }
    if (d->secure_boot) {
        rtw_err(d, "chip needs a secure (MSS) download, efuse 0x5EC = %02x %02x", d->efuse_sec[0],
                d->efuse_sec[1]);
        return RTW_ENOTSUP;
    }
    for (retry = 0; retry < 5; retry++) {
        d->fwdl_tries = retry + 1;
        ret = rtw_fw_download_once(d);
        if (!ret) {
            return RTW_OK;
        }
    }
    return ret;
}

/*
 * rtw89_h2c_pkt_set_hdr + rtw89_h2c_tx: a firmware command once the
 * firmware runs. AX chips ask for a receive ACK on every fourth.
 */
int
rtw_fw_h2c(rtw_dev *d, u8 cat, u8 cls, u8 func, int rack, int dack, const u8 *payload, u32 len)
{
    int ret;

    if (!d->fw_ready) {
        return RTW_EINVAL;
    }
    if ((d->h2c_seq % 4) == 0) {
        rack = 1;
    }
    ret = rtw_pci_h2c_send(d, payload, len, 1, 0, cat, cls, func,
                           (rack ? H2C_HDR_REC_ACK : 0) | (dack ? H2C_HDR_DONE_ACK : 0));
    if (!ret) {
        d->h2c_seq++;
    }
    return ret;
}

/* rtw89_mac_partial_init(include_bb false) */
int
rtw_mac_partial_init(rtw_dev *d)
{
    int ret;

    rtw_set32(d, R_AX_HCI_FUNC_EN, B_AX_HCI_TXDMA_EN | B_AX_HCI_RXDMA_EN);
    ret = rtw_mac_dmac_pre_init(d);
    if (ret) {
        return ret;
    }
    d->step = "pci mac pre-init";
    ret = rtw_pci_mac_pre_init(d);
    if (ret) {
        return ret;
    }
    return rtw_fw_download(d);
}

/* ------------------------------------------------------------- MAC init */

/* __rtw8852bx_mac_enable_bb_rf */
int
rtw8852b_mac_enable_bb_rf(rtw_dev *d)
{
    int ret;

    rtw_set8(d, R_AX_SYS_FUNC_EN, B_AX_FEN_BBRSTB | B_AX_FEN_BB_GLB_RSTN);
    rtw_mask32(d, R_AX_SPS_DIG_ON_CTRL0, B_AX_REG_ZCDC_H_MASK, 0x1);
    rtw_set32(d, R_AX_WLRF_CTRL, B_AX_AFC_AFEDIG);
    rtw_clr32(d, R_AX_WLRF_CTRL, B_AX_AFC_AFEDIG);
    rtw_set32(d, R_AX_WLRF_CTRL, B_AX_AFC_AFEDIG);

    ret = rtw_mac_write_xtal_si(d, XTAL_SI_WL_RFC_S0, 0xC7, FULL_BIT_MASK);
    if (ret) {
        return ret;
    }
    ret = rtw_mac_write_xtal_si(d, XTAL_SI_WL_RFC_S1, 0xC7, FULL_BIT_MASK);
    if (ret) {
        return ret;
    }
    rtw_wr8(d, R_AX_PHYREG_SET, PHYREG_SET_XYN_CYCLE);
    return RTW_OK;
}

/* __rtw8852bx_mac_disable_bb_rf */
int
rtw8852b_mac_disable_bb_rf(rtw_dev *d)
{
    u8 v;
    int ret;

    rtw_clr32(d, R_AX_WLRF_CTRL, B_AX_AFC_AFEDIG);
    rtw_clr8(d, R_AX_SYS_FUNC_EN, B_AX_FEN_BBRSTB | B_AX_FEN_BB_GLB_RSTN);
    ret = rtw_mac_read_xtal_si(d, XTAL_SI_WL_RFC_S0, &v);
    if (ret) {
        return ret;
    }
    ret = rtw_mac_write_xtal_si(d, XTAL_SI_WL_RFC_S0, (u8)(v & ~XTAL_SI_RF00S_EN), FULL_BIT_MASK);
    if (ret) {
        return ret;
    }
    ret = rtw_mac_read_xtal_si(d, XTAL_SI_WL_RFC_S1, &v);
    if (ret) {
        return ret;
    }
    return rtw_mac_write_xtal_si(d, XTAL_SI_WL_RFC_S1, (u8)(v & ~XTAL_SI_RF10S_EN), FULL_BIT_MASK);
}

/* sys_init_ax: dmac_func_en_ax, cmac_func_en_ax(0, true), chip_func_en_ax */
static void
rtw_mac_sys_init(rtw_dev *d)
{
    rtw_wr32(d, R_AX_DMAC_FUNC_EN,
             B_AX_MAC_FUNC_EN | B_AX_DMAC_FUNC_EN | B_AX_MAC_SEC_EN | B_AX_DISPATCHER_EN | B_AX_DLE_CPUIO_EN |
             B_AX_PKT_IN_EN | B_AX_DMAC_TBL_EN | B_AX_PKT_BUF_EN | B_AX_STA_SCH_EN | B_AX_TXPKT_CTRL_EN |
             B_AX_WD_RLS_EN | B_AX_MPDU_PROC_EN | B_AX_DMAC_CRPRT);
    rtw_wr32(d, R_AX_DMAC_CLK_EN,
             B_AX_MAC_SEC_CLK_EN | B_AX_DISPATCHER_CLK_EN | B_AX_DLE_CPUIO_CLK_EN | B_AX_PKT_IN_CLK_EN |
             B_AX_STA_SCH_CLK_EN | B_AX_TXPKT_CTRL_CLK_EN | B_AX_WD_RLS_CLK_EN | B_AX_BBRPT_CLK_EN);

    rtw_set32(d, R_AX_CK_EN,
              B_AX_CMAC_CKEN | B_AX_PHYINTF_CKEN | B_AX_CMAC_DMA_CKEN | B_AX_PTCLTOP_CKEN | B_AX_SCHEDULER_CKEN |
              B_AX_TMAC_CKEN | B_AX_RMAC_CKEN);
    rtw_set32(d, R_AX_CMAC_FUNC_EN,
              B_AX_CMAC_EN | B_AX_CMAC_TXEN | B_AX_CMAC_RXEN | B_AX_PHYINTF_EN | B_AX_CMAC_DMA_EN |
              B_AX_PTCLTOP_EN | B_AX_SCHEDULER_EN | B_AX_TMAC_EN | B_AX_RMAC_EN | B_AX_CMAC_CRPRT);

    rtw_set32(d, R_AX_SPS_DIG_ON_CTRL0, B_AX_OCP_L1_MASK);
}

static int
sta_sch_init_ax(rtw_dev *d)
{
    u32 v;
    int ret;

    ret = rtw_mac_check_mac_en(d, 0);
    if (ret) {
        return ret;
    }
    rtw_wr8(d, R_AX_SS_CTRL, (u8)(rtw_rd8(d, R_AX_SS_CTRL) | B_AX_SS_EN));
    RTW_POLL(ret, d, v, rtw_rd32(d, R_AX_SS_CTRL), v & B_AX_SS_INIT_DONE_1, 1, TRXCFG_WAIT_CNT);
    if (ret) {
        rtw_err(d, "STA scheduler init");
        return ret;
    }
    rtw_set32(d, R_AX_SS_CTRL, B_AX_SS_WARM_INIT_FLG);
    rtw_clr32(d, R_AX_SS_CTRL, B_AX_SS_NONEMPTY_SS2FINFO_EN);
    return RTW_OK;
}

static void
mpdu_proc_init_ax(rtw_dev *d)
{
    rtw_wr32(d, R_AX_ACTION_FWD0, TRXCFG_MPDU_PROC_ACT_FRWD);
    rtw_wr32(d, R_AX_TF_FWD, TRXCFG_MPDU_PROC_TF_FRWD);
    rtw_set32(d, R_AX_MPDU_PROC, B_AX_APPEND_FCS | B_AX_A_ICV_ERR);
    rtw_wr32(d, R_AX_CUT_AMSDU_CTRL, TRXCFG_MPDU_PROC_CUT_CTRL);
}

static void
sec_eng_init_ax(rtw_dev *d)
{
    u32 v = rtw_rd32(d, R_AX_SEC_ENG_CTRL);

    v |= B_AX_CLK_EN_CGCMP | B_AX_CLK_EN_WAPI | B_AX_CLK_EN_WEP_TKIP;
    v |= B_AX_SEC_TX_ENC | B_AX_SEC_RX_DEC;
    v |= B_AX_MC_DEC | B_AX_BC_DEC;
    v &= ~B_AX_TX_PARTIAL_MODE;
    rtw_wr32(d, R_AX_SEC_ENG_CTRL, v);
    rtw_wr32(d, R_AX_SEC_MPDU_PROC, rtw_rd32(d, R_AX_SEC_MPDU_PROC) | B_AX_APPEND_ICV | B_AX_APPEND_MIC);
}

/* dmac_init_ax (no preload init on RTL885xB) */
static int
dmac_init_ax(rtw_dev *d)
{
    int ret;

    d->step = "dmac init: dle";
    ret = rtw_mac_dle_init(d, RTW89_QTA_SCC, RTW89_QTA_SCC);
    if (ret) {
        return ret;
    }
    d->step = "dmac init: hfc";
    ret = rtw_mac_hfc_init(d, 1, 1, 1);
    if (ret) {
        return ret;
    }
    d->step = "dmac init: sta scheduler";
    ret = sta_sch_init_ax(d);
    if (ret) {
        return ret;
    }
    mpdu_proc_init_ax(d);
    sec_eng_init_ax(d);
    return RTW_OK;
}

static void
scheduler_init_ax(rtw_dev *d)
{
    rtw_mask32(d, R_AX_PREBKF_CFG_1, B_AX_SIFS_MACTXEN_T1_MASK, SIFS_MACTXEN_T1);
    rtw_set32(d, R_AX_SCH_EXT_CTRL, B_AX_PORT_RST_TSF_ADV);
    rtw_clr32(d, R_AX_CCA_CFG_0, B_AX_BTCCA_EN);
    rtw_mask32(d, R_AX_PREBKF_CFG_0, B_AX_PREBKF_TIME_MASK, SCH_PREBKF_24US);
}

static int
addr_cam_init_ax(rtw_dev *d)
{
    u32 v;
    u16 p;
    int ret;

    v = rtw_rd32(d, R_AX_ADDR_CAM_CTRL);
    v |= FIELD_PREP32(B_AX_ADDR_CAM_RANGE_MASK, 0x7f) | B_AX_ADDR_CAM_CLR | B_AX_ADDR_CAM_EN;
    rtw_wr32(d, R_AX_ADDR_CAM_CTRL, v);
    RTW_POLL(ret, d, p, rtw_rd16(d, R_AX_ADDR_CAM_CTRL), !(p & B_AX_ADDR_CAM_CLR), 1, TRXCFG_WAIT_CNT);
    if (ret) {
        rtw_err(d, "ADDR_CAM reset");
    }
    return ret;
}

static void
rx_fltr_init_ax(rtw_dev *d)
{
    /* every management, control and data frame type to the host */
    rtw_wr32(d, R_AX_MGNT_FLTR, RX_FLTR_FRAME_TO_HOST);
    rtw_wr32(d, R_AX_CTRL_FLTR, RX_FLTR_FRAME_TO_HOST);
    rtw_wr32(d, R_AX_DATA_FLTR, RX_FLTR_FRAME_TO_HOST);
    rtw_wr32(d, R_AX_RX_FLTR_OPT, d->rx_fltr);
    rtw_wr16(d, R_AX_PLCP_HDR_FLTR,
             (u16)(B_AX_CCK_CRC_CHK | B_AX_CCK_SIG_CHK | B_AX_LSIG_PARITY_CHK_EN | B_AX_SIGA_CRC_CHK |
                   B_AX_VHT_SU_SIGB_CRC_CHK | B_AX_VHT_MU_SIGB_CRC_CHK | B_AX_HE_SIGB_CRC_CHK));
}

static void
cca_ctrl_init_ax(rtw_dev *d)
{
    u32 v = rtw_rd32(d, R_AX_CCA_CONTROL);

    v |= B_AX_TB_CHK_BASIC_NAV | B_AX_TB_CHK_BTCCA | B_AX_TB_CHK_EDCCA | B_AX_TB_CHK_CCA_P20 |
         B_AX_SIFS_CHK_BTCCA | B_AX_SIFS_CHK_CCA_P20 | B_AX_CTN_CHK_INTRA_NAV | B_AX_CTN_CHK_BASIC_NAV |
         B_AX_CTN_CHK_BTCCA | B_AX_CTN_CHK_EDCCA | B_AX_CTN_CHK_CCA_S80 | B_AX_CTN_CHK_CCA_S40 |
         B_AX_CTN_CHK_CCA_S20 | B_AX_CTN_CHK_CCA_P20;
    v &= ~(B_AX_TB_CHK_TX_NAV | B_AX_TB_CHK_CCA_S80 | B_AX_TB_CHK_CCA_S40 | B_AX_TB_CHK_CCA_S20 |
           B_AX_SIFS_CHK_CCA_S80 | B_AX_SIFS_CHK_CCA_S40 | B_AX_SIFS_CHK_CCA_S20 | B_AX_CTN_CHK_TXNAV |
           B_AX_SIFS_CHK_EDCCA);
    rtw_wr32(d, R_AX_CCA_CONTROL, v);

    /* _patch_dis_resp_chk, RTL8852B */
    rtw_wr32(d, R_AX_RSP_CHK_SIG,
             rtw_rd32(d, R_AX_RSP_CHK_SIG) & ~(B_AX_RSP_CHK_TXNAV | B_AX_RSP_CHK_INTRA_NAV | B_AX_RSP_CHK_BASIC_NAV));
    rtw_wr32(d, R_AX_TRXPTCL_RESP_0,
             rtw_rd32(d, R_AX_TRXPTCL_RESP_0) &
                 ~(B_AX_RSP_CHK_SEC_CCA_80 | B_AX_RSP_CHK_SEC_CCA_40 | B_AX_RSP_CHK_SEC_CCA_20 |
                   B_AX_RSP_CHK_BTCCA | B_AX_RSP_CHK_EDCCA | B_AX_RSP_CHK_CCA));
}

static void
nav_spatial_tmac_init_ax(rtw_dev *d)
{
    /* nav_ctrl_init_ax */
    rtw_set32(d, R_AX_WMAC_NAV_CTL, B_AX_WMAC_PLCP_UP_NAV_EN | B_AX_WMAC_TF_UP_NAV_EN | B_AX_WMAC_NAV_UPPER_EN);
    rtw_mask32(d, R_AX_WMAC_NAV_CTL, B_AX_WMAC_NAV_UPPER_MASK, NAV_25MS);
    /* spatial_reuse_init_ax */
    rtw_clr8(d, R_AX_RX_SR_CTRL, B_AX_SR_EN);
    rtw_set8(d, R_AX_BSSID_SRC_CTRL, B_AX_PLCP_SRC_EN);
    /* tmac_init_ax */
    rtw_clr32(d, R_AX_MAC_LOOPBACK, B_AX_MACLBK_EN);
    rtw_mask32(d, R_AX_TCR0, B_AX_TCR_UDF_THSD_MASK, TCR_UDF_THSD);
    rtw_mask32(d, R_AX_TXD_FIFO_CTRL, B_AX_TXDFIFO_HIGH_MCS_THRE_MASK, TXDFIFO_HIGH_MCS_THRE);
    rtw_mask32(d, R_AX_TXD_FIFO_CTRL, B_AX_TXDFIFO_LOW_MCS_THRE_MASK, TXDFIFO_LOW_MCS_THRE);
}

static void
trxptcl_init_ax(rtw_dev *d)
{
    u32 v = rtw_rd32(d, R_AX_TRXPTCL_RESP_0);

    v = rtw_replace32(v, WMAC_SPEC_SIFS_CCK, B_AX_WMAC_SPEC_SIFS_CCK_MASK);
    v = rtw_replace32(v, WMAC_SPEC_SIFS_OFDM_52B, B_AX_WMAC_SPEC_SIFS_OFDM_MASK);
    rtw_wr32(d, R_AX_TRXPTCL_RESP_0, v);
    rtw_set32(d, R_AX_RXTRIG_TEST_USER_2, B_AX_RXTRIG_FCSCHK_EN);
    /* rtw8852b_rrsr_cfgs */
    rtw_mask32(d, R_AX_TRXPTCL_RRSR_CTL_0, B_AX_WMAC_RESP_REF_RATE_SEL, 0);
    rtw_mask32(d, R_AX_TRXPTCL_RRSR_CTL_0, B_AX_WMAC_RESP_RSC_MASK, 2);
}

static void
rmac_init_ax(rtw_dev *d)
{
    u32 v, rx_qta, rx_max_len;
    u16 w;
    int ret;

    /* rst_bacam */
    rtw_mask32(d, R_AX_RESPBA_CAM_CTRL, B_AX_BACAM_RST_MASK, S_AX_BACAM_RST_ALL);
    RTW_POLL(ret, d, v, rtw_rd32_mask(d, R_AX_RESPBA_CAM_CTRL, B_AX_BACAM_RST_MASK), v == 0, 1, 1000);
    if (ret) {
        rtw_info(d, "failed to reset BA CAM");
    }
    rtw_set8(d, R_AX_RESPBA_CAM_CTRL, B_AX_SSN_SEL);

    w = rtw_rd16(d, R_AX_DLK_PROTECT_CTL);
    w = (u16)rtw_replace32(w, 15, B_AX_RX_DLK_DATA_TIME_MASK);  /* TRXCFG_RMAC_DATA_TO */
    w = (u16)rtw_replace32(w, 32, B_AX_RX_DLK_CCA_TIME_MASK);   /* TRXCFG_RMAC_CCA_TO */
    rtw_wr16(d, R_AX_DLK_PROTECT_CTL, w);

    rtw_mask8(d, R_AX_RCR, B_AX_CH_EN_MASK, 0x1);

    rx_qta = d->c0_rx_qta < 127 ? d->c0_rx_qta : 127;           /* PLD_RLS_MAX_PG */
    rx_max_len = rx_qta * d->ple_pg_size;
    if (rx_max_len > 11454 + 512) {                             /* RX_SPEC_MAX_LEN */
        rx_max_len = 11454 + 512;
    }
    rx_max_len /= 512;                                          /* RX_MAX_LEN_UNIT */
    rtw_mask32(d, R_AX_RX_FLTR_OPT, B_AX_RX_MPDU_MAX_LEN_MASK, rx_max_len);

    rtw_clr8(d, R_AX_PLCP_HDR_FLTR, B_AX_VHT_SU_SIGB_CRC_CHK);
}

static void
cmac_com_ptcl_dma_init_ax(rtw_dev *d)
{
    u32 v;

    /* cmac_com_init_ax */
    v = rtw_rd32(d, R_AX_TX_SUB_CARRIER_VALUE);
    v = rtw_replace32(v, 0, B_AX_TXSC_20M_MASK);
    v = rtw_replace32(v, 0, B_AX_TXSC_40M_MASK);
    v = rtw_replace32(v, 0, B_AX_TXSC_80M_MASK);
    rtw_wr32(d, R_AX_TX_SUB_CARRIER_VALUE, v);
    rtw_mask32(d, R_AX_PTCL_RRSR1, B_AX_RRSR_RATE_EN_MASK, RRSR_OFDM_CCK_EN);

    /* ptcl_init_ax, PCIe, MAC 0 */
    v = rtw_rd32(d, R_AX_SIFS_SETTING);
    v = rtw_replace32(v, S_AX_CTS2S_TH_1K, B_AX_HW_CTS2SELF_PKT_LEN_TH_MASK);
    v = rtw_replace32(v, S_AX_CTS2S_TH_SEC_256B, B_AX_HW_CTS2SELF_PKT_LEN_TH_TWW_MASK);
    v |= B_AX_HW_CTS2SELF_EN;
    rtw_wr32(d, R_AX_SIFS_SETTING, v);
    v = rtw_rd32(d, R_AX_PTCL_FSM_MON);
    v = rtw_replace32(v, S_AX_PTCL_TO_2MS, B_AX_PTCL_TX_ARB_TO_THR_MASK);
    v &= ~B_AX_PTCL_TX_ARB_TO_MODE;
    rtw_wr32(d, R_AX_PTCL_FSM_MON, v);
    rtw_set8(d, R_AX_PTCL_COMMON_SETTING_0, (u8)(B_AX_CMAC_TX_MODE_0 | B_AX_CMAC_TX_MODE_1));
    rtw_clr8(d, R_AX_PTCL_COMMON_SETTING_0,
             (u8)(B_AX_PTCL_TRIGGER_SS_EN_0 | B_AX_PTCL_TRIGGER_SS_EN_1 | B_AX_PTCL_TRIGGER_SS_EN_UL));
    rtw_mask8(d, R_AX_PTCLRPT_FULL_HDL, B_AX_SPE_RPT_PATH_MASK, FWD_TO_WLCPU);
    rtw_mask32(d, R_AX_AGG_LEN_VHT_0, B_AX_AMPDU_MAX_LEN_VHT_MASK, 0x3FF80);

    /* cmac_dma_init_ax */
    rtw_clr8(d, R_AX_RXDMA_CTRL_0, RX_FULL_MODE);
}

/* cmac_init_ax(0) */
static int
cmac_init_ax(rtw_dev *d)
{
    int ret;

    ret = rtw_mac_check_mac_en(d, 1);
    if (ret) {
        return ret;
    }
    scheduler_init_ax(d);
    d->step = "cmac init: addr cam";
    ret = addr_cam_init_ax(d);
    if (ret) {
        return ret;
    }
    rx_fltr_init_ax(d);
    cca_ctrl_init_ax(d);
    nav_spatial_tmac_init_ax(d);
    trxptcl_init_ax(d);
    rmac_init_ax(d);
    cmac_com_ptcl_dma_init_ax(d);
    return RTW_OK;
}

/* enable_imr_ax for DMAC and CMAC 0, with rtw8852b_imr_info */
static void
enable_imr_ax(rtw_dev *d)
{
    /* DMAC */
    rtw_clr32(d, R_AX_WDRLS_ERR_IMR, B_AX_WDRLS_IMR_EN_CLR);
    rtw_set32(d, R_AX_WDRLS_ERR_IMR, B_AX_WDRLS_IMR_SET);
    rtw_set32(d, R_AX_SEC_DEBUG, B_AX_IMR_ERROR);
    rtw_clr32(d, R_AX_MPDU_TX_ERR_IMR,
              B_AX_TX_GET_ERRPKTID_INT_EN | B_AX_TX_NXT_ERRPKTID_INT_EN | B_AX_TX_MPDU_SIZE_ZERO_INT_EN |
              B_AX_TX_OFFSET_ERR_INT_EN | B_AX_TX_HDR3_SIZE_ERR_INT_EN);
    rtw_set32(d, R_AX_MPDU_TX_ERR_IMR, 0);
    rtw_clr32(d, R_AX_MPDU_RX_ERR_IMR, B_AX_GETPKTID_ERR_INT_EN | B_AX_MHDRLEN_ERR_INT_EN | B_AX_RPT_ERR_INT_EN);
    rtw_set32(d, R_AX_MPDU_RX_ERR_IMR, 0);
    rtw_clr32(d, R_AX_STA_SCHEDULER_ERR_IMR,
              B_AX_SEARCH_HANG_TIMEOUT_INT_EN | B_AX_RPT_HANG_TIMEOUT_INT_EN | B_AX_PLE_B_PKTID_ERR_INT_EN);
    rtw_set32(d, R_AX_STA_SCHEDULER_ERR_IMR, B_AX_STA_SCHEDULER_IMR_SET);
    rtw_clr32(d, R_AX_TXPKTCTL_ERR_IMR_ISR, B_AX_TXPKTCTL_IMR_B0_CLR);
    rtw_set32(d, R_AX_TXPKTCTL_ERR_IMR_ISR, B_AX_TXPKTCTL_IMR_B0_SET);
    rtw_clr32(d, R_AX_TXPKTCTL_ERR_IMR_ISR_B1, B_AX_TXPKTCTL_IMR_B1_CLR);
    rtw_set32(d, R_AX_TXPKTCTL_ERR_IMR_ISR_B1, B_AX_TXPKTCTL_IMR_B1_SET);
    rtw_clr32(d, R_AX_WDE_ERR_IMR, B_AX_WDE_IMR_CLR);
    rtw_set32(d, R_AX_WDE_ERR_IMR, B_AX_WDE_IMR_SET);
    rtw_clr32(d, R_AX_PLE_ERR_IMR, B_AX_PLE_IMR_CLR);
    rtw_set32(d, R_AX_PLE_ERR_IMR, B_AX_PLE_IMR_SET);
    rtw_set32(d, R_AX_PKTIN_ERR_IMR, B_AX_PKTIN_GETPKTID_ERR_INT_EN);
    rtw_clr32(d, R_AX_HOST_DISPATCHER_ERR_IMR, B_AX_HOST_DISP_IMR_CLR);
    rtw_set32(d, R_AX_HOST_DISPATCHER_ERR_IMR, B_AX_HOST_DISP_IMR_SET);
    rtw_clr32(d, R_AX_CPU_DISPATCHER_ERR_IMR, B_AX_CPU_DISP_IMR_CLR);
    rtw_set32(d, R_AX_CPU_DISPATCHER_ERR_IMR, B_AX_CPU_DISP_IMR_SET);
    rtw_clr32(d, R_AX_OTHER_DISPATCHER_ERR_IMR, B_AX_OTHER_DISP_IMR_CLR);
    rtw_set32(d, R_AX_OTHER_DISPATCHER_ERR_IMR, 0);
    rtw_clr32(d, R_AX_CPUIO_ERR_IMR, B_AX_CPUIO_IMR_CLR);
    rtw_set32(d, R_AX_CPUIO_ERR_IMR, B_AX_CPUIO_IMR_SET);
    rtw_set32(d, R_AX_BBRPT_COM_ERR_IMR_ISR, B_AX_BBRPT_COM_NULL_PLPKTID_ERR_INT_EN);
    rtw_clr32(d, R_AX_BBRPT_CHINFO_ERR_IMR_ISR, B_AX_BBRPT_CHINFO_IMR_CLR);
    rtw_set32(d, R_AX_BBRPT_CHINFO_ERR_IMR_ISR, 0);
    rtw_set32(d, R_AX_BBRPT_DFS_ERR_IMR_ISR, B_AX_BBRPT_DFS_TO_ERR_INT_EN);
    rtw_set32(d, R_AX_LA_ERRFLAG, B_AX_LA_IMR_DATA_LOSS_ERR);

    /* CMAC 0 */
    rtw_clr32(d, R_AX_SCHEDULE_ERR_IMR, B_AX_SORT_NON_IDLE_ERR_INT_EN | B_AX_FSM_TIMEOUT_ERR_INT_EN);
    rtw_set32(d, R_AX_SCHEDULE_ERR_IMR, B_AX_FSM_TIMEOUT_ERR_INT_EN);
    rtw_clr32(d, R_AX_PTCL_IMR0, B_AX_PTCL_IMR_CLR_ALL);
    rtw_set32(d, R_AX_PTCL_IMR0, B_AX_PTCL_IMR_SET);
    rtw_clr32(d, R_AX_DLE_CTRL, B_AX_DLE_IMR_CLR);
    rtw_set32(d, R_AX_DLE_CTRL, B_AX_DLE_IMR_SET);
    rtw_clr32(d, R_AX_PHYINFO_ERR_IMR, 0);
    rtw_set32(d, R_AX_PHYINFO_ERR_IMR, 0);
    rtw_clr32(d, R_AX_RMAC_ERR_ISR, B_AX_RMAC_IMR_CLR);
    rtw_set32(d, R_AX_RMAC_ERR_ISR, B_AX_RMAC_IMR_SET);
    rtw_clr32(d, R_AX_TMAC_ERR_IMR_ISR, B_AX_TMAC_IMR_CLR);
    rtw_set32(d, R_AX_TMAC_ERR_IMR_ISR, B_AX_TMAC_IMR_SET);
}

/* trx_init_ax */
static int
rtw_mac_trx_init(rtw_dev *d)
{
    int ret;

    ret = dmac_init_ax(d);
    if (ret) {
        return ret;
    }
    d->step = "cmac init";
    ret = cmac_init_ax(d);
    if (ret) {
        return ret;
    }
    d->step = "imr";
    ret = rtw_mac_check_mac_en(d, 0);
    if (!ret) {
        ret = rtw_mac_check_mac_en(d, 1);
    }
    if (ret) {
        return ret;
    }
    enable_imr_ax(d);
    /* err_imr_ctrl_ax(true) */
    rtw_wr32(d, R_AX_DMAC_ERR_IMR, DMAC_ERR_IMR_EN);
    rtw_wr32(d, R_AX_CMAC_ERR_IMR, CMAC0_ERR_IMR_EN);
    /* set_host_rpr_ax, PCIe */
    rtw_mask32(d, R_AX_WDRLS_CFG, B_AX_WDRLS_MODE_MASK, RTW89_RPR_MODE_POH);
    rtw_set32(d, R_AX_RLSRPT0_CFG0, B_AX_RLSRPT0_FLTR_MAP_MASK);
    rtw_mask32(d, R_AX_RLSRPT0_CFG1, B_AX_RLSRPT0_AGGNUM_MASK, 30);
    rtw_mask32(d, R_AX_RLSRPT0_CFG1, B_AX_RLSRPT0_TO_MASK, 255);
    return RTW_OK;
}

/*
 * rtw89_mac_init without the early H2Cs: partial init (firmware download),
 * BB/RF enable, sys init, trx init, PCIe post init.
 */
int
rtw_mac_init(rtw_dev *d)
{
    int ret;

    ret = rtw_mac_partial_init(d);
    if (ret) {
        return ret;
    }
    d->step = "enable bb rf";
    ret = rtw8852b_mac_enable_bb_rf(d);
    if (ret) {
        return ret;
    }
    d->step = "sys init";
    rtw_mac_sys_init(d);
    ret = rtw_mac_trx_init(d);
    if (ret) {
        return ret;
    }
    d->step = "pci mac post-init";
    ret = rtw_pci_mac_post_init(d);
    if (ret) {
        return ret;
    }
    /* rtw89_fw_h2c_set_ofld_cfg (no early H2Cs are queued at this point) */
    d->step = "h2c ofld cfg";
    {
        static const u8 cfg[8] = { 0x09, 0x00, 0x00, 0x00, 0x5e, 0x00, 0x00, 0x00 };

        ret = rtw_fw_h2c(d, H2C_CAT_MAC, H2C_CL_MAC_FW_OFLD, H2C_FUNC_OFLD_CFG, 0, 1, cfg, sizeof(cfg));
    }
    return ret;
}
