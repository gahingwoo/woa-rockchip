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
            s->h2c_cmds++;      /* a firmware command after the download */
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

static void s_wr32(void *c, u32 o, u32 v) { sim *s = c; if (!s->dead) { mwr32(s, o, v); sim_after_write(s, o & ~3u); } }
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

    free(buf);
    printf("%s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures ? 1 : 0;
}
