/*
 * hw.c - the HDMI receiver hardware layer (stages 1 and 2)
 *
 * Ported from mainline Linux drivers/media/platform/synopsys/hdmirx/
 * snps_hdmirx.c (Copyright (C) 2025 Collabora, Ltd.; Shreeya Patel, Dmitry
 * Osipenko; Rockchip Electronics; GPL-2.0): the init, EDID, HPD, PHY,
 * controller and signal-lock sequences and the timing read-out follow it
 * step by step. What differs:
 *
 * - No interrupt is connected. Where Linux waits for an interrupt (PHY
 *   CR-para read/write done, timer base locked, AVI infoframe received) this
 *   polls the raw status bit; the mask registers stay 0. Signal changes are
 *   found by polling the lock status and the active size.
 * - One system thread does every register access, so no lock is needed
 *   around them; the 5V detect DPC only wakes it.
 * - HPD polarity: hpd-trigger-level from _DSD, or HpdLevelOverride in Device
 *   Parameters. Without the override, if a source is attached and no TMDS
 *   clock arrives within HRX_HPD_TRY_MS, the other level is tried once.
 *
 * Everything the thread learns goes into Device Parameters (see README).
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "hdmirx.h"
#include "hdmirx_regs.h"
#include "hdmirx_guard.h"

static VOID HrxStreamStop(_In_ PHRX_DEVICE Dev);

#define CRU_CLKSEL_CON(x)       (0x300 + (x) * 4)
#define CRU_CLKGATE_CON(x)      (0x800 + (x) * 4)
#define CRU_SOFTRST_CON(x)      (0xA00 + (x) * 4)
#define GATE61_PCLK_HDMIRX      (1u << 10)
#define SRST61_A_HDMIRX         (1u << 9)

#define PMU_REPAIR_STATUS       0x290
#define PD_VO1_ON               (1u << 18)

#define HRX_POLL_MS             250
#define HRX_HPD_TRY_MS          8000
#define HRX_LOCK_RETRY_MS       2000
#define HRX_START_RETRY_MS      2000
#define HRX_MODE_CHECK_MS       1000

/* snps_hdmirx.c: clk_hdmirx_ref, which mainline assumes */
#define HRX_IREF_CLK_HZ         428571429u

/* hdmi-4k-300mhz EDID produced by the v4l2-ctl tool (snps_hdmirx.c). */
static const UCHAR g_Edid4k30[] = {
    0x00, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00,
    0x31, 0xd8, 0x34, 0x12, 0x00, 0x00, 0x00, 0x00,
    0x22, 0x1a, 0x01, 0x03, 0x80, 0x60, 0x36, 0x78,
    0x0f, 0xee, 0x91, 0xa3, 0x54, 0x4c, 0x99, 0x26,
    0x0f, 0x50, 0x54, 0x2f, 0xcf, 0x00, 0x31, 0x59,
    0x45, 0x59, 0x81, 0x80, 0x81, 0x40, 0x90, 0x40,
    0x95, 0x00, 0xa9, 0x40, 0xb3, 0x00, 0x04, 0x74,
    0x00, 0x30, 0xf2, 0x70, 0x5a, 0x80, 0xb0, 0x58,
    0x8a, 0x00, 0xc0, 0x1c, 0x32, 0x00, 0x00, 0x1e,
    0x00, 0x00, 0x00, 0xfd, 0x00, 0x18, 0x55, 0x18,
    0x87, 0x1e, 0x00, 0x0a, 0x20, 0x20, 0x20, 0x20,
    0x20, 0x20, 0x00, 0x00, 0x00, 0xfc, 0x00, 0x68,
    0x64, 0x6d, 0x69, 0x2d, 0x34, 0x6b, 0x2d, 0x33,
    0x30, 0x30, 0x0a, 0x20, 0x00, 0x00, 0x00, 0x10,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0xc5,

    0x02, 0x03, 0x40, 0xf1, 0x4f, 0x5f, 0x5e, 0x5d,
    0x10, 0x1f, 0x04, 0x13, 0x22, 0x21, 0x20, 0x05,
    0x14, 0x02, 0x11, 0x01, 0x23, 0x09, 0x07, 0x07,
    0x83, 0x01, 0x00, 0x00, 0x6d, 0x03, 0x0c, 0x00,
    0x10, 0x00, 0x00, 0x3c, 0x21, 0x00, 0x60, 0x01,
    0x02, 0x03, 0x67, 0xd8, 0x5d, 0xc4, 0x01, 0x00,
    0x00, 0x00, 0xe2, 0x00, 0xca, 0xe3, 0x05, 0x00,
    0x00, 0xe3, 0x06, 0x01, 0x00, 0xe2, 0x0d, 0x5f,
    0xa3, 0x66, 0x00, 0xa0, 0xf0, 0x70, 0x1f, 0x80,
    0x30, 0x20, 0x35, 0x00, 0xc0, 0x1c, 0x32, 0x00,
    0x00, 0x1e, 0x1a, 0x36, 0x80, 0xa0, 0x70, 0x38,
    0x1f, 0x40, 0x30, 0x20, 0x35, 0x00, 0xc0, 0x1c,
    0x32, 0x00, 0x00, 0x1a, 0x1a, 0x1d, 0x00, 0x80,
    0x51, 0xd0, 0x1c, 0x20, 0x40, 0x80, 0x35, 0x00,
    0xc0, 0x1c, 0x32, 0x00, 0x00, 0x1c, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xa1,
};

/*
 * EdidProfile 0 (default): the same EDID with 1920x1080p60 (CTA-861 VIC 16)
 * as the preferred timing and the native VIC, 3840x2160p30 as the second
 * detailed timing, the standard timings set to common 60 Hz modes (1920x1080,
 * 1280x720, 1600x900, 1680x1050, 1440x900, 1280x1024, 1280x800, 1600x1200)
 * and the name "TaishanPi 4M". EdidProfile 1: mainline's EDID unchanged.
 */
static const UCHAR g_Edid1080p60[] = {
    0x00, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00,
    0x31, 0xd8, 0x34, 0x12, 0x00, 0x00, 0x00, 0x00,
    0x22, 0x1a, 0x01, 0x03, 0x80, 0x60, 0x36, 0x78,
    0x0f, 0xee, 0x91, 0xa3, 0x54, 0x4c, 0x99, 0x26,
    0x0f, 0x50, 0x54, 0x2f, 0xcf, 0x00, 0xd1, 0xc0,
    0x81, 0xc0, 0xa9, 0xc0, 0xb3, 0x00, 0x95, 0x00,
    0x81, 0x80, 0x81, 0x00, 0xa9, 0x40, 0x02, 0x3a,
    0x80, 0x18, 0x71, 0x38, 0x2d, 0x40, 0x58, 0x2c,
    0x45, 0x00, 0xc0, 0x1c, 0x32, 0x00, 0x00, 0x1e,
    0x00, 0x00, 0x00, 0xfd, 0x00, 0x18, 0x55, 0x18,
    0x87, 0x1e, 0x00, 0x0a, 0x20, 0x20, 0x20, 0x20,
    0x20, 0x20, 0x00, 0x00, 0x00, 0xfc, 0x00, 0x54,
    0x61, 0x69, 0x73, 0x68, 0x61, 0x6e, 0x50, 0x69,
    0x20, 0x34, 0x4d, 0x0a, 0x04, 0x74, 0x00, 0x30,
    0xf2, 0x70, 0x5a, 0x80, 0xb0, 0x58, 0x8a, 0x00,
    0xc0, 0x1c, 0x32, 0x00, 0x00, 0x1e, 0x01, 0x1f,
    0x02, 0x03, 0x40, 0xf1, 0x4f, 0x90, 0x5f, 0x5e,
    0x5d, 0x1f, 0x04, 0x13, 0x22, 0x21, 0x20, 0x05,
    0x14, 0x02, 0x11, 0x01, 0x23, 0x09, 0x07, 0x07,
    0x83, 0x01, 0x00, 0x00, 0x6d, 0x03, 0x0c, 0x00,
    0x10, 0x00, 0x00, 0x3c, 0x21, 0x00, 0x60, 0x01,
    0x02, 0x03, 0x67, 0xd8, 0x5d, 0xc4, 0x01, 0x00,
    0x00, 0x00, 0xe2, 0x00, 0xca, 0xe3, 0x05, 0x00,
    0x00, 0xe3, 0x06, 0x01, 0x00, 0xe2, 0x0d, 0x5f,
    0xa3, 0x66, 0x00, 0xa0, 0xf0, 0x70, 0x1f, 0x80,
    0x30, 0x20, 0x35, 0x00, 0xc0, 0x1c, 0x32, 0x00,
    0x00, 0x1e, 0x1a, 0x36, 0x80, 0xa0, 0x70, 0x38,
    0x1f, 0x40, 0x30, 0x20, 0x35, 0x00, 0xc0, 0x1c,
    0x32, 0x00, 0x00, 0x1a, 0x1a, 0x1d, 0x00, 0x80,
    0x51, 0xd0, 0x1c, 0x20, 0x40, 0x80, 0x35, 0x00,
    0xc0, 0x1c, 0x32, 0x00, 0x00, 0x1c, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x21,
};

/* ---- register access ----------------------------------------------------- */

static __inline ULONG
HrxRead(_In_ volatile UCHAR *Base, _In_ ULONG Offset)
{
    return READ_REGISTER_ULONG((volatile ULONG *)(Base + Offset));
}

static __inline VOID
HrxWrite(_In_ volatile UCHAR *Base, _In_ ULONG Offset, _In_ ULONG Value)
{
    WRITE_REGISTER_ULONG((volatile ULONG *)(Base + Offset), Value);
}

#define RD(dev, reg)        HrxRead((dev)->Mmio, (reg))
#define WR(dev, reg, val)   HrxWrite((dev)->Mmio, (reg), (val))

static VOID
HrxUpdate(_In_ PHRX_DEVICE Dev, _In_ ULONG Reg, _In_ ULONG Mask, _In_ ULONG Data)
{
    ULONG v = RD(Dev, Reg) & ~Mask;

    WR(Dev, Reg, v | (Data & Mask));
}

/* Interrupt status = clear register - 8; read it, then clear. */
static VOID
HrxClearInt(_In_ PHRX_DEVICE Dev, _In_ ULONG ClearReg, _In_ ULONG Val)
{
    (VOID)RD(Dev, ClearReg - 0x8);
    WR(Dev, ClearReg, Val);
}

static VOID
HrxSleepMs(_In_ ULONG Ms)
{
    LARGE_INTEGER t;

    t.QuadPart = -10LL * 1000 * Ms;
    KeDelayExecutionThread(KernelMode, FALSE, &t);
}

static ULONGLONG
HrxNowMs(VOID)
{
    return KeQueryInterruptTime() / 10000;
}

/* Poll Reg until (value & Mask) == Expect, about Us microseconds at most. */
static BOOLEAN
HrxPoll(_In_ volatile UCHAR *Base, _In_ ULONG Reg, _In_ ULONG Mask, _In_ ULONG Expect, _In_ ULONG Us)
{
    ULONG i;

    for (i = 0; i <= Us; i += 10) {
        if ((HrxRead(Base, Reg) & Mask) == Expect) {
            return TRUE;
        }
        KeStallExecutionProcessor(10);
    }
    return FALSE;
}

/* ---- 5V detect --------------------------------------------------------------- */

BOOLEAN
HrxHwSourcePresent(_In_ PHRX_DEVICE Dev)
{
    ULONG level;

    if (Dev->Gpio2 == NULL) {
        return FALSE;
    }
    level = (HrxRead(Dev->Gpio2, HRX_GPIO_EXT_PORT) >> HRX_DET_PIN) & 1;
    return Dev->DetActiveLow ? (level == 0) : (level != 0);
}

/* tx_5v_power_present(): 7 of 10 samples 1 ms apart. */
static BOOLEAN
HrxTx5v(_In_ PHRX_DEVICE Dev)
{
    ULONG i, cnt = 0;

    for (i = 0; i < 10; i++) {
        KeStallExecutionProcessor(1000);
        if (HrxHwSourcePresent(Dev)) {
            cnt++;
        }
        if (cnt >= 7) {
            return TRUE;
        }
    }
    return FALSE;
}

/* ---- PHY CR-para interface, polled -------------------------------------------- */

static NTSTATUS
HrxPhyRead(_In_ PHRX_DEVICE Dev, _In_ ULONG PhyReg, _Out_ ULONG *Val)
{
    ULONG status;

    *Val = 0;
    HrxClearInt(Dev, MAINUNIT_2_INT_CLEAR, 0xffffffff);
    WR(Dev, PHYCREG_CONFIG1, PhyReg);
    WR(Dev, PHYCREG_CONTROL, PHYCREG_CR_PARA_READ_P);
    if (!HrxPoll(Dev->Mmio, MAINUNIT_2_INT_STATUS, PHYCREG_CR_READ_DONE, PHYCREG_CR_READ_DONE, 20000)) {
        return STATUS_IO_TIMEOUT;
    }
    status = RD(Dev, PHYCREG_STATUS);
    HrxClearInt(Dev, MAINUNIT_2_INT_CLEAR, PHYCREG_CR_READ_DONE);
    if (!(status & PHYCREG_CR_PARA_DATAVALID)) {
        return STATUS_DEVICE_DATA_ERROR;
    }
    *Val = status & PHYCREG_CR_PARA_RD_DATA_MASK;
    return STATUS_SUCCESS;
}

static NTSTATUS
HrxPhyWrite(_In_ PHRX_DEVICE Dev, _In_ ULONG PhyReg, _In_ ULONG Val)
{
    HrxClearInt(Dev, MAINUNIT_2_INT_CLEAR, 0xffffffff);
    WR(Dev, PHYCREG_CONFIG1, PhyReg);
    WR(Dev, PHYCREG_CONFIG2, Val);
    WR(Dev, PHYCREG_CONTROL, PHYCREG_CR_PARA_WRITE_P);
    if (!HrxPoll(Dev->Mmio, MAINUNIT_2_INT_STATUS, PHYCREG_CR_WRITE_DONE, PHYCREG_CR_WRITE_DONE, 20000)) {
        return STATUS_IO_TIMEOUT;
    }
    HrxClearInt(Dev, MAINUNIT_2_INT_CLEAR, PHYCREG_CR_WRITE_DONE);
    return STATUS_SUCCESS;
}

/* ---- HPD and EDID -------------------------------------------------------------- */

static VOID
HrxHpd(_In_ PHRX_DEVICE Dev, _In_ BOOLEAN En)
{
    HrxUpdate(Dev, SCDC_CONFIG, HPDLOW, En ? 0 : HPDLOW);
    WR(Dev, CORE_CONFIG, Dev->Rx.HpdLevel ? (ULONG)En : (ULONG)!En);
    if (En) {
        Dev->Rx.HpdSince = HrxNowMs();
    } else {
        /* 100 ms per the HDMI spec, plus 43 ms of internal delay */
        HrxSleepMs(143);
    }
}

static VOID
HrxWriteEdid(_In_ PHRX_DEVICE Dev, _In_reads_bytes_(Len) const UCHAR *Edid, _In_ ULONG Len)
{
    ULONG i, bad = 0;

    HrxUpdate(Dev, DMA_CONFIG11, EDID_READ_EN_MASK | EDID_WRITE_EN_MASK | EDID_SLAVE_ADDR_MASK,
              EDID_READ_EN(0) | EDID_WRITE_EN(1) | EDID_SLAVE_ADDR(0x50));
    for (i = 0; i < Len; i++) {
        WR(Dev, DMA_CONFIG10, Edid[i]);
    }

    /* Read it back once, for the log. */
    HrxUpdate(Dev, DMA_CONFIG11, EDID_READ_EN_MASK | EDID_WRITE_EN_MASK,
              EDID_READ_EN(1) | EDID_WRITE_EN(0));
    for (i = 0; i < Len; i++) {
        if ((RD(Dev, DMA_STATUS14) & 0xff) != Edid[i]) {
            bad++;
        }
    }

    /* Both enables must go back to 0, or other register accesses suffer. */
    HrxUpdate(Dev, DMA_CONFIG11, EDID_READ_EN_MASK | EDID_WRITE_EN_MASK,
              EDID_READ_EN(0) | EDID_WRITE_EN(0));

    HrxWriteDiagDword(Dev, L"EdidBytes", Len);
    HrxWriteDiagDword(Dev, L"EdidReadbackMismatch", bad);
}

/* ---- init, PHY, controller ----------------------------------------------------- */

static VOID
HrxDisableAllInterrupts(_In_ PHRX_DEVICE Dev)
{
    static const ULONG masks[] = {
        MAINUNIT_0_INT_MASK_N, MAINUNIT_1_INT_MASK_N, MAINUNIT_2_INT_MASK_N,
        AVPUNIT_0_INT_MASK_N, AVPUNIT_1_INT_MASK_N, PKT_0_INT_MASK_N,
        PKT_1_INT_MASK_N, PKT_2_INT_MASK_N, SCDC_INT_MASK_N, CEC_INT_MASK_N,
    };
    static const ULONG clears[] = {
        MAINUNIT_0_INT_CLEAR, MAINUNIT_1_INT_CLEAR, MAINUNIT_2_INT_CLEAR,
        AVPUNIT_0_INT_CLEAR, AVPUNIT_1_INT_CLEAR, PKT_0_INT_CLEAR, PKT_1_INT_CLEAR,
        PKT_2_INT_CLEAR, SCDC_INT_CLEAR, HDCP_INT_CLEAR, HDCP_1_INT_CLEAR, CEC_INT_CLEAR,
    };
    ULONG i;

    for (i = 0; i < ARRAYSIZE(masks); i++) {
        WR(Dev, masks[i], 0);
    }
    for (i = 0; i < ARRAYSIZE(clears); i++) {
        HrxClearInt(Dev, clears[i], 0xffffffff);
    }
}

/* hdmirx_init(), with the "broken interrupt" probe as a polled CR-para read. */
static VOID
HrxInit(_In_ PHRX_DEVICE Dev)
{
    ULONG val = 0;
    NTSTATUS st;

    HrxUpdate(Dev, PHY_CONFIG, PHY_RESET | PHY_PDDQ, 0);
    if (Dev->Vo1Grf != NULL) {
        HrxWrite(Dev->Vo1Grf, VO1_GRF_VO1_CON2,
                 (HDMIRX_SDAIN_MSK | HDMIRX_SCLIN_MSK) | ((HDMIRX_SDAIN_MSK | HDMIRX_SCLIN_MSK) << 16));
    }
    WR(Dev, PHYCREG_CONFIG0, 0x3);
    st = HrxPhyRead(Dev, HDMIPCS_DIG_CTRL_PATH_MAIN_FSM_FSM_CONFIG, &val);
    HrxWriteDiagDword(Dev, L"CrReadStatus", (ULONG)st);
    HrxWriteDiagDword(Dev, L"CrReadValue", val);
    HRX_LOG("CR-para read: 0x%08x, value 0x%04x", st, val);

    HrxDisableAllInterrupts(Dev);
}

static VOID
HrxTmdsClkRatio(_In_ PHRX_DEVICE Dev)
{
    ULONG v = RD(Dev, SCDC_REGBANK_STATUS1);

    HrxUpdate(Dev, PHY_CONFIG, TMDS_CLOCK_RATIO, (v & SCDC_TMDSBITCLKRATIO) ? TMDS_CLOCK_RATIO : 0);
}

static ULONG
HrxPhyConfig(_In_ PHRX_DEVICE Dev)
{
    static const ULONG anaNc[] = { 2, 3, 2, 2, 3, 2, 0, 1, 0, 0 };
    ULONG i, errors = 0;

    HrxClearInt(Dev, SCDC_INT_CLEAR, 0xffffffff);
    HrxUpdate(Dev, SCDC_INT_MASK_N, SCDCTMDSCCFG_CHG, 0);   /* polled, not SCDCTMDSCCFG_CHG */
    HrxUpdate(Dev, PHY_CONFIG, REFFREQ_SEL_MASK, REFFREQ_SEL(0));   /* cr_para 24 MHz */
    HrxUpdate(Dev, PHY_CONFIG, RXDATA_WIDTH, RXDATA_WIDTH);
    HrxUpdate(Dev, PHY_CONFIG, PHY_RESET, PHY_RESET);
    KeStallExecutionProcessor(110);
    HrxUpdate(Dev, PHY_CONFIG, PHY_RESET, 0);
    KeStallExecutionProcessor(110);
    WR(Dev, PHYCREG_CONFIG0, 0x3);

    if (Dev->SysGrf == NULL ||
        !HrxPoll(Dev->SysGrf, SYS_GRF_SOC_STATUS1, HDMIRXPHY_SRAM_INIT_DONE, HDMIRXPHY_SRAM_INIT_DONE, 10000)) {
        errors |= 1;
    }
    if (Dev->SysGrf != NULL) {
        HrxWrite(Dev->SysGrf, SYS_GRF_SOC_CON1, (HDMIRXPHY_SRAM_EXT_LD_DONE << 16) | HDMIRXPHY_SRAM_EXT_LD_DONE);
    }
    for (i = 0; i < ARRAYSIZE(anaNc); i++) {
        if (!NT_SUCCESS(HrxPhyWrite(Dev, SUP_DIG_ANA_CREGS_SUP_ANA_NC, anaNc[i]))) {
            errors |= 2;
        }
    }
    if (!NT_SUCCESS(HrxPhyWrite(Dev, HDMIPCS_DIG_CTRL_PATH_MAIN_FSM_RATE_CALC_HDMI14_CDR_SETTING_3_REG,
                                CDR_SETTING_BOUNDARY_3_DEFAULT)) ||
        !NT_SUCCESS(HrxPhyWrite(Dev, HDMIPCS_DIG_CTRL_PATH_MAIN_FSM_RATE_CALC_HDMI14_CDR_SETTING_4_REG,
                                CDR_SETTING_BOUNDARY_4_DEFAULT)) ||
        !NT_SUCCESS(HrxPhyWrite(Dev, HDMIPCS_DIG_CTRL_PATH_MAIN_FSM_RATE_CALC_HDMI14_CDR_SETTING_5_REG,
                                CDR_SETTING_BOUNDARY_5_DEFAULT)) ||
        !NT_SUCCESS(HrxPhyWrite(Dev, HDMIPCS_DIG_CTRL_PATH_MAIN_FSM_RATE_CALC_HDMI14_CDR_SETTING_6_REG,
                                CDR_SETTING_BOUNDARY_6_DEFAULT)) ||
        !NT_SUCCESS(HrxPhyWrite(Dev, HDMIPCS_DIG_CTRL_PATH_MAIN_FSM_RATE_CALC_HDMI14_CDR_SETTING_7_REG,
                                CDR_SETTING_BOUNDARY_7_DEFAULT))) {
        errors |= 4;
    }

    HrxUpdate(Dev, PHY_CONFIG, PHY_PDDQ, 0);
    if (!HrxPoll(Dev->Mmio, PHY_STATUS, PDDQ_ACK, 0, 10000)) {
        errors |= 8;
    }
    HrxUpdate(Dev, PHY_CONFIG, HDMI_DISABLE, 0);
    if (!HrxPoll(Dev->Mmio, PHY_STATUS, HDMI_DISABLE_ACK, 0, 50000)) {
        errors |= 16;
    }
    HrxTmdsClkRatio(Dev);
    return errors;
}

static VOID
HrxControllerInit(_In_ PHRX_DEVICE Dev)
{
    BOOLEAN locked;

    HrxClearInt(Dev, MAINUNIT_0_INT_CLEAR, 0xffffffff);
    WR(Dev, GLOBAL_TIMER_REF_BASE, HRX_IREF_CLK_HZ);
    locked = HrxPoll(Dev->Mmio, MAINUNIT_0_INT_STATUS, TIMER_BASE_LOCKED_IRQ, TIMER_BASE_LOCKED_IRQ, 20000);
    HrxClearInt(Dev, MAINUNIT_0_INT_CLEAR, TIMER_BASE_LOCKED_IRQ);
    HrxWriteDiagDword(Dev, L"TimerBaseLocked", locked);

    HrxUpdate(Dev, CMU_CONFIG0, TMDSQPCLK_STABLE_FREQ_MARGIN_MASK | AUDCLK_STABLE_FREQ_MARGIN_MASK,
              TMDSQPCLK_STABLE_FREQ_MARGIN(2) | AUDCLK_STABLE_FREQ_MARGIN(1));
    HrxUpdate(Dev, DESCRAND_EN_CONTROL, SCRAMB_EN_SEL_QST_MASK, SCRAMB_EN_SEL_QST(1));
    HrxUpdate(Dev, CED_CONFIG,
              CED_VIDDATACHECKEN_QST | CED_DATAISCHECKEN_QST | CED_GBCHECKEN_QST |
              CED_CTRLCHECKEN_QST | CED_CHLOCKMAXER_QST_MASK,
              CED_VIDDATACHECKEN_QST | CED_GBCHECKEN_QST | CED_CTRLCHECKEN_QST |
              CED_CHLOCKMAXER_QST(0x10));
    HrxUpdate(Dev, DEFRAMER_CONFIG0, VS_REMAPFILTER_EN_QST | VS_FILTER_ORDER_QST_MASK,
              VS_REMAPFILTER_EN_QST | VS_FILTER_ORDER_QST(0x3));
}

static VOID
HrxSubmoduleInit(_In_ PHRX_DEVICE Dev)
{
    /* HDCP2_CONFIG must be set, or there are errors. */
    HrxUpdate(Dev, HDCP2_CONFIG, HDCP2_SWITCH_OVR_VALUE | HDCP2_SWITCH_OVR_EN, HDCP2_SWITCH_OVR_EN);
    /* hdmirx_scdc_init() */
    HrxUpdate(Dev, I2C_SLAVE_CONFIG1, I2C_SDA_OUT_HOLD_VALUE_QST_MASK | I2C_SDA_IN_HOLD_VALUE_QST_MASK,
              I2C_SDA_OUT_HOLD_VALUE_QST(0x80) | I2C_SDA_IN_HOLD_VALUE_QST(0x15));
    HrxUpdate(Dev, SCDC_REGBANK_CONFIG0, SCDC_SINKVERSION_QST_MASK, SCDC_SINKVERSION_QST(1));
    HrxControllerInit(Dev);
}

static VOID
HrxResetDma(_In_ PHRX_DEVICE Dev)
{
    if (Dev->Cru == NULL) {
        return;
    }
    HrxWrite(Dev->Cru, CRU_SOFTRST_CON(61), (SRST61_A_HDMIRX << 16) | SRST61_A_HDMIRX);
    KeStallExecutionProcessor(10);
    HrxWrite(Dev->Cru, CRU_SOFTRST_CON(61), SRST61_A_HDMIRX << 16);
}

static VOID
HrxDmaStop(_In_ PHRX_DEVICE Dev)
{
    HrxUpdate(Dev, DMA_CONFIG6, HDMIRX_DMA_EN, 0);
    HrxUpdate(Dev, DMA_CONFIG4,
              LINE_FLAG_INT_EN | HDMIRX_DMA_IDLE_INT | HDMIRX_LOCK_DISABLE_INT |
              LAST_FRAME_AXI_UNFINISH_INT_EN | FIFO_OVERFLOW_INT_EN | FIFO_UNDERFLOW_INT_EN |
              HDMIRX_AXI_ERROR_INT_EN, 0);
    HrxResetDma(Dev);
}

/* ---- plug in / out ------------------------------------------------------------- */

static VOID
HrxSetSignal(_In_ PHRX_DEVICE Dev, _In_ const HRX_SIGNAL *Signal)
{
    KIRQL irql;

    KeAcquireSpinLock(&Dev->Lock, &irql);
    Dev->Signal = *Signal;
    KeReleaseSpinLock(&Dev->Lock, irql);
}

static VOID
HrxPlugin(_In_ PHRX_DEVICE Dev)
{
    ULONG phy;

    HrxSubmoduleInit(Dev);
    HrxUpdate(Dev, SCDC_CONFIG, POWERPROVIDED, POWERPROVIDED);
    phy = HrxPhyConfig(Dev);
    HrxWriteDiagDword(Dev, L"PhyConfigErrors", phy);
    Dev->Rx.Plugged = TRUE;
    Dev->Rx.Locked = FALSE;
    Dev->Rx.NextLockTry = 0;
    HRX_LOG("plug in: PHY errors 0x%x", phy);
}

static VOID
HrxPlugout(_In_ PHRX_DEVICE Dev)
{
    HRX_SIGNAL none;

    if (!Dev->Rx.Plugged) {
        return;
    }
    HrxStreamStop(Dev);
    HrxUpdate(Dev, SCDC_CONFIG, POWERPROVIDED, 0);
    HrxDmaStop(Dev);
    HrxUpdate(Dev, PHY_CONFIG, HDMI_DISABLE | PHY_RESET | PHY_PDDQ, HDMI_DISABLE);
    WR(Dev, PHYCREG_CONFIG0, 0x0);
    Dev->Rx.Plugged = FALSE;
    Dev->Rx.Locked = FALSE;
    RtlZeroMemory(&none, sizeof(none));
    HrxSetSignal(Dev, &none);
    HrxWriteDiagDword(Dev, L"Locked", 0);
    HRX_LOG("plug out");
}

/* ---- lock and timing ----------------------------------------------------------- */

static BOOLEAN
HrxSignalLocked(_In_ PHRX_DEVICE Dev)
{
    return (RD(Dev, MAINUNIT_STATUS) & TMDSVALID_STABLE_ST) &&
           (RD(Dev, DMA_STATUS10) & HDMIRX_LOCK) &&
           (RD(Dev, CMU_STATUS) & TMDSQPCLK_LOCKED_ST);
}

static ULONG
HrxColorDepth(_In_ PHRX_DEVICE Dev)
{
    switch ((RD(Dev, DMA_STATUS11) & HDMIRX_COLOR_DEPTH_MASK) >> 3) {
    case 0x5: return 30;
    case 0x6: return 36;
    case 0x7: return 48;
    default:  return 24;
    }
}

typedef struct _HRX_TIMING {
    ULONG Width, Height, HTotal, VTotal;
    ULONG HFront, HSync, HBack, VFront, VSync, VBack;
    ULONG Interlaced, PixFmt, ColorDepth, Dvi;
    ULONGLONG PixelClock;
    ULONG FrameRateMilliHz;
} HRX_TIMING;

static VOID
HrxReadTimings(_In_ PHRX_DEVICE Dev, _Out_ HRX_TIMING *T)
{
    ULONG v, tmdsqp;
    ULONGLONG tmds;

    RtlZeroMemory(T, sizeof(*T));
    v = RD(Dev, DMA_STATUS11);
    T->Interlaced = ((v & HDMIRX_TYPE_MASK) >> 7) & 1;
    T->PixFmt = v & HDMIRX_FORMAT_MASK;
    T->Dvi = !(RD(Dev, DEFRAMER_STATUS) & OPMODE_STS_MASK);
    T->ColorDepth = HrxColorDepth(Dev);

    tmdsqp = RD(Dev, CMU_TMDSQPCLK_FREQ);
    tmds = (ULONGLONG)tmdsqp * 4 * 1000;
    T->PixelClock = tmds * 24 / T->ColorDepth;
    if (T->PixFmt == 3) {
        T->PixelClock *= 2;     /* YUV420 */
    }

    v = RD(Dev, DMA_STATUS2); T->Width = v >> 16; T->Height = v & 0xffff;
    v = RD(Dev, DMA_STATUS3); T->HTotal = v >> 16; T->VTotal = v & 0xffff;
    v = RD(Dev, DMA_STATUS4); T->HSync = v >> 16; T->VSync = v & 0xffff;
    v = RD(Dev, DMA_STATUS5); T->HBack = v >> 16; T->VBack = v & 0xffff;
    if (T->PixFmt == 3) {
        T->HTotal *= 2;
        T->HBack *= 2;
        T->HSync *= 2;
    }
    T->HFront = T->HTotal - T->Width - T->HSync - T->HBack;
    T->VFront = T->VTotal - T->Height - T->VSync - T->VBack;
    if (T->HTotal != 0 && T->VTotal != 0) {
        T->FrameRateMilliHz = (ULONG)((T->PixelClock * 1000 + (T->HTotal * (ULONGLONG)T->VTotal) / 2) /
                                      (T->HTotal * (ULONGLONG)T->VTotal));
    }
    if (T->Interlaced) {
        T->Height *= 2;
    }
}

static BOOLEAN
HrxTimingValid(_In_ const HRX_TIMING *T)
{
    if (T->Width < 100 || T->Width > 5000 || T->Height < 100 || T->Height > 5000) return FALSE;
    if (!T->HSync || T->HSync > 200 || !T->VSync || T->VSync > 100) return FALSE;
    if (!T->HBack || T->HBack > 3000 || !T->VBack || T->VBack > 3000) return FALSE;
    if (!T->HFront || T->HFront > 3000 || !T->VFront || T->VFront > 3000) return FALSE;
    return TRUE;
}

static VOID
HrxTogglePolarity(_In_ PHRX_DEVICE Dev)
{
    ULONG v = RD(Dev, DMA_CONFIG6);
    const ULONG ovr = VPROC_VSYNC_POL_OVR_VALUE | VPROC_VSYNC_POL_OVR_EN |
                      VPROC_HSYNC_POL_OVR_VALUE | VPROC_HSYNC_POL_OVR_EN;

    if (!(v & (VSYNC_TOGGLE_EN | HSYNC_TOGGLE_EN))) {
        HrxUpdate(Dev, DMA_CONFIG6, VSYNC_TOGGLE_EN | HSYNC_TOGGLE_EN, VSYNC_TOGGLE_EN | HSYNC_TOGGLE_EN);
        HrxUpdate(Dev, VIDEO_CONFIG2, ovr, VPROC_VSYNC_POL_OVR_EN | VPROC_HSYNC_POL_OVR_EN);
    } else {
        HrxUpdate(Dev, DMA_CONFIG6, VSYNC_TOGGLE_EN | HSYNC_TOGGLE_EN, 0);
        HrxUpdate(Dev, VIDEO_CONFIG2, ovr, 0);
    }
    Dev->Rx.PolarityToggled++;
}

static VOID
HrxRecordTiming(_In_ PHRX_DEVICE Dev, _In_ const HRX_TIMING *T, _In_ BOOLEAN Valid)
{
    static const PCWSTR fmts[] = { L"RGB", L"YUV422", L"YUV444", L"YUV420" };
    WCHAR mode[96];
    UCHAR avi[3 + 7 * 4];
    ULONG i, b, n = 0, v;

    HrxWriteDiagDword(Dev, L"TimingValid", Valid);
    HrxWriteDiagDword(Dev, L"Width", T->Width);
    HrxWriteDiagDword(Dev, L"Height", T->Height);
    HrxWriteDiagDword(Dev, L"HTotal", T->HTotal);
    HrxWriteDiagDword(Dev, L"VTotal", T->VTotal);
    HrxWriteDiagDword(Dev, L"HFrontSyncBack", (T->HFront << 20) | (T->HSync << 10) | T->HBack);
    HrxWriteDiagDword(Dev, L"VFrontSyncBack", (T->VFront << 20) | (T->VSync << 10) | T->VBack);
    HrxWriteDiagDword(Dev, L"PixelClockKhz", (ULONG)(T->PixelClock / 1000));
    HrxWriteDiagDword(Dev, L"FrameRateMilliHz", T->FrameRateMilliHz);
    HrxWriteDiagDword(Dev, L"Interlaced", T->Interlaced);
    HrxWriteDiagDword(Dev, L"PixFmt", T->PixFmt);
    HrxWriteDiagDword(Dev, L"ColorDepth", T->ColorDepth);
    HrxWriteDiagDword(Dev, L"DviMode", T->Dvi);
    HrxWriteDiagDword(Dev, L"TmdsClockRatio", (RD(Dev, SCDC_REGBANK_STATUS1) & SCDC_TMDSBITCLKRATIO) != 0);
    HrxWriteDiagDword(Dev, L"PolarityToggles", Dev->Rx.PolarityToggled);

    /* hdmirx_read_avi_infoframe() */
    avi[n++] = 0x82;
    v = RD(Dev, PKTDEC_AVIIF_PH2_1);
    avi[n++] = (UCHAR)(v & 0xff);
    avi[n++] = (UCHAR)((v >> 8) & 0xff);
    for (i = 0; i < 7; i++) {
        v = RD(Dev, PKTDEC_AVIIF_PB3_0 + 4 * i);
        for (b = 0; b < 4; b++) {
            avi[n++] = (UCHAR)((v >> (8 * b)) & 0xff);
        }
    }
    HrxWriteDiagValue(Dev, L"AviInfoFrame", REG_BINARY, avi, sizeof(avi));

    if (NT_SUCCESS(RtlStringCchPrintfW(mode, ARRAYSIZE(mode), L"%ux%u%s%u.%03u %s %ubpc %llu kHz %s",
                                       T->Width, T->Height, T->Interlaced ? L"i" : L"p",
                                       T->FrameRateMilliHz / 1000, T->FrameRateMilliHz % 1000,
                                       fmts[T->PixFmt & 3], T->ColorDepth / 3, T->PixelClock / 1000,
                                       T->Dvi ? L"DVI" : L"HDMI"))) {
        HrxWriteDiagValue(Dev, L"Mode", REG_SZ, mode, (ULONG)((wcslen(mode) + 1) * sizeof(WCHAR)));
        HRX_LOG("mode %ws", mode);
    }
}

static VOID
HrxDmaConfig(_In_ PHRX_DEVICE Dev, _In_ ULONG PixFmt)
{
    static const ULONG store[] = { 0 /* RGB888 */, 4 /* YUV422 8 */, 6 /* YUV444 8 */, 2 /* YUV420 8 */ };

    HrxUpdate(Dev, DMA_CONFIG1, DDR_STORE_FORMAT_MASK, DDR_STORE_FORMAT(store[PixFmt & 3]));
    /* uv_swap, rb can not swap, doc err (snps_hdmirx.c): all but NV16 */
    HrxUpdate(Dev, DMA_CONFIG6, RB_SWAP_EN, PixFmt == 1 ? 0 : RB_SWAP_EN);
    HrxUpdate(Dev, DMA_CONFIG7, LOCK_FRAME_NUM_MASK, LOCK_FRAME_NUM(2));
    HrxUpdate(Dev, DMA_CONFIG1, UV_WID_MASK | Y_WID_MASK | ABANDON_EN, UV_WID(1) | Y_WID(2) | ABANDON_EN);
}

/* hdmirx_delayed_work_res_change() + hdmirx_wait_signal_lock(). */
static BOOLEAN
HrxTryLock(_In_ PHRX_DEVICE Dev)
{
    HRX_TIMING t;
    HRX_SIGNAL sig;
    ULONG i, tries;
    BOOLEAN valid = FALSE;

    Dev->Rx.LockAttempts++;
    HrxWriteDiagDword(Dev, L"LockAttempts", Dev->Rx.LockAttempts);

    HrxSubmoduleInit(Dev);
    HrxUpdate(Dev, SCDC_CONFIG, POWERPROVIDED, POWERPROVIDED);
    (VOID)HrxPhyConfig(Dev);

    /* Linux: 300 tries about 1 ms apart; here about 3 s, sleeping between. */
    for (i = 0; i < 300; i++) {
        if (HrxSignalLocked(Dev)) {
            break;
        }
        if (!HrxHwSourcePresent(Dev)) {
            return FALSE;
        }
        HrxTmdsClkRatio(Dev);
        HrxSleepMs(10);
    }
    HrxWriteDiagDword(Dev, L"LastMainUnitStatus", RD(Dev, MAINUNIT_STATUS));
    HrxWriteDiagDword(Dev, L"LastDmaStatus10", RD(Dev, DMA_STATUS10));
    HrxWriteDiagDword(Dev, L"LastCmuStatus", RD(Dev, CMU_STATUS));
    HrxWriteDiagDword(Dev, L"LastScdcStatus3", RD(Dev, SCDC_REGBANK_STATUS3));
    HrxWriteDiagDword(Dev, L"LastTmdsQpClkFreq", RD(Dev, CMU_TMDSQPCLK_FREQ));
    if (i == 300) {
        Dev->Rx.LockFails++;
        HrxWriteDiagDword(Dev, L"LockFails", Dev->Rx.LockFails);
        HRX_LOG("signal not locked, mu 0x%08x dma10 0x%08x", RD(Dev, MAINUNIT_STATUS), RD(Dev, DMA_STATUS10));
        return FALSE;
    }

    WR(Dev, GLOBAL_SWRESET_REQUEST, DATAPATH_SWRESETREQ);
    HrxClearInt(Dev, PKT_2_INT_CLEAR, 0xffffffff);
    for (i = 0; i < 30; i++) {
        if (RD(Dev, PKT_2_INT_STATUS) & PKTDEC_AVIIF_RCV_IRQ) {
            break;
        }
        HrxSleepMs(10);
    }
    HrxWriteDiagDword(Dev, L"AviReceived", i < 30);
    HrxClearInt(Dev, PKT_2_INT_CLEAR, PKTDEC_AVIIF_RCV_CLEAR);
    HrxSleepMs(50);

    /* hdmirx_get_detected_timings(): latch, toggling sync polarity at try 10 */
    for (tries = 0; tries < 20; tries++) {
        HrxReadTimings(Dev, &t);
        if (HrxTimingValid(&t)) {
            valid = TRUE;
            break;
        }
        if (tries == 9) {
            HrxTogglePolarity(Dev);
        }
        HrxSleepMs(10);
    }
    HrxRecordTiming(Dev, &t, valid);
    HrxDmaConfig(Dev, t.PixFmt);

    Dev->Rx.Locked = TRUE;
    Dev->Rx.DmaStatus2 = RD(Dev, DMA_STATUS2);
    Dev->Rx.DmaStatus3 = RD(Dev, DMA_STATUS3);
    Dev->Rx.HpdResult = 1;
    HrxWriteDiagDword(Dev, L"Locked", 1);
    HrxWriteDiagDword(Dev, L"HpdResult", 1);

    RtlZeroMemory(&sig, sizeof(sig));
    sig.Locked = valid;
    sig.Width = t.Width;
    sig.Height = t.Height;
    sig.FrameRateMilliHz = t.FrameRateMilliHz;
    sig.PixFmt = t.PixFmt;
    HrxSetSignal(Dev, &sig);
    return TRUE;
}

/* ---- stage 3: one frame to memory ------------------------------------------------ */

#define HRX_CAPTURE_FILE    L"\\SystemRoot\\Temp\\hdmirx-frame.raw"
#define HRX_CAPTURE_PATH    L"C:\\Windows\\Temp\\hdmirx-frame.raw"
#define HRX_ALIGN64(x)      (((x) + 63) & ~63u)
#define HRX_DMA_ERRORS      (HDMIRX_LOCK_DISABLE_INT | LAST_FRAME_AXI_UNFINISH_INT_EN | \
                             FIFO_OVERFLOW_INT_EN | FIFO_UNDERFLOW_INT_EN | HDMIRX_AXI_ERROR_INT_EN)
#define HRX_DMA_INTS        (LINE_FLAG_INT_EN | HDMIRX_DMA_IDLE_INT | HRX_DMA_ERRORS)
/*
 * Enabled while streaming. Not the FIFO overflow/underflow interrupts:
 * starting the DMA in the middle of a frame raises FIFO overflow some
 * hundreds to thousands of times before the next frame starts (measured:
 * 100+ in the first millisecond, once over 2000), which tripped the storm
 * guard. Their status bits are still read and counted at the other
 * interrupts.
 */
#define HRX_DMA_INTS_STREAM (LINE_FLAG_INT_EN | HDMIRX_DMA_IDLE_INT | HDMIRX_LOCK_DISABLE_INT | \
                             LAST_FRAME_AXI_UNFINISH_INT_EN | HDMIRX_AXI_ERROR_INT_EN)

static VOID
HrxCapFree(_In_ PHRX_DEVICE Dev)
{
    ULONG i;

    for (i = 0; i < 2; i++) {
        if (Dev->Rx.CapVa[i] != NULL) {
            MmFreeContiguousMemorySpecifyCache(Dev->Rx.CapVa[i], Dev->Rx.CapSize, MmWriteCombined);
            Dev->Rx.CapVa[i] = NULL;
        }
    }
    Dev->Rx.CapSize = 0;
}

static NTSTATUS
HrxCapAlloc(_In_ PHRX_DEVICE Dev, _In_ SIZE_T Size)
{
    PHYSICAL_ADDRESS lo, hi, none;
    ULONG i;

    Size = ROUND_TO_PAGES(Size);
    if (Dev->Rx.CapVa[0] != NULL && Dev->Rx.CapSize == Size) {
        return STATUS_SUCCESS;
    }
    HrxCapFree(Dev);
    lo.QuadPart = 0;
    hi.QuadPart = 0xFFFFFFFFLL;     /* the DMA takes 32-bit addresses */
    none.QuadPart = 0;
    Dev->Rx.CapSize = Size;
    for (i = 0; i < 2; i++) {
        Dev->Rx.CapVa[i] = MmAllocateContiguousMemorySpecifyCache(Size, lo, hi, none, MmWriteCombined);
        if (Dev->Rx.CapVa[i] == NULL) {
            HrxCapFree(Dev);
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        Dev->Rx.CapPa[i] = MmGetPhysicalAddress(Dev->Rx.CapVa[i]);
    }
    return STATUS_SUCCESS;
}

static NTSTATUS
HrxWriteFile2(_In_reads_bytes_(Len) const VOID *Data, _In_ ULONG Len,
              _In_reads_bytes_opt_(Len2) const VOID *Data2, _In_ ULONG Len2);

static NTSTATUS
HrxWriteFile(_In_reads_bytes_(Len) const VOID *Data, _In_ ULONG Len)
{
    UNICODE_STRING name;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    HANDLE h;
    NTSTATUS status;

    RtlInitUnicodeString(&name, HRX_CAPTURE_FILE);
    InitializeObjectAttributes(&oa, &name, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    status = ZwCreateFile(&h, GENERIC_WRITE | SYNCHRONIZE, &oa, &iosb, NULL, FILE_ATTRIBUTE_NORMAL, 0,
                          FILE_OVERWRITE_IF, FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE,
                          NULL, 0);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    status = ZwWriteFile(h, NULL, NULL, NULL, &iosb, (PVOID)Data, Len, NULL, NULL);
    ZwClose(h);
    return status;
}

/* The file layout of the dump: the Y plane, then the chroma plane. */
static NTSTATUS
HrxWriteFile2(_In_reads_bytes_(Len) const VOID *Data, _In_ ULONG Len,
              _In_reads_bytes_opt_(Len2) const VOID *Data2, _In_ ULONG Len2)
{
    UNICODE_STRING name;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    HANDLE h;
    NTSTATUS status;

    RtlInitUnicodeString(&name, HRX_CAPTURE_FILE);
    InitializeObjectAttributes(&oa, &name, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    status = ZwCreateFile(&h, GENERIC_WRITE | SYNCHRONIZE, &oa, &iosb, NULL, FILE_ATTRIBUTE_NORMAL, 0,
                          FILE_OVERWRITE_IF, FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE,
                          NULL, 0);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    status = ZwWriteFile(h, NULL, NULL, NULL, &iosb, (PVOID)Data, Len, NULL, NULL);
    if (NT_SUCCESS(status) && Data2 != NULL && Len2 != 0) {
        status = ZwWriteFile(h, NULL, NULL, NULL, &iosb, (PVOID)Data2, Len2, NULL, NULL);
    }
    ZwClose(h);
    return status;
}

/*
 * One frame, the hdmirx_start_streaming() / line flag / DMA idle sequence
 * of snps_hdmirx.c, polled: buffer A from the start; at the line flag of
 * the first frame past the 6 Linux skips, the next address is set to
 * buffer B, so the frame in progress is the last one written to A, and the
 * DMA idle that ends it ends the capture. A holds one whole frame.
 */
static VOID
HrxCaptureOne(_In_ PHRX_DEVICE Dev, _In_ ULONG Seq)
{
    ULONG w, h, pix, strideY, strideUV, uvRows, uvOffset, total;
    ULONG lineFlags = 0, idles = 0, errors = 0, st, i;
    ULONGLONG t0, deadline;
    BOOLEAN switched = FALSE, done = FALSE, interlaced;
    NTSTATUS status;
    ULONG untouched = 0;
    PUCHAR a;

    HrxWriteDiagDword(Dev, L"CaptureSeqDone", 0);
    if (!Dev->Rx.Locked) {
        HrxWriteDiagDword(Dev, L"CaptureStatus", (ULONG)STATUS_DEVICE_NOT_READY);
        HrxWriteDiagDword(Dev, L"CaptureSeqDone", Seq);
        return;
    }

    st = RD(Dev, DMA_STATUS2);
    w = st >> 16;
    h = st & 0xffff;
    st = RD(Dev, DMA_STATUS11);
    pix = st & HDMIRX_FORMAT_MASK;
    interlaced = ((st & HDMIRX_TYPE_MASK) >> 7) & 1;

    /* hdmirx_set_fmt(): BGR24, NV16, NV24 or NV12, each plane 64-byte aligned */
    switch (pix) {
    case 0:  strideY = HRX_ALIGN64(w * 3); strideUV = 0;                  uvRows = 0;     break;
    case 1:  strideY = HRX_ALIGN64(w);     strideUV = HRX_ALIGN64(w);     uvRows = h;     break;
    case 2:  strideY = HRX_ALIGN64(w);     strideUV = HRX_ALIGN64(w * 2); uvRows = h;     break;
    default: strideY = HRX_ALIGN64(w);     strideUV = HRX_ALIGN64(w);     uvRows = h / 2; break;
    }
    uvOffset = strideY * h;
    total = uvOffset + strideUV * uvRows;

    HrxWriteDiagDword(Dev, L"CaptureWidth", w);
    HrxWriteDiagDword(Dev, L"CaptureHeight", h);
    HrxWriteDiagDword(Dev, L"CapturePixFmt", pix);
    HrxWriteDiagDword(Dev, L"CaptureStrideY", strideY);
    HrxWriteDiagDword(Dev, L"CaptureStrideUV", strideUV);
    HrxWriteDiagDword(Dev, L"CaptureUVOffset", uvOffset);
    HrxWriteDiagDword(Dev, L"CaptureBytes", total);

    if (w < 100 || h < 100 || w > 4096 || h > 4096 || !hrx_format_known(pix)) {
        HrxWriteDiagDword(Dev, L"CaptureStatus", (ULONG)STATUS_INVALID_DEVICE_STATE);
        HrxWriteDiagDword(Dev, L"CaptureSeqDone", Seq);
        return;
    }
    status = HrxCapAlloc(Dev, total);
    if (!NT_SUCCESS(status)) {
        HrxWriteDiagDword(Dev, L"CaptureStatus", (ULONG)status);
        HrxWriteDiagDword(Dev, L"CaptureSeqDone", Seq);
        return;
    }
    HrxWriteDiagDword(Dev, L"CapturePhysA", Dev->Rx.CapPa[0].LowPart);
    HrxWriteDiagDword(Dev, L"CapturePhysB", Dev->Rx.CapPa[1].LowPart);

    /* 0x5A where the DMA has not written, to see a short frame */
    a = (PUCHAR)Dev->Rx.CapVa[0];
    RtlFillMemory(a, total, 0x5A);
    KeMemoryBarrier();

    HrxDmaConfig(Dev, pix);
    WR(Dev, DMA_CONFIG2, Dev->Rx.CapPa[0].LowPart);
    WR(Dev, DMA_CONFIG3, pix == 0 ? Dev->Rx.CapPa[0].LowPart : Dev->Rx.CapPa[0].LowPart + uvOffset);
    HrxUpdate(Dev, DMA_CONFIG7, LINE_FLAG_NUM_MASK, LINE_FLAG_NUM(interlaced ? h / 4 : h / 2));
    WR(Dev, DMA_CONFIG5, 0xffffffff);
    WR(Dev, CED_DYN_CONTROL, 0x1);
    HrxUpdate(Dev, DMA_CONFIG4, HRX_DMA_INTS, HRX_DMA_INTS);
    HrxUpdate(Dev, DMA_CONFIG6, HDMIRX_DMA_EN, HDMIRX_DMA_EN);

    t0 = HrxNowMs();
    deadline = t0 + 1500;
    while (HrxNowMs() < deadline) {
        st = RD(Dev, DMA_STATUS1);
        if ((st & HRX_DMA_INTS) == 0) {
            KeStallExecutionProcessor(20);
            continue;
        }
        WR(Dev, DMA_CONFIG5, 0xffffffff);
        errors |= st & HRX_DMA_ERRORS;
        if (st & HDMIRX_DMA_IDLE_INT) {
            idles++;
            if (switched) {
                done = TRUE;
                break;
            }
        }
        if (st & LINE_FLAG_INT_EN) {
            lineFlags++;
            if (lineFlags > 6 && (!interlaced || (lineFlags % 2) == 0)) {
                WR(Dev, DMA_CONFIG2, Dev->Rx.CapPa[1].LowPart);
                WR(Dev, DMA_CONFIG3, pix == 0 ? Dev->Rx.CapPa[1].LowPart
                                              : Dev->Rx.CapPa[1].LowPart + uvOffset);
                switched = TRUE;
            }
        }
    }

    HrxUpdate(Dev, DMA_CONFIG6, HDMIRX_DMA_EN, 0);
    HrxUpdate(Dev, DMA_CONFIG4, HRX_DMA_INTS, 0);
    WR(Dev, DMA_CONFIG5, 0xffffffff);
    KeMemoryBarrier();

    HrxWriteDiagDword(Dev, L"CaptureMs", (ULONG)(HrxNowMs() - t0));
    HrxWriteDiagDword(Dev, L"CaptureLineFlags", lineFlags);
    HrxWriteDiagDword(Dev, L"CaptureIdles", idles);
    HrxWriteDiagDword(Dev, L"CaptureDmaErrors", errors);

    /* how much of the frame stayed 0x5A, in 1/1000 (sampled every 4 KiB) */
    for (i = 0; i < total; i += 4096) {
        if (a[i] == 0x5A && a[i + 1 < total ? i + 1 : i] == 0x5A) {
            untouched++;
        }
    }
    HrxWriteDiagDword(Dev, L"CaptureUntouchedPermille", untouched * 1000 / ((total + 4095) / 4096));
    HrxWriteDiagDword(Dev, L"CaptureFirstBytes", (ULONG)a[0] | ((ULONG)a[1] << 8) | ((ULONG)a[2] << 16) |
                                                 ((ULONG)a[uvOffset < total ? uvOffset : 0] << 24));

    status = done ? HrxWriteFile(a, total) : STATUS_IO_TIMEOUT;
    if (done) {
        HrxWriteDiagValue(Dev, L"CaptureFile", REG_SZ, HRX_CAPTURE_PATH, sizeof(HRX_CAPTURE_PATH));
    }
    HrxWriteDiagDword(Dev, L"CaptureStatus", (ULONG)status);
    HrxWriteDiagDword(Dev, L"CaptureSeqDone", Seq);
    HRX_LOG("capture %u: 0x%08x, %ux%u fmt %u, %u line flags, %u idles, errors 0x%x",
            Seq, status, w, h, pix, lineFlags, idles, errors);

    /* The mode may have been reprogrammed by the DMA path: check it again soon. */
    Dev->Rx.NextModeCheck = 0;
}

/* ---- stage 4: continuous capture --------------------------------------------------- */

/*
 * The DMA ISR, snps_hdmirx.c hdmirx_dma_irq_handler(): at the DMA idle that
 * ends a frame whose successor's address was already set (the line flag),
 * the frame is done; at the line flag the next free buffer's address is set
 * for the frame after. Free = not the one being written, not the newest
 * done one, not the one the pin is converting. HRX_RING = 4 covers all.
 */
static KSERVICE_ROUTINE HrxDmaIsr;

static BOOLEAN
HrxDmaIsr(_In_ PKINTERRUPT Interrupt, _In_opt_ PVOID Context)
{
    PHRX_DEVICE dev = (PHRX_DEVICE)Context;
    HRX_STREAM *s;
    ULONG st, i;
    ULONGLONG now;

    UNREFERENCED_PARAMETER(Interrupt);
    if (dev == NULL || dev->Mmio == NULL) {
        return FALSE;
    }
    s = &dev->Stream;
    st = RD(dev, DMA_STATUS1);
    if ((st & HRX_DMA_INTS) == 0) {
        return FALSE;
    }
    WR(dev, DMA_CONFIG5, 0xffffffff);
    s->IsrCount++;
    if (s->HistCount < 32) {
        s->Hist[s->HistCount * 2] = st;
        s->Hist[s->HistCount * 2 + 1] = (ULONG)((KeQueryInterruptTime() - s->HistStart) / 10);
        s->HistCount++;
    }

    /* storm guard: far more than two per frame means something is wrong */
    now = KeQueryInterruptTime();
    if (now - s->StormStart > 10000000ULL) {
        s->StormStart = now;
        s->StormCount = 0;
    }
    if (++s->StormCount > 2000 || !s->Running) {
        HrxUpdate(dev, DMA_CONFIG4, HRX_DMA_INTS, 0);
        if (s->Running) {
            s->Storm = TRUE;
        }
        return TRUE;
    }

    s->Errors |= st & HRX_DMA_ERRORS;

    /*
     * Another size or format: the DMA would go on writing frames of the new
     * one into buffers of the old one until the thread's next mode check.
     * Read twice, so that a value caught changing does not stop a stream.
     */
    if (!hrx_same_picture(RD(dev, DMA_STATUS2), RD(dev, DMA_STATUS11), s->Status2, s->Status11) &&
        !hrx_same_picture(RD(dev, DMA_STATUS2), RD(dev, DMA_STATUS11), s->Status2, s->Status11)) {
        HrxUpdate(dev, DMA_CONFIG6, HDMIRX_DMA_EN, 0);
        HrxUpdate(dev, DMA_CONFIG4, HRX_DMA_INTS, 0);
        s->PictureChanged = TRUE;       /* the thread polls it (HrxStep) */
        return TRUE;
    }

    if (st & HDMIRX_DMA_IDLE_INT) {
        s->Idles++;
        if (s->LineFlags > HRX_SKIP_FRAMES && s->Next >= 0) {
            LONG done = s->Curr;

            s->Qpc[done] = KeQueryPerformanceCounter(NULL).QuadPart;
            s->FrameSeq[done] = ++s->Seq;
            s->Latest = done;
            s->Curr = s->Next;
            s->Next = -1;
            KeInsertQueueDpc(&dev->Stream.FrameDpc, NULL, NULL);
        }
    }
    if (st & LINE_FLAG_INT_EN) {
        s->LineFlags++;
        if (s->LineFlags > HRX_SKIP_FRAMES && s->Next < 0) {
            LONG pick = -1;

            for (i = 0; i < s->RingCount; i++) {
                if ((LONG)i != s->Curr && (LONG)i != s->Latest && (LONG)i != s->Reading) {
                    pick = (LONG)i;
                    break;
                }
            }
            /* a 3-buffer ring: overwrite the newest done frame the pin has not taken */
            if (pick < 0) {
                for (i = 0; i < s->RingCount; i++) {
                    if ((LONG)i != s->Curr && (LONG)i != s->Reading) {
                        pick = (LONG)i;
                        s->Latest = -1;
                        break;
                    }
                }
            }
            if (pick >= 0) {
                WR(dev, DMA_CONFIG2, s->PaY[pick].LowPart);
                WR(dev, DMA_CONFIG3, s->PixFmt == 0 ? s->PaY[pick].LowPart : s->PaUv[pick].LowPart);
                s->Next = pick;
            }
        }
    }
    return TRUE;
}

static KDEFERRED_ROUTINE HrxFrameDpc;

static VOID
HrxFrameDpc(_In_ PKDPC Dpc, _In_opt_ PVOID Context, _In_opt_ PVOID A1, _In_opt_ PVOID A2)
{
    PHRX_DEVICE dev = (PHRX_DEVICE)Context;
    PKSPIN pin;

    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(A1);
    UNREFERENCED_PARAMETER(A2);
    if (dev == NULL) {
        return;
    }
    KeAcquireSpinLockAtDpcLevel(&dev->Lock);
    pin = dev->Stream.ActivePin;
    KeReleaseSpinLockFromDpcLevel(&dev->Lock);
    if (pin != NULL) {
        KsPinAttemptProcessing(pin, TRUE);
    }
}

static NTSTATUS
HrxConnectDma(_In_ PHRX_DEVICE Dev)
{
    IO_CONNECT_INTERRUPT_PARAMETERS p;
    const CM_PARTIAL_RESOURCE_DESCRIPTOR *d = &Dev->Stream.DmaIrq;
    NTSTATUS status;

    if (!Dev->Stream.HaveDmaIrq) {
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }
    /* nothing may be pending or enabled before the ISR exists */
    HrxUpdate(Dev, DMA_CONFIG4, HRX_DMA_INTS, 0);
    WR(Dev, DMA_CONFIG5, 0xffffffff);

    RtlZeroMemory(&p, sizeof(p));
    p.Version = CONNECT_FULLY_SPECIFIED;
    p.FullySpecified.PhysicalDeviceObject = Dev->KsDevice->PhysicalDeviceObject;
    p.FullySpecified.InterruptObject = &Dev->Stream.DmaInt;
    p.FullySpecified.ServiceRoutine = HrxDmaIsr;
    p.FullySpecified.ServiceContext = Dev;
    p.FullySpecified.SpinLock = NULL;
    p.FullySpecified.SynchronizeIrql = (KIRQL)d->u.Interrupt.Level;
    p.FullySpecified.FloatingSave = FALSE;
    p.FullySpecified.ShareVector = (d->ShareDisposition == CmResourceShareShared);
    p.FullySpecified.Vector = d->u.Interrupt.Vector;
    p.FullySpecified.Irql = (KIRQL)d->u.Interrupt.Level;
    p.FullySpecified.InterruptMode = (d->Flags & CM_RESOURCE_INTERRUPT_LATCHED) ? Latched : LevelSensitive;
    p.FullySpecified.ProcessorEnableMask = d->u.Interrupt.Affinity;
#if defined(NT_PROCESSOR_GROUPS)
    p.FullySpecified.Group = d->u.Interrupt.Group;
#endif
    status = IoConnectInterruptEx(&p);
    if (!NT_SUCCESS(status)) {
        Dev->Stream.DmaInt = NULL;
    }
    return status;
}

static VOID
HrxDisconnectDma(_In_ PHRX_DEVICE Dev)
{
    IO_DISCONNECT_INTERRUPT_PARAMETERS p;

    if (Dev->Stream.DmaInt == NULL) {
        return;
    }
    RtlZeroMemory(&p, sizeof(p));
    p.Version = CONNECT_FULLY_SPECIFIED;
    p.ConnectionContext.InterruptObject = Dev->Stream.DmaInt;
    IoDisconnectInterruptEx(&p);
    Dev->Stream.DmaInt = NULL;
}

static VOID
HrxStreamFree(_In_ PHRX_DEVICE Dev)
{
    HRX_STREAM *s = &Dev->Stream;
    ULONG i;

    for (i = 0; i < HRX_RING; i++) {
        if (s->VaY[i] != NULL) {
            MmFreeContiguousMemorySpecifyCache(s->VaY[i], s->AllocY, s->AllocCache);
            s->VaY[i] = NULL;
        }
        if (s->VaUv[i] != NULL) {
            MmFreeContiguousMemorySpecifyCache(s->VaUv[i], s->AllocUv, s->AllocCache);
            s->VaUv[i] = NULL;
        }
    }
    s->AllocY = 0;
    s->AllocUv = 0;
    s->RingCount = 0;
}

/* Wait until the pin is not converting a buffer. Not running, so no new take. */
static VOID
HrxStreamWaitReader(_In_ PHRX_DEVICE Dev)
{
    ULONG i;

    for (i = 0; i < 200 && *(volatile LONG *)&Dev->Stream.Reading >= 0; i++) {
        HrxSleepMs(10);
    }
}

static VOID
HrxStreamStop(_In_ PHRX_DEVICE Dev)
{
    HRX_STREAM *s = &Dev->Stream;
    KIRQL irql;

    if (!s->Running || s->DmaInt == NULL) {
        return;
    }
    irql = KeAcquireInterruptSpinLock(s->DmaInt);
    s->Running = FALSE;
    KeReleaseInterruptSpinLock(s->DmaInt, irql);
    HrxUpdate(Dev, DMA_CONFIG6, HDMIRX_DMA_EN, 0);
    HrxUpdate(Dev, DMA_CONFIG4, HRX_DMA_INTS, 0);
    WR(Dev, DMA_CONFIG5, 0xffffffff);
    HrxWriteDiagDword(Dev, L"StreamRunning", 0);
    HrxWriteDiagDword(Dev, L"StreamFrames", s->Seq);
    HrxWriteDiagDword(Dev, L"StreamIsrCount", s->IsrCount);
    HrxWriteDiagDword(Dev, L"StreamDmaErrors", s->Errors);
    HrxWriteDiagDword(Dev, L"StreamStorm", s->Storm);
    HrxWriteDiagDword(Dev, L"StreamLineFlags", s->LineFlags);
    HrxWriteDiagDword(Dev, L"StreamIdles", s->Idles);
    HrxWriteDiagValue(Dev, L"StreamIsrHistory", REG_BINARY, s->Hist, s->HistCount * 2 * sizeof(ULONG));
    HRX_LOG("stream stop: %u frames, %u interrupts, errors 0x%x", s->Seq, s->IsrCount, s->Errors);
}

static VOID
HrxStreamStart(_In_ PHRX_DEVICE Dev)
{
    HRX_STREAM *s = &Dev->Stream;
    ULONG w, h, pix, sy, suv, rows, st, st2, st11, i;
    SIZE_T size, sizeUv;
    KIRQL irql;

    if (s->DmaInt == NULL) {
        return;
    }
    st = RD(Dev, DMA_STATUS2);
    w = st >> 16;
    h = st & 0xffff;
    st2 = st;
    st = RD(Dev, DMA_STATUS11);
    st11 = st;
    pix = st & HDMIRX_FORMAT_MASK;
    if (((st & HDMIRX_TYPE_MASK) >> 7) & 1) {
        HrxWriteDiagDword(Dev, L"StreamRefused", 1);    /* interlaced: not yet */
        return;
    }
    if (!hrx_format_known(st)) {
        HrxWriteDiagDword(Dev, L"StreamRefused", 4);
        return;
    }
    if (w < 100 || h < 100 || w > 4096 || h > 4096) {
        HrxWriteDiagDword(Dev, L"StreamRefused", 2);
        return;
    }
    switch (pix) {
    case 0:  sy = HRX_ALIGN64(w * 3); suv = 0;                  rows = 0;     break;
    case 1:  sy = HRX_ALIGN64(w);     suv = HRX_ALIGN64(w);     rows = h;     break;
    case 2:  sy = HRX_ALIGN64(w);     suv = HRX_ALIGN64(w * 2); rows = h;     break;
    default: sy = HRX_ALIGN64(w);     suv = HRX_ALIGN64(w);     rows = h / 2; break;
    }
    size = ROUND_TO_PAGES((SIZE_T)sy * h);
    sizeUv = rows ? ROUND_TO_PAGES((SIZE_T)suv * rows) : 0;

    HrxStreamWaitReader(Dev);
    if (*(volatile LONG *)&s->Reading >= 0) {
        HrxWriteDiagDword(Dev, L"StreamRefused", 5);    /* a frame is still read: its buffer stays */
        return;
    }
    {
        /* StreamCached 0 in Device Parameters: write-combined buffers, as before */
        ULONG cachedParam = 1, v;
        MEMORY_CACHING_TYPE want;

        if (HrxReadParamDword(Dev, L"StreamCached", &v)) {
            cachedParam = v;
        }
        want = cachedParam ? MmCached : MmWriteCombined;
        if (want != s->AllocCache) {
            HrxStreamFree(Dev);
            s->AllocCache = want;
        }
    }
    if (s->AllocY != size || s->AllocUv != sizeUv || s->RingCount < 3) {
        PHYSICAL_ADDRESS lo, hi, none;

        HrxStreamFree(Dev);
        lo.QuadPart = 0;
        hi.QuadPart = 0xFFFFFFFFLL;
        none.QuadPart = 0;
        s->AllocY = size;
        s->AllocUv = sizeUv;
        for (i = 0; i < HRX_RING; i++) {
            s->VaY[i] = MmAllocateContiguousMemorySpecifyCache(size, lo, hi, none, s->AllocCache);
            if (s->VaY[i] != NULL && sizeUv != 0) {
                s->VaUv[i] = MmAllocateContiguousMemorySpecifyCache(sizeUv, lo, hi, none, s->AllocCache);
                if (s->VaUv[i] == NULL) {
                    MmFreeContiguousMemorySpecifyCache(s->VaY[i], size, s->AllocCache);
                    s->VaY[i] = NULL;
                }
            }
            if (s->VaY[i] == NULL) {
                break;
            }
            s->PaY[i] = MmGetPhysicalAddress(s->VaY[i]);
            if (sizeUv != 0) {
                s->PaUv[i] = MmGetPhysicalAddress(s->VaUv[i]);
            }
            /* a frame that is not written completely must not show what was here before */
            RtlZeroMemory(s->VaY[i], size);
            if (sizeUv != 0) {
                RtlZeroMemory(s->VaUv[i], sizeUv);
            }
            /* whatever is left dirty must not land on DMA data later */
            if (s->AllocCache == MmCached) {
                HrxDcacheCleanInvalidate(s->VaY[i], size);
                if (sizeUv != 0) {
                    HrxDcacheCleanInvalidate(s->VaUv[i], sizeUv);
                }
            }
        }
        s->RingCount = i;
        HrxWriteDiagDword(Dev, L"StreamRingCount", i);
        if (i < 3) {
            HrxStreamFree(Dev);
            HrxWriteDiagDword(Dev, L"StreamRefused", 3);
            return;
        }
    }

    HrxDmaConfig(Dev, pix);
    irql = KeAcquireInterruptSpinLock(s->DmaInt);
    s->Width = w;
    s->Height = h;
    s->PixFmt = pix;
    s->StrideY = sy;
    s->StrideUV = suv;
    s->UVOffset = sy * h;
    s->Bytes = sy * h + suv * rows;
    s->Curr = 0;
    s->Next = -1;
    s->Latest = -1;
    s->Reading = -1;
    s->LineFlags = 0;
    s->Idles = 0;
    s->Errors = 0;
    s->StormCount = 0;
    s->StormStart = KeQueryInterruptTime();
    s->HistStart = s->StormStart;
    s->HistCount = 0;
    s->IsrCount = 0;
    s->Storm = FALSE;
    s->Status2 = st2;
    s->Status11 = st11;
    s->PictureChanged = FALSE;
    s->Running = TRUE;
    KeReleaseInterruptSpinLock(s->DmaInt, irql);

    WR(Dev, DMA_CONFIG2, s->PaY[0].LowPart);
    WR(Dev, DMA_CONFIG3, pix == 0 ? s->PaY[0].LowPart : s->PaUv[0].LowPart);
    HrxUpdate(Dev, DMA_CONFIG7, LINE_FLAG_NUM_MASK, LINE_FLAG_NUM(h / 2));
    WR(Dev, DMA_CONFIG5, 0xffffffff);
    WR(Dev, CED_DYN_CONTROL, 0x1);
    /* one step to the ISR, which may turn both off again */
    irql = KeAcquireInterruptSpinLock(s->DmaInt);
    HrxUpdate(Dev, DMA_CONFIG4, HRX_DMA_INTS, HRX_DMA_INTS_STREAM);
    HrxUpdate(Dev, DMA_CONFIG6, HDMIRX_DMA_EN, HDMIRX_DMA_EN);
    KeReleaseInterruptSpinLock(s->DmaInt, irql);

    s->Starts++;
    HrxWriteDiagDword(Dev, L"StreamCfg1", RD(Dev, DMA_CONFIG1));
    HrxWriteDiagDword(Dev, L"StreamCfg4", RD(Dev, DMA_CONFIG4));
    HrxWriteDiagDword(Dev, L"StreamCfg6", RD(Dev, DMA_CONFIG6));
    HrxWriteDiagDword(Dev, L"StreamCfg7", RD(Dev, DMA_CONFIG7));
    HrxWriteDiagDword(Dev, L"StreamPhys0", s->PaY[0].LowPart);
    HrxWriteDiagDword(Dev, L"StreamRunning", 1);
    HrxWriteDiagDword(Dev, L"StreamStarts", s->Starts);
    HrxWriteDiagDword(Dev, L"StreamRefused", 0);
    HrxWriteDiagDword(Dev, L"StreamWidth", w);
    HrxWriteDiagDword(Dev, L"StreamHeight", h);
    HrxWriteDiagDword(Dev, L"StreamPixFmt", pix);
    HrxWriteDiagDword(Dev, L"StreamCachedBuffers", s->AllocCache == MmCached);
    HRX_LOG("stream start: %ux%u fmt %u", w, h, pix);
}

VOID
HrxHwStreamWant(_In_ PHRX_DEVICE Dev, _In_opt_ PKSPIN Pin)
{
    KIRQL irql;

    KeAcquireSpinLock(&Dev->Lock, &irql);
    Dev->Stream.ActivePin = Pin;
    Dev->Stream.Want = (Pin != NULL);
    KeReleaseSpinLock(&Dev->Lock, irql);
    if (Pin == NULL) {
        KeFlushQueuedDpcs();
    }
    KeSetEvent(&Dev->Rx.Wake, IO_NO_INCREMENT, FALSE);
}

BOOLEAN
HrxHwTakeFrame(_In_ PHRX_DEVICE Dev, _In_ ULONG LastSeq, _Out_ HRX_FRAME_INFO *F)
{
    HRX_STREAM *s = &Dev->Stream;
    BOOLEAN ok = FALSE;
    KIRQL irql;
    LONG idx;

    RtlZeroMemory(F, sizeof(*F));
    F->Index = -1;
    if (s->DmaInt == NULL) {
        return FALSE;
    }
    irql = KeAcquireInterruptSpinLock(s->DmaInt);
    idx = s->Latest;
    if (s->Running && idx >= 0 && s->FrameSeq[idx] != LastSeq) {
        s->Reading = idx;
        s->Latest = -1;
        F->Index = idx;
        F->Va = (PUCHAR)s->VaY[idx];
        F->VaUv = (PUCHAR)s->VaUv[idx];
        F->Width = s->Width;
        F->Height = s->Height;
        F->PixFmt = s->PixFmt;
        F->StrideY = s->StrideY;
        F->StrideUV = s->StrideUV;
        F->UVOffset = s->UVOffset;
        F->Qpc = s->Qpc[idx];
        F->Seq = s->FrameSeq[idx];
        F->Bytes = s->Bytes;
        F->Cached = (s->AllocCache == MmCached);
        ok = TRUE;
    }
    KeReleaseInterruptSpinLock(s->DmaInt, irql);
    return ok;
}

VOID
HrxHwReleaseFrame(_In_ PHRX_DEVICE Dev)
{
    HRX_STREAM *s = &Dev->Stream;
    KIRQL irql;

    if (s->DmaInt == NULL) {
        return;
    }
    irql = KeAcquireInterruptSpinLock(s->DmaInt);
    s->Reading = -1;
    KeReleaseInterruptSpinLock(s->DmaInt, irql);
}

LONGLONG
HrxQpcTo100ns(_In_ LONGLONG Qpc)
{
    LARGE_INTEGER f;

    (VOID)KeQueryPerformanceCounter(&f);
    return (Qpc / f.QuadPart) * 10000000LL + ((Qpc % f.QuadPart) * 10000000LL) / f.QuadPart;
}

/* Stage 3 with the DMA interrupt connected: one frame through the stream engine. */
static VOID
HrxCaptureViaStream(_In_ PHRX_DEVICE Dev, _In_ ULONG Seq)
{
    HRX_FRAME_INFO f;
    NTSTATUS status = STATUS_IO_TIMEOUT;
    ULONGLONG t0 = HrxNowMs();
    ULONG i, total;

    HrxStreamStart(Dev);
    if (!Dev->Stream.Running) {
        status = STATUS_DEVICE_NOT_READY;
    } else {
        for (i = 0; i < 150; i++) {
            if (HrxHwTakeFrame(Dev, 0, &f)) {
                total = f.UVOffset + f.StrideUV * (f.PixFmt == 3 ? f.Height / 2 : f.PixFmt == 0 ? 0 : f.Height);
                HrxWriteDiagDword(Dev, L"CaptureWidth", f.Width);
                HrxWriteDiagDword(Dev, L"CaptureHeight", f.Height);
                HrxWriteDiagDword(Dev, L"CapturePixFmt", f.PixFmt);
                HrxWriteDiagDword(Dev, L"CaptureStrideY", f.StrideY);
                HrxWriteDiagDword(Dev, L"CaptureStrideUV", f.StrideUV);
                HrxWriteDiagDword(Dev, L"CaptureUVOffset", f.UVOffset);
                HrxWriteDiagDword(Dev, L"CaptureBytes", total);
                if (f.Cached) {
                    HrxDcacheCleanInvalidate(f.Va, f.UVOffset);
                    if (f.VaUv != NULL && total > f.UVOffset) {
                        HrxDcacheCleanInvalidate(f.VaUv, total - f.UVOffset);
                    }
                }
                status = HrxWriteFile2(f.Va, f.PixFmt == 0 ? total : f.UVOffset,
                                       f.VaUv, f.PixFmt == 0 ? 0 : total - f.UVOffset);
                HrxHwReleaseFrame(Dev);
                if (NT_SUCCESS(status)) {
                    HrxWriteDiagValue(Dev, L"CaptureFile", REG_SZ, HRX_CAPTURE_PATH, sizeof(HRX_CAPTURE_PATH));
                }
                break;
            }
            if (Dev->Stream.Storm) {
                status = STATUS_INTERRUPT_STILL_CONNECTED;
                break;
            }
            HrxSleepMs(10);
        }
        HrxStreamStop(Dev);
    }
    HrxWriteDiagDword(Dev, L"CaptureMs", (ULONG)(HrxNowMs() - t0));
    HrxWriteDiagDword(Dev, L"CaptureDmaErrors", Dev->Stream.Errors);
    HrxWriteDiagDword(Dev, L"CaptureStatus", (ULONG)status);
    HrxWriteDiagDword(Dev, L"CaptureSeqDone", Seq);
}

/* ---- the receiver thread -------------------------------------------------------- */

static VOID
HrxStep(_In_ PHRX_DEVICE Dev)
{
    HRX_RX *rx = &Dev->Rx;
    BOOLEAN present = HrxTx5v(Dev);
    ULONGLONG now = HrxNowMs();

    if (present != rx->Plugged) {
        HrxPlugout(Dev);
        if (present) {
            HrxPlugin(Dev);
        }
        HrxWriteDiagDword(Dev, L"Plugged", rx->Plugged);
        return;
    }
    if (!rx->Plugged) {
        return;
    }

    if (rx->Locked) {
        ULONG req;

        if (HrxReadParamDword(Dev, L"CaptureRequest", &req) && req != 0 && req != rx->CaptureSeq) {
            rx->CaptureSeq = req;
            if (Dev->Stream.Running) {
                HrxWriteDiagDword(Dev, L"CaptureStatus", (ULONG)STATUS_DEVICE_BUSY);
                HrxWriteDiagDword(Dev, L"CaptureSeqDone", req);
            } else if (Dev->Stream.DmaInt != NULL) {
                HrxCaptureViaStream(Dev, req);
            } else {
                HrxCaptureOne(Dev, req);
            }
        }
        if (Dev->Stream.Running && Dev->Stream.PictureChanged) {
            /* lock again if it is still another picture, else just restart */
            BOOLEAN other = !hrx_same_picture(RD(Dev, DMA_STATUS2), RD(Dev, DMA_STATUS11),
                                              Dev->Stream.Status2, Dev->Stream.Status11);

            HrxStreamStop(Dev);
            rx->StreamRetryAfter = now + 100;
            if (other) {
                rx->ModeChanges++;
                HrxWriteDiagDword(Dev, L"ModeChanges", rx->ModeChanges);
                HRX_LOG("the picture changed while streaming");
                rx->Locked = FALSE;
                HrxDmaStop(Dev);
                HrxWriteDiagDword(Dev, L"Locked", 0);
                rx->NextLockTry = now + 50;
                return;
            }
        } else if (Dev->Stream.Running && Dev->Stream.Storm) {
            HrxStreamStop(Dev);
            rx->StreamRetryAfter = now + 5000;
        } else if (Dev->Stream.Want && !Dev->Stream.Running && now >= rx->StreamRetryAfter) {
            HrxStreamStart(Dev);
            if (!Dev->Stream.Running) {     /* interlaced, or no contiguous memory: not at every step */
                rx->StreamRetryAfter = now + HRX_START_RETRY_MS;
            }
        } else if (!Dev->Stream.Want && Dev->Stream.Running) {
            HrxStreamStop(Dev);
        } else if (Dev->Stream.Running && now >= rx->NextStreamReport) {
            rx->NextStreamReport = now + 2000;
            HrxWriteDiagDword(Dev, L"StreamFrames", Dev->Stream.Seq);
            HrxWriteDiagDword(Dev, L"StreamIsrCount", Dev->Stream.IsrCount);
            HrxWriteDiagDword(Dev, L"StreamDmaErrors", Dev->Stream.Errors);
            HrxWriteDiagDword(Dev, L"StreamStorm", Dev->Stream.Storm);
        }
        if (!HrxSignalLocked(Dev)) {
            HRX_LOG("lock lost");
            rx->Locked = FALSE;
            HrxStreamStop(Dev);
            HrxDmaStop(Dev);
            HrxWriteDiagDword(Dev, L"Locked", 0);
            rx->NextLockTry = now + 50;
        } else if (now >= rx->NextModeCheck) {
            rx->NextModeCheck = now + HRX_MODE_CHECK_MS;
            if (RD(Dev, DMA_STATUS2) != rx->DmaStatus2 || RD(Dev, DMA_STATUS3) != rx->DmaStatus3) {
                rx->ModeChanges++;
                HrxWriteDiagDword(Dev, L"ModeChanges", rx->ModeChanges);
                HRX_LOG("mode change");
                rx->Locked = FALSE;
                HrxStreamStop(Dev);
                HrxDmaStop(Dev);
                rx->NextLockTry = now + 50;
            }
        }
        return;
    }

    /* Plugged, not locked: wait for a TMDS clock, then lock. */
    if (RD(Dev, CMU_STATUS) & TMDSQPCLK_LOCKED_ST) {
        if (now >= rx->NextLockTry) {
            if (!HrxTryLock(Dev)) {
                /* as Linux: plug out, plug in again, retry later */
                HrxPlugout(Dev);
                HrxPlugin(Dev);
                rx->NextLockTry = HrxNowMs() + HRX_LOCK_RETRY_MS;
            }
            rx->NextModeCheck = HrxNowMs() + HRX_MODE_CHECK_MS;
        }
        return;
    }

    /* No TMDS clock: maybe the HPD level is the wrong one. */
    if (rx->HpdAuto && rx->HpdResult == 0 && rx->HpdFlips < 2 &&
        now - rx->HpdSince > HRX_HPD_TRY_MS) {
        HrxHpd(Dev, FALSE);
        rx->HpdLevel = !rx->HpdLevel;
        rx->HpdFlips++;
        HrxHpd(Dev, TRUE);
        HrxWriteDiagDword(Dev, L"HpdLevel", rx->HpdLevel);
        HrxWriteDiagDword(Dev, L"HpdFlips", rx->HpdFlips);
        HRX_LOG("no TMDS clock in %u ms: HPD level now %u", HRX_HPD_TRY_MS, rx->HpdLevel);
    }
}

static KSTART_ROUTINE HrxThread;

static VOID
HrxThread(_In_ PVOID Context)
{
    PHRX_DEVICE dev = (PHRX_DEVICE)Context;
    HRX_RX *rx = &dev->Rx;
    LARGE_INTEGER timeout;
    ULONG ovr;

    HrxInit(dev);

    if (HrxReadParamDword(dev, L"HpdLevelOverride", &ovr) && ovr <= 1) {
        rx->HpdLevel = ovr;
        rx->HpdAuto = FALSE;
    } else {
        rx->HpdLevel = dev->HpdTriggerLevel == 0 ? 0 : 1;
        rx->HpdAuto = TRUE;
    }
    HrxWriteDiagDword(dev, L"HpdLevel", rx->HpdLevel);
    HrxWriteDiagDword(dev, L"HpdAuto", rx->HpdAuto);
    HrxWriteDiagDword(dev, L"HpdFlips", 0);
    HrxWriteDiagDword(dev, L"HpdResult", 0);
    HrxWriteDiagDword(dev, L"Plugged", 0);
    HrxWriteDiagDword(dev, L"Locked", 0);

    /* hdmirx_load_default_edid(): HPD low, EDID, HPD high */
    HrxHpd(dev, FALSE);
    if (HrxReadParamDword(dev, L"EdidProfile", &ovr) && ovr == 1) {
        HrxWriteEdid(dev, g_Edid4k30, sizeof(g_Edid4k30));
        HrxWriteDiagDword(dev, L"EdidInUse", 1);
    } else {
        HrxWriteEdid(dev, g_Edid1080p60, sizeof(g_Edid1080p60));
        HrxWriteDiagDword(dev, L"EdidInUse", 0);
    }
    HrxHpd(dev, TRUE);

    timeout.QuadPart = -10LL * 1000 * HRX_POLL_MS;
    while (!rx->Stop) {
        HrxStep(dev);
        (VOID)KeWaitForSingleObject(&rx->Wake, Executive, KernelMode, FALSE, &timeout);
    }

    HrxStreamStop(dev);
    HrxPlugout(dev);
    HrxHpd(dev, FALSE);
    HrxCapFree(dev);
    HrxStreamWaitReader(dev);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* ---- stage 0 probe, kept: the snapshot of what the firmware left ------------------ */

_IRQL_requires_(PASSIVE_LEVEL)
VOID
HrxHwProbe(_In_ PHRX_DEVICE Dev)
{
    ULONG pmu = 0, gate61 = 0;

    if (Dev->Pmu != NULL) {
        pmu = HrxRead(Dev->Pmu, PMU_REPAIR_STATUS);
    }
    if (Dev->Cru != NULL) {
        gate61 = HrxRead(Dev->Cru, CRU_CLKGATE_CON(61));
        HrxWriteDiagDword(Dev, L"CruGate59", HrxRead(Dev->Cru, CRU_CLKGATE_CON(59)));
        HrxWriteDiagDword(Dev, L"CruGate61", gate61);
        HrxWriteDiagDword(Dev, L"CruGate65", HrxRead(Dev->Cru, CRU_CLKGATE_CON(65)));
        HrxWriteDiagDword(Dev, L"CruSel128", HrxRead(Dev->Cru, CRU_CLKSEL_CON(128)));
        HrxWriteDiagDword(Dev, L"CruRst59", HrxRead(Dev->Cru, CRU_SOFTRST_CON(59)));
        HrxWriteDiagDword(Dev, L"CruRst61", HrxRead(Dev->Cru, CRU_SOFTRST_CON(61)));
    }
    if (Dev->PmuCru != NULL) {
        HrxWriteDiagDword(Dev, L"PmuCruGate4", HrxRead(Dev->PmuCru, CRU_CLKGATE_CON(4)));
        HrxWriteDiagDword(Dev, L"PmuCruSel15", HrxRead(Dev->PmuCru, CRU_CLKSEL_CON(15)));
    }
    HrxWriteDiagDword(Dev, L"PmuRepair", pmu);

    if (Dev->SysGrf != NULL) {
        HrxWriteDiagDword(Dev, L"GrfChipId", HrxRead(Dev->SysGrf, SYS_GRF_CHIP_ID));
        HrxWriteDiagDword(Dev, L"GrfSocCon1", HrxRead(Dev->SysGrf, SYS_GRF_SOC_CON1));
        HrxWriteDiagDword(Dev, L"GrfSocStatus1", HrxRead(Dev->SysGrf, SYS_GRF_SOC_STATUS1));
    }
    if (Dev->Vo1Grf != NULL) {
        HrxWriteDiagDword(Dev, L"Vo1GrfCon2", HrxRead(Dev->Vo1Grf, VO1_GRF_VO1_CON2));
    }

    /* An access with PD_VO1 off or pclk_hdmirx gated is an external abort. */
    Dev->ClocksOk = (pmu & PD_VO1_ON) != 0 && (gate61 & GATE61_PCLK_HDMIRX) == 0 && Dev->Mmio != NULL;
    HrxWriteDiagDword(Dev, L"ClocksOk", Dev->ClocksOk);
    if (!Dev->ClocksOk) {
        HRX_LOG("controller not readable: pmu 0x%08x gate61 0x%08x", pmu, gate61);
        return;
    }

    HrxWriteDiagDword(Dev, L"RegGlobalSwEnable", RD(Dev, GLOBAL_SWENABLE));
    HrxWriteDiagDword(Dev, L"RegTimerRefBase", RD(Dev, GLOBAL_TIMER_REF_BASE));
    HrxWriteDiagDword(Dev, L"RegCoreConfig", RD(Dev, CORE_CONFIG));
    HrxWriteDiagDword(Dev, L"RegCmuConfig0", RD(Dev, CMU_CONFIG0));
    HrxWriteDiagDword(Dev, L"RegCmuStatus", RD(Dev, CMU_STATUS));
    HrxWriteDiagDword(Dev, L"RegPhyConfig", RD(Dev, PHY_CONFIG));
    HrxWriteDiagDword(Dev, L"RegPhyStatus", RD(Dev, PHY_STATUS));
    HrxWriteDiagDword(Dev, L"RegPhyCregConfig0", RD(Dev, PHYCREG_CONFIG0));
    HrxWriteDiagDword(Dev, L"RegPhyCregStatus", RD(Dev, PHYCREG_STATUS));
}

/* exported by the kernel, declared only in ntifs.h */
NTSYSAPI NTSTATUS NTAPI ZwWaitForSingleObject(_In_ HANDLE Handle, _In_ BOOLEAN Alertable,
                                              _In_opt_ PLARGE_INTEGER Timeout);

VOID
HrxHwGetSignal(_In_ PHRX_DEVICE Dev, _Out_ HRX_SIGNAL *Signal)
{
    KIRQL irql;

    KeAcquireSpinLock(&Dev->Lock, &irql);
    *Signal = Dev->Signal;
    KeReleaseSpinLock(&Dev->Lock, irql);
}

_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS
HrxHwStart(_In_ PHRX_DEVICE Dev)
{
    HANDLE h;
    NTSTATUS status;

    if (Dev->Rx.Thread != NULL) {
        return STATUS_SUCCESS;
    }
    Dev->Rx.Stop = FALSE;
    KeClearEvent(&Dev->Rx.Wake);
    KeInitializeDpc(&Dev->Stream.FrameDpc, HrxFrameDpc, Dev);
    Dev->Stream.Reading = -1;
    Dev->Stream.Latest = -1;
    Dev->Stream.ConnectStatus = HrxConnectDma(Dev);
    HrxWriteDiagDword(Dev, L"DmaIrqConnect", (ULONG)Dev->Stream.ConnectStatus);
    status = PsCreateSystemThread(&h, THREAD_ALL_ACCESS, NULL, NULL, NULL, HrxThread, Dev);
    if (!NT_SUCCESS(status)) {
        HrxDisconnectDma(Dev);
        return status;
    }
    status = ObReferenceObjectByHandle(h, THREAD_ALL_ACCESS, *PsThreadType, KernelMode,
                                       (PVOID *)&Dev->Rx.Thread, NULL);
    if (!NT_SUCCESS(status)) {
        /* the thread runs; the device goes away, so wait until it has stopped */
        Dev->Rx.Thread = NULL;
        Dev->Rx.Stop = TRUE;
        KeSetEvent(&Dev->Rx.Wake, IO_NO_INCREMENT, FALSE);
        (VOID)ZwWaitForSingleObject(h, FALSE, NULL);
        HrxDisconnectDma(Dev);
        KeFlushQueuedDpcs();
        HrxStreamFree(Dev);
    }
    ZwClose(h);
    return status;
}

_IRQL_requires_(PASSIVE_LEVEL)
VOID
HrxHwStop(_In_ PHRX_DEVICE Dev)
{
    if (Dev->Rx.Thread == NULL) {
        return;
    }
    Dev->Rx.Stop = TRUE;
    KeSetEvent(&Dev->Rx.Wake, IO_NO_INCREMENT, FALSE);
    (VOID)KeWaitForSingleObject(Dev->Rx.Thread, Executive, KernelMode, FALSE, NULL);
    ObDereferenceObject(Dev->Rx.Thread);
    Dev->Rx.Thread = NULL;
    HrxDisconnectDma(Dev);
    KeFlushQueuedDpcs();
    HrxStreamFree(Dev);
}
