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
    default:
        break;
    }
    mwr32(s, reg, v);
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

    free(buf);
    printf("%s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures ? 1 : 0;
}
