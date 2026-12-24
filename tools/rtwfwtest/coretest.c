/*
 * coretest - host tests for the rtw8852be core (drivers/net/rtw8852be
 * rtwmac.c, rtwpci.c, rtwh2c.c, rtwcore.c, rtwfw.c):
 *
 *   1. H2C framing: the TX WD body and H2C header bytes of a download
 *      header packet, a download section packet and a firmware command.
 *   2. The download plan of rtw8852b_fw-2.bin (sections, header to send).
 *   3. W1 against a simulated chip: power on, firmware download over the
 *      CH12 ring (the simulator walks the ring, checks every packet and
 *      reassembles the image), efuse, MAC init, power off.
 *   4. Failures stop in bounded (simulated) time and leave the MAC off:
 *      power never ready, firmware never ready, a dead register window.
 *   5. W2 without a radio: RX descriptor, C2H and beacon parsing with
 *      synthesized buffers, and the interrupt path on the simulator (the
 *      firmware's done ACK for an H2C arrives in RXQ, the ISR claims it
 *      and masks, the service routine delivers it and unmasks).
 *   6. W3: channel math, the BB/RF table walk (headline selection and the
 *      if/elif/else/end branches) on synthetic tables and on the real
 *      firmware elements, PPDU status RSSI and SSID decoding, then PHY
 *      init, every scan channel and a beacon with its RSSI through RXQ on
 *      the simulator (which models the RF serial interface).
 *
 *   coretest <rtw8852b_fw-2.bin>
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../drivers/net/rtw8852be/rtwcore.h"
#include "../../drivers/net/rtw8852be/rtw89_reg_ax.h"
#include "../../drivers/net/rtw8852be/rtw89_reg_phy.h"

static int failures;

#define CHECK(cond, ...)                                    \
    do {                                                    \
        if (!(cond)) {                                      \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);     \
            printf(__VA_ARGS__);                            \
            printf("\n");                                   \
            failures++;                                     \
        }                                                   \
    } while (0)

/* ------------------------------------------------------------ simulator */

#define SIM_MMIO        0x100000
#define SIM_EFUSE       0x800

typedef struct sim {
    u8 mmio[SIM_MMIO];
    u8 efuse[SIM_EFUSE];
    u64 now;
    int mac_on;
    /* faults */
    int no_syspwr;
    int fw_never_ready;
    int dead;
    /* the firmware the device saw */
    const u8 *expect_img;
    u32 expect_len;
    const rtwfw_bin *plan;
    u32 hdr_pkts, sec_pkts, sec_bytes, bad_pkts, ch12_hw;
    u32 sec_index, sec_off;
    u8 *ring_va;    /* CH12 BD ring (host memory, so "DMA" = pointer) */
    u8 *h2c_va;
    u64 h2c_dma;
    u32 h2c_cmds;
    /* RXQ, for C2H the firmware sends back */
    u8 **rxq_va;
    u32 rxq_len, rxq_hw;
    /* RF registers behind the serial interface (W3) */
    u32 rf[2][256];
    u32 swsi_writes, swsi_reads;
    int rf_no_lock;     /* the synthesizer never reports lock */
    int iqk;            /* the calibration engine: 0 silent, 1 works, 2 reports failure */
    u32 iqk_shots;
} sim;

static u32 mrd32(sim *s, u32 o) { return rtw_get_le32(s->mmio + o); }
static void mwr32(sim *s, u32 o, u32 v) { rtw_put_le32(s->mmio + o, v); }

/* read side effects: the bits the chip sets on its own */
static void
sim_before_read(sim *s, u32 reg)
{
    u32 v = mrd32(s, reg);

    switch (reg) {
    case R_AX_SYS_PW_CTRL:
        if (!s->no_syspwr) {
            v |= B_AX_RDY_SYSPWR;
        }
        break;
    case R_AX_WDE_INI_STATUS:
        v |= WDE_MGN_INI_RDY;
        break;
    case R_AX_PLE_INI_STATUS:
        v |= PLE_MGN_INI_RDY;
        break;
    case R_AX_SS_CTRL:
        v |= B_AX_SS_INIT_DONE_1;
        break;
    case R_AX_IC_PWR_STATE:
        v = rtw_replace32(v, s->mac_on ? MAC_AX_MAC_ON : 0, B_AX_WLMAC_PWR_STE_MASK);
        break;
    case R_AX_PUB_PAGE_INFO2:
        /* all public pages free: g0 used 0 + g1 used 0 + public 446 */
        v = rtw_replace32(v, mrd32(s, R_AX_PUB_PAGE_CTRL2) & B_AX_PUBPG_ALL_MASK, B_AX_PUB_AVAL_PG_MASK);
        break;
    case R_AX_SYS_WL_EFUSE_CTRL:
        v |= B_AX_AUTOLOAD_SUS;
        break;
    case R_AX_LTE_CTRL:
        v |= BIT(29);       /* byte 3 bit 5: LTE indirect access ready */
        break;
    /* BB calibration engines report done at once */
    case RTW_PHY_CR_BASE + R_DACK_S0P0:
    case RTW_PHY_CR_BASE + R_DACK_S0P1:
    case RTW_PHY_CR_BASE + R_DACK_S1P0:
    case RTW_PHY_CR_BASE + R_DACK_S1P1:
        v |= BIT(31);
        break;
    case RTW_PHY_CR_BASE + R_DACK_S0P2:
    case RTW_PHY_CR_BASE + R_DACK_S0P3:
    case RTW_PHY_CR_BASE + R_DACK10S:
    case RTW_PHY_CR_BASE + R_DACK11S:
        v |= BIT(2);
        break;
    case RTW_PHY_CR_BASE + 0xBFF8:
        v = (v & ~0xFFu) | (s->iqk ? 0x55u : 0u);
        break;
    case RTW_PHY_CR_BASE + R_NCTL_RPT:
        v = (v & ~B_NCTL_RPT_FLG) | (s->iqk == 2 ? B_NCTL_RPT_FLG : 0u);
        break;
    case RTW_PHY_CR_BASE + R_DRCK_RS:
        v |= B_DRCK_RS_DONE;
        break;
    case RTW_PHY_CR_BASE + R_ADDCKR0:
    case RTW_PHY_CR_BASE + R_ADDCKR1:
        v |= BIT(0);
        break;
    default:
        break;
    }
    mwr32(s, reg, v);
}

/* what an RF register reads as: the status bits the RF sets on its own */
static u32
sim_rf_read(sim *s, u32 path, u32 addr)
{
    u32 v = s->rf[path][addr & 0xFF];

    if (addr == RR_RCKS) {
        v |= BIT(3);        /* RCK done */
    } else if (addr == RR_SYNFB && !s->rf_no_lock) {
        v |= RR_SYNFB_LK;   /* synthesizer locked */
    } else if (addr == RR_LPF) {
        v &= ~RR_LPF_BUSY;  /* LCK finished */
    }
    return v & 0xFFFFF;
}

static void sim_ch12_doorbell(sim *s, u32 wp);

/* RX descriptor (short) + C2H done ACK, as the chip would DMA it into RXQ */
static u32
build_rx(u8 *buf, u32 type, const u8 *pkt, u32 len, u32 drv_info_units)
{
    u32 off = 4 + drv_info_units * 8 + 16;

    memset(buf, 0, off);
    rtw_put_le32(buf, (1u << 15) | (1u << 14) | (off + len));  /* FS, LS, write size */
    rtw_put_le32(buf + 4, len | (type << 24) | (drv_info_units << 28));
    memcpy(buf + off, pkt, len);
    return off + len;
}

static void
sim_c2h_done_ack(sim *s, u32 h2c_hdr0)
{
    u8 c2h[12];
    u32 w2;

    rtw_put_le32(c2h, 1u | (0u << 2) | (1u << 8));     /* MAC, class INFO, DONE_ACK */
    rtw_put_le32(c2h + 4, 12);
    w2 = (h2c_hdr0 & 0xFFFF) | (0u << 16) | (h2c_hdr0 & 0xFF000000u);  /* cat/class/func, return 0, seq */
    rtw_put_le32(c2h + 8, w2);
    build_rx(s->rxq_va[s->rxq_hw], RTW89_CORE_RX_TYPE_C2H, c2h, 12, 0);
    s->rxq_hw = (s->rxq_hw + 1) % s->rxq_len;
    mwr32(s, R_AX_RXQ_RXBD_IDX & ~3u,
          (mrd32(s, R_AX_RXQ_RXBD_IDX & ~3u) & ~TXBD_HW_IDX_MASK) | FIELD_PREP32(TXBD_HW_IDX_MASK, s->rxq_hw));
    mwr32(s, R_AX_PCIE_HISR00, mrd32(s, R_AX_PCIE_HISR00) | B_AX_RXDMA_INT);
}

/* write side effects */
static void
sim_after_write(sim *s, u32 reg)
{
    u32 v = mrd32(s, reg);

    switch (reg) {
    case R_AX_SYS_PW_CTRL:
        if (v & B_AX_APFN_ONMAC) {
            s->mac_on = 1;
        }
        if (v & B_AX_APFM_OFFMAC) {
            s->mac_on = 0;
        }
        v &= ~(B_AX_APFN_ONMAC | B_AX_APFM_OFFMAC);
        break;
    case R_AX_WLAN_XTAL_SI_CTRL:
        v &= ~B_AX_WL_XTAL_SI_CMD_POLL;
        break;
    case R_AX_EFUSE_CTRL:
        if (!(v & B_AX_EF_RDY)) {
            u32 a = FIELD_GET32(B_AX_EF_ADDR_MASK, v);
            v = (v & ~0xFFu) | (a < SIM_EFUSE ? s->efuse[a] : 0xFF) | B_AX_EF_RDY;
        }
        break;
    case R_AX_MDIO_CFG:
        v &= ~(u32)(B_AX_MDIO_RFLAG | B_AX_MDIO_WFLAG);
        break;
    case R_AX_DBI_FLAG:
        v &= ~(B_AX_DBI_RFLAG | B_AX_DBI_WFLAG);
        break;
    case R_AX_PCIE_INIT_CFG1:
        v &= ~B_AX_RST_BDRAM;
        break;
    case R_AX_ADDR_CAM_CTRL:
        v &= ~B_AX_ADDR_CAM_CLR;
        break;
    case R_AX_RESPBA_CAM_CTRL:
        v &= ~B_AX_BACAM_RST_MASK;
        break;
    case R_AX_PLATFORM_ENABLE:
        if ((v & B_AX_WCPU_EN) && (mrd32(s, R_AX_WCPU_FW_CTRL) & B_AX_WCPU_FWDL_EN)) {
            /* the boot ROM opens the H2C path for the download */
            mwr32(s, R_AX_WCPU_FW_CTRL, mrd32(s, R_AX_WCPU_FW_CTRL) | B_AX_H2C_PATH_RDY);
            s->sec_index = 0;
            s->sec_off = 0;
        }
        break;
    case R_AX_CH12_TXBD_IDX & ~3u:
        sim_ch12_doorbell(s, v & 0xFFFF);
        return;
    case R_AX_PCIE_HISR00:
    case R_AX_PCIE_HISR10:
    case R_AX_HISR0:
        return;     /* handled in the write paths below (write 1 to clear) */
    case R_AX_RXBD_RWPTR_CLR:
        if (v & B_AX_CLR_RXQ_IDX) {
            s->rxq_hw = 0;
            mwr32(s, R_AX_RXQ_RXBD_IDX & ~3u, 0);
        }
        v = 0;
        break;
    case R_AX_TXBD_RWPTR_CLR1:
        if (v & B_AX_CLR_CH12_IDX) {
            s->ch12_hw = 0;
            mwr32(s, R_AX_CH12_TXBD_IDX & ~3u, 0);
        }
        v = 0;
        break;
    case RTW_PHY_CR_BASE + R_NCTL_CFG:
        s->iqk_shots++;
        break;
    case RTW_PHY_CR_BASE + R_SWSI_DATA_V1: {
        /* rtw89_phy_write_rf_a: path, address, data, optional bit mask */
        u32 path = FIELD_GET32(B_SWSI_DATA_PATH_V1, v), addr = FIELD_GET32(B_SWSI_DATA_ADDR_V1, v);
        u32 data = FIELD_GET32(B_SWSI_DATA_VAL_V1, v), mask = 0xFFFFF;

        if (v & B_SWSI_DATA_BIT_MASK_EN_V1) {
            mask = mrd32(s, RTW_PHY_CR_BASE + R_SWSI_BIT_MASK_V1) & 0xFFFFF;
        }
        if (path < 2) {
            s->rf[path][addr] = (s->rf[path][addr] & ~mask) | (data & mask);
        }
        s->swsi_writes++;
        break;
    }
    case RTW_PHY_CR_BASE + R_SWSI_READ_ADDR_V1: {
        u32 a = FIELD_GET32(B_SWSI_READ_ADDR_V1, v);
        u32 path = FIELD_GET32(B_SWSI_READ_ADDR_PATH_V1, a), addr = FIELD_GET32(B_SWSI_READ_ADDR_ADDR_V1, a);

        mwr32(s, RTW_PHY_CR_BASE + R_SWSI_V1, (path < 2 ? sim_rf_read(s, path, addr) : 0) | B_SWSI_R_DATA_DONE_V1);
        s->swsi_reads++;
        break;
    }
    default:
        break;
    }
    mwr32(s, reg, v);
}

/* The chip's side of CH12: read each new BD, check the packet, advance. */
static void
sim_ch12_doorbell(sim *s, u32 wp)
{
    while (s->ch12_hw != wp) {
        const u8 *bd = s->ring_va + s->ch12_hw * RTW_BD_SIZE;
        u16 len = rtw_get_le16(bd), opt = rtw_get_le16(bd + 2);
        u64 dma = ((u64)FIELD_GET32(RTW89_PCI_TXBD_OPT_DMA_HI, opt) << 32) | rtw_get_le32(bd + 4);
        const u8 *pkt = s->h2c_va + (dma - s->h2c_dma);
        u32 dw0 = rtw_get_le32(pkt), dw2 = rtw_get_le32(pkt + 8);
        u32 size = FIELD_GET32(RTW89_TXWD_BODY2_TXPKT_SIZE, dw2);
        int fwdl = (dw0 & RTW89_TXWD_BODY0_FW_DL) != 0;
        const u8 *pl = pkt + RTW_TXWD_BODY_SIZE;
        u32 fwctrl = mrd32(s, R_AX_WCPU_FW_CTRL);

        if (!(opt & RTW89_PCI_TXBD_OPT_LS) || FIELD_GET32(RTW89_TXWD_BODY0_CHANNEL_DMA, dw0) != 12 ||
            size + RTW_TXWD_BODY_SIZE != len || dma < s->h2c_dma ||
            dma + len > s->h2c_dma + RTW_H2C_SLOTS * RTW_H2C_SLOT_SIZE) {
            s->bad_pkts++;
        } else if (!fwdl && (fwctrl & B_AX_WCPU_FWDL_EN) && !(fwctrl & B_AX_FWDL_PATH_RDY)) {
            /* the download header: H2C header, then the image header */
            u32 h0 = rtw_get_le32(pl), h1 = rtw_get_le32(pl + 4);

            if (FIELD_GET32(H2C_HDR_CAT_MASK, h0) != H2C_CAT_MAC ||
                FIELD_GET32(H2C_HDR_CLASS_MASK, h0) != H2C_CL_MAC_FWDL ||
                FIELD_GET32(H2C_HDR_FUNC_MASK, h0) != H2C_FUNC_MAC_FWHDR_DL ||
                FIELD_GET32(H2C_HDR_TOTAL_LEN_MASK, h1) != size ||
                size != s->plan->send_hdr_len + RTW_H2C_HDR_LEN ||
                memcmp(pl + 8, s->expect_img, 28) != 0 ||          /* words 0..6 as in the image */
                (rtw_get_le32(pl + 8 + 28) & 0xFFFF) != RTWFW_PART_SIZE) {
                s->bad_pkts++;
            }
            s->hdr_pkts++;
            mwr32(s, R_AX_WCPU_FW_CTRL, fwctrl | B_AX_FWDL_PATH_RDY);
        } else if (fwdl) {
            const rtwfw_section *sec = &s->plan->section[s->sec_index];

            if (s->sec_index >= s->plan->sections || size > RTWFW_PART_SIZE ||
                memcmp(pl, s->expect_img + sec->offset + s->sec_off, size) != 0) {
                s->bad_pkts++;
            } else {
                s->sec_off += size;
                if (s->sec_off == sec->len) {
                    s->sec_index++;
                    s->sec_off = 0;
                }
            }
            s->sec_pkts++;
            s->sec_bytes += size;
            if (s->sec_index == s->plan->sections && !s->fw_never_ready) {
                fwctrl = mrd32(s, R_AX_WCPU_FW_CTRL);
                mwr32(s, R_AX_WCPU_FW_CTRL, rtw_replace32(fwctrl, RTW89_FWDL_WCPU_FW_INIT_RDY,
                                                          B_AX_WCPU_FWDL_STS_MASK));
            }
        } else {
            u32 h1 = rtw_get_le32(pl + 4);

            s->h2c_cmds++;      /* a firmware command after the download */
            if ((h1 & H2C_HDR_DONE_ACK) && s->rxq_va != 0) {
                sim_c2h_done_ack(s, rtw_get_le32(pl));
            }
        }
        s->ch12_hw = (s->ch12_hw + 1) % RTW_TXBD_NUM;
        mwr32(s, R_AX_CH12_TXBD_IDX & ~3u,
              (mrd32(s, R_AX_CH12_TXBD_IDX & ~3u) & ~TXBD_HW_IDX_MASK) | FIELD_PREP32(TXBD_HW_IDX_MASK, s->ch12_hw));
    }
}

static u32
s_rd32(void *c, u32 o)
{
    sim *s = c;

    if (s->dead) {
        return 0xFFFFFFFF;
    }
    sim_before_read(s, o & ~3u);
    return mrd32(s, o);
}

static u16
s_rd16(void *c, u32 o)
{
    sim *s = c;

    if (s->dead) {
        return 0xFFFF;
    }
    sim_before_read(s, o & ~3u);
    return rtw_get_le16(s->mmio + o);
}

static u8
s_rd8(void *c, u32 o)
{
    sim *s = c;

    if (s->dead) {
        return 0xFF;
    }
    sim_before_read(s, o & ~3u);
    return s->mmio[o];
}

static int
w1c(sim *s, u32 o, u32 v)
{
    if (o == R_AX_PCIE_HISR00 || o == R_AX_PCIE_HISR10 || o == R_AX_HISR0) {
        mwr32(s, o, mrd32(s, o) & ~v);
        return 1;
    }
    return 0;
}

static void s_wr32(void *c, u32 o, u32 v) { sim *s = c; if (!s->dead && !w1c(s, o, v)) { mwr32(s, o, v); sim_after_write(s, o & ~3u); } }
static void s_wr16(void *c, u32 o, u16 v) { sim *s = c; if (!s->dead) { rtw_put_le16(s->mmio + o, v); sim_after_write(s, o & ~3u); } }
static void s_wr8(void *c, u32 o, u8 v) { sim *s = c; if (!s->dead) { s->mmio[o] = v; sim_after_write(s, o & ~3u); } }

static int
s_cfg_rd8(void *c, u32 o, u8 *v)
{
    (void)c;
    *v = o == 0x82 ? 0x01 : 0x00;   /* RTW89_PCIE_PHY_RATE: Gen1, L1 off */
    return 0;
}

static int s_cfg_wr8(void *c, u32 o, u8 v) { (void)c; (void)o; (void)v; return 0; }
static void s_delay(void *c, u32 us) { ((sim *)c)->now += us; }
static u64 s_time(void *c) { return ((sim *)c)->now; }
static void s_log(void *c, const char *line) { (void)c; if (getenv("CORETEST_LOG")) printf("    log: %s\n", line); }

static const rtw_hal_ops sim_ops = {
    s_rd32, s_rd16, s_rd8, s_wr32, s_wr16, s_wr8, s_cfg_rd8, s_cfg_wr8, s_delay, s_time, 0, s_log,
};

/* --------------------------------------------------------- test fixture */

#define RX_BDS 64

typedef struct fixture {
    sim *s;
    rtw_dev d;
    u8 *rings[RTW89_TXCH_NUM + RTW89_RXCH_NUM];
    u8 *rxbuf[RTW89_RXCH_NUM][RX_BDS];
    u64 rxdma[RTW89_RXCH_NUM][RX_BDS];
    u8 *h2c;
    u8 phy[0x600], log[RTW_EFUSE_LOG_SIZE];
} fixture;

static void
efuse_put(sim *s)
{
    static const u8 mac[6] = { 0x00, 0xE0, 0x4C, 0x88, 0x52, 0xBE };
    u32 i;

    memset(s->efuse, 0xFF, sizeof(s->efuse));
    /* block 0x80 (logical 0x400..0x407), all four words: the PCIe MAC address */
    s->efuse[4] = 0x38;
    s->efuse[5] = 0x00;
    for (i = 0; i < 6; i++) {
        s->efuse[6 + i] = mac[i];
    }
    s->efuse[12] = 0x00;
    s->efuse[13] = 0x00;
    /* block 0x59 (logical 0x2C8..0x2CF), word 1 only: RFE type 1, country 'U' */
    s->efuse[14] = 0x35;
    s->efuse[15] = 0x9D;
    s->efuse[16] = 0x01;
    s->efuse[17] = 'U';
    s->efuse[0x5E9] = 0xAA;    /* power calibration valid */
}

static void
fixture_init(fixture *f, const u8 *img, u32 len)
{
    u32 i;

    memset(f, 0, sizeof(*f));
    f->s = calloc(1, sizeof(sim));
    efuse_put(f->s);
    mwr32(f->s, R_AX_SYS_CFG1, FIELD_PREP32(B_AX_CHIP_VER_MASK, CHIP_CBV));   /* cut B, as on the board */
    rtw_core_init(&f->d, &sim_ops, f->s);
    for (i = 0; i < RTW89_TXCH_NUM; i++) {
        if (RTW_TXCH_USED_MASK & BIT(i)) {
            f->rings[i] = calloc(RTW_TXBD_NUM, RTW_BD_SIZE);
            f->d.tx[i].va = f->rings[i];
            f->d.tx[i].dma = 0x10000000u + i * 0x1000u;
            f->d.tx[i].len = RTW_TXBD_NUM;
        }
    }
    for (i = 0; i < RTW89_RXCH_NUM; i++) {
        u32 j;

        f->rings[RTW89_TXCH_NUM + i] = calloc(RX_BDS, RTW_BD_SIZE);
        f->d.rx[i].va = f->rings[RTW89_TXCH_NUM + i];
        f->d.rx[i].dma = 0x20000000u + i * 0x1000u;
        f->d.rx[i].len = RX_BDS;
        for (j = 0; j < RX_BDS; j++) {
            f->rxbuf[i][j] = calloc(1, RTW_RX_BUF_SIZE);
            f->rxdma[i][j] = 0x40000000u + (i * RX_BDS + j) * 0x4000u;
        }
        f->d.rx[i].rx_va = f->rxbuf[i];
        f->d.rx[i].rx_dma = f->rxdma[i];
        f->d.rx[i].rx_buf_size = RTW_RX_BUF_SIZE;
    }
    f->h2c = calloc(RTW_H2C_SLOTS, RTW_H2C_SLOT_SIZE);
    f->d.h2c_va = f->h2c;
    f->d.h2c_dma = 0x30000000u;
    f->d.efuse_phy = f->phy;
    f->d.efuse_log = f->log;
    f->s->ring_va = f->rings[RTW89_TXCH_CH12];
    f->s->rxq_va = f->rxbuf[RTW89_RXCH_RXQ];
    f->s->rxq_len = RX_BDS;
    f->s->h2c_va = f->h2c;
    f->s->h2c_dma = f->d.h2c_dma;
    if (img) {
        f->d.fw_image = img;
        f->d.fw_image_len = len;
        rtwfw_sections(img, len, &f->d.fw);
        f->s->expect_img = img;
        f->s->expect_len = len;
        f->s->plan = &f->d.fw;
    }
}

static void
fixture_free(fixture *f)
{
    u32 i;

    for (i = 0; i < RTW89_TXCH_NUM + RTW89_RXCH_NUM; i++) {
        free(f->rings[i]);
    }
    for (i = 0; i < RTW89_RXCH_NUM * RX_BDS; i++) {
        free(f->rxbuf[i / RX_BDS][i % RX_BDS]);
    }
    free(f->h2c);
    free(f->s);
}

/* ------------------------------------------------------------------ tests */

static void
test_framing(void)
{
    static const u8 payload[4] = { 0xA1, 0xB2, 0xC3, 0xD4 };
    u8 buf[64];
    u32 n;

    /* download header: no FW_DL bit, H2C header, sequence number, no ACK bits */
    n = rtw_h2c_build(buf, payload, 4, 1, 0, H2C_CAT_MAC, H2C_CL_MAC_FWDL, H2C_FUNC_MAC_FWHDR_DL, 5, 0);
    CHECK(n == 24 + 8 + 4, "hdr packet length %u", n);
    CHECK(rtw_get_le32(buf) == 0x000C0000, "hdr dw0 0x%08x", rtw_get_le32(buf));
    CHECK(rtw_get_le32(buf + 4) == 0 && rtw_get_le32(buf + 12) == 0, "hdr dw1/dw3 not zero");
    CHECK(rtw_get_le32(buf + 8) == 12, "hdr dw2 (pkt size) 0x%08x", rtw_get_le32(buf + 8));
    CHECK(rtw_get_le32(buf + 24) == 0x0500000D, "h2c hdr0 0x%08x", rtw_get_le32(buf + 24));
    CHECK(rtw_get_le32(buf + 28) == 12, "h2c hdr1 0x%08x", rtw_get_le32(buf + 28));
    CHECK(memcmp(buf + 32, payload, 4) == 0, "hdr payload");

    /* download section: FW_DL, no H2C header */
    n = rtw_h2c_build(buf, payload, 4, 0, 1, 0, 0, 0, 0, 0);
    CHECK(n == 28, "section packet length %u", n);
    CHECK(rtw_get_le32(buf) == 0x001C0000, "section dw0 0x%08x", rtw_get_le32(buf));
    CHECK(rtw_get_le32(buf + 8) == 4, "section dw2 0x%08x", rtw_get_le32(buf + 8));
    CHECK(memcmp(buf + 24, payload, 4) == 0, "section payload");

    /* firmware command (H2C_FUNC_OFLD_CFG), done ACK and receive ACK */
    n = rtw_h2c_build(buf, payload, 4, 1, 0, H2C_CAT_MAC, H2C_CL_MAC_FW_OFLD, H2C_FUNC_OFLD_CFG, 0,
                      H2C_HDR_REC_ACK | H2C_HDR_DONE_ACK);
    CHECK(rtw_get_le32(buf + 24) == 0x00001425, "ofld hdr0 0x%08x", rtw_get_le32(buf + 24));
    CHECK(rtw_get_le32(buf + 28) == (12 | 0xC000), "ofld hdr1 0x%08x", rtw_get_le32(buf + 28));
}

static void
test_plan(const u8 *img, u32 len)
{
    rtwfw_bin b;
    u32 i, total = 0;

    CHECK(rtwfw_sections(img, len, &b) == RTWFW_OK, "plan err %d", b.err);
    CHECK(b.hdr_ver == 0 && b.sections == 3, "hdr v%u, %u sections", b.hdr_ver, b.sections);
    CHECK(b.hdr_len == 144 && b.dyn_hdr_len == 64 && b.send_hdr_len == 80, "hdr %u dyn %u send %u", b.hdr_len,
          b.dyn_hdr_len, b.send_hdr_len);
    CHECK((rtw_get_le32(b.hdr + 28) & 0xFFFF) == RTWFW_PART_SIZE, "PART_SIZE not patched");
    CHECK(b.security_section == 1, "no security section");
    for (i = 0; i < b.sections; i++) {
        total += b.section[i].len;
    }
    CHECK(b.hdr_len + total == len, "sections %u + header %u != %u", total, b.hdr_len, len);
    printf("  plan: header %u (send %u), sections %u/%u/%u bytes, types %u/%u/%u\n", b.hdr_len, b.send_hdr_len,
           b.section[0].len, b.section[1].len, b.section[2].len, b.section[0].type, b.section[1].type,
           b.section[2].type);

    /* truncated or corrupt images are refused, not read past */
    CHECK(rtwfw_sections(img, len - 1, &b) == RTWFW_ERR_SIZE, "short image accepted (%d)", b.err);
    CHECK(rtwfw_sections(img, 16, &b) == RTWFW_ERR_SHORT, "16-byte image accepted (%d)", b.err);
}

static u32
expected_packets(const rtwfw_bin *b)
{
    u32 i, n = 0;

    for (i = 0; i < b->sections; i++) {
        n += (b->section[i].len + RTWFW_PART_SIZE - 1) / RTWFW_PART_SIZE;
    }
    return n;
}

static void
test_w1(const u8 *img, u32 len)
{
    fixture f;
    int ret;

    fixture_init(&f, img, len);
    ret = rtw_core_chip_setup(&f.d);
    CHECK(ret == RTW_OK, "chip setup %d at '%s': %s", ret, f.d.step, f.d.last_err);
    CHECK(!f.d.powered && !f.s->mac_on, "chip setup left the MAC on");
    CHECK(f.s->hdr_pkts == 1 && f.s->sec_pkts == expected_packets(&f.d.fw), "packets: %u hdr, %u sections",
          f.s->hdr_pkts, f.s->sec_pkts);
    CHECK(f.s->bad_pkts == 0, "%u malformed packets", f.s->bad_pkts);
    CHECK(f.d.mac_addr[0] == 0x00 && f.d.mac_addr[1] == 0xE0 && f.d.mac_addr[5] == 0xBE, "MAC address");
    CHECK(f.d.rfe_type == 1 && f.d.country[0] == 'U' && f.d.power_k_valid == 1 && !f.d.secure_boot,
          "efuse: rfe %u country %c pwr_k %d secure %d", f.d.rfe_type, f.d.country[0], f.d.power_k_valid,
          f.d.secure_boot);
    printf("  chip setup: %u H2C packets, %u ms simulated\n", f.d.h2c_sent, (u32)(f.s->now / 1000));

    f.s->hdr_pkts = f.s->sec_pkts = 0;
    ret = rtw_core_start(&f.d);
    CHECK(ret == RTW_OK, "core start %d at '%s': %s", ret, f.d.step, f.d.last_err);
    CHECK(f.d.powered && f.d.fw_ready && f.s->mac_on, "MAC not running after core start");
    CHECK(f.s->hdr_pkts == 1 && f.s->bad_pkts == 0, "second download: %u hdr, %u bad", f.s->hdr_pkts,
          f.s->bad_pkts);
    CHECK(f.s->h2c_cmds == 1, "%u firmware commands after the download (want ofld cfg)", f.s->h2c_cmds);
    CHECK((mrd32(f.s, R_AX_DMAC_FUNC_EN) & (B_AX_MAC_FUNC_EN | B_AX_DMAC_FUNC_EN)) ==
              (B_AX_MAC_FUNC_EN | B_AX_DMAC_FUNC_EN), "DMAC off after MAC init");
    CHECK((mrd32(f.s, R_AX_PCIE_DMA_STOP1) & (B_AX_STOP_WPDMA | B_AX_STOP_PCIEIO | B_AX_TX_STOP1_MASK_V1)) == 0,
          "PCIe DMA still stopped after post init");
    CHECK(rtw_get_le32(f.s->mmio + R_AX_CH12_TXBD_DESA_L) == (u32)f.d.tx[RTW89_TXCH_CH12].dma,
          "CH12 ring base not programmed");
    CHECK(rtw_get_le16(f.s->mmio + R_AX_RXQ_RXBD_NUM) == RX_BDS, "RXQ size not programmed");
    CHECK(rtw_get_le32(f.d.rx[0].va + 8 * 5 + 4) == (u32)f.rxdma[0][5] &&
              rtw_get_le16(f.d.rx[0].va + 8 * 5) == RTW_RX_BUF_SIZE, "RX BD 5 does not point at its buffer");
    CHECK(f.d.cv == CHIP_CBV, "cut %u", f.d.cv);
    printf("  core start: MAC init done, %u ms simulated in all\n", (u32)(f.s->now / 1000));

    rtw_core_stop(&f.d);
    CHECK(!f.d.powered && !f.s->mac_on, "core stop left the MAC on");
    fixture_free(&f);
}

static void
test_failures(const u8 *img, u32 len)
{
    fixture f;
    int ret;

    /* the power state machine never reports ready */
    fixture_init(&f, img, len);
    f.s->no_syspwr = 1;
    ret = rtw_core_chip_setup(&f.d);
    CHECK(ret == RTW_ETIMEOUT, "no syspwr: %d", ret);
    CHECK(!f.d.powered, "no syspwr: powered");
    CHECK(f.s->now < 1000000, "no syspwr took %u ms", (u32)(f.s->now / 1000));
    printf("  power never ready: '%s', %s, %u ms\n", f.d.step, f.d.last_err, (u32)(f.s->now / 1000));
    fixture_free(&f);

    /* the firmware never reports ready: five tries, then power off */
    fixture_init(&f, img, len);
    f.s->fw_never_ready = 1;
    ret = rtw_core_chip_setup(&f.d);
    CHECK(ret == RTW_EBUSY, "fw never ready: %d", ret);
    CHECK(f.d.fwdl_tries == 5 && !f.d.powered && !f.s->mac_on, "fw never ready: tries %u powered %d",
          f.d.fwdl_tries, f.d.powered);
    CHECK(f.s->now < 10000000, "fw never ready took %u ms", (u32)(f.s->now / 1000));
    printf("  firmware never ready: '%s', %s, %u tries, %u ms\n", f.d.step, f.d.last_err, f.d.fwdl_tries,
           (u32)(f.s->now / 1000));
    fixture_free(&f);

    /* BAR reads all ones (card gone): bounded, no download attempted */
    fixture_init(&f, img, len);
    f.s->dead = 1;
    ret = rtw_core_chip_setup(&f.d);
    CHECK(ret == RTW_EFAULT && f.s->hdr_pkts == 0 && !f.d.powered, "dead window: %d", ret);
    CHECK(f.s->now < 1000000, "dead window took %u ms", (u32)(f.s->now / 1000));
    printf("  dead register window: %d at '%s', %u ms\n", ret, f.d.step, (u32)(f.s->now / 1000));
    fixture_free(&f);

    /* secure-boot efuse: refused before any download */
    fixture_init(&f, img, len);
    f.s->efuse[0x5EC] = 0x12;
    ret = rtw_core_chip_setup(&f.d);
    CHECK(ret == RTW_ENOTSUP && f.s->hdr_pkts == 0 && !f.d.powered, "secure boot: %d", ret);
    fixture_free(&f);

    /* no firmware image */
    fixture_init(&f, 0, 0);
    ret = rtw_core_chip_setup(&f.d);
    CHECK(ret == RTW_ENOENT && !f.d.powered, "no image: %d", ret);
    fixture_free(&f);
}

typedef struct rx_seen {
    u32 pkts, c2h, done_acks, wifi;
    rtw_c2h last;
    rtw_bss_list bss;
} rx_seen;

static void
on_rx(void *ctx, u32 ch, const u8 *buf, u32 size)
{
    rx_seen *r = ctx;
    rtw_rx_pkt p;
    rtw_c2h c;

    r->pkts++;
    if (ch != RTW89_RXCH_RXQ || rtw_rx_parse(buf, size, &p) != RTW_OK) {
        return;
    }
    if (p.pkt_type == RTW89_CORE_RX_TYPE_C2H && rtw_c2h_parse(p.data, p.len, &c) == RTW_OK) {
        r->c2h++;
        r->last = c;
        r->done_acks += (u32)c.is_done_ack;
    } else if (p.pkt_type == RTW89_CORE_RX_TYPE_WIFI) {
        rtw_bss b;

        r->wifi++;
        if (rtw_beacon_parse(p.data, p.len, 6, &b) == RTW_OK) {
            rtw_bss_list_add(&r->bss, &b, -128);
        }
    }
}

static u32
make_beacon(u8 *f, const u8 *bssid, const char *ssid, u8 ch)
{
    u32 n = 0, l = (u32)strlen(ssid);

    memset(f, 0, 36);
    f[0] = 0x80;                    /* management, subtype 8 */
    memset(f + 4, 0xFF, 6);         /* addr1 broadcast */
    memcpy(f + 10, bssid, 6);
    memcpy(f + 16, bssid, 6);
    rtw_put_le16(f + 32, 100);
    rtw_put_le16(f + 34, 0x0411);
    n = 36;
    f[n++] = 0;
    f[n++] = (u8)l;
    memcpy(f + n, ssid, l);
    n += l;
    f[n++] = 1;                     /* supported rates */
    f[n++] = 1;
    f[n++] = 0x82;
    f[n++] = 3;                     /* DS parameter set */
    f[n++] = 1;
    f[n++] = ch;
    return n;
}

static void
test_rx_parsing(void)
{
    static u8 buf[RTW_RX_BUF_SIZE];
    static const u8 bssid[6] = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x55 };
    u8 frame[128];
    rtw_rx_pkt p;
    rtw_bss b;
    rtw_bss_list l;
    rx_seen r;
    u32 n, i;

    /* a beacon behind 2 units of drv info (PHY status) */
    n = make_beacon(frame, bssid, "TaishanPi-Test", 11);
    build_rx(buf, RTW89_CORE_RX_TYPE_WIFI, frame, n, 2);
    CHECK(rtw_rx_parse(buf, sizeof(buf), &p) == RTW_OK && p.offset == 4 + 16 + 16 && p.len == n,
          "rx parse: offset %u len %u", p.offset, p.len);
    CHECK(rtw_beacon_parse(p.data, p.len, 1, &b) == RTW_OK, "beacon parse");
    CHECK(memcmp(b.bssid, bssid, 6) == 0 && b.channel == 11 && b.ssid_len == 14 &&
              strcmp(b.ssid, "TaishanPi-Test") == 0 && b.interval == 100, "beacon fields: ch %u ssid '%s'",
          b.channel, b.ssid);

    /* decrypted (bit 2 of dword 3) only when the MIC was right (AX_RXD_ICV_ERR) */
    i = rtw_get_le32(buf + 16);
    rtw_put_le32(buf + 16, i | BIT(2));
    CHECK(rtw_rx_parse(buf, sizeof(buf), &p) == RTW_OK && p.hw_dec, "a decrypted frame not marked");
    rtw_put_le32(buf + 16, i | BIT(2) | BIT(10));
    CHECK(rtw_rx_parse(buf, sizeof(buf), &p) == RTW_OK && !p.hw_dec, "a wrong MIC counts as decrypted");
    rtw_put_le32(buf + 16, i);

    /* the chip says more than it wrote, or more than the buffer: refused */
    rtw_put_le32(buf, (1u << 15) | (1u << 14) | 10);
    CHECK(rtw_rx_parse(buf, sizeof(buf), &p) != RTW_OK, "write size below the descriptor accepted");
    rtw_put_le32(buf, (1u << 15) | (1u << 14) | 0x3FFF);
    CHECK(rtw_rx_parse(buf, 64, &p) != RTW_OK, "write size past the buffer accepted");
    rtw_put_le32(buf, (1u << 15) | 0x100);
    CHECK(rtw_rx_parse(buf, sizeof(buf), &p) == RTW_ENOTSUP, "first-only segment accepted");

    /* a truncated SSID IE and a data frame */
    n = make_beacon(frame, bssid, "x", 6);
    frame[37] = 40;
    CHECK(rtw_beacon_parse(frame, n, 6, &b) == RTW_OK && b.ssid_len == 0, "truncated SSID IE parsed");
    frame[0] = 0x08;
    CHECK(rtw_beacon_parse(frame, n, 6, &b) == RTW_ENOENT, "data frame taken for a beacon");

    /* the list is bounded and keyed on BSSID */
    memset(&l, 0, sizeof(l));
    for (i = 0; i < RTW_BSS_MAX + 8; i++) {
        u8 id[6] = { 0x02, 0, 0, 0, 0, (u8)i };

        n = make_beacon(frame, id, "ap", 1);
        rtw_beacon_parse(frame, n, 1, &b);
        rtw_bss_list_add(&l, &b, -40 - (int)i);
        rtw_bss_list_add(&l, &b, -30);
    }
    CHECK(l.count == RTW_BSS_MAX && l.dropped == 16 && l.bss[0].beacons == 2 && l.bss[0].rssi == -30,
          "bss list: count %u dropped %u", l.count, l.dropped);

    /* done ACK */
    memset(&r, 0, sizeof(r));
    {
        u8 c2h[12];

        rtw_put_le32(c2h, 0x00000101);
        rtw_put_le32(c2h + 4, 12);
        rtw_put_le32(c2h + 8, 0x07001425);
        n = build_rx(buf, RTW89_CORE_RX_TYPE_C2H, c2h, 12, 0);
        on_rx(&r, RTW89_RXCH_RXQ, buf, sizeof(buf));
    }
    CHECK(r.done_acks == 1 && r.last.h2c_cls == H2C_CL_MAC_FW_OFLD && r.last.h2c_func == H2C_FUNC_OFLD_CFG &&
              r.last.h2c_seq == 7, "done ack: cls %u func %u seq %u", r.last.h2c_cls, r.last.h2c_func,
          r.last.h2c_seq);
}

static void
test_w2_irq(const u8 *img, u32 len)
{
    static const u8 cfg[8] = { 0x09, 0x00, 0x00, 0x00, 0x5e, 0x00, 0x00, 0x00 };
    fixture f;
    rx_seen r;
    u32 n;
    int ret;

    fixture_init(&f, img, len);
    CHECK(rtw_core_chip_setup(&f.d) == RTW_OK && rtw_core_start(&f.d) == RTW_OK, "W1 for W2 failed");
    memset(&r, 0, sizeof(r));

    /* MAC init's OFLD_CFG asked for a done ACK: it waits in RXQ for the first interrupt */
    rtw_pci_enable_intr(&f.d);
    CHECK(rtw_pci_isr(&f.d) == 1, "ISR did not claim the pending RXQ interrupt");
    CHECK(mrd32(f.s, R_AX_PCIE_HIMR00) == 0, "ISR left the interrupt unmasked");
    n = rtw_pci_service(&f.d, on_rx, &r, 64);
    CHECK(n == 1 && r.done_acks == 1 && r.last.h2c_func == H2C_FUNC_OFLD_CFG, "service: %u packets, %u done acks",
          n, r.done_acks);
    CHECK(mrd32(f.s, R_AX_PCIE_HIMR00) != 0 && (mrd32(f.s, R_AX_PCIE_HISR00) & B_AX_RXDMA_INT) == 0,
          "service did not clear and unmask");
    CHECK(rtw_pci_isr(&f.d) == 0, "ISR claimed an idle line");

    /* one more command with a done ACK: a full round trip */
    ret = rtw_fw_h2c(&f.d, H2C_CAT_MAC, H2C_CL_MAC_FW_OFLD, H2C_FUNC_OFLD_CFG, 0, 1, cfg, sizeof(cfg));
    CHECK(ret == RTW_OK && rtw_pci_isr(&f.d) == 1, "second H2C: %d", ret);
    n = rtw_pci_service(&f.d, on_rx, &r, 64);
    CHECK(n == 1 && r.done_acks == 2 && r.last.h2c_seq == 1, "second done ack: seq %u", r.last.h2c_seq);
    CHECK(f.d.irq.isr_ours == 2 && f.d.irq.isr_not_ours == 1 && f.d.irq.rxq_pkts == 2, "irq stats %u/%u/%u",
          f.d.irq.isr_ours, f.d.irq.isr_not_ours, f.d.irq.rxq_pkts);
    printf("  interrupts: %u claimed, %u passed on, %u RXQ packets, %u done ACKs\n", f.d.irq.isr_ours,
           f.d.irq.isr_not_ours, f.d.irq.rxq_pkts, r.done_acks);

    rtw_core_stop(&f.d);
    CHECK(rtw_pci_isr(&f.d) == 0, "ISR claimed after power off");
    fixture_free(&f);
}

/* ------------------------------------------------------------------- W3 */

static void
test_chan_math(void)
{
    static const struct { u8 ch; u16 freq; u8 band, sub, gband, idx, sco; } want[] = {
        { 1, 2412, RTW89_BAND_2G, RTW89_CH_2G, 0, 0x01, 109 },
        { 6, 2437, RTW89_BAND_2G, RTW89_CH_2G, 0, 0x06, 108 },
        { 13, 2472, RTW89_BAND_2G, RTW89_CH_2G, 0, 0x0D, 106 },
        { 14, 2484, RTW89_BAND_2G, RTW89_CH_2G, 0, 0x0E, 106 },
        { 36, 5180, RTW89_BAND_5G, RTW89_CH_5G_BAND_1, 1, 0x20, 51 },
        { 64, 5320, RTW89_BAND_5G, RTW89_CH_5G_BAND_1, 1, 0x2E, 49 },
        { 100, 5500, RTW89_BAND_5G, RTW89_CH_5G_BAND_3, 2, 0x30, 48 },
        { 128, 5640, RTW89_BAND_5G, RTW89_CH_5G_BAND_3, 2, 0x3E, 46 },
        { 132, 5660, RTW89_BAND_5G, RTW89_CH_5G_BAND_3, 2, 0x40, 46 },
        { 144, 5720, RTW89_BAND_5G, RTW89_CH_5G_BAND_3, 2, 0x46, 46 },
        { 149, 5745, RTW89_BAND_5G, RTW89_CH_5G_BAND_4, 3, 0x50, 46 },
        { 165, 5825, RTW89_BAND_5G, RTW89_CH_5G_BAND_4, 3, 0x58, 45 },
    };
    static const u8 bad[] = { 0, 15, 34, 35, 37, 66, 145, 148, 150, 152, 181, 255 };
    rtw_chan c;
    u32 i;

    for (i = 0; i < sizeof(want) / sizeof(want[0]); i++) {
        CHECK(rtw_chan_make(want[i].ch, &c) == RTW_OK, "channel %u refused", want[i].ch);
        CHECK(c.freq == want[i].freq && c.band == want[i].band && c.subband == want[i].sub &&
                  c.gain_band == want[i].gband, "channel %u: %u MHz band %u sub %u gain band %u", want[i].ch,
              c.freq, c.band, c.subband, c.gain_band);
        CHECK(rtw_encode_chan_idx(want[i].ch, c.band) == want[i].idx, "channel %u index 0x%02x", want[i].ch,
              rtw_encode_chan_idx(want[i].ch, c.band));
        CHECK(rtw_sco_mapping(want[i].ch) == want[i].sco, "channel %u sco %u", want[i].ch,
              rtw_sco_mapping(want[i].ch));
    }
    for (i = 0; i < sizeof(bad); i++) {
        CHECK(rtw_chan_make(bad[i], &c) == RTW_EINVAL, "channel %u accepted", bad[i]);
    }
    CHECK(rtw_scan_channel_count == 38, "%u scan channels", rtw_scan_channel_count);
    for (i = 0; i < rtw_scan_channel_count; i++) {
        CHECK(rtw_chan_make(rtw_scan_channels[i], &c) == RTW_OK, "scan channel %u invalid", rtw_scan_channels[i]);
        CHECK(i == 0 || rtw_scan_channels[i] > rtw_scan_channels[i - 1], "scan list not ascending at %u", i);
    }
}

typedef struct walk_log {
    u32 n, addr[64], data[64];
    u32 max_addr, flow, bypass;
} walk_log;

static void
walk_cb(rtw_dev *d, u32 addr, u32 data, void *ctx)
{
    walk_log *w = ctx;

    (void)d;
    if (w->n < 64) {
        w->addr[w->n] = addr;
        w->data[w->n] = data;
    }
    w->n++;
    if (addr >= 0xF9 && addr <= 0xFE) {
        w->flow++;
    } else if (data == 0xBABECAFEu) {
        w->bypass++;
    } else if (addr > w->max_addr) {
        w->max_addr = addr;
    }
}

static void
put_pairs(u8 *b, const u32 *v, u32 n)
{
    u32 i;

    for (i = 0; i < n; i++) {
        rtw_put_le32(b + i * 4, v[i]);
    }
}

static void
test_phy_walk_synthetic(void)
{
    /* headlines: (rfe 1, cv 1) and (rfe 2, cv don't care); body with if/elif/else/end */
    static const u32 t1[] = {
        0xF0010001, 0, 0xF00200FF, 0,
        0x00000100, 0xA,                    /* always */
        0x80010001, 0, 0x40000000, 0,       /* if (rfe 1, cv 1) */
        0x00000200, 0xB,
        0x900200FF, 0, 0x40000000, 0,       /* elif (rfe 2, cv any) */
        0x00000300, 0xC,
        0xA0000000, 0, 0x40000000, 0,       /* else: rtw89 never applies it */
        0x00000400, 0xD,
        0xB0000000, 0,                      /* end */
        0x00000500, 0xE,
    };
    /* no case for rfe 3 before the else: rtw89 stops loading */
    static const u32 t2[] = {
        0xF0010001, 0, 0xF0030000, 0,
        0x80010001, 0, 0x40000000, 0, 0x00000200, 0xB,
        0xA0000000, 0, 0x40000000, 0, 0x00000400, 0xD,
        0xB0000000, 0, 0x00000500, 0xE,
    };
    u8 b1[sizeof(t1)], b2[sizeof(t2)];
    rtw_phy_tbl t;
    walk_log w;
    rtw_dev d;

    memset(&d, 0, sizeof(d));
    put_pairs(b1, t1, sizeof(t1) / 4);
    put_pairs(b2, t2, sizeof(t2) / 4);
    t.regs = b1;
    t.n = sizeof(t1) / 8;

    memset(&w, 0, sizeof(w));
    CHECK(rtw_phy_walk(&d, &t, 1, 1, walk_cb, &w) == RTW_OK, "walk rfe 1 cv 1");
    CHECK(w.n == 3 && w.data[0] == 0xA && w.data[1] == 0xB && w.data[2] == 0xE, "rfe 1 cv 1: %u writes %x %x %x",
          w.n, w.data[0], w.data[1], w.data[2]);

    memset(&w, 0, sizeof(w));
    CHECK(rtw_phy_walk(&d, &t, 2, 7, walk_cb, &w) == RTW_OK, "walk rfe 2 cv 7");
    CHECK(w.n == 3 && w.data[1] == 0xC && w.data[2] == 0xE, "rfe 2 (cv don't care): %u writes, 2nd %x", w.n,
          w.data[1]);

    /* rfe 1 with another cv: case 3, the highest cv of rfe 1 (cv 1) */
    memset(&w, 0, sizeof(w));
    CHECK(rtw_phy_walk(&d, &t, 1, 2, walk_cb, &w) == RTW_OK && w.n == 3 && w.data[1] == 0xB, "rfe 1 cv 2");

    /* no headline for rfe 5 and none with rfe don't care */
    memset(&w, 0, sizeof(w));
    CHECK(rtw_phy_walk(&d, &t, 5, 1, walk_cb, &w) == RTW_EINVAL && w.n == 0, "rfe 5 accepted");

    /* the else with nothing matched */
    t.regs = b2;
    t.n = sizeof(t2) / 8;
    memset(&w, 0, sizeof(w));
    CHECK(rtw_phy_walk(&d, &t, 3, 0, walk_cb, &w) == RTW_EFAULT && w.n == 0, "else without a case: %u writes",
          w.n);
}

static void
test_phy_tables(const u8 *file, u32 len)
{
    static rtw_dev d;
    walk_log w;
    u32 path, cv, cut;

    memset(&d, 0, sizeof(d));
    d.fw_file = file;
    d.fw_file_len = len;
    CHECK(rtw_phy_find_tables(&d) == RTW_OK, "tables: %s", d.last_err);
    CHECK(d.phy.bb.n == 8144 / 8 && d.phy.bb_gain.n == 528 / 8 && d.phy.radio[0].n == 80592 / 8 &&
              d.phy.radio[1].n == 82560 / 8 && d.phy.nctl.n == 10552 / 8,
          "element sizes: bb %u gain %u a %u b %u nctl %u", d.phy.bb.n, d.phy.bb_gain.n, d.phy.radio[0].n,
          d.phy.radio[1].n, d.phy.nctl.n);
    for (cv = CHIP_CBV; cv <= CHIP_CCV; cv++) {
        memset(&w, 0, sizeof(w));
        CHECK(rtw_phy_walk(&d, &d.phy.bb, 1, (u8)cv, walk_cb, &w) == RTW_OK, "bb walk cv %u", cv);
        CHECK(w.n == 1018 && w.max_addr < 0x10000, "bb cv %u: %u entries, highest 0x%x", cv, w.n, w.max_addr);
        printf("  BB table, RFE 1 cut %c: %u entries (%u flow, %u bypass), highest 0x%04x\n", 'A' + cv, w.n,
               w.flow, w.bypass, w.max_addr);
        for (path = 0; path < 2; path++) {
            memset(&w, 0, sizeof(w));
            CHECK(rtw_phy_walk(&d, &d.phy.radio[path], 1, (u8)cv, walk_cb, &w) == RTW_OK, "radio %u walk", path);
            /*
             * The pinned rtw8852b_fw-2.bin selects 948 (A) and 932 (B) of
             * 10074 / 10320 entries for RFE 1 (14 board variants per branch);
             * an independent walk of the same file gave the same counts.
             */
            CHECK(w.n == (path == 0 ? 948u : 932u) && w.max_addr < 0x20000, "radio %c: %u entries, highest 0x%x",
                  'A' + path, w.n, w.max_addr);
            if (cv == CHIP_CBV) {
                printf("  radio %c, RFE 1 cut B: %u entries, highest 0x%05x\n", 'A' + path, w.n, w.max_addr);
            }
        }
    }
    memset(&w, 0, sizeof(w));
    CHECK(rtw_phy_walk(&d, &d.phy.nctl, 1, CHIP_CBV, walk_cb, &w) == RTW_OK && w.n == 1319, "nctl walk: %u", w.n);
    memset(&w, 0, sizeof(w));
    CHECK(rtw_phy_walk(&d, &d.phy.bb_gain, 1, CHIP_CBV, walk_cb, &w) == RTW_OK && w.n == 66, "gain walk: %u", w.n);

    /* a file cut inside the radio B table: refused, not read past */
    cut = (u32)(d.phy.radio[1].regs - file) + 100;
    memset(&d, 0, sizeof(d));
    d.fw_file = file;
    d.fw_file_len = cut;
    CHECK(rtw_phy_find_tables(&d) != RTW_OK, "truncated file accepted");
    d.fw_file_len = 64;
    CHECK(rtw_phy_find_tables(&d) != RTW_OK, "64-byte file accepted");
}

/* RX descriptor with d1 (PPDU counter) and the MAC-info-valid bit */
static u32
build_rx2(u8 *buf, u32 type, const u8 *pkt, u32 len, u32 ppdu_cnt, int mac_info)
{
    u32 n = build_rx(buf, type, pkt, len, 0);

    rtw_put_le32(buf + 4, rtw_get_le32(buf + 4) | (mac_info ? (1u << 23) : 0));
    rtw_put_le32(buf + 8, (ppdu_cnt & 7u) << 4);
    return n;
}

/* a PPDU status packet: MAC info for Usr users, 16 PLCP bytes, PHY status header with Rssi (raw) */
static u32
make_ppdu(u8 *p, u32 usr, u32 rssi_raw)
{
    u32 off, n;

    memset(p, 0, 128);
    rtw_put_le32(p, usr);
    rtw_put_le32(p + 4, 2u << 16);          /* PLCP 2 x 8 bytes */
    off = 8 + usr * 4 + ((usr & 1) ? 4 : 0) + 16;
    n = off + 16;                            /* header (8) and one more 8-byte unit */
    rtw_put_le32(p + off, (1u << 7) | (2u << 8) | (rssi_raw << 24));
    return n;
}

static void
test_ppdu_ssid(void)
{
    u8 p[128];
    u16 out[40];
    rtw_bss b;
    rtw_bss_list l;
    u32 n;
    int rssi = 0;

    n = make_ppdu(p, 1, 110);   /* (110 >> 1) - 110 = -55 dBm */
    CHECK(rtw_ppdu_rssi(p, n, 1, &rssi) == RTW_OK && rssi == -55, "ppdu rssi %d", rssi);
    n = make_ppdu(p, 2, 61);
    CHECK(rtw_ppdu_rssi(p, n, 1, &rssi) == RTW_OK && rssi == -80, "ppdu rssi (2 users) %d", rssi);
    CHECK(rtw_ppdu_rssi(p, n - 8, 1, &rssi) == RTW_EINVAL, "length mismatch accepted");
    CHECK(rtw_ppdu_rssi(p, 6, 1, &rssi) == RTW_EINVAL, "short mac info accepted");
    rtw_put_le32(p, 5);
    CHECK(rtw_ppdu_rssi(p, n, 1, &rssi) == RTW_EINVAL, "5 users accepted");
    /* no MAC info: the PHY status header comes first */
    memset(p, 0, 16);
    rtw_put_le32(p, (1u << 7) | (2u << 8) | (100u << 24));
    CHECK(rtw_ppdu_rssi(p, 16, 0, &rssi) == RTW_OK && rssi == -60, "no mac info: %d", rssi);
    rtw_put_le32(p, (2u << 8) | (100u << 24));
    CHECK(rtw_ppdu_rssi(p, 16, 0, &rssi) == RTW_EINVAL, "invalid phy status accepted");

    memset(&b, 0, sizeof(b));
    memcpy(b.ssid, "Caf\xC3\xA9 \xE6\x97\xA0\xE7\xBA\xBF \xF0\x9F\x98\x80", 18);
    b.ssid_len = 17;
    n = rtw_ssid_utf16(&b, out, 40);
    CHECK(n == 10 && out[3] == 0xE9 && out[5] == 0x65E0 && out[6] == 0x7EBF && out[8] == 0xD83D &&
              out[9] == 0xDE00 && out[10] == 0, "utf-8 ssid: %u chars %04x %04x %04x %04x", n, out[3], out[5],
          out[8], out[9]);
    memcpy(b.ssid, "a\x01\xE6\x97", 4);     /* a control byte and a cut sequence */
    b.ssid_len = 4;
    n = rtw_ssid_utf16(&b, out, 40);
    CHECK(n == 4 && out[0] == 'a' && out[1] == '?' && out[2] == '?' && out[3] == '?', "bad ssid: %u %c%c%c%c", n,
          out[0], out[1], out[2], out[3]);
    memcpy(b.ssid, "\xFF\xC0\x80", 3);
    b.ssid_len = 3;
    n = rtw_ssid_utf16(&b, out, 3);
    CHECK(n == 2 && out[2] == 0, "output bound: %u", n);

    /* sort: strongest first, unknown last */
    memset(&l, 0, sizeof(l));
    l.count = 4;
    l.bss[0].rssi = -128;
    l.bss[1].rssi = -70;
    l.bss[2].rssi = -40;
    l.bss[3].rssi = -90;
    rtw_bss_sort(&l);
    CHECK(l.bss[0].rssi == -40 && l.bss[1].rssi == -70 && l.bss[2].rssi == -90 && l.bss[3].rssi == -128, "sort");
}

/* the chip's side of RXQ: put a packet in the next buffer and raise the interrupt */
static void
sim_rxq_push(sim *s, const u8 *pkt, u32 n)
{
    memcpy(s->rxq_va[s->rxq_hw], pkt, n);
    s->rxq_hw = (s->rxq_hw + 1) % s->rxq_len;
    mwr32(s, R_AX_RXQ_RXBD_IDX & ~3u,
          (mrd32(s, R_AX_RXQ_RXBD_IDX & ~3u) & ~TXBD_HW_IDX_MASK) | FIELD_PREP32(TXBD_HW_IDX_MASK, s->rxq_hw));
    mwr32(s, R_AX_PCIE_HISR00, mrd32(s, R_AX_PCIE_HISR00) | B_AX_RXDMA_INT);
}

static void
on_rx_w3(void *ctx, u32 ch, const u8 *buf, u32 size)
{
    if (ch == RTW89_RXCH_RXQ) {
        rtw_rx_handle((rtw_rx_stats *)ctx, buf, size);
    }
}

static void
test_w3_sim(const u8 *file, u32 file_len, const u8 *img, u32 len)
{
    static const u8 bssid[6] = { 0x02, 0xAA, 0xBB, 0xCC, 0xDD, 0x01 };
    static const rtw_w3_cfg cfg = { 1, 1, 1 };
    static u8 buf[RTW_RX_BUF_SIZE];
    static rtw_rx_stats st;
    u8 frame[128], ppdu[128];
    fixture f;
    u32 i, n, cmds, t0, fltr;
    int ret;

    fixture_init(&f, img, len);
    CHECK(rtw_core_chip_setup(&f.d) == RTW_OK && rtw_core_start(&f.d) == RTW_OK, "W1 for W3 failed");
    f.d.fw_file = file;
    f.d.fw_file_len = file_len;
    cmds = f.s->h2c_cmds;
    t0 = (u32)(f.s->now / 1000);

    ret = rtw_phy_init(&f.d, &cfg);
    CHECK(ret == RTW_OK, "phy init %d at '%s': %s", ret, f.d.step, f.d.last_err);
    CHECK(f.d.phy.bb_writes == 1018 && f.d.phy.rf_writes[0] == 948 && f.d.phy.rf_writes[1] == 932,
          "phy writes: bb %u rf %u/%u", f.d.phy.bb_writes, f.d.phy.rf_writes[0], f.d.phy.rf_writes[1]);
    CHECK(f.d.phy.rf_h2c[0] == 294 && f.d.phy.rf_h2c[1] == 294 && f.s->h2c_cmds == cmds + 2 && f.s->bad_pkts == 0,
          "rf h2c %u/%u, %u commands, %u bad", f.d.phy.rf_h2c[0], f.d.phy.rf_h2c[1], f.s->h2c_cmds - cmds,
          f.s->bad_pkts);
    CHECK(f.d.phy.nctl_ok && f.d.phy.nctl_writes == 1319 && f.d.phy.dack_done && f.d.phy.dack_timeouts == 0 &&
              f.d.phy.rx_dck_runs == 1 && f.d.phy.swsi_timeouts == 0,
          "nctl %d/%u dack %d/%x rxdck %u swsi %u", f.d.phy.nctl_ok, f.d.phy.nctl_writes, f.d.phy.dack_done,
          f.d.phy.dack_timeouts, f.d.phy.rx_dck_runs, f.d.phy.swsi_timeouts);
    CHECK(f.d.phy.bb_gain_entries == 66, "gain entries %u", f.d.phy.bb_gain_entries);
    CHECK((mrd32(f.s, R_AX_PPDU_STAT) & B_AX_PPDU_STAT_RPT_EN) != 0, "PPDU status not enabled");
    CHECK((mrd32(f.s, R_AX_SYS_SDIO_CTRL) & BIT(26)) != 0, "control path not WL");
    printf("  phy init: BB %u, gain %u, RF %u/%u writes (%u SWSI), RF H2C %u/%u (dropped %u), NCTL %u, "
           "%u ms simulated\n", f.d.phy.bb_writes, f.d.phy.bb_gain_entries, f.d.phy.rf_writes[0],
           f.d.phy.rf_writes[1], f.s->swsi_writes, f.d.phy.rf_h2c[0], f.d.phy.rf_h2c[1], f.d.phy.rf_h2c_dropped,
           f.d.phy.nctl_writes, (u32)(f.s->now / 1000) - t0);

    /* every scan channel: RF 0x18 carries channel and band, BB the channel index */
    for (i = 0; i < rtw_scan_channel_count; i++) {
        u8 ch = rtw_scan_channels[i];
        u32 rf18;

        ret = rtw_set_channel(&f.d, ch, &cfg);
        rf18 = f.s->rf[0][RR_CFGCH];
        CHECK(ret == RTW_OK && FIELD_GET32(RR_CFGCH_CH, rf18) == ch &&
                  FIELD_GET32(RR_CFGCH_BAND1, rf18) == (ch > 14 ? 1u : 0u) &&
                  FIELD_GET32(RR_CFGCH_BW, rf18) == CFGCH_BW_20M &&
                  FIELD_GET32(RR_CFGCH_CH, f.s->rf[1][RR_CFGCH]) == ch,
              "channel %u: %d, RF 0x18 %05x / %05x", ch, ret, rf18, f.s->rf[1][RR_CFGCH]);
        CHECK(FIELD_GET32(B_CH_IDX_SEG0, mrd32(f.s, RTW_PHY_CR_BASE + R_MAC_PIN_SEL)) ==
                  rtw_encode_chan_idx(ch, ch > 14), "channel %u index", ch);
        CHECK(FIELD_GET32(B_FC0_BW_INV, mrd32(f.s, RTW_PHY_CR_BASE + R_FC0_BW_V1)) == rtw_sco_mapping(ch),
              "channel %u sco", ch);
        CHECK(f.d.phy.chan.channel == ch, "channel %u not recorded", ch);
    }
    CHECK(f.d.phy.rx_dck_runs == 3, "RX DCK %u runs (init, first channel, 5 GHz)", f.d.phy.rx_dck_runs);
    CHECK(rtw_set_channel(&f.d, 15, &cfg) == RTW_EINVAL, "channel 15 accepted");

    /* 80 MHz with channel 48 as the primary, 40 MHz with 36: the middle in RF 0x18, the primary's index */
    CHECK(rtw_set_channel_bw(&f.d, 48, RTW_BW_80, &cfg) == RTW_OK && f.d.phy.chan.center == 42 &&
              FIELD_GET32(RR_CFGCH_CH, f.s->rf[0][RR_CFGCH]) == 42 && FIELD_GET32(RR_CFGCH_CH, f.s->rf[1][RR_CFGCH]) == 42 &&
              FIELD_GET32(RR_CFGCH_BW, f.s->rf[1][RR_CFGCH]) == CFGCH_BW_80M &&
              FIELD_GET32(B_FC0_BW_SET, mrd32(f.s, RTW_PHY_CR_BASE + R_FC0_BW_V1)) == 2 &&
              FIELD_GET32(B_CHBW_MOD_PRICH, mrd32(f.s, RTW_PHY_CR_BASE + R_CHBW_MOD_V1)) == 3 &&
              FIELD_GET32(B_CH_IDX_SEG0, mrd32(f.s, RTW_PHY_CR_BASE + R_MAC_PIN_SEL)) == rtw_encode_chan_idx(48, 1) &&
              mrd32(f.s, R_AX_TX_SUB_CARRIER_VALUE) == 0x93u && (f.s->mmio[R_AX_WMAC_RFMOD] & 3) == 2 &&
              (mrd32(f.s, RTW_PHY_CR_BASE + R_PATH0_5MDET_V1) & (B_PATH0_5MDET_EN | B_PATH0_5MDET_SB2 | B_PATH0_5MDET_SB0)) ==
                  (B_PATH0_5MDET_EN | B_PATH0_5MDET_SB2),
          "80 MHz: center %u, RF %05x, sub carrier %x", f.d.phy.chan.center, f.s->rf[0][RR_CFGCH],
          mrd32(f.s, R_AX_TX_SUB_CARRIER_VALUE));
    CHECK(rtw_set_channel_bw(&f.d, 36, RTW_BW_40, &cfg) == RTW_OK && f.d.phy.chan.center == 38 &&
              FIELD_GET32(RR_CFGCH_BW, f.s->rf[0][RR_CFGCH]) == CFGCH_BW_40M &&
              FIELD_GET32(B_CHBW_MOD_PRICH, mrd32(f.s, RTW_PHY_CR_BASE + R_CHBW_MOD_V1)) == 2 &&
              mrd32(f.s, R_AX_TX_SUB_CARRIER_VALUE) == 2 && (f.s->mmio[R_AX_WMAC_RFMOD] & 3) == 1, "40 MHz");
    CHECK(rtw_set_channel_bw(&f.d, 6, RTW_BW_40, &cfg) == RTW_EINVAL && rtw_set_channel_bw(&f.d, 165, RTW_BW_80, &cfg) == RTW_EINVAL &&
              rtw_set_channel_bw(&f.d, 36, 3, &cfg) == RTW_EINVAL && f.d.phy.chan.channel == 36, "a width there is not");

    /* the IQ calibration: works, reports failure, never answers; the RF comes back as it was */
    for (i = 0; i < 3; i++) {
        static const u8 keep[] = { 0xde, 0xdf, 0x8b, 0x90, 0x97, 0x85, 0x1e, 0x0, 0x2, 0x5, 0x18 };
        u32 before[2][256], k, bad = 0, want = i == 0 ? 0u : 0x66u, t1, cca;

        CHECK(rtw_set_channel_bw(&f.d, i == 1 ? 6 : 48, i == 1 ? RTW_BW_20 : RTW_BW_80, &cfg) == RTW_OK, "channel for IQK");
        f.s->iqk = i == 0 ? 1 : i == 1 ? 2 : 0;
        f.s->iqk_shots = 0;
        for (k = 0; k < 2; k++) {
            f.s->rf[k][0x58] = (0x10u << 15) | (0x10u << 10);   /* LOK results in the middle */
            f.s->rf[k][0x0a] = (0x20u << 14) | (0x20u << 4);
        }
        memcpy(before, f.s->rf, sizeof(before));
        cca = mrd32(f.s, RTW_PHY_CR_BASE + 0x2344);
        t1 = (u32)(f.s->now / 1000);
        n = rtw_rfk_iqk(&f.d);
        for (k = 0; k < sizeof(keep) * 2; k++) {
            bad += before[k & 1][keep[k / 2]] != f.s->rf[k & 1][keep[k / 2]];
        }
        CHECK(n == want && bad == 0 && f.d.phy.iqk_fail == want && f.d.phy.iqk_runs == i + 1 &&
                  f.s->iqk_shots == 2u * (4 + 4 + 4 + 1) && f.d.phy.swsi_timeouts == 0,
              "IQK %u: failed %02x, %u RF registers changed, %u shots", i, n, bad, f.s->iqk_shots);
        CHECK(mrd32(f.s, RTW_PHY_CR_BASE + R_TXIQC) == (i ? 0x40000002u : 0x40000000u) &&
                  mrd32(f.s, RTW_PHY_CR_BASE + R_RXIQC + 0x100) == (i ? 0x40000002u : 0x40000000u) &&
                  FIELD_GET32(B_IQK_RES_TXCFIR, mrd32(f.s, RTW_PHY_CR_BASE + R_IQK_RES)) == (i ? 0u : 5u) &&
                  FIELD_GET32(B_IQK_RES_RXCFIR, mrd32(f.s, RTW_PHY_CR_BASE + R_IQK_RES + 0x100)) == (i ? 0u : 5u) &&
                  mrd32(f.s, RTW_PHY_CR_BASE + 0x2344) == cca, "IQK %u: results %08x %08x, %08x %08x, BB 2344 %08x", i,
              mrd32(f.s, RTW_PHY_CR_BASE + R_TXIQC), mrd32(f.s, RTW_PHY_CR_BASE + R_RXIQC + 0x100),
              mrd32(f.s, RTW_PHY_CR_BASE + R_IQK_RES), mrd32(f.s, RTW_PHY_CR_BASE + R_IQK_RES + 0x100),
              mrd32(f.s, RTW_PHY_CR_BASE + 0x2344));
        CHECK((u32)(f.s->now / 1000) - t1 < 500, "IQK %u took %u ms", i, (u32)(f.s->now / 1000) - t1);
    }
    CHECK(f.d.phy.iqk_timeouts == 26, "IQK timeouts %u", f.d.phy.iqk_timeouts);
    printf("  %u channels set, LCK retries %u, %u ms simulated in all\n", rtw_scan_channel_count,
           f.d.phy.lck_retries, (u32)(f.s->now / 1000) - t0);

    /* scan filter on and off */
    rtw_scan_rx_filter(&f.d, 1, 0);
    fltr = mrd32(f.s, R_AX_RX_FLTR_OPT);
    CHECK((fltr & (B_AX_A_A1_MATCH | B_AX_A_BC | B_AX_A_BCN_CHK_EN | B_AX_A_BC_CAM_MATCH)) == 0 &&
              (fltr & B_AX_A_MC) != 0, "scan filter 0x%08x", fltr);
    CHECK(FIELD_GET32(B_AX_RX_MPDU_MAX_LEN_MASK, fltr) != 0, "scan filter cleared the max MPDU length");

    /* drain what MAC init left in RXQ (its done ACK) */
    memset(&st, 0, sizeof(st));
    rtw_pci_enable_intr(&f.d);
    if (rtw_pci_isr(&f.d)) {
        (void)rtw_pci_service(&f.d, on_rx_w3, &st, 64);
    }
    /* a beacon on channel 36, then its PPDU status: the BSS gets the RSSI */
    memset(&st, 0, sizeof(st));
    st.channel = 36;
    st.chan_idx = 13;
    n = make_beacon(frame, bssid, "TaishanPi-5G", 36);
    sim_rxq_push(f.s, buf, build_rx2(buf, RTW89_CORE_RX_TYPE_WIFI, frame, n, 3, 0));
    n = make_ppdu(ppdu, 1, 2 * (110 - 47));     /* -47 dBm */
    sim_rxq_push(f.s, buf, build_rx2(buf, RTW89_CORE_RX_TYPE_PPDU_STAT, ppdu, n, 3, 1));
    /* a PPDU status with no frame before it, and a frame with a CRC error */
    sim_rxq_push(f.s, buf, build_rx2(buf, RTW89_CORE_RX_TYPE_PPDU_STAT, ppdu, n, 5, 1));
    n = make_beacon(frame, bssid, "TaishanPi-5G", 36);
    build_rx2(buf, RTW89_CORE_RX_TYPE_WIFI, frame, n, 6, 0);
    rtw_put_le32(buf + 16, 1u << 9);
    sim_rxq_push(f.s, buf, 4 + 16 + n);
    CHECK(rtw_pci_isr(&f.d) == 1, "beacon interrupt not claimed");
    n = rtw_pci_service(&f.d, on_rx_w3, &st, 64);
    CHECK(n == 4 && st.beacons == 1 && st.bss.count == 1 && st.ppdu_rssi == 1 && st.ppdu_unmatched == 1 &&
              st.crc == 1 && st.chan_rx[13] == 1, "scan rx: %u packets, %u beacons, %u bss, rssi %u, unmatched %u, "
          "crc %u", n, st.beacons, st.bss.count, st.ppdu_rssi, st.ppdu_unmatched, st.crc);
    CHECK(st.bss.bss[0].rssi == -47 && st.bss.bss[0].channel == 36 && strcmp(st.bss.bss[0].ssid, "TaishanPi-5G") == 0,
          "bss: '%s' ch %u rssi %d", st.bss.bss[0].ssid, st.bss.bss[0].channel, st.bss.bss[0].rssi);
    rtw_scan_rx_filter(&f.d, 0, 0);
    CHECK((mrd32(f.s, R_AX_RX_FLTR_OPT) & B_AX_RX_FLTR_CFG_MASK) == (f.d.rx_fltr & B_AX_RX_FLTR_CFG_MASK),
          "filter not restored");

    rtw_core_stop(&f.d);
    CHECK(!f.d.powered && !f.s->mac_on, "core stop after W3 left the MAC on");
    CHECK(rtw_set_channel(&f.d, 1, &cfg) == RTW_EINVAL, "channel set with the MAC off");
    fixture_free(&f);

    /* the synthesizer never locks: LCK retries, but set_channel stays bounded */
    fixture_init(&f, img, len);
    CHECK(rtw_core_chip_setup(&f.d) == RTW_OK && rtw_core_start(&f.d) == RTW_OK, "W1 for W3 (no lock) failed");
    f.d.fw_file = file;
    f.d.fw_file_len = file_len;
    f.s->rf_no_lock = 1;
    CHECK(rtw_phy_init(&f.d, &cfg) == RTW_OK, "phy init (no lock)");
    t0 = (u32)(f.s->now / 1000);
    CHECK(rtw_set_channel(&f.d, 6, &cfg) == RTW_OK && f.d.phy.lck_retries == 3, "no lock: %u retries",
          f.d.phy.lck_retries);
    CHECK((u32)(f.s->now / 1000) - t0 < 100, "no-lock channel set took %u ms", (u32)(f.s->now / 1000) - t0);
    rtw_core_stop(&f.d);
    fixture_free(&f);

    /* no table elements (an old firmware file): phy init refuses before writing anything */
    fixture_init(&f, img, len);
    CHECK(rtw_core_chip_setup(&f.d) == RTW_OK && rtw_core_start(&f.d) == RTW_OK, "W1 for W3 (no tables) failed");
    f.d.fw_file = img;      /* a bare image: no container, no elements */
    f.d.fw_file_len = len;
    i = f.s->swsi_writes;
    CHECK(rtw_phy_init(&f.d, &cfg) == RTW_ENOENT && f.s->swsi_writes == i, "no tables: not refused");
    rtw_core_stop(&f.d);
    fixture_free(&f);
}

/*
 * W4: the scan store keeps one body per BSSID for Windows (frame body
 * without the 24-byte header and the FCS), a probe response over a beacon,
 * the RSSI of the PPDU status that follows, and stays bounded.
 */
static void
test_scan_store(void)
{
    static const u8 a[6] = { 0x02, 0x10, 0x20, 0x30, 0x40, 0x50 };
    static rtw_scan_store st;
    static rtw_rx_stats rx;
    static u8 buf[RTW_RX_BUF_SIZE];
    u8 frame[3000], ppdu[128];
    rtw_bss b;
    u32 n, i;
    int idx;

    rtw_scan_store_reset(&st);
    n = make_beacon(frame, a, "Store-A", 6);
    memset(frame + n, 0xEE, 4);                     /* the FCS the chip leaves on */
    CHECK(rtw_beacon_parse(frame, n, 1, &b) == RTW_OK, "store: beacon parse");
    idx = rtw_scan_store_add(&st, &b, frame, n + 4);
    CHECK(idx == 0 && st.count == 1 && st.e[0].len == n - 24 && st.e[0].channel == 6 && !st.e[0].probe_resp &&
              st.e[0].rssi == -128 && memcmp(st.body + st.e[0].off, frame + 24, n - 24) == 0,
          "store: first beacon idx %d len %u", idx, st.e[0].len);

    /* a longer probe response replaces the beacon */
    n = make_beacon(frame, a, "Store-A-with-a-longer-name", 6);
    frame[0] = 0x50;
    memset(frame + n, 0xEE, 4);
    CHECK(rtw_beacon_parse(frame, n, 1, &b) == RTW_OK, "store: probe response parse");
    idx = rtw_scan_store_add(&st, &b, frame, n + 4);
    CHECK(idx == 0 && st.count == 1 && st.e[0].probe_resp && st.e[0].len == n - 24 &&
              memcmp(st.body + st.e[0].off, frame + 24, n - 24) == 0 && st.e[0].heard == 2,
          "store: probe response not kept (len %u, probe %u)", st.e[0].len, st.e[0].probe_resp);

    /* a beacon after it changes nothing but the count */
    n = make_beacon(frame, a, "Store-A", 6);
    memset(frame + n, 0xEE, 4);
    (void)rtw_beacon_parse(frame, n, 1, &b);
    idx = rtw_scan_store_add(&st, &b, frame, n + 4);
    CHECK(idx == 0 && st.e[0].probe_resp && st.e[0].heard == 3, "store: beacon replaced the probe response");
    rtw_scan_store_set_rssi(&st, 0, -55);
    rtw_scan_store_set_rssi(&st, 7, -10);
    CHECK(st.e[0].rssi == -55, "store: rssi");

    /* runts and oversized bodies are refused */
    CHECK(rtw_scan_store_add(&st, &b, frame, 24 + 4) == -1, "store: runt accepted");
    memset(frame + 36, 0, sizeof(frame) - 36);
    CHECK(rtw_scan_store_add(&st, &b, frame, 24 + RTW_SCAN_BODY_MAX + 1 + 4) == -1 && st.too_long == 1,
          "store: oversized body accepted");

    /* bounded: entries and body bytes */
    rtw_scan_store_reset(&st);
    for (i = 0; i < RTW_SCAN_MAX + 8; i++) {
        u8 m[6] = { 0x02, 0, 0, 0, (u8)(i >> 8), (u8)i };

        n = make_beacon(frame, m, "Store-many", 1);
        memset(frame + n, 0xEE, 4);
        (void)rtw_beacon_parse(frame, n, 1, &b);
        (void)rtw_scan_store_add(&st, &b, frame, n + 4);
    }
    CHECK(st.count == RTW_SCAN_MAX && st.dropped == 8 && st.body_used <= RTW_SCAN_BODY, "store: %u entries %u dropped",
          st.count, st.dropped);
    rtw_scan_store_reset(&st);
    for (i = 0; i < 64; i++) {
        u8 m[6] = { 0x02, 1, 0, 0, 0, (u8)i };

        n = make_beacon(frame, m, "Store-big", 1);
        memset(frame + n, 0x11, 2000);
        frame[n] = 221;                             /* one long vendor IE, 255 bytes, repeated */
        n += 2000;
        memset(frame + n, 0xEE, 4);
        (void)rtw_beacon_parse(frame, n, 1, &b);
        (void)rtw_scan_store_add(&st, &b, frame, n + 4);
    }
    CHECK(st.body_used <= RTW_SCAN_BODY && st.dropped > 0 && st.count < 64, "store: body bound (%u used, %u entries)",
          st.body_used, st.count);

    /* through the RXQ handler: a beacon and its PPDU status */
    memset(&rx, 0, sizeof(rx));
    rtw_scan_store_reset(&st);
    rx.scan = &st;
    rx.channel = 11;
    rx.chan_idx = RTW_RX_CHANNELS_MAX;
    n = make_beacon(frame, a, "Store-RX", 11);
    memset(frame + n, 0xEE, 4);
    rtw_rx_handle(&rx, buf, build_rx2(buf, RTW89_CORE_RX_TYPE_WIFI, frame, n + 4, 2, 0));
    i = make_ppdu(ppdu, 1, 2 * (110 - 61));         /* -61 dBm */
    rtw_rx_handle(&rx, buf, build_rx2(buf, RTW89_CORE_RX_TYPE_PPDU_STAT, ppdu, i, 2, 1));
    CHECK(st.count == 1 && st.e[0].rssi == -61 && st.e[0].channel == 11 && st.e[0].len == n - 24 &&
              rx.bss.count == 1 && rx.bss.bss[0].rssi == -61,
          "store via RX: %u entries, rssi %d, len %u", st.count, st.e[0].rssi, st.e[0].len);
    /* no store: the BSS list still works and nothing is written */
    rx.scan = 0;
    rtw_rx_handle(&rx, buf, build_rx2(buf, RTW89_CORE_RX_TYPE_WIFI, frame, n + 4, 3, 0));
    CHECK(st.e[0].heard == 1 && rx.beacons == 2, "store written without a scan");
}

/* linked: the signal follows the AP's frames, and only those */
static void
test_link(void)
{
    static const u8 ap[6] = { 0x02, 0x10, 0x20, 0x30, 0x40, 0x50 }, other[6] = { 0x02, 0x10, 0x20, 0x30, 0x40, 0x51 };
    static rtw_rx_stats rx;
    static u8 buf[RTW_RX_BUF_SIZE];
    u8 frame[256], ppdu[128];
    u32 n, i, k;

    memset(&rx, 0, sizeof(rx));
    rx.chan_idx = RTW_RX_CHANNELS_MAX;
    rtw_rx_link(&rx, ap);
    for (i = 0; i < 80; i++) {
        /* 10 at -50 dBm, then the AP moves away to -80; a neighbour at -30 all the time */
        k = i & 7;
        n = make_beacon(frame, (i & 1) ? other : ap, "Link", 36);
        memset(frame + n, 0xEE, 4);
        rtw_rx_handle(&rx, buf, build_rx2(buf, RTW89_CORE_RX_TYPE_WIFI, frame, n + 4, k, 0));
        n = make_ppdu(ppdu, 1, 2 * (110 - ((i & 1) ? 30 : i < 20 ? 50 : 80)));
        rtw_rx_handle(&rx, buf, build_rx2(buf, RTW89_CORE_RX_TYPE_PPDU_STAT, ppdu, n, k, 1));
        if (i == 19) {
            CHECK(rx.link_rssis == 10 && rx.link_rssi16 / 16 == -50, "link: %u reports, %d", rx.link_rssis,
                  rx.link_rssi16 / 16);
        }
    }
    CHECK(rx.link_rssis == 40 && rx.link_rssi16 / 16 <= -78 && rx.link_rssi16 / 16 >= -80, "link: %u reports, %d",
          rx.link_rssis, rx.link_rssi16 / 16);
    rtw_rx_link(&rx, NULL);
    n = make_beacon(frame, ap, "Link", 36);
    rtw_rx_handle(&rx, buf, build_rx2(buf, RTW89_CORE_RX_TYPE_WIFI, frame, n + 4, 1, 0));
    n = make_ppdu(ppdu, 1, 100);
    rtw_rx_handle(&rx, buf, build_rx2(buf, RTW89_CORE_RX_TYPE_PPDU_STAT, ppdu, n, 1, 1));
    CHECK(rx.link_rssis == 0, "link: a report after the link ended");

    /* beacon loss: a beacon written after the clock was read is not 49 days of silence */
    CHECK(rtw_link_lost(1000, 9001, 8000) && !rtw_link_lost(1000, 9000, 8000), "link lost: limit");
    CHECK(!rtw_link_lost(1001, 1000, 8000) && !rtw_link_lost(1016, 1000, 8000), "link lost: crossed clocks");
    CHECK(!rtw_link_lost(0xFFFFFFF0u, 0x10, 8000) && rtw_link_lost(0xFFFFFFF0u, 9000, 8000), "link lost: wrap");

    /* EAPOL-Key, not EAP: only the first gets exactly one answer */
    memset(frame, 0, sizeof(frame));
    frame[0] = 0x08;
    memcpy(frame + 24, "\xAA\xAA\x03\x00\x00\x00\x88\x8E\x02\x03", 10);
    CHECK(rtw_is_eapol_key(frame, 34) && !rtw_is_eapol_key(frame, 33), "EAPOL-Key");
    frame[33] = 0;
    CHECK(rtw_is_eapol(frame, 34) && !rtw_is_eapol_key(frame, 34), "EAP taken for a key frame");
    memmove(frame + 26, frame + 24, 10);
    frame[0] = 0x88;
    frame[35] = 3;
    CHECK(rtw_is_eapol_key(frame, 36), "EAPOL-Key with QoS control");
}

/*
 * W4b groundwork: TX descriptors bit for bit against rtw89's layout, the
 * WD page, the pool and the CH8 ring on the simulated chip, release
 * reports, and the management frames.
 */
static void
test_tx(const u8 *img, u32 len)
{
    static const u8 sa[6] = { 0xFC, 0x23, 0xCD, 0x91, 0x09, 0x15 };
    static const u8 ap[6] = { 0x02, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE };
    static u8 rpq[RTW_RX_BUF_SIZE];
    rtw_tx_desc t;
    fixture f;
    u8 wd[64], page[RTW_TXWD_PAGE_SIZE], frame[256], rpp[16], *pool, *bd;
    u32 n;
    int ret;

    /* a broadcast management frame on 2.4 GHz: CH8, CCK 1M, hardware sequence */
    rtw_tx_desc_mgmt(&t, 60, 1, RTW89_BAND_2G, 0);
    n = rtw_txwd_fill(&t, wd);
    CHECK(n == 48 && rtw_get_le32(wd) == 0x00480085u && rtw_get_le32(wd + 8) == 0x0024003Cu &&
              rtw_get_le32(wd + 12) == 0 && rtw_get_le32(wd + 24) == 0x40000400u &&
              rtw_get_le32(wd + 28) == 0 && rtw_get_le32(wd + 40) == 0x80000000u,
          "mgmt desc: %u bytes, %08x %08x info0 %08x info4 %08x", n, rtw_get_le32(wd), rtw_get_le32(wd + 8),
          rtw_get_le32(wd + 24), rtw_get_le32(wd + 40));
    rtw_tx_desc_mgmt(&t, 60, 0, RTW89_BAND_5G, 0);
    (void)rtw_txwd_fill(&t, wd);
    CHECK(rtw_get_le32(wd + 24) == (0x40000400u | (4u << 16)) && rtw_get_le32(wd + 40) == 0x88000000u,
          "mgmt desc 5 GHz unicast: info0 %08x info4 %08x", rtw_get_le32(wd + 24), rtw_get_le32(wd + 40));

    /* a QoS data frame, TID 6 (voice), MAC ID 3, software sequence */
    rtw_tx_desc_data(&t, 100, 0, 6, RTW89_BAND_5G, 3, 0x1123);
    n = rtw_txwd_fill(&t, wd);
    CHECK(n == 48 && rtw_get_le32(wd) == 0x00430080u && rtw_get_le32(wd + 8) == 0x03060064u &&
              rtw_get_le32(wd + 12) == 0x123u && rtw_get_le32(wd + 24) == 0 && rtw_get_le32(wd + 28) == 0x00040000u &&
              rtw_get_le32(wd + 40) == 0x88000000u,
          "data desc: %08x %08x %08x info1 %08x", rtw_get_le32(wd), rtw_get_le32(wd + 8), rtw_get_le32(wd + 12),
          rtw_get_le32(wd + 28));
    rtw_tx_desc_data(&t, 100, 0, 5, RTW89_BAND_2G, 3, 0);
    CHECK(t.qsel == RTW89_TX_QSEL_VI_0 && t.ch_dma == RTW89_TXCH_ACH2 && t.tid_indicate == 1, "TID 5 queue");
    CHECK(rtw_tid_to_qsel(0) == RTW89_TX_QSEL_BE_0 && rtw_tid_to_qsel(1) == RTW89_TX_QSEL_BK_0 &&
              rtw_qsel_to_ch(RTW89_TX_QSEL_BK_0) == RTW89_TXCH_ACH1 && rtw_qsel_to_ch(RTW89_TX_QSEL_B0_HI) == 9,
          "queue mapping");

    /* the WD page: descriptor, wp_info with the page's sequence, one addr_info */
    rtw_tx_desc_data(&t, 100, 0, 0, RTW89_BAND_2G, 0, 0);
    n = rtw_txwd_page(&t, page, 7, 0x123456780ull, 100);
    CHECK(n == 64 && rtw_get_le16(page + 48) == 0x8007u && rtw_get_le16(page + 50) == 0 &&
              rtw_get_le16(page + 56) == 100 && rtw_get_le16(page + 58) == 0x8041u &&
              rtw_get_le32(page + 60) == 0x23456780u,
          "WD page: %u bytes, wp %04x, addr %u/%04x/%08x", n, rtw_get_le16(page + 48), rtw_get_le16(page + 56),
          rtw_get_le16(page + 58), rtw_get_le32(page + 60));

    /* the pool on CH8 of the simulated chip */
    fixture_init(&f, img, len);
    CHECK(rtw_core_chip_setup(&f.d) == RTW_OK && rtw_core_start(&f.d) == RTW_OK, "W1 for TX failed");
    pool = calloc(4, RTW_TX_SLOT_SIZE);
    CHECK(rtw_tx_pool_init(&f.d, RTW89_TXCH_CH12, pool, 0x10000000ull, 4) == RTW_EINVAL, "pool on CH12 accepted");
    CHECK(rtw_tx_pool_init(&f.d, RTW89_TXCH_CH8, pool, 0x10000000ull, 4) == RTW_OK, "pool init");
    n = rtw_build_probe_req(frame, sizeof(frame), sa, (const u8 *)"", 0, RTW89_BAND_2G);
    rtw_tx_desc_mgmt(&t, (u16)n, 1, RTW89_BAND_2G, 0);
    ret = rtw_tx_submit(&f.d, &t, frame, (u16)n);
    bd = f.d.tx[RTW89_TXCH_CH8].va;
    CHECK(ret == RTW_OK && rtw_get_le16(bd) == 64 && rtw_get_le32(bd + 4) == 0x10000000u &&
              (rtw_get_le16(bd + 2) & RTW89_PCI_TXBD_OPT_LS) != 0 &&
              (mrd32(f.s, f.d.tx[RTW89_TXCH_CH8].reg_idx) & 0xFFFFu) == 1,
          "submit: %d, BD %u bytes at %08x, doorbell %08x", ret, rtw_get_le16(bd), rtw_get_le32(bd + 4),
          mrd32(f.s, f.d.tx[RTW89_TXCH_CH8].reg_idx));
    CHECK(memcmp(pool + RTW_TXWD_PAGE_SIZE, frame, n) == 0 && rtw_get_le32(pool + 60) == 0x10000000u + RTW_TXWD_PAGE_SIZE &&
              rtw_get_le16(pool + 56) == n && rtw_get_le16(pool + 48) == 0x8000u,
          "submit: frame or addr_info wrong");
    ret = rtw_tx_submit(&f.d, &t, frame, (u16)n);
    ret |= rtw_tx_submit(&f.d, &t, frame, (u16)n);
    CHECK(ret == RTW_OK && rtw_get_le32(bd + 2 * 8 + 4) == 0x10000000u + 2 * RTW_TX_SLOT_SIZE &&
              rtw_get_le16(pool + 2 * RTW_TX_SLOT_SIZE + 48) == 0x8002u, "submit: slots 1 and 2");
    CHECK(rtw_tx_submit(&f.d, &t, frame, (u16)n) == RTW_ENOSPC && f.d.wd[RTW89_TXCH_CH8].full == 1,
          "a full pool took a frame");
    CHECK(rtw_tx_submit(&f.d, &t, frame, RTW_TX_SLOT_SIZE) == RTW_EINVAL, "an oversized frame was taken");

    /* release reports: done, retry limit, and one for a page that does not exist */
    rtw_put_le32(rpp, (0u << 16) | (RTW89_TX_QSEL_B0_MGMT << 8));
    rtw_put_le32(rpp + 4, (1u << 16) | (RTW_TX_RETRY_LIMIT << 13) | (RTW89_TX_QSEL_B0_MGMT << 8));
    rtw_put_le32(rpp + 8, (9u << 16) | (RTW89_TX_QSEL_B0_MGMT << 8));
    n = rtw_tx_release(&f.d, rpq, build_rx(rpq, 1, rpp, 12, 0), 0, 0);
    CHECK(n == 2 && f.d.wd[8].busy == 1 && f.d.wd[8].released == 2 && f.d.wd[8].failed == 1 &&
              f.d.wd[8].bad_release == 1, "release: %u reports, busy %u, failed %u, bad %u", n, f.d.wd[8].busy,
          f.d.wd[8].failed, f.d.wd[8].bad_release);
    CHECK(rtw_tx_submit(&f.d, &t, frame, (u16)n + 40) == RTW_OK &&
              rtw_get_le16(pool + 3 * RTW_TX_SLOT_SIZE + 48) == 0x8003u, "submit after release");
    rtw_core_stop(&f.d);
    CHECK(rtw_tx_submit(&f.d, &t, frame, 40) == RTW_EINVAL, "submit with the MAC off");
    free(pool);
    fixture_free(&f);

    /* frames */
    n = rtw_build_probe_req(frame, sizeof(frame), sa, (const u8 *)"TaishanPi", 9, RTW89_BAND_2G);
    CHECK(n == 24 + 11 + 10 + 6 && rtw_get_le16(frame) == 0x0040 && frame[4] == 0xFF && memcmp(frame + 10, sa, 6) == 0 &&
              frame[16] == 0xFF && frame[24] == 0 && frame[25] == 9 && frame[35] == 1 && frame[36] == 8 &&
              frame[45] == 50, "probe request: %u bytes", n);
    n = rtw_build_probe_req(frame, sizeof(frame), sa, (const u8 *)"", 0, RTW89_BAND_5G);
    CHECK(n == 24 + 2 + 10 && frame[26] == 1 && frame[28] == 0x8C, "probe request 5 GHz: %u bytes", n);
    CHECK(rtw_build_probe_req(frame, 30, sa, (const u8 *)"", 0, RTW89_BAND_2G) == 0, "probe request overflow");
    n = rtw_build_auth(frame, sizeof(frame), sa, ap, 0, 1, 0, 0, 0);
    CHECK(n == 30 && rtw_get_le16(frame) == 0x00B0 && memcmp(frame + 4, ap, 6) == 0 && memcmp(frame + 16, ap, 6) == 0 &&
              rtw_get_le16(frame + 24) == 0 && rtw_get_le16(frame + 26) == 1 && rtw_get_le16(frame + 28) == 0,
          "auth: %u bytes", n);
    n = rtw_build_auth(frame, sizeof(frame), sa, ap, 3, 1, 0, (const u8 *)"\x13\x00", 2);
    CHECK(n == 32 && rtw_get_le16(frame + 24) == 3 && frame[30] == 0x13, "SAE auth: %u bytes", n);
    n = rtw_build_deauth(frame, sizeof(frame), sa, ap, 3, 0);
    CHECK(n == 26 && rtw_get_le16(frame) == 0x00C0 && rtw_get_le16(frame + 24) == 3, "deauth");
    n = rtw_build_deauth(frame, sizeof(frame), sa, ap, 8, 1);
    CHECK(n == 26 && rtw_get_le16(frame) == 0x00A0, "disassoc");
    {
        u8 ies[64];
        u32 k = rtw_ie_put(ies, 1, sizeof(ies), 0, (const u8 *)"AP", 2) - 1;

        memmove(ies, ies + 1, k);
        n = rtw_build_assoc_req(frame, sizeof(frame), sa, ap, 0x0431, 10, ies, k);
        CHECK(n == 28 + 4 && rtw_get_le16(frame) == 0 && rtw_get_le16(frame + 24) == 0x0431 &&
                  rtw_get_le16(frame + 26) == 10 && frame[28] == 0 && frame[29] == 2 && frame[30] == 'A',
              "assoc request: %u bytes", n);
    }
    CHECK(rtw_ie_put(frame, 0, sizeof(frame), 0, frame, 1) == 0 && rtw_ie_put(frame, 250, 253, 0, frame, 2) == 0,
          "IE overflow");
}

/* W4b: station H2C payloads against rtw89's layouts, the station on the simulator, frames, FIFO */
static void
test_sta(const u8 *img, u32 len)
{
    static const u8 me[6] = { 0xFC, 0x23, 0xCD, 0x91, 0x09, 0x15 };
    static const u8 ap[6] = { 0x02, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE };
    static const u8 key[16] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };
    static u8 fqmem[4 * RTW_FQ_SLOT];
    u8 p[RTW_H2C_CMC_LEN], body[256], ies[256], f[256], out[256];
    rtw_sta st;
    fixture fx;
    rtw_fq q;
    u32 n, cmds, i, tag;
    u16 seq;
    const u8 *e;

    CHECK(rtw_h2c_role_maintain(p, 0) == 4 && rtw_get_le32(p) == 0x00002000u, "role %08x", rtw_get_le32(p));
    (void)rtw_h2c_join_info(p, 1);
    CHECK(rtw_get_le32(p) == 0x06000000u, "join connect %08x", rtw_get_le32(p));
    (void)rtw_h2c_join_info(p, 0);
    CHECK(rtw_get_le32(p) == 0x04000100u, "join disconnect %08x", rtw_get_le32(p));
    memset(&st, 0, sizeof(st));
    memcpy(st.mac, me, 6);
    memcpy(st.bssid, ap, 6);
    st.assoc = 1;
    st.aid = 5;
    n = rtw_h2c_addr_cam(p, &st);
    CHECK(n == 60 && rtw_get_le32(p + 4) == 0x00400000u &&
              rtw_get_le32(p + 8) == (1u | 2u << 1 | (u32)(me[0] ^ me[1] ^ me[2] ^ me[3] ^ me[4] ^ me[5]) << 16 |
                                      (u32)(ap[0] ^ ap[1] ^ ap[2] ^ ap[3] ^ ap[4] ^ ap[5]) << 24) &&
              rtw_get_le32(p + 16) == 0x91CD23FCu && rtw_get_le32(p + 20) == 0xAA021509u &&
              rtw_get_le32(p + 24) == 0xEEDDCCBBu && rtw_get_le32(p + 36) == (5u | 2u << 16) &&
              rtw_get_le32(p + 48) == 0x00080000u && rtw_get_le32(p + 52) == (0xFDu | 0xAA02u << 16) &&
              rtw_get_le32(p + 56) == 0xEEDDCCBBu,
          "addr cam: w1 %08x w2 %08x w9 %08x w13 %08x", rtw_get_le32(p + 4), rtw_get_le32(p + 8), rtw_get_le32(p + 36),
          rtw_get_le32(p + 52));
    n = rtw_h2c_default_cmac(p);
    CHECK(n == 68 && rtw_get_le32(p) == 0x80u && rtw_get_le32(p + 24) == 0x00430000u &&
              rtw_get_le32(p + 56) == 0xFFFF0000u && rtw_get_le32(p + 52) == 0x00000E00u &&
              rtw_get_le32(p + 36) == BIT(21) && rtw_get_le32(p + 60) == 0x0F0C0000u,
          "cmac: d6 %08x m6 %08x m5 %08x m7 %08x", rtw_get_le32(p + 24), rtw_get_le32(p + 56), rtw_get_le32(p + 52),
          rtw_get_le32(p + 60));
    n = rtw_h2c_assoc_cmac(p, 1);
    CHECK(n == 68 && rtw_get_le32(p) == 0x80u && rtw_get_le32(p + 4) == 0x06000000u &&
              rtw_get_le32(p + 36) == 0x06000000u && rtw_get_le32(p + 8) == 0x40000000u &&
              rtw_get_le32(p + 40) == 0xF0000800u && rtw_get_le32(p + 44) == 0x40u &&
              rtw_get_le32(p + 28) == 0x00020000u && rtw_get_le32(p + 60) == 0xC0F20000u,
          "assoc cmac: d1 %08x m2 %08x d7 %08x m7 %08x", rtw_get_le32(p + 4), rtw_get_le32(p + 40),
          rtw_get_le32(p + 28), rtw_get_le32(p + 60));
    {
        /* an AP's WMM parameters, VO first; and nothing (802.11's defaults, long slots) */
        static const u8 wmm[24] = { 0x00, 0x50, 0xF2, 0x02, 0x01, 0x01, 0x00, 0x00, 0x62, 0x32, 0x2F, 0x00,
                                    0x03, 0xA4, 0x00, 0x00, 0x27, 0xA4, 0x00, 0x00, 0x42, 0x43, 0x5E, 0x00 };
        u32 v[4] = { 0 };

        memset(body, 0, 12);
        n = rtw_ie_put(body, 12, sizeof(body), 1, wmm, 4);
        n = rtw_ie_put(body, n, sizeof(body), 221, wmm, 24);
        rtw_edca_from_body(body, n, 1, v);
        CHECK(v[0] == 0x0000A42Bu && v[1] == 0x0000A44Fu && v[2] == 0x005E4322u && v[3] == 0x002F3222u,
              "EDCA %08x %08x %08x %08x", v[0], v[1], v[2], v[3]);
        rtw_edca_from_body(body, 12, 0, v);
        CHECK(v[0] == 0x0000A446u && v[3] == 0x002F3232u, "EDCA defaults %08x %08x", v[0], v[3]);
        body[11] = 0x04;                /* short slots */
        rtw_edca_from_body(body, n - 1, 0, v);
        CHECK(v[0] == 0x0000A425u, "EDCA of a cut element %08x", v[0]);
    }
    n = rtw_h2c_sec_cam(p, 2, key);
    CHECK(n == 24 && rtw_get_le32(p) == (2u | 20u << 16) && rtw_get_le32(p + 4) == 6 && memcmp(p + 8, key, 16) == 0,
          "sec cam %08x %08x", rtw_get_le32(p), rtw_get_le32(p + 4));

    /* on the simulated chip: create, BSSID, assoc, keys, disconnect */
    fixture_init(&fx, img, len);
    CHECK(rtw_core_chip_setup(&fx.d) == RTW_OK && rtw_core_start(&fx.d) == RTW_OK, "W1 for the station failed");
    cmds = fx.s->h2c_cmds;
    CHECK(rtw_sta_create(&fx.d, &st, me) == RTW_OK && st.created && fx.s->h2c_cmds == cmds + 4,
          "create: %u commands", fx.s->h2c_cmds - cmds);
    CHECK((mrd32(fx.s, R_AX_PORT_CFG_P0) & (B_AX_PORT_FUNC_EN | B_AX_NET_TYPE_MASK)) == B_AX_PORT_FUNC_EN,
          "port after create %08x", mrd32(fx.s, R_AX_PORT_CFG_P0));
    CHECK(rtw_sta_set_bssid(&fx.d, &st, ap) == RTW_OK && memcmp(st.bssid, ap, 6) == 0, "bssid");
    cmds = fx.s->h2c_cmds;
    memset(body, 0, 12);
    CHECK(rtw_sta_link_params(&fx.d, &st, body, 12, 1, 1, 1) == RTW_OK && fx.s->h2c_cmds == cmds + 5 &&
              st.edca_be == 0x0000A42Bu, "link params: %u commands, BE %08x", fx.s->h2c_cmds - cmds, st.edca_be);
    CHECK(rtw_sta_link_params(&fx.d, &st, body, 12, 1, 0, 0) == RTW_OK && fx.s->h2c_cmds == cmds + 5,
          "link params: sent although off");
    CHECK(rtw_sta_assoc(&fx.d, &st, 3, 100) == RTW_OK && st.assoc &&
              FIELD_GET32(B_AX_NET_TYPE_MASK, mrd32(fx.s, R_AX_PORT_CFG_P0)) == 2 &&
              (mrd32(fx.s, R_AX_PORT_CFG_P0) & B_AX_RX_BSSID_FIT_EN) != 0 &&
              (mrd32(fx.s, R_AX_BCN_SPACE_CFG_P0) & 0xFFFF) == 100, "assoc: port %08x", mrd32(fx.s, R_AX_PORT_CFG_P0));
    CHECK(rtw_sta_set_key(&fx.d, &st, 1, 0, key) == RTW_OK && st.ptk_valid && st.sec_valid == 1 && st.tx_pn == 1,
          "pairwise key");
    st.tx_pn = 77;
    CHECK(rtw_sta_set_key(&fx.d, &st, 1, 0, key) == RTW_OK && st.tx_pn == 77, "a rekey went back to PN %u",
          (u32)st.tx_pn);
    CHECK(rtw_sta_set_key(&fx.d, &st, 0, 1, key) == RTW_OK && st.sec_valid == 0x05 && st.sec_ent[2] == 1 &&
              st.sec_ent_keyid[2] == 1, "group key: valid %02x", st.sec_valid);
    CHECK(rtw_sta_set_key(&fx.d, &st, 0, 0, key) == RTW_EINVAL, "group key 0 accepted");
    CHECK(rtw_sta_disconnect(&fx.d, &st) == RTW_OK && !st.assoc && !st.ptk_valid && st.sec_valid == 0 &&
              FIELD_GET32(B_AX_NET_TYPE_MASK, mrd32(fx.s, R_AX_PORT_CFG_P0)) == 0, "disconnect");
    CHECK(st.h2c_errors == 0 && fx.s->bad_pkts == 0, "station H2C: %u errors, %u bad packets", st.h2c_errors,
          fx.s->bad_pkts);
    rtw_core_stop(&fx.d);
    fixture_free(&fx);

    /* association elements from an AP body: SSID, rates, RSN CCMP, HT, WMM */
    memset(body, 0, 12);
    n = 12;
    n = rtw_ie_put(body, n, sizeof(body), 0, (const u8 *)"Corp", 4);
    n = rtw_ie_put(body, n, sizeof(body), 1, (const u8 *)"\x8c\x12\x98\x24", 4);
    n = rtw_ie_put(body, n, sizeof(body), 48, (const u8 *)"\x01\x00\x00\x0f\xac\x04\x01\x00\x00\x0f\xac\x04"
                                                           "\x01\x00\x00\x0f\xac\x01\x00\x00", 20);
    n = rtw_ie_put(body, n, sizeof(body), 45, ies, 26);
    n = rtw_ie_put(body, n, sizeof(body), 221, (const u8 *)"\x00\x50\xf2\x02\x01\x01\x00", 7);
    CHECK(n != 0 && rtw_body_has_wmm(body, n), "AP body");
    CHECK(rtw_build_assoc_ies(body, n, 1, NULL, 0, ies, sizeof(ies), &i) == RTW_OK, "assoc IEs");
    e = rtw_ie_find(ies, i, 0, 48);
    CHECK(ies[0] == 0 && ies[1] == 4 && memcmp(ies + 2, "Corp", 4) == 0 && ies[6] == 1 && e != 0 && e[1] == 20 &&
              e[19] == 1 && rtw_ie_find(ies, i, 0, 45) != 0 && rtw_ie_find(ies, i, 0, 45)[1] == 26 &&
              rtw_ie_find(ies, i, 0, 221) != 0,
          "assoc IEs: %u bytes", i);
    CHECK(rtw_build_assoc_ies(body, n, 0, NULL, 0, ies, sizeof(ies), &i) == RTW_OK && rtw_ie_find(ies, i, 0, 48) == 0,
          "open assoc IEs carry RSN");
    body[12 + 6 + 6 + 2 + 2 + 3] = 2;   /* group cipher TKIP */
    CHECK(rtw_build_assoc_ies(body, n, 2, NULL, 0, ies, sizeof(ies), &i) == RTW_ENOTSUP, "TKIP group accepted");

    /* a hidden network: the SSID comes from Windows */
    body[12 + 6 + 6 + 2 + 2 + 3] = 4;
    body[12 + 1] = 0;                   /* the beacon's SSID element emptied ... */
    memmove(body + 14, body + 18, n - 18);
    n -= 4;
    CHECK(rtw_build_assoc_ies(body, n, 2, (const u8 *)"uni", 3, ies, sizeof(ies), &i) == RTW_OK && ies[0] == 0 &&
              ies[1] == 3 && memcmp(ies + 2, "uni", 3) == 0 && rtw_ie_find(ies, i, 0, 48)[19] == 2,
          "hidden SSID assoc IEs");

    /* the default TX power and its reference (rtw8852bx_bb_cal_txpwr_ref, ref 0) */
    CHECK(rtw_txpwr_ref_cw(0) == ((172u << 18) | (312u << 9)), "txpwr ref %08x", rtw_txpwr_ref_cw(0));

    /* RX: a protected QoS data frame the hardware decrypted */
    memset(f, 0, sizeof(f));
    f[0] = 0x88; f[1] = 0x42;           /* QoS data, from DS, protected */
    memcpy(f + 4, me, 6); memcpy(f + 10, ap, 6); memcpy(f + 16, ap, 6);
    f[24] = 6;                          /* TID 6 */
    memset(f + 26, 0x77, 8);            /* CCMP header */
    memcpy(f + 34, "\xaa\xaa\x03\x00\x00\x00\x88\x8e\x01\x03", 10);
    memset(f + 44, 0x55, 8 + 4);        /* MIC, FCS */
    n = rtw_rx_data_native(f, 56, 1, out, sizeof(out));
    CHECK(n == 34 && out[0] == 0x08 && out[1] == 0x02 && memcmp(out + 24, "\xaa\xaa\x03", 3) == 0 &&
              rtw_is_eapol(out, n), "rx native: %u bytes, fc %02x %02x", n, out[0], out[1]);
    CHECK(rtw_rx_data_native(f, 56, 0, out, sizeof(out)) == 0, "undecrypted frame passed");
    CHECK(rtw_rx_clear_ok(f, out, n, 1), "decrypted frame refused with a key");
    f[24] = 0x86;                       /* A-MSDU */
    CHECK(rtw_rx_data_native(f, 56, 1, out, sizeof(out)) == 0, "A-MSDU passed as one frame");
    f[24] = 6;
    f[1] |= 0x04;                       /* the first fragment */
    CHECK(rtw_rx_data_native(f, 56, 1, out, sizeof(out)) == 0, "first fragment passed as a frame");
    f[1] &= (u8)~0x04;
    f[22] = 0x11;                       /* sequence 1, the last fragment */
    CHECK(rtw_rx_data_native(f, 56, 1, out, sizeof(out)) == 0, "last fragment passed as a frame");
    f[22] = 0x10;
    CHECK(rtw_rx_data_native(f, 56, 1, out, sizeof(out)) == 34, "sequence number taken for a fragment");
    f[22] = 0;
    {
        u8 c[64];                       /* the same without encryption */

        memset(c, 0, sizeof(c));
        c[0] = 0x08; c[1] = 0x02;
        memcpy(c + 24, "\xaa\xaa\x03\x00\x00\x00\x88\x8e\x01\x03", 10);
        n = rtw_rx_data_native(c, 38, 0, out, sizeof(out));
        CHECK(n == 34 && rtw_rx_clear_ok(c, out, n, 0) && rtw_rx_clear_ok(c, out, n, 1), "clear EAPOL refused");
        c[30] = 0x08; c[31] = 0x00;     /* IPv4 */
        n = rtw_rx_data_native(c, 38, 0, out, sizeof(out));
        CHECK(n == 34 && rtw_rx_clear_ok(c, out, n, 0), "clear frame refused on an open network");
        CHECK(!rtw_rx_clear_ok(c, out, n, 1), "clear frame passed on a secured network");
    }
    f[0] = 0xC8;                        /* QoS null */
    CHECK(rtw_rx_data_native(f, 56, 1, out, sizeof(out)) == 0, "null data passed");
    f[0] = 0x80;
    CHECK(rtw_rx_data_native(f, 56, 1, out, sizeof(out)) == 0, "beacon passed as data");

    /* TX: our sequence number, and a CCMP header once the pairwise key is in */
    memset(&st, 0, sizeof(st));
    memset(f, 0, sizeof(f));
    f[0] = 0x08; f[1] = 0x01;           /* data, to DS */
    memcpy(f + 24, "\xaa\xaa\x03\x00\x00\x00\x08\x00", 8);
    n = rtw_tx_data_prepare(&st, f, 40, out, sizeof(out), &seq, -1);
    CHECK(n == 40 && seq == 0 && out[1] == 0x01 && rtw_get_le16(out + 22) == 0, "tx plain");
    st.ptk_valid = 1;
    st.ptk_keyid = 0;
    st.tx_pn = 0x0102030405ull;
    n = rtw_tx_data_prepare(&st, f, 40, out, sizeof(out), &seq, -1);
    CHECK(n == 48 && seq == 1 && out[1] == 0x41 && rtw_get_le16(out + 22) == 0x10 && out[24] == 0x05 &&
              out[25] == 0x04 && out[26] == 0 && out[27] == 0x20 && out[28] == 0x03 && out[29] == 0x02 &&
              out[30] == 0x01 && out[31] == 0 && memcmp(out + 32, f + 24, 16) == 0 && st.tx_pn == 0x0102030406ull,
          "tx CCMP: %u bytes, fc1 %02x, PN %02x %02x", n, out[1], out[24], out[25]);
    /* as QoS data, TID 0, for a block ack session */
    st.ptk_valid = 0;
    n = rtw_tx_data_prepare(&st, f, 40, out, sizeof(out), &seq, 0);
    CHECK(n == 42 && out[0] == 0x88 && out[24] == 0 && out[25] == 0 && memcmp(out + 26, f + 24, 16) == 0 &&
              rtw_get_le16(out + 22) == (u16)(2u << 4), "tx QoS: %u bytes fc %02x", n, out[0]);
    st.ptk_valid = 1;
    n = rtw_tx_data_prepare(&st, f, 40, out, sizeof(out), &seq, 5);
    CHECK(n == 50 && out[0] == 0x88 && out[1] == 0x41 && out[24] == 5 && out[29] == 0x20 &&
              memcmp(out + 34, f + 24, 16) == 0, "tx QoS CCMP: %u bytes", n);
    f[0] = 0xB0;
    CHECK(rtw_tx_data_prepare(&st, f, 40, out, sizeof(out), &seq, -1) == 0, "management frame prepared as data");

    /* FIFO */
    rtw_fq_init(&q, fqmem, 4);
    for (i = 0; i < 5; i++) {
        f[0] = (u8)i;
        (void)rtw_fq_push(&q, f, 10 + i, i);
    }
    CHECK(rtw_fq_count(&q) == 4 && q.drops == 1, "fq full: %u, drops %u", rtw_fq_count(&q), q.drops);
    e = rtw_fq_peek(&q, &n, &tag);
    CHECK(e != 0 && n == 10 && tag == 0 && e[0] == 0, "fq peek");
    rtw_fq_pop(&q);
    e = rtw_fq_peek(&q, &n, &tag);
    CHECK(e != 0 && n == 11 && tag == 1 && e[0] == 1, "fq order");
    CHECK(rtw_fq_push(&q, f, RTW_FQ_SLOT, 0) == 0, "fq oversized");
}

/* W4c: RA from the AP's elements, the RA and BA CAM H2Cs, ADDBA, duplicates */
static void
test_w4c(void)
{
    static const u8 me[6] = { 0xFC, 0x23, 0xCD, 0x91, 0x09, 0x15 };
    static const u8 ap[6] = { 0x02, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE };
    u8 body[128], ht[26], p[16], f[64], g[64];
    rtw_ra ra;
    rtw_addba a, b;
    rtw_rxdup d;
    u32 n;

    memset(body, 0, 12);
    memset(ht, 0, sizeof(ht));
    ht[0] = 0x21; ht[1] = 0x01;         /* LDPC, SGI20, RX STBC 1 */
    ht[3] = 0xFF; ht[4] = 0xFF;         /* MCS 0..15 */
    n = rtw_ie_put(body, 12, sizeof(body), 1, (const u8 *)"\x82\x84\x8b\x96\x0c\x12\x18\x24", 8);
    n = rtw_ie_put(body, n, sizeof(body), 50, (const u8 *)"\x30\x48\x60\x6c", 4);
    n = rtw_ie_put(body, n, sizeof(body), 45, ht, sizeof(ht));
    rtw_ra_from_body(body, n, 0, -40, &ra);
    CHECK(ra.mode == (RTW_RA_MODE_CCK | RTW_RA_MODE_OFDM | RTW_RA_MODE_HT) && ra.ss_num == 1 && ra.sgi && ra.stbc &&
              ra.ldpc && ra.mask == (0xFF0FF000ull | 0x10ull | 0x05ull) && ra.init_lv == 1,
          "ra 2.4: mode %u ss %u mask %llx lv %u", ra.mode, ra.ss_num, (unsigned long long)ra.mask, ra.init_lv);
    rtw_ra_from_body(body, n, 1, -95, &ra);
    CHECK(!(ra.mode & RTW_RA_MODE_CCK) && ra.mask == (0xFF0FF000ull | 0x10ull) && ra.init_lv == 3,
          "ra 5 GHz: mode %u mask %llx lv %u", ra.mode, (unsigned long long)ra.mask, ra.init_lv);
    ht[4] = 0;                          /* one stream AP */
    n = rtw_ie_put(body, 12, sizeof(body), 1, (const u8 *)"\x8c\x12\x98\x24", 4);
    n = rtw_ie_put(body, n, sizeof(body), 45, ht, sizeof(ht));
    rtw_ra_from_body(body, n, 1, -60, &ra);
    CHECK(ra.ss_num == 0 && ra.mask == (0xFF000ull | 0x10ull), "ra 1SS: mask %llx", (unsigned long long)ra.mask);
    n = rtw_ie_put(body, 12, sizeof(body), 1, (const u8 *)"\x8c\x12\x98\x24", 4);
    rtw_ra_from_body(body, n, 1, -60, &ra);
    CHECK(ra.mode == RTW_RA_MODE_OFDM && ra.mask == 0xF0ull, "ra legacy: mode %u mask %llx", ra.mode,
          (unsigned long long)ra.mask);
    ra.mode = 7; ra.ss_num = 1; ra.sgi = 1; ra.stbc = 0; ra.ldpc = 0; ra.init_lv = 1; ra.mask = 0xFF0FF015ull;
    CHECK(rtw_h2c_ra(p, &ra) == 16 && rtw_get_le32(p) == ((7u << 1) | (1u << 18) | BIT(20) | BIT(21) | (1u << 24)) &&
              rtw_get_le32(p + 4) == 0xFF0FF015u && rtw_get_le32(p + 8) == 0, "ra h2c %08x", rtw_get_le32(p));
    CHECK(rtw_h2c_ba_cam(p, 1, 1, 6, 0x123, 64) == 8 && rtw_get_le32(p) == (1u | 2u | (1u << 2) | (6u << 4) | (0x123u << 20)),
          "ba cam %08x", rtw_get_le32(p));
    (void)rtw_h2c_ba_cam(p, 0, 1, 6, 0x123, 64);
    CHECK(rtw_get_le32(p) == (1u << 2), "ba cam off %08x", rtw_get_le32(p));

    /* the width, from the AP's operation elements; what we then ask for and send at */
    {
        static const u8 hop[22] = { 48, 0x07 }, vcap[12] = { 0xB2, 0x01, 0x80, 0x03, 0xFA, 0xFF, 0, 0, 0xFA, 0xFF, 0, 0 };
        u8 vop[5] = { 1, 42, 0, 0, 0 }, b[256], ies[256];
        u32 m, k;
        const u8 *e;

        memset(b, 0, 12);
        ht[0] = 0x63;                   /* LDPC, 40 MHz, SGI at 20 and 40 */
        ht[4] = 0xFF;
        m = rtw_ie_put(b, 12, sizeof(b), 1, (const u8 *)"\x8c\x12\x98\x24", 4);
        m = rtw_ie_put(b, m, sizeof(b), 45, ht, sizeof(ht));
        m = rtw_ie_put(b, m, sizeof(b), 61, hop, 22);
        CHECK(rtw_width_from_body(b, m, 48, RTW_BW_80) == RTW_BW_40 && rtw_width_from_body(b, m, 48, RTW_BW_20) == RTW_BW_20 &&
                  rtw_width_from_body(b, m, 44, RTW_BW_80) == RTW_BW_20, "width of an HT40 AP");
        m = rtw_ie_put(b, m, sizeof(b), 191, vcap, 12);
        k = m;
        m = rtw_ie_put(b, m, sizeof(b), 192, vop, 5);
        CHECK(rtw_width_from_body(b, m, 48, RTW_BW_80) == RTW_BW_80 && rtw_width_from_body(b, m, 48, RTW_BW_40) == RTW_BW_40 &&
                  rtw_width_from_body(b, m - 3, 48, RTW_BW_80) == RTW_BW_40, "width of a VHT80 AP");
        rtw_ra_from_body(b, m, 1, -52, &ra);
        rtw_ra_wide(&ra, b, m, RTW_BW_80);
        CHECK(ra.mode == (RTW_RA_MODE_OFDM | RTW_RA_MODE_VHT) && ra.bw == 2 && ra.ss_num == 1 && ra.ldpc && ra.sgi && ra.stbc &&
                  ra.mask == (0x3FF3FF000ull | 0x10ull), "ra VHT80: mode %u mask %llx", ra.mode, (unsigned long long)ra.mask);
        CHECK(rtw_h2c_ra(p, &ra) == 16 && ((rtw_get_le32(p) >> 6) & 3) == 2 && rtw_get_le32(p + 8) == 3, "ra h2c VHT80");
        b[k + 3] = 58;                  /* another middle than the primary allows */
        CHECK(rtw_width_from_body(b, m, 48, RTW_BW_80) == RTW_BW_40, "a wrong middle taken");
        rtw_ra_from_body(b, m, 1, -52, &ra);
        rtw_ra_wide(&ra, b, m, RTW_BW_40);
        CHECK(ra.bw == 1 && ra.sgi && (ra.mode & RTW_RA_MODE_HT) && ra.mask == (0xFF0FF000ull | 0x10ull), "ra HT40");

        m = rtw_ie_put(b, m, sizeof(b), 221, (const u8 *)"\x00\x50\xf2\x02\x01\x01\x00", 7);
        CHECK(rtw_build_assoc_ies(b, m, 0, (const u8 *)"x", 1, ies, sizeof(ies), &k) == RTW_OK, "assoc IEs");
        m = k;
        CHECK(rtw_assoc_ies_add(ies, m, &k, RTW_BW_80, 1) == RTW_EINVAL && k == m, "VHT without room");
        CHECK(rtw_assoc_ies_add(ies, sizeof(ies), &k, RTW_BW_80, 1) == RTW_OK && k == m + 14 &&
                  (e = rtw_ie_find(ies, k, 0, 191)) != 0 && e[14] == 221 && e[1] == 12 && rtw_get_le32(e + 2) == 0x03800130u &&
                  rtw_ie_find(ies, k, 0, 45)[2] == 0x6F && rtw_ie_find(ies, k, 0, 221)[1] == 7, "VHT80 assoc IEs");
        ht[0] = 0x21;
        ht[4] = 0;
    }

    /* an ADDBA request and our response */
    memset(f, 0, sizeof(f));
    f[0] = 0xD0;
    f[24] = 3; f[25] = 0; f[26] = 9;
    rtw_put_le16(f + 27, (u16)(1u | 2u | (5u << 2) | (256u << 6)));
    rtw_put_le16(f + 29, 0);
    rtw_put_le16(f + 31, (u16)(0x456 << 4));
    CHECK(rtw_parse_addba_req(f, 33, &a) == RTW_OK && a.token == 9 && a.tid == 5 && a.buf_size == 256 && a.ssn == 0x456 &&
              a.amsdu == 1, "addba parse: tid %u size %u ssn %x", a.tid, a.buf_size, a.ssn);
    n = rtw_build_addba_resp(g, sizeof(g), me, ap, &a);
    CHECK(n == 33 && g[0] == 0xD0 && memcmp(g + 4, ap, 6) == 0 && memcmp(g + 10, me, 6) == 0 && g[24] == 3 &&
              g[25] == 1 && g[26] == 9 && rtw_get_le16(g + 27) == 0 &&
              rtw_get_le16(g + 29) == (u16)(2u | (5u << 2) | (64u << 6)), "addba resp %04x", rtw_get_le16(g + 29));
    f[25] = 1;
    CHECK(rtw_parse_addba_req(f, 33, &b) == RTW_EINVAL, "addba response parsed as request");

    /* our ADDBA request and the AP's response */
    n = rtw_build_addba_req(g, sizeof(g), me, ap, 7, 0, 64, 0x321);
    CHECK(n == 33 && g[24] == 3 && g[25] == 0 && g[26] == 7 && rtw_get_le16(g + 27) == (u16)(2u | (64u << 6)) &&
              rtw_get_le16(g + 31) == (u16)(0x321 << 4), "addba req");
    g[25] = 1;
    rtw_put_le16(g + 27, 0);
    rtw_put_le16(g + 29, (u16)(2u | (0u << 2) | (32u << 6)));
    {
        u16 st2 = 0xFFFF;

        CHECK(rtw_parse_addba_resp(g, 33, &b, &st2) == RTW_OK && st2 == 0 && b.tid == 0 && b.buf_size == 32 &&
                  b.token == 7, "addba resp parse");
    }
    ht[2] = 0x17;                       /* A-MPDU 64 KB, density 5 (4 us) */
    n = rtw_ie_put(body, 12, sizeof(body), 45, ht, sizeof(ht));
    CHECK(rtw_body_ampdu_density(body, n) == 5, "ampdu density %u", rtw_body_ampdu_density(body, n));
    {
        u8 c2h[16];
        rtw_ra_rpt r;

        memset(c2h, 0, sizeof(c2h));
        rtw_put_le32(c2h + 12, 15u | (1u << 8) | (1u << 10));     /* HT MCS 15, short GI */
        CHECK(rtw_parse_ra_rpt(c2h, 16, &r) == RTW_OK && r.mode == 1 && r.rate == 15 && r.kbps == 144400,
              "ra report: mode %u rate %u %u kb/s", r.mode, r.rate, r.kbps);
        rtw_put_le32(c2h + 12, 11u);                                /* legacy 54M */
        CHECK(rtw_parse_ra_rpt(c2h, 16, &r) == RTW_OK && r.mode == 0 && r.kbps == 54000, "ra report legacy");
    }

    /* replays: the CCMP packet number, per TID and per group key */
    {
        static const u8 k1[16] = { 1 }, k2[16] = { 2 };
        rtw_rxpn pn;
        u32 v;

#define PN(tid, val, now) (g[24] = (u8)(tid), rtw_put_le16(g + 26, (u16)(val)), \
                           rtw_put_le32(g + 30, (u32)((u64)(val) >> 16)), rtw_rx_pn_ok(&pn, g, 60, (now)))
        u8 g[64];

        memset(&pn, 0, sizeof(pn));
        memset(g, 0, sizeof(g));
        g[0] = 0x88; g[1] = 0x42; memcpy(g + 4, me, 6); g[29] = 0x20;
        rtw_rx_pn_key(&pn, 1, 0, k1, 0);
        CHECK(!PN(0, 0, 0), "packet number 0 taken");
        CHECK(PN(0, 1, 0) && !PN(0, 1, 0), "packet number 1 not taken once");
        for (v = 200; v > 137; v--)     /* a block ack session, last frame first */
            CHECK(PN(0, v, 0), "PN %u refused", v);
        for (v = 200; v > 137; v--)
            CHECK(!PN(0, v, 0), "PN %u taken twice", v);
        CHECK(PN(0, 137, 0) && !PN(0, 136, 0) && !PN(0, 2, 0), "the window's lower end");
        CHECK(PN(5, 3, 0), "another TID's numbers mixed in");
        CHECK(PN(0, 0xFFFFFFFFFFFFull, 0) && !PN(0, 200, 0) && !PN(0, 0xFFFFFFFFFFFFull, 0), "48 bits");
        CHECK(rtw_rx_pn_ok(&pn, g, 33, 0) == 0, "a frame without its CCMP header");
        /* the same key again starts nothing over */
        rtw_rx_pn_key(&pn, 1, 0, k1, 0);
        CHECK(!PN(0, 1, 0) && !PN(0, 1, 9000), "same key again: a replay taken");
        /* a new key: late frames of the old one, then low numbers */
        memset(&pn, 0, sizeof(pn));
        rtw_rx_pn_key(&pn, 1, 0, k1, 0);
        CHECK(PN(0, 5000, 0), "old key");
        rtw_rx_pn_key(&pn, 1, 0, k2, 100);
        CHECK(PN(0, 5001, 101) && !PN(0, 5001, 101), "a late frame of the old key");
        CHECK(PN(0, 1, 102) && PN(0, 2, 103) && !PN(0, 1, 104) && !PN(0, 2, 9000), "the new key's numbers");
        CHECK(PN(5, 7, 9000) && !PN(5, 7, 9001) && !PN(5, 6, 9001) && PN(5, 8, 9002), "a TID quiet since the rekey");
        /* group keys: each key ID its own numbers */
        g[4] = 0xFF; g[29] = 0x20 | 1 << 6;
        CHECK(PN(0, 10, 0) && !PN(0, 10, 0), "group key 1");
        g[29] = 0x20 | 2 << 6;
        CHECK(PN(0, 10, 0) && !PN(0, 10, 0), "group key 2");
        g[1] = 0x02;
        CHECK(PN(0, 10, 0) && pn.replays != 0, "a clear frame checked for its number");
#undef PN
    }

    /* duplicates */
    memset(&d, 0, sizeof(d));
    memset(f, 0, sizeof(f));
    f[0] = 0x88; memcpy(f + 4, me, 6); f[24] = 6;
    rtw_put_le16(f + 22, 0x0120);
    CHECK(rtw_rx_dup(&d, f, 40) == 0, "first frame dropped");
    f[1] = 0x08;                        /* retry */
    CHECK(rtw_rx_dup(&d, f, 40) == 1 && d.dups == 1 && d.retries == 1, "retry copy kept");
    rtw_put_le16(f + 22, 0x0130);
    CHECK(rtw_rx_dup(&d, f, 40) == 0, "new retried frame dropped");
    f[24] = 0;
    rtw_put_le16(f + 22, 0x0130);
    CHECK(rtw_rx_dup(&d, f, 40) == 0, "other TID's frame dropped");
}

/* the data path: copies at every alignment, one RX buffer out of DMA memory */
static void
test_copies(void)
{
    static const u8 me[6] = { 0xFC, 0x23, 0xCD, 0x91, 0x09, 0x15 };
    static u64 a64[64], b64[64], dma[512], cpu[512];
    u8 *a = (u8 *)a64, *b = (u8 *)b64, f[1600];
    rtw_rx_pkt p;
    u32 i, so, dof, len, n, bad = 0;

    for (so = 0; so < 8; so++) {
        for (dof = 0; dof < 8; dof++) {
            for (len = 0; len < 70; len++) {
                int k;

                for (k = 0; k < 3; k++) {
                    for (i = 0; i < 100; i++) {
                        a[i] = (u8)(i * 7 + 1);
                        b[i] = 0xEE;
                    }
                    if (k == 0) {
                        rtw_copy(b + dof, a + so, len);
                    } else if (k == 1) {
                        rtw_copy_in(b + dof, a + so, len);
                    } else {
                        rtw_copy_out(b + dof, a + so, len);
                    }
                    bad += memcmp(b + dof, a + so, len) != 0 || b[dof + len] != 0xEE || (dof && b[dof - 1] != 0xEE);
                }
            }
        }
    }
    CHECK(bad == 0, "%u copies wrong", bad);
    /* in place, downwards: the QoS control and CCMP header taken out */
    for (len = 0; len < 90; len++) {
        for (so = 0; so < 19; so++) {
            for (i = 0; i < 120; i++) {
                a[i] = (u8)(i * 5 + 3);
            }
            rtw_copy(a, a + so, len);
            for (i = 0; i < len; i++) {
                bad += a[i] != (u8)((i + so) * 5 + 3);
            }
        }
    }
    CHECK(bad == 0, "%u bytes wrong in place", bad);

    /* a data frame to us: everything */
    memset(f, 0, sizeof(f));
    f[0] = 0x88;
    memcpy(f + 4, me, 6);
    for (i = 26; i < sizeof(f); i++) {
        f[i] = (u8)(i * 3);
    }
    memset(cpu, 0xEE, sizeof(cpu));
    n = build_rx((u8 *)dma, RTW89_CORE_RX_TYPE_WIFI, f, 1600, 1);
    CHECK(rtw_rx_fetch((u8 *)cpu, (u8 *)dma, sizeof(dma), me) == n && memcmp(cpu, dma, n) == 0 &&
              ((u8 *)cpu)[n] == 0xEE, "fetch: a frame to us");
    /* to somebody else: the headers only, and the parser agrees; not without an address to compare */
    ((u8 *)dma)[4 + 8 + 16 + 4] ^= 0x10;
    memset(cpu, 0xEE, sizeof(cpu));
    CHECK(rtw_rx_fetch((u8 *)cpu, (u8 *)dma, sizeof(dma), me) == RTW_RX_PEEK && ((u8 *)cpu)[RTW_RX_PEEK] == 0xEE &&
              rtw_rx_parse((u8 *)cpu, sizeof(cpu), &p) == RTW_OK && p.len == RTW_RX_PEEK - 28 && p.pkt_size == 1600 &&
              memcmp(p.data + 10, f + 10, 90) == 0, "fetch: a frame to another station");
    CHECK(rtw_rx_fetch((u8 *)cpu, (u8 *)dma, sizeof(dma), NULL) == n, "fetch: cut without an address");
    ((u8 *)dma)[4 + 8 + 16 + 4] = 0xFF;     /* a group frame */
    CHECK(rtw_rx_fetch((u8 *)cpu, (u8 *)dma, sizeof(dma), me) == n, "fetch: a group frame cut");
    /* a write size past the buffer is left to the parser */
    rtw_put_le32((u8 *)dma, 0x3FFF);
    CHECK(rtw_rx_fetch((u8 *)cpu, (u8 *)dma, 600, me) == RTW_RX_PEEK &&
              rtw_rx_parse((u8 *)cpu, 600, &p) != RTW_OK, "fetch: a bad write size");
    CHECK(rtw_rx_fetch((u8 *)cpu, (u8 *)dma, 3, me) == 3, "fetch: a tiny buffer");
}

/* the receive reorder buffer against a plain model, and the rates */
typedef struct ro_out { u32 n; u16 sn[8192]; } ro_out;

static void
ro_got(void *c, const u8 *f, u32 len, u32 tag)
{
    ro_out *o = c;

    CHECK(len == 40u + (rtw_get_le16(f + 22) >> 4) % 100 && tag == 1 && f[39] == (u8)(rtw_get_le16(f + 22) >> 4),
          "reorder: a frame changed");
    if (o->n < 8192) {
        o->sn[o->n++] = (u16)(rtw_get_le16(f + 22) >> 4);
    }
}

static void
ro_put(rtw_ro *ro, u32 sn, u32 now, ro_out *o)
{
    u8 f[160];

    memset(f, 0, sizeof(f));
    f[0] = 0x88;
    rtw_put_le16(f + 22, (u16)((sn & 0xFFF) << 4));
    f[39] = (u8)sn;
    rtw_ro_rx(ro, f, 40 + (sn & 0xFFF) % 100, 1, now, ro_got, o);
}

static void
test_reorder(void)
{
    static u8 mem[64 * RTW_FQ_SLOT];
    static ro_out o;
    rtw_ro ro;
    u32 i, k, bad = 0, x = 12345, order[64];

    memset(&ro, 0, sizeof(ro));
    memset(&o, 0, sizeof(o));
    /* off, or without memory: frames pass */
    ro_put(&ro, 7, 0, &o);
    rtw_ro_start(&ro, 0, 0, ro_got, &o);
    ro_put(&ro, 3, 0, &o);
    CHECK(o.n == 2 && o.sn[0] == 7 && o.sn[1] == 3 && !ro.on, "reorder without memory");

    /* blocks of 64 in any order, across the wrap of the sequence numbers: all of them, in order */
    ro.mem = mem;
    rtw_ro_start(&ro, 0, 4000, ro_got, &o);
    o.n = 0;
    for (k = 0; k < 8; k++) {
        for (i = 0; i < 64; i++) {
            order[i] = i;
        }
        for (i = 63; i > 0; i--) {
            u32 j, t;

            x = x * 1103515245u + 12345u;
            j = (x >> 16) % (i + 1);
            t = order[i]; order[i] = order[j]; order[j] = t;
        }
        for (i = 0; i < 64; i++) {
            ro_put(&ro, 4000 + k * 64 + order[i], 0, &o);
        }
    }
    for (i = 0; i < o.n; i++) {
        bad += o.sn[i] != ((4000 + i) & 0xFFF);
    }
    CHECK(o.n == 512 && bad == 0 && ro.count == 0 && ro.old == 0 && ro.holes == 0, "reorder: %u frames, %u wrong", o.n, bad);

    /* a loss: what follows waits, then goes up after the limit, once */
    rtw_ro_start(&ro, 0, 10, ro_got, &o);
    o.n = 0;
    ro_put(&ro, 11, 100, &o);
    ro_put(&ro, 12, 110, &o);
    ro_put(&ro, 14, 120, &o);
    ro_put(&ro, 12, 120, &o);           /* twice */
    CHECK(o.n == 0 && ro.count == 3 && rtw_ro_expire(&ro, 150, 50, ro_got, &o) == 1 && o.n == 0, "reorder: gave up early");
    CHECK(rtw_ro_expire(&ro, 151, 50, ro_got, &o) == 1 && o.n == 2 && o.sn[1] == 12 && ro.holes == 1, "reorder: timeout");
    ro_put(&ro, 10, 152, &o);           /* too late: TCP has it again by now */
    CHECK(o.n == 2, "reorder: an old frame passed");
    CHECK(rtw_ro_expire(&ro, 90, 50, ro_got, &o) == 1, "reorder: crossed clocks");
    CHECK(rtw_ro_expire(&ro, 202, 50, ro_got, &o) == 0 && o.n == 3 && o.sn[2] == 14 && ro.head == 15, "reorder: 2nd gap");

    /* a block ack request, and a jump past the window */
    ro_put(&ro, 17, 300, &o);
    rtw_ro_bar(&ro, 16, 300, ro_got, &o);
    CHECK(o.n == 3 && ro.head == 16, "BAR before the frame");
    rtw_ro_bar(&ro, 17, 300, ro_got, &o);
    CHECK(o.n == 4 && ro.head == 18 && ro.count == 0, "BAR");
    rtw_ro_bar(&ro, 5, 300, ro_got, &o);
    CHECK(ro.head == 18, "an old BAR moved the window");
    ro_put(&ro, 20, 300, &o);
    ro_put(&ro, 100, 300, &o);
    CHECK(o.n == 5 && o.sn[4] == 20 && ro.count == 1 && ro.head == 37, "jump: %u up, head %u", o.n, ro.head);
    rtw_ro_stop(&ro, ro_got, &o);
    CHECK(o.n == 6 && o.sn[5] == 100 && !ro.on && ro.count == 0, "stop loses a frame");

    /* the sender starts over somewhere behind: 31 lost, then it follows */
    rtw_ro_start(&ro, 0, 2000, ro_got, &o);
    o.n = 0;
    ro_put(&ro, 2001, 0, &o);
    for (i = 0; i < 40; i++) {
        ro_put(&ro, 100 + i, 0, &o);
    }
    CHECK(o.n == 10 && o.sn[0] == 2001 && o.sn[1] == 131 && o.sn[9] == 139 && ro.resync == 1, "resync: %u", o.n);

    /* any sequence of calls: every frame at most once, nothing left behind */
    rtw_ro_start(&ro, 0, 0, ro_got, &o);
    for (i = 0; i < 200000; i++) {
        o.n = 0;
        x = x * 1103515245u + 12345u;
        if ((x >> 28) == 0) {
            rtw_ro_bar(&ro, (u16)((x >> 8) & 0xFFF), i, ro_got, &o);
        } else if ((x >> 28) == 1) {
            (void)rtw_ro_expire(&ro, i, 20, ro_got, &o);
        } else {
            ro_put(&ro, ro.head + ((x >> 24) & 1 ? (x >> 8) % 90 : (x >> 8)), i, &o);
        }
        for (k = 0, bad = 0; k < 64; k++) {
            bad += (u32)(ro.have >> k) & 1u;
        }
        if (bad != ro.count || o.n > 65 || (ro.count != 0 && (ro.have >> (ro.head & 63) & 1))) {
            CHECK(0, "reorder state: %u bits, count %u, %u up", bad, ro.count, o.n);
            break;
        }
    }

    CHECK(rtw_rate_kbps(1, 7, 2, 0, 1) == 144400 && rtw_rate_kbps(1, 7, 2, 1, 1) == 300000 &&
              rtw_rate_kbps(2, 9, 2, 2, 1) == 866600 && rtw_rate_kbps(2, 0, 1, 0, 0) == 6500 &&
              rtw_rate_kbps(0, 11, 1, 0, 0) == 54000 && rtw_rate_kbps(3, 0, 1, 0, 0) == 0 &&
              rtw_rate_kbps(0, 12, 1, 0, 0) == 0 && rtw_rate_kbps(2, 10, 1, 3, 0) == 0, "rates %u %u",
          rtw_rate_kbps(1, 7, 2, 0, 1), rtw_rate_kbps(2, 9, 2, 2, 1));
    {
        static rtw_perf q;
        rtw_rx_pkt p;
        u8 f[40];

        memset(&p, 0, sizeof(p));
        memset(f, 0, sizeof(f));
        p.data = f;
        p.len = 40;
        p.data_rate = 0x80 | 15;
        p.gi_ltf = 1;
        for (i = 0; i < 12; i++) {
            p.ppdu_cnt = i < 8 ? 3 : 4;
            f[1] = i == 5 ? 0x08 : 0;
            rtw_perf_rx(&q, &p);
        }
        CHECK(q.rx_frames == 12 && q.rx_ppdus == 2 && q.rx_agg_max == 8 && q.rx_retry == 1 && q.rx_mcs == 7 &&
                  q.rx_nss == 2 && q.rx_kbps_sum == 12ull * 144400, "rate counters: %u PPDUs, most %u", q.rx_ppdus,
              q.rx_agg_max);
    }
}

/* which frames belong to a block ack session, and which block ack requests are read */
static void
test_ro_session(void)
{
    static const u8 me[6] = { 0x00, 0xE0, 0x4C, 0x88, 0x52, 0xBE }, ap[6] = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x55 };
    static rtw_ro ro;
    static u8 mem[64 * RTW_FQ_SLOT];
    static ro_out o;
    u8 f[160], tid = 0;
    u16 ssn = 0;
    u32 i;

    memset(f, 0, sizeof(f));
    f[0] = 0x88; f[1] = 0x02; memcpy(f + 4, me, 6); memcpy(f + 10, ap, 6); f[24] = 5;
    CHECK(rtw_ro_tid(f, 40) == 5, "session: QoS data");
    f[24] = 5 | 3 << 5;
    CHECK(rtw_ro_tid(f, 40) == 5, "session: block ack policy");
    f[24] = 5 | 1 << 5;
    CHECK(rtw_ro_tid(f, 40) == -1, "session: no ack");
    f[24] = 5;
    CHECK(rtw_ro_tid(f, 25) == -1, "session: no QoS control");
    f[0] = 0xC8;
    CHECK(rtw_ro_tid(f, 40) == -1, "session: a QoS Null");
    f[0] = 0x08;
    CHECK(rtw_ro_tid(f, 40) == -1, "session: not QoS");
    f[0] = 0x88; f[4] = 0x01;
    CHECK(rtw_ro_tid(f, 40) == -1, "session: a group frame");
    f[4] = me[0]; f[1] = 0x06;
    CHECK(rtw_ro_tid(f, 40) == -1, "session: more fragments");
    f[1] = 0x02; f[22] = 0x21;
    CHECK(rtw_ro_tid(f, 40) == -1, "session: a fragment");
    f[22] = 0x20;
    CHECK(rtw_ro_tid(f, 40) == 5, "session: sequence number 2");

    /* what the classifier keeps out: a QoS Null numbered far ahead would move the window, and the
     * data frames that follow would be 31 times too old */
    ro.mem = mem;
    rtw_ro_start(&ro, 0, 10, ro_got, &o);
    o.n = 0;
    ro_put(&ro, 10, 0, &o);
    ro_put(&ro, 11, 0, &o);
    CHECK(o.n == 2 && ro.head == 12 && ro.old == 0, "session: in order");
    rtw_ro_stop(&ro, ro_got, &o);

    /* our block ack was lost: the 64 frames before the window come again as retries. None goes
     * up twice and the window stays; 32 first transmissions from behind still start it over */
    rtw_ro_start(&ro, 0, 0, ro_got, &o);
    o.n = 0;
    for (i = 0; i < 100; i++) {
        ro_put(&ro, i, 0, &o);
    }
    for (i = 36; i < 100; i++) {
        memset(f, 0, sizeof(f));
        f[0] = 0x88; f[1] = 0x0A;
        rtw_put_le16(f + 22, (u16)(i << 4));
        f[39] = (u8)i;
        rtw_ro_rx(&ro, f, 40 + i % 100, 1, 1, ro_got, &o);
    }
    CHECK(o.n == 100 && ro.head == 100 && ro.old == 64 && ro.resync == 0 && ro.count == 0,
          "retries: %u up, head %u, %u old, %u resync", o.n, ro.head, ro.old, ro.resync);
    ro_put(&ro, 100, 2, &o);
    CHECK(o.n == 101 && ro.head == 101, "retries: the next frame");
    for (i = 0; i < 32; i++) {
        ro_put(&ro, 3000 + i, 3, &o);
    }
    CHECK(o.n == 102 && ro.resync == 1 && ro.head == 3032, "resync after retries: %u up, head %u", o.n, ro.head);
    rtw_ro_stop(&ro, ro_got, &o);

    /* a compressed block ack request for TID 5 from sequence number 0x123 */
    memset(f, 0, sizeof(f));
    f[0] = 0x84; memcpy(f + 4, me, 6); memcpy(f + 10, ap, 6); f[16] = 0x04; f[17] = 0x50;
    rtw_put_le16(f + 18, 0x1230);
    CHECK(rtw_bar_parse(f, 20, me, ap, &tid, &ssn) == 1 && tid == 5 && ssn == 0x123, "BAR: %u %u", tid, ssn);
    f[16] = 0x05;
    CHECK(rtw_bar_parse(f, 20, me, ap, &tid, &ssn) == 1, "BAR: its ack policy");
    f[16] = 0x06;
    CHECK(rtw_bar_parse(f, 20, me, ap, &tid, &ssn) == 0, "BAR: Multi-TID");
    f[16] = 0x00;
    CHECK(rtw_bar_parse(f, 20, me, ap, &tid, &ssn) == 0, "BAR: basic");
    f[16] = 0x04;
    CHECK(rtw_bar_parse(f, 19, me, ap, &tid, &ssn) == 0, "BAR: short");
    f[9] ^= 1;
    CHECK(rtw_bar_parse(f, 20, me, ap, &tid, &ssn) == 0, "BAR: to another station");
    f[9] ^= 1; f[15] ^= 1;
    CHECK(rtw_bar_parse(f, 20, me, ap, &tid, &ssn) == 0, "BAR: from another AP");
    f[15] ^= 1; f[0] = 0x94;
    CHECK(rtw_bar_parse(f, 20, me, ap, &tid, &ssn) == 0, "BAR: a block ack");
}

/* the packet number check behind the reorder buffer, as w4.c's PushRx does it */
typedef struct pn_out { rtw_rxpn pn; u32 up, refused; } pn_out;

static void
pn_got(void *c, const u8 *f, u32 len, u32 tag)
{
    pn_out *o = c;

    (void)tag;
    if (rtw_rx_pn_ok(&o->pn, f, len, 0)) {
        o->up++;
    } else {
        o->refused++;
    }
}

static u32
pn_frame(u8 *f, u32 sn, u32 pn)
{
    memset(f, 0, 64);
    f[0] = 0x88; f[1] = 0x42;           /* QoS data, from DS, protected */
    rtw_put_le16(f + 22, (u16)((sn & 0xFFF) << 4));
    f[26] = (u8)pn; f[27] = (u8)(pn >> 8); f[29] = 0x20; f[30] = (u8)(pn >> 16);
    return 64;
}

static void
test_pn_after_reorder(void)
{
    static rtw_ro ro;
    static u8 mem[64 * RTW_FQ_SLOT];
    static pn_out a, b;
    u8 f[64];
    u32 i, n;

    /* sequence numbers 0 to 64 of TID 0; the sender's frames of another TID take every other
     * packet number. Number 1 is lost and comes again after the 63 that followed it. */
    memset(&a, 0, sizeof(a));
    memset(&b, 0, sizeof(b));
    ro.mem = mem;
    rtw_ro_start(&ro, 0, 0, pn_got, &b);
    for (i = 0; i <= 65; i++) {
        u32 sn = i == 0 ? 0 : i <= 63 ? i + 1 : i == 64 ? 1 : 65;

        n = pn_frame(f, sn, 100 + 2 * sn);
        pn_got(&a, f, n, 1);                            /* as the frames arrive */
        rtw_ro_rx(&ro, f, n, 1, i, pn_got, &b);         /* behind the reorder buffer */
    }
    CHECK(a.up == 65 && a.refused == 1, "PN on arrival: %u up, %u refused", a.up, a.refused);
    CHECK(b.up == 66 && b.refused == 0 && ro.count == 0 && ro.head == 66, "PN in order: %u up, %u refused, head %u",
          b.up, b.refused, ro.head);
    /* a recorded frame sent again under a new sequence number is still refused */
    n = pn_frame(f, 66, 100 + 2 * 40);
    rtw_ro_rx(&ro, f, n, 1, 70, pn_got, &b);
    CHECK(b.up == 66 && b.refused == 1 && ro.head == 67, "PN replay: %u up, %u refused", b.up, b.refused);
    /* and one that is not reordered (a group frame, no session) is checked all the same */
    n = pn_frame(f, 67, 100 + 2 * 67);
    pn_got(&b, f, n, 1);
    pn_got(&b, f, n, 1);
    CHECK(b.up == 67 && b.refused == 2, "PN without a session: %u up, %u refused", b.up, b.refused);
    rtw_ro_stop(&ro, pn_got, &b);
}

/*
 * Width and mode of a link (registry ChannelWidth, PhyMode): which links
 * are VHT, the association request's elements at 20, 40 and 80 MHz, the
 * rate adaptation command's bytes, and that a data frame's descriptor
 * leaves rate and width to the firmware.
 */
static void
test_width_modes(void)
{
    /* an AP on channel 48: HT with LDPC, 40 MHz, both short GIs, two streams; VHT 80 around channel 42 */
    static const u8 htc[26] = { 0x63, 0x00, 0x17, 0xFF, 0xFF }, hop[22] = { 48, 0x07 };
    static const u8 vcap[12] = { 0xB2, 0x01, 0x80, 0x03, 0xFA, 0xFF, 0, 0, 0xFA, 0xFF, 0, 0 }, vop[5] = { 1, 42 };
    static const u8 vht_ie[14] = { 191, 12, 0x30, 0x01, 0x80, 0x03, 0xFA, 0xFF, 0x00, 0x00, 0xFA, 0xFF, 0x00, 0x00 };
    u8 b[256], b_ht[256], base[256], ies[256], old[256], p[16], wd[64];
    u32 m, m_ht, n, k, ko, bw;
    rtw_ra ra, ra0, ra_old;
    rtw_tx_desc t;
    const u8 *e;

    memset(b, 0, sizeof(b));
    m = rtw_ie_put(b, 12, sizeof(b), 1, (const u8 *)"\x8c\x12\x98\x24", 4);
    m = rtw_ie_put(b, m, sizeof(b), 45, htc, sizeof(htc));
    m = rtw_ie_put(b, m, sizeof(b), 61, hop, sizeof(hop));
    m_ht = m;
    memcpy(b_ht, b, sizeof(b));
    m = rtw_ie_put(b, m, sizeof(b), 191, vcap, sizeof(vcap));
    m = rtw_ie_put(b, m, sizeof(b), 192, vop, sizeof(vop));
    m = rtw_ie_put(b, m, sizeof(b), 221, (const u8 *)"\x00\x50\xf2\x02\x01\x01\x00", 7);
    m_ht = rtw_ie_put(b_ht, m_ht, sizeof(b_ht), 221, (const u8 *)"\x00\x50\xf2\x02\x01\x01\x00", 7);

    /* which links are VHT: 80 MHz always; below it only with PhyMode 1 and an AP that runs VHT at that width */
    CHECK(rtw_link_vht(b, m, 48, RTW_BW_80, 0) == 1 && rtw_link_vht(b_ht, m_ht, 48, RTW_BW_80, 0) == 1, "80 MHz is VHT");
    CHECK(rtw_link_vht(b, m, 48, RTW_BW_20, 0) == 0 && rtw_link_vht(b, m, 48, RTW_BW_40, 0) == 0,
          "PhyMode 0: VHT below 80 MHz");
    CHECK(rtw_link_vht(b, m, 48, RTW_BW_20, 1) == 0 && rtw_link_vht(b, m, 48, RTW_BW_40, 1) == 0,
          "VHT at 20 or 40 MHz with an AP that sends at 80");
    CHECK(rtw_link_vht(b_ht, m_ht, 48, RTW_BW_40, 1) == 0, "VHT with an AP that has none");
    {
        u8 v[256];
        u8 *vo, *ho;

        memcpy(v, b, sizeof(v));
        vo = v + (rtw_ie_find(v, m, 12, 192) - v);
        ho = v + (rtw_ie_find(v, m, 12, 61) - v);
        vo[2] = 0;                      /* VHT at the width HT operation says: 40 MHz, 44 below 48 */
        vo[3] = 0;
        CHECK(rtw_link_vht(v, m, 48, RTW_BW_40, 1) == 1 && rtw_link_vht(v, m, 48, RTW_BW_40, 0) == 0 &&
                  rtw_link_vht(v, m, 48, RTW_BW_20, 1) == 0, "VHT with an AP at 40 MHz");
        ho[3] = 0;                      /* and at 20 MHz */
        CHECK(rtw_link_vht(v, m, 48, RTW_BW_20, 1) == 1 && rtw_link_vht(v, m, 48, RTW_BW_40, 1) == 0,
              "VHT with an AP at 20 MHz");
        vo[2] = 2;                      /* 160 MHz */
        CHECK(rtw_link_vht(v, m, 48, RTW_BW_20, 1) == 0, "VHT at 20 MHz with an AP that sends at 160");
        ho[2] = 6;
        vo[2] = 0;
        CHECK(rtw_link_vht(v, m, 6, RTW_BW_20, 1) == 0, "VHT on 2.4 GHz");
    }

    /* the association request: nothing new at 20 MHz HT, and the old function's bytes at 40 and 80 */
    CHECK(rtw_build_assoc_ies(b, m, 0, (const u8 *)"x", 1, base, sizeof(base), &n) == RTW_OK, "assoc IEs");
    for (bw = RTW_BW_20; bw <= RTW_BW_80; bw++) {
        memcpy(ies, base, n);
        memcpy(old, base, n);
        k = ko = n;
        CHECK(rtw_assoc_ies_mode(ies, sizeof(ies), &k, (u8)bw, 0, bw == RTW_BW_80) == RTW_OK &&
                  rtw_assoc_ies_add(old, sizeof(old), &ko, (u8)bw, 0) == RTW_OK && k == ko && memcmp(ies, old, k) == 0,
              "assoc IEs at width %u differ from before", bw);
        e = rtw_ie_find(ies, k, 0, 45);
        CHECK(e != 0 && e[2] == (bw == RTW_BW_20 ? 0x2C : 0x6E) && e[3] == 0x01 && e[5] == 0xFF && e[6] == 0xFF,
              "HT capabilities at width %u: %02x", bw, e ? e[2] : 0);
        CHECK((rtw_ie_find(ies, k, 0, 191) != 0) == (bw == RTW_BW_80) && k == n + (bw == RTW_BW_80 ? 14u : 0u),
              "VHT element at width %u", bw);
        if (bw == RTW_BW_20) {
            CHECK(k == n && memcmp(ies, base, n) == 0, "20 MHz HT: the request changed");
        }
        /* PhyMode 1: the VHT element at every width, before the vendor elements; HT's as without */
        memcpy(ies, base, n);
        k = n;
        CHECK(rtw_assoc_ies_mode(ies, sizeof(ies), &k, (u8)bw, 1, 1) == RTW_OK && k == n + 14 &&
                  (e = rtw_ie_find(ies, k, 0, 191)) != 0 && memcmp(e, vht_ie, 14) == 0 && e[14] == 221 &&
                  rtw_ie_find(ies, k, 0, 45)[2] == (bw == RTW_BW_20 ? 0x2D : 0x6F) && rtw_ie_find(ies, k, 0, 221)[1] == 7,
              "VHT assoc IEs at width %u", bw);
    }

    /* the rate table. HT at 20 MHz: rtw_ra_from_body's, untouched */
    rtw_ra_from_body(b, m, 1, -52, &ra0);
    ra = ra0;
    rtw_ra_mode(&ra, b, m, RTW_BW_20, 0);
    CHECK(ra.mode == ra0.mode && ra.mask == ra0.mask && ra.sgi == ra0.sgi && ra.ldpc == ra0.ldpc && ra.stbc == ra0.stbc &&
              ra.ss_num == ra0.ss_num && ra.init_lv == ra0.init_lv && ra.mode == (RTW_RA_MODE_OFDM | RTW_RA_MODE_HT) &&
              ra.bw == 0 && ra.mask == (0xFF0FF000ull | 0x10ull), "ra HT20 changed");
    /* as before at 40 (HT) and 80 (VHT) */
    for (bw = RTW_BW_40; bw <= RTW_BW_80; bw++) {
        ra = ra_old = ra0;
        rtw_ra_mode(&ra, b, m, (u8)bw, bw == RTW_BW_80);
        rtw_ra_wide(&ra_old, b, m, (u8)bw);
        CHECK(ra.mode == ra_old.mode && ra.bw == ra_old.bw && ra.mask == ra_old.mask && ra.sgi == ra_old.sgi &&
                  ra.ldpc == ra_old.ldpc && ra.stbc == ra_old.stbc && ra.ss_num == ra_old.ss_num && ra.bw == bw,
              "ra at width %u differs from before", bw);
    }
    /* VHT at 20 MHz: MCS 0..8 a stream (get_mcs_ra_mask(map, 8, 1)), HT's short GI at 20 MHz */
    ra = ra0;
    rtw_ra_mode(&ra, b, m, RTW_BW_20, 1);
    CHECK(ra.mode == (RTW_RA_MODE_OFDM | RTW_RA_MODE_VHT) && ra.bw == 0 && ra.ss_num == 1 && ra.sgi && ra.ldpc && ra.stbc &&
              ra.mask == (0x1FF1FF000ull | 0x10ull), "ra VHT20: mode %u mask %llx", ra.mode, (unsigned long long)ra.mask);
    /* VHT at 40 MHz: MCS 0..9, HT's short GI at 40 MHz */
    ra = ra0;
    rtw_ra_mode(&ra, b, m, RTW_BW_40, 1);
    CHECK(ra.mode == (RTW_RA_MODE_OFDM | RTW_RA_MODE_VHT) && ra.bw == 1 && ra.ss_num == 1 && ra.sgi &&
              ra.mask == (0x3FF3FF000ull | 0x10ull), "ra VHT40: mode %u mask %llx", ra.mode, (unsigned long long)ra.mask);
    CHECK(rtw_h2c_ra(p, &ra) == 16 &&
              rtw_get_le32(p) == ((0x0Au << 1) | (1u << 6) | (1u << 18) | BIT(20) | BIT(21) | BIT(22) | BIT(23) | (1u << 24)) &&
              rtw_get_le32(p + 4) == 0xFF3FF010u && rtw_get_le32(p + 8) == 3 && rtw_get_le32(p + 12) == 0,
          "ra h2c VHT40 %08x %08x %08x", rtw_get_le32(p), rtw_get_le32(p + 4), rtw_get_le32(p + 8));
    /* VHT at 80 MHz, every byte of the command */
    ra = ra0;
    rtw_ra_mode(&ra, b, m, RTW_BW_80, 1);
    CHECK(rtw_h2c_ra(p, &ra) == 16 &&
              rtw_get_le32(p) == ((0x0Au << 1) | (2u << 6) | (1u << 18) | BIT(20) | BIT(21) | BIT(22) | BIT(23) | (1u << 24)) &&
              rtw_get_le32(p + 4) == 0xFF3FF010u && rtw_get_le32(p + 8) == 3 && rtw_get_le32(p + 12) == 0,
          "ra h2c VHT80 %08x %08x %08x", rtw_get_le32(p), rtw_get_le32(p + 4), rtw_get_le32(p + 8));
    /* an AP that receives one VHT stream up to MCS 7: one stream, 8 rates (7 at 20 MHz, as rtw89 has it) */
    memcpy(b_ht, b, sizeof(b));
    e = rtw_ie_find(b_ht, m, 12, 191);
    b_ht[(u32)(e - b_ht) + 6] = 0xFC;
    rtw_ra_from_body(b_ht, m, 1, -52, &ra);
    rtw_ra_mode(&ra, b_ht, m, RTW_BW_80, 1);
    CHECK(ra.ss_num == 0 && ra.mask == (0xFF000ull | 0x10ull), "ra VHT80 one stream: mask %llx", (unsigned long long)ra.mask);
    rtw_ra_from_body(b_ht, m, 1, -52, &ra);
    rtw_ra_mode(&ra, b_ht, m, RTW_BW_20, 1);
    CHECK(ra.ss_num == 0 && ra.mask == (0x7F000ull | 0x10ull), "ra VHT20 one stream: mask %llx", (unsigned long long)ra.mask);

    /* a data frame under rate adaptation: no rate and no width in the descriptor (the firmware's, from
     * the command above), LDPC and STBC as the caller sets them, retries down to 6 Mbit/s on 5 GHz */
    rtw_tx_desc_data(&t, 1500, 0, 0, RTW89_BAND_5G, 0, 0x123);
    t.ldpc = 1;
    t.stbc = 1;
    CHECK(rtw_txwd_fill(&t, wd) == 48 && rtw_get_le32(wd + 24) == (BIT(11) | BIT(12)) &&
              ((rtw_get_le32(wd + 28) >> 16) & 0x1FF) == RTW89_HW_RATE_OFDM6,
          "data descriptor: info0 %08x info1 %08x", rtw_get_le32(wd + 24), rtw_get_le32(wd + 28));
}

/*
 * rtw89's own calibrations (rtw89rfk.c: Linux rtw8852b_rfk.c compiled as
 * it is) on the simulated chip. The calibrations written again for this
 * driver (rtwrfk.c, rtwiqk.c) are held against them: from the same chip
 * state both must make the same register writes in the same order.
 */
typedef struct wr_log { u32 n, over; u32 at[1 << 16][2]; } wr_log;
static wr_log *rec;

/*
 * Left out of the comparison: the address of an RF read (rtw89's IQK reads
 * the channel register twice more) and the two registers rtw89's IQK notes
 * its version and channel in for a debugger, which ours does not write.
 */
static void
rec_put(u32 o, u32 v)
{
    if (rec == NULL || o == RTW_PHY_CR_BASE + 0x0378 || o == RTW_PHY_CR_BASE + 0x9fe0 || o == RTW_PHY_CR_BASE + 0x9fe8) {
        return;
    }
    if (rec->n < sizeof(rec->at) / sizeof(rec->at[0])) {
        rec->at[rec->n][0] = o;
        rec->at[rec->n][1] = v;
        rec->n++;
    } else {
        rec->over++;
    }
}

static void r_wr32(void *c, u32 o, u32 v) { rec_put(o, v); s_wr32(c, o, v); }
static void r_wr16(void *c, u32 o, u16 v) { rec_put(o | 0x40000000u, v); s_wr16(c, o, v); }
static void r_wr8(void *c, u32 o, u8 v) { rec_put(o | 0x80000000u, v); s_wr8(c, o, v); }

static const rtw_hal_ops rec_ops = {
    s_rd32, s_rd16, s_rd8, r_wr32, r_wr16, r_wr8, s_cfg_rd8, s_cfg_wr8, s_delay, s_time, 0, s_log,
};

typedef void (*rfk_fn)(rtw_dev *d);
static void own_rck(rtw_dev *d) { rtw_rfk_rck(d); }
static void own_dack(rtw_dev *d) { rtw_rfk_dack(d); }
static void own_rx_dck(rtw_dev *d) { rtw_rfk_rx_dck(d); }
static void own_iqk(rtw_dev *d) { (void)rtw_rfk_iqk(d); }
static void l_rck(rtw_dev *d) { rtw_rfk89_run(d, RTW89B_RCK); }
static void l_dack(rtw_dev *d) { rtw_rfk89_run(d, RTW89B_DACK); }
static void l_rx_dck(rtw_dev *d) { rtw_rfk89_run(d, RTW89B_RX_DCK); }
static void l_iqk(rtw_dev *d) { rtw_rfk89_run(d, RTW89B_IQK); }
static void l_tssi(rtw_dev *d) { rtw_rfk89_run(d, RTW89B_TSSI); }
static void l_dpk(rtw_dev *d) { rtw_rfk89_run(d, RTW89B_DPK); }
static void l_all(rtw_dev *d) { rtw_rfk89_run(d, RTW89B_RX_DCK | RTW89B_IQK | RTW89B_TSSI | RTW89B_DPK); }

/* Fn from the saved chip state; the writes into Log, the simulated time it took in ms */
static u32
rfk_from(fixture *f, const sim *chip, const rtw_dev *dev, rfk_fn fn, wr_log *log)
{
    u64 t0;

    memcpy(f->s, chip, sizeof(sim));
    memcpy(&f->d, dev, sizeof(rtw_dev));
    f->d.ops = &rec_ops;
    log->n = log->over = 0;
    rec = log;
    t0 = f->s->now;
    fn(&f->d);
    rec = NULL;
    f->d.ops = &sim_ops;
    return (u32)((f->s->now - t0) / 1000);
}

static void
test_rfk89(const u8 *file, u32 file_len, const u8 *img, u32 len)
{
    static const rtw_w3_cfg cfg = { 1, 1, 1 };
    static const struct { const char *name; rfk_fn own, linux; } pair[] = {
        { "RCK", own_rck, l_rck }, { "DACK", own_dack, l_dack }, { "RX DCK", own_rx_dck, l_rx_dck },
        { "IQK", own_iqk, l_iqk },
    };
    static const struct { u8 ch, bw; } chans[] = { { 48, RTW_BW_80 }, { 36, RTW_BW_40 }, { 149, RTW_BW_20 }, { 6, RTW_BW_20 } };
    wr_log *a = malloc(sizeof(wr_log)), *b = malloc(sizeof(wr_log));
    sim *chip = malloc(sizeof(sim)), *chip0 = malloc(sizeof(sim));
    rtw_dev *dev = malloc(sizeof(rtw_dev)), *dev0 = malloc(sizeof(rtw_dev));
    rtw89b_cfg ec;
    fixture f;
    u32 i, k, c, ms, engine;

    fixture_init(&f, img, len);
    CHECK(rtw_core_chip_setup(&f.d) == RTW_OK && rtw_core_start(&f.d) == RTW_OK, "W1 for the calibrations failed");
    f.d.fw_file = file;
    f.d.fw_file_len = file_len;
    CHECK(rtw_phy_init(&f.d, &cfg) == RTW_OK, "phy init for the calibrations");
    CHECK(rtw89b_size() <= sizeof(f.d.phy.rfk89) && rtw89b_size() > 1000, "rtw89 state %u bytes of %u", rtw89b_size(),
          (u32)sizeof(f.d.phy.rfk89));

    /* the efuse: TSSI offsets of both paths, the thermal values, the trim counted downwards */
    for (i = 0; i < 32; i++) {
        f.d.efuse_log[0x210 + i] = (u8)(0x10 + i);
        f.d.efuse_log[0x23A + i] = (u8)(0x90 + i);
    }
    f.d.efuse_log[0x2D0] = 0x21;
    f.d.efuse_log[0x2D1] = 0x22;
    for (i = 0; i < 8; i++) {
        f.d.efuse_phy[0x5D6 - i] = (u8)(0xF0 + i);
        f.d.efuse_phy[0x5AB - i] = 0xFF;
    }
    rtw_rfk89_cfg(&f.d, &ec);
    CHECK(ec.cv == f.d.cv && ec.thermal[0] == 0x21 && ec.thermal[1] == 0x22 && ec.tssi_cck[0][0] == 0x10 &&
              ec.tssi_cck[0][5] == 0x15 && ec.tssi_mcs[0][0] == 0x16 && ec.tssi_mcs[0][4] == 0x1A &&
              ec.tssi_mcs[0][5] == 0x10 + 18 && ec.tssi_mcs[0][18] == 0x10 + 31 && ec.tssi_cck[1][0] == (signed char)0x90 &&
              ec.tssi_mcs[1][18] == (signed char)(0x90 + 31) && ec.tssi_trim[0][0] == (signed char)0xF0 &&
              ec.tssi_trim[0][7] == (signed char)0xF7 && ec.tssi_trim[1][0] == (signed char)0xFF,
          "efuse TSSI: %x %x, %x %x %x %x, %x", ec.thermal[0], ec.thermal[1], ec.tssi_cck[0][0], ec.tssi_mcs[0][0],
          ec.tssi_mcs[0][5], ec.tssi_mcs[0][18], ec.tssi_trim[0][7]);
    for (i = 0; i < 8; i++) {
        f.d.efuse_phy[0x5D6 - i] = 0xFF;
    }
    rtw_rfk89_cfg(&f.d, &ec);
    CHECK(ec.tssi_trim[0][0] == 0 && ec.tssi_trim[1][7] == 0, "no trim programmed: zero");

    /* rtw8852b_dpk_init writes the back-off once */
    rec = a;
    a->n = a->over = 0;
    f.d.ops = &rec_ops;
    rtw_rfk89_setup(&f.d);
    rtw_rfk89_setup(&f.d);
    f.d.ops = &sim_ops;
    rec = NULL;
    CHECK(a->n == 2 && f.d.phy.rfk89_ready == 1, "setup: %u writes", a->n);
    memcpy(chip0, f.s, sizeof(sim));
    memcpy(dev0, &f.d, sizeof(rtw_dev));

    for (c = 0; c < sizeof(chans) / sizeof(chans[0]); c++) {
        for (engine = 0; engine < 3; engine++) {
            /* a chip no rtw89 calibration has touched, on this channel */
            memcpy(f.s, chip0, sizeof(sim));
            memcpy(&f.d, dev0, sizeof(rtw_dev));
            CHECK(rtw_set_channel_bw(&f.d, chans[c].ch, chans[c].bw, &cfg) == RTW_OK, "channel %u", chans[c].ch);
            for (k = 0; k < 2; k++) {
                f.s->rf[k][0x58] = (0x10u << 15) | (0x10u << 10);
                f.s->rf[k][0x0a] = (0x20u << 14) | (0x20u << 4);
                f.s->rf[k][0x42] = (0x30u + k) << 1;
            }
            f.s->iqk = (int)engine;     /* silent, works, reports failure */
            memcpy(chip, f.s, sizeof(sim));
            memcpy(dev, &f.d, sizeof(rtw_dev));
            for (i = 0; i < sizeof(pair) / sizeof(pair[0]); i++) {
                u32 ms_own = rfk_from(&f, chip, dev, pair[i].own, a);

                ms = rfk_from(&f, chip, dev, pair[i].linux, b);
                for (k = 0; k < a->n && k < b->n && a->at[k][0] == b->at[k][0] && a->at[k][1] == b->at[k][1]; k++) {
                }
                CHECK(a->n == b->n && k == a->n && a->over == 0 && a->n != 0,
                      "%s, channel %u, engine %u: ours %u writes, rtw89 %u, the same up to %u: ours %08x=%08x, rtw89 %08x=%08x",
                      pair[i].name, chans[c].ch, engine, a->n, b->n, k, k < a->n ? a->at[k][0] : 0, k < a->n ? a->at[k][1] : 0,
                      k < b->n ? b->at[k][0] : 0, k < b->n ? b->at[k][1] : 0);
                if (c == 0 && engine == 1) {
                    printf("  %s: %u register writes, %u ms (ours %u ms)\n", pair[i].name, b->n, ms, ms_own);
                    if (getenv("CORETEST_RFK") != NULL) {
                        for (k = 0; k < a->n || k < b->n; k++) {
                            printf("    %s %4u  ours %08x=%08x  rtw89 %08x=%08x\n", pair[i].name, k, k < a->n ? a->at[k][0] : 0,
                                   k < a->n ? a->at[k][1] : 0, k < b->n ? b->at[k][0] : 0, k < b->n ? b->at[k][1] : 0);
                        }
                    }
                }
                if (i == 3) {
                    CHECK(f.d.phy.rfk89_res.iqk_fail == (engine == 1 ? 0u : 0x66u), "rtw89 IQK, engine %u: failed %02x",
                          engine, f.d.phy.rfk89_res.iqk_fail);
                }
            }
            /* TSSI and DPK have no second version to hold against: they end, and leave what they say */
            ms = rfk_from(&f, chip, dev, l_tssi, a);
            CHECK(a->n > 100 && a->over == 0 && ms < 2000 && f.d.phy.rfk89_res.tssi_mode[0] == 1 &&
                      f.d.phy.rfk89_res.tssi_mode[1] == 1 && f.d.phy.rfk89_sch_tx == 2 && f.d.phy.rfk89_coex == 2,
                  "TSSI, channel %u: %u writes, %u ms, mode %u %u, scheduler stops %u", chans[c].ch, a->n, ms,
                  f.d.phy.rfk89_res.tssi_mode[0], f.d.phy.rfk89_res.tssi_mode[1], f.d.phy.rfk89_sch_tx);
            if (c == 0 && engine == 1) {
                printf("  TSSI: %u register writes, %u ms\n", a->n, ms);
            }
            ms = rfk_from(&f, chip, dev, l_dpk, a);
            CHECK(a->n > 100 && a->over == 0 && ms < 5000, "DPK, channel %u, engine %u: %u writes, %u ms", chans[c].ch,
                  engine, a->n, ms);
            if (c == 0) {
                printf("  DPK, engine %u: %u register writes, %u ms, failed %x, txagc %x %x\n", engine, a->n, ms,
                       f.d.phy.rfk89_res.dpk_fail, f.d.phy.rfk89_res.dpk_txagc[0], f.d.phy.rfk89_res.dpk_txagc[1]);
            }
            /* all four of a channel change, then two rounds of tracking */
            ms = rfk_from(&f, chip, dev, l_all, a);
            CHECK(a->over == 0 && ms < 8000 && f.d.phy.rfk89_runs == 1 && f.d.phy.rfk89_coex != 0, "all, channel %u: %u ms",
                  chans[c].ch, ms);
            /* in TSSI mode the thermal value is the baseband's */
            mwr32(f.s, RTW_PHY_CR_BASE + 0x1c10, 0x30u << 24);
            mwr32(f.s, RTW_PHY_CR_BASE + 0x3c10, 0x32u << 24);
            rtw_rfk89_track(&f.d);
            rtw_rfk89_track(&f.d);
            CHECK(f.d.phy.rfk89_tracks == 2 && f.d.phy.rfk89_thermal[0] == 0x30 && f.d.phy.rfk89_thermal[1] == 0x32, "tracking ran %u times, thermal %u %u",
                  f.d.phy.rfk89_tracks, f.d.phy.rfk89_thermal[0], f.d.phy.rfk89_thermal[1]);
            if (c == 0 && engine == 1) {
                printf("  all four %u ms; tracking: thermal %u %u\n", ms, f.d.phy.rfk89_thermal[0], f.d.phy.rfk89_thermal[1]);
            }
            /* with TSSI running our RX DCK holds its tracking as rtw89's does (a scan's band change runs ours) */
            memcpy(chip, f.s, sizeof(sim));
            memcpy(dev, &f.d, sizeof(rtw_dev));
            (void)rfk_from(&f, chip, dev, own_rx_dck, a);
            (void)rfk_from(&f, chip, dev, l_rx_dck, b);
            for (k = 0; k < a->n && k < b->n && a->at[k][0] == b->at[k][0] && a->at[k][1] == b->at[k][1]; k++) {
            }
            CHECK(a->n == b->n && k == a->n && a->n == 34, "RX DCK in TSSI mode: ours %u writes, rtw89 %u, the same up to %u",
                  a->n, b->n, k);
            memcpy(f.s, chip, sizeof(sim));
            memcpy(&f.d, dev, sizeof(rtw_dev));
            /* a scan on the other band with TSSI running: its tables for that band, once */
            rec = a;
            a->n = a->over = 0;
            f.d.ops = &rec_ops;
            CHECK(rtw_set_channel_bw(&f.d, chans[c].ch == 6 ? 36 : 6, RTW_BW_20, &cfg) == RTW_OK, "the other band");
            k = a->n;
            rtw_rfk89_band(&f.d);
            i = a->n;
            rtw_rfk89_scan_end(&f.d);
            f.d.ops = &sim_ops;
            rec = NULL;
            CHECK(i > k + 50 && a->n >= i + 6 && f.d.phy.rfk89_bands == 1 && a->over == 0,
                  "band change and scan end with TSSI: %u and %u writes", i - k, a->n - i);
        }
    }
    /* nothing calibrated: tracking does nothing, and no bit does nothing */
    memcpy(&f.d, dev0, sizeof(rtw_dev));
    rtw_rfk89_reset(&f.d);
    rtw_rfk89_track(&f.d);
    rtw_rfk89_run(&f.d, 0);
    rtw_rfk89_run(&f.d, RTW89B_DPK_TRK);
    rtw_rfk89_band(&f.d);
    rtw_rfk89_setup(&f.d);
    rec = a;
    a->n = 0;
    f.d.ops = &rec_ops;
    rtw_rfk89_band(&f.d);       /* no TSSI: no write */
    rtw_rfk89_scan_end(&f.d);
    f.d.ops = &sim_ops;
    rec = NULL;
    CHECK(f.d.phy.rfk89_tracks == 0 && f.d.phy.rfk89_bands == 0 && a->n == 0, "off is off");
    free(a);
    free(b);
    free(chip);
    free(dev);
    free(chip0);
    free(dev0);
    fixture_free(&f);
}

int
main(int argc, char **argv)
{
    FILE *fp;
    long n;
    u8 *buf;
    rtwfw_info info;
    const u8 *img;

    if (argc < 2) {
        fprintf(stderr, "usage: %s <rtw8852b_fw-2.bin>\n", argv[0]);
        return 2;
    }
    fp = fopen(argv[1], "rb");
    if (!fp || fseek(fp, 0, SEEK_END) || (n = ftell(fp)) <= 0 || fseek(fp, 0, SEEK_SET)) {
        perror(argv[1]);
        return 2;
    }
    buf = malloc((size_t)n);
    if (!buf || fread(buf, 1, (size_t)n, fp) != (size_t)n) {
        perror("read");
        return 2;
    }
    fclose(fp);
    if (rtwfw_parse(buf, (u32)n, CHIP_CBV, &info) != RTWFW_OK) {
        printf("FAIL: firmware file does not parse (%d)\n", info.err);
        return 1;
    }
    img = buf + info.image_offset;

    printf("framing\n");
    test_framing();
    printf("download plan\n");
    test_plan(img, info.image_size);
    printf("W1 on the simulated chip\n");
    test_w1(img, info.image_size);
    printf("failure paths\n");
    test_failures(img, info.image_size);
    printf("W2 RX parsing\n");
    test_rx_parsing();
    printf("W2 interrupts on the simulated chip\n");
    test_w2_irq(img, info.image_size);
    printf("W3 channel math\n");
    test_chan_math();
    printf("W3 table walk (synthetic)\n");
    test_phy_walk_synthetic();
    printf("W3 firmware table elements\n");
    test_phy_tables(buf, (u32)n);
    printf("W3 PPDU status and SSID\n");
    test_ppdu_ssid();
    printf("W3 radio and scan on the simulated chip\n");
    test_w3_sim(buf, (u32)n, img, info.image_size);
    printf("W4 scan store\n");
    test_scan_store();
    printf("linked: signal, beacon loss, key frames\n");
    test_link();
    printf("W4b TX descriptors, pool and frames\n");
    test_tx(img, info.image_size);
    printf("W4b station, frames and FIFO\n");
    test_sta(img, info.image_size);
    printf("W4c rate adaptation, block ack, duplicates\n");
    test_w4c();
    printf("data path: copies\n");
    test_copies();
    printf("data path: reordering, rates\n");
    test_reorder();
    printf("data path: block ack sessions\n");
    test_ro_session();
    test_pn_after_reorder();
    printf("width and mode: VHT at 20, 40 and 80 MHz\n");
    test_width_modes();
    printf("rtw89's calibrations against ours\n");
    test_rfk89(buf, (u32)n, img, info.image_size);

    free(buf);
    printf("%s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures ? 1 : 0;
}
