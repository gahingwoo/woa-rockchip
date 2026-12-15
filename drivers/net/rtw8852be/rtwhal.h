/*
 * rtwhal.h - the portable core of rtw8852be: device state, register access
 * through a small ops table, bounded polling, and the errors the core
 * returns. Plain C with no Windows types, so the same core builds into the
 * driver (KMDF, MSVC) and into the host tests (gcc), where a simulated
 * register file stands behind the ops.
 *
 * The core (rtwmac.c, rtwpci.c, rtwcore.c) is a port of Linux rtw89
 * (drivers/net/wireless/realtek/rtw89: mac.c, pci.c, fw.c, efuse.c,
 * rtw8852b.c), specialised for the RTL8852B on PCIe. rtw89 is
 * Copyright(c) 2019-2022 Realtek Corporation, GPL-2.0 OR BSD-3-Clause; it
 * is carried here under GPL-2.0.
 *
 * Rules the port keeps: every wait is a bounded poll (RTW_POLL, by elapsed
 * time and by iteration count, so a stuck clock cannot hang it), every
 * failure returns an error the caller acts on, and the caller powers the
 * MAC off after a failure.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#pragma once

#include <stdarg.h>

#include "rtwfw.h"

#if defined(_MSC_VER) && !defined(__cplusplus)
#define RTW_INLINE static __inline
#else
#define RTW_INLINE static inline
#endif

/* do { } while (RTW_ONCE): a constant condition MSVC's /W4 does not flag */
#define RTW_ONCE ((void)0, 0)

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;

#ifndef BIT
#define BIT(n)              (1u << (n))
#endif
#define GENMASK(h, l)       ((u32)(((0xFFFFFFFFu) >> (31 - (h))) & ~((1u << (l)) - 1u)))
#define MASKBYTE0           0x000000FFu
#define MASKBYTE1           0x0000FF00u
#define MASKBYTE2           0x00FF0000u
#define MASKBYTE3           0xFF000000u

/* errors (negative, errno-like so they read the same as rtw89's) */
#define RTW_OK              0
#define RTW_EPERM           (-1)
#define RTW_ENOENT          (-2)
#define RTW_EFAULT          (-14)
#define RTW_EBUSY           (-16)
#define RTW_EINVAL          (-22)
#define RTW_ENOSPC          (-28)
#define RTW_ENOTSUP         (-95)
#define RTW_ETIMEOUT        (-110)
#define RTW_ESTOP           (-200)  /* a registry stop point, not an error */

/* rtw89 reads these from dead or unpowered register windows */
#define RTW89_R32_EA        0xEAEAEAEAu
#define RTW89_R32_DEAD      0xDEADBEEFu

/* enum rtw89_core_chip_cut */
#define CHIP_CAV            0
#define CHIP_CBV            1
#define CHIP_CCV            2

/* enum rtw89_dma_ch / rtw89_tx_channel (the same numbers for AX PCIe) */
#define RTW89_TXCH_ACH0     0
#define RTW89_TXCH_ACH1     1
#define RTW89_TXCH_ACH2     2
#define RTW89_TXCH_ACH3     3
#define RTW89_TXCH_CH8      8
#define RTW89_TXCH_CH9      9
#define RTW89_TXCH_CH12     12
#define RTW89_TXCH_NUM      13
#define RTW89_DMA_B1HI      11
#define RTW89_DMA_H2C       12
#define RTW89_DMA_CH_NUM    13
#define RTW89_RXCH_RXQ      0
#define RTW89_RXCH_RPQ      1
#define RTW89_RXCH_NUM      2

/*
 * RTL8852BE uses ACH0..3, CH8, CH9 (band 0 management/high) and CH12
 * (firmware commands); rtw8852b_pci_info.tx_dma_ch_mask masks the rest.
 */
#define RTW_TXCH_USED_MASK  (BIT(0) | BIT(1) | BIT(2) | BIT(3) | BIT(8) | BIT(9) | BIT(12))

#define RTW_BD_SIZE         8       /* rtw89_pci_tx_bd_32, rtw89_pci_rx_bd_32 */
#define RTW_TXBD_NUM        256     /* RTW89_PCI_TXBD_NUM_MAX */
#define RTW_RXBD_NUM        256     /* RTW89_PCI_RXBD_NUM_MAX */
#define RTW_RX_BUF_SIZE     (11454 + 40 + 4)  /* RTW89_PCI_RX_BUF_SIZE */
#define RTW_TXWD_BODY_SIZE  24      /* struct rtw89_txwd_body: the H2C descriptor */
#define RTW_H2C_HDR_LEN     8       /* struct fwcmd_hdr */
#define RTW_FWDL_PART_SIZE  2020    /* FWDL_SECTION_PER_PKT_LEN for AX chips */
#define RTW_H2C_SLOT_SIZE   2112    /* TX WD body + H2C header + one FWDL part, 64-aligned */
#define RTW_H2C_SLOTS       64      /* divides RTW_TXBD_NUM */

#define RTW_EFUSE_PHY_SIZE  1216    /* physical_efuse_size */
#define RTW_EFUSE_LOG_SIZE  2048    /* logical_efuse_size */

typedef struct rtw_hal_ops {
    u32 (*rd32)(void *ctx, u32 off);
    u16 (*rd16)(void *ctx, u32 off);
    u8 (*rd8)(void *ctx, u32 off);
    void (*wr32)(void *ctx, u32 off, u32 val);
    void (*wr16)(void *ctx, u32 off, u16 val);
    void (*wr8)(void *ctx, u32 off, u8 val);
    /* PCI config space bytes; NULL or a non-zero return falls back to DBI */
    int (*cfg_rd8)(void *ctx, u32 off, u8 *val);
    int (*cfg_wr8)(void *ctx, u32 off, u8 val);
    /* wait; may sleep for 1000 us and more (the core runs at PASSIVE_LEVEL) */
    void (*delay_us)(void *ctx, u32 us);
    u64 (*time_us)(void *ctx);
    /* order CPU writes to DMA memory before a doorbell register write */
    void (*wmb)(void *ctx);
    void (*log)(void *ctx, const char *line);   /* one formatted message, optional */
} rtw_hal_ops;

/* A buffer descriptor ring in DMA-coherent (uncached) memory. */
typedef struct rtw_ring {
    u8 *va;
    u64 dma;
    u16 len;            /* number of BDs, 0 when not allocated */
    u16 wp;
    u16 rp;
    u32 reg_num, reg_idx, reg_bdram, reg_desa;
    /* RX rings: one buffer per BD, in DMA-coherent memory */
    u8 **rx_va;
    u64 *rx_dma;
    u16 rx_buf_size;
} rtw_ring;

/* rtw89_hfc_* for the one configuration RTL8852BE PCIe uses */
typedef struct rtw_hfc_ch_cfg { u16 min, max; u8 grp; } rtw_hfc_ch_cfg;
typedef struct rtw_hfc_pub_cfg { u16 grp0, grp1, pub_max, wp_thrd; } rtw_hfc_pub_cfg;
typedef struct rtw_hfc_prec_cfg {
    u16 ch011_prec, h2c_prec, wp_ch07_prec, wp_ch811_prec;
    u8 ch011_full_cond, h2c_full_cond, wp_ch07_full_cond, wp_ch811_full_cond;
} rtw_hfc_prec_cfg;

typedef struct rtw_hfc_param {
    int en, h2c_en;
    u8 mode;
    const rtw_hfc_ch_cfg *ch_cfg;     /* NULL in the DLFW quota */
    u16 ch_aval[RTW89_DMA_CH_NUM], ch_used[RTW89_DMA_CH_NUM];
    rtw_hfc_pub_cfg pub_cfg;
    rtw_hfc_prec_cfg prec_cfg;
    u16 g0_used, g1_used, g0_aval, g1_aval, pub_aval, wp_aval;
} rtw_hfc_param;

/* the DLE (WDE/PLE packet memory) quota mode, enum rtw89_qta_mode */
#define RTW89_QTA_SCC       0
#define RTW89_QTA_DLFW      2

typedef struct rtw_snapshot {
    u32 sys_pw_ctrl, ic_pwr_state, platform_enable, wcpu_fw_ctrl;
    u32 dmac_func_en, cmac_func_en, hci_func_en, hci_fc_ctrl;
    u32 pcie_init_cfg1, pcie_dma_stop1, pcie_dma_busy1;
    u32 ch12_idx, rxq_idx, rpq_idx;
    u32 pub_page_info1, pub_page_info2, wde_ini, ple_ini;
} rtw_snapshot;

/* interrupt and RX counters (W2), written by the DPC */
typedef struct rtw_irq_stats {
    u32 isr_ours, isr_not_ours, dpc;
    u32 rdu, halt_c2h, txdma_stuck, rxdma_stuck;
    u32 rxq_pkts, rpq_pkts;
    u32 last_isr0, last_isr10, last_hisr0;
} rtw_irq_stats;

typedef struct rtw_dev {
    const rtw_hal_ops *ops;
    void *ctx;

    u8 cv;                  /* R_AX_SYS_CFG1[15:12] */
    int powered;
    int fw_ready;

    /* firmware image to download: set by the caller (rtwfw_sections) */
    const u8 *fw_image;
    u32 fw_image_len;
    rtwfw_bin fw;
    u8 h2c_seq;

    /* efuse */
    int efuse_valid;        /* autoload succeeded */
    int secure_boot;        /* the chip asks for a signed MSS download */
    u8 efuse_sec[2];        /* physical 0x5EC, 0x5ED */
    u8 mac_addr[6];
    u8 rfe_type;
    u8 xtal_cap;
    u8 country[2];
    int power_k_valid;      /* phycap 0x5E9 == 0xAA */
    u8 *efuse_log;          /* RTW_EFUSE_LOG_SIZE bytes from the caller, or NULL */
    u8 *efuse_phy;          /* RTW_EFUSE_PHY_SIZE bytes from the caller, or NULL */

    /* DLE and HCI flow control state (rtw89_dle_info, rtw89_hfc_param) */
    u32 qta_mode;
    u16 ple_pg_size;
    u16 c0_rx_qta, c1_rx_qta;
    rtw_hfc_param hfc;
    u32 rx_fltr;

    /* PCI rings: the caller allocates them, the core programs and runs them */
    rtw_ring tx[RTW89_TXCH_NUM];
    rtw_ring rx[RTW89_RXCH_NUM];
    u8 *h2c_va;             /* RTW_H2C_SLOTS x RTW_H2C_SLOT_SIZE */
    u64 h2c_dma;

    /* diagnostics the caller records */
    const char *step;       /* the step running or that failed */
    char last_err[128];
    u32 fwdl_status;        /* R_AX_WCPU_FW_CTRL[7:5] at the end of FWDL */
    u32 fwdl_tries;
    u32 h2c_sent;
    u32 fw_pc[4];
    rtw_snapshot fail_snap;  /* registers just before the power off after a failure */
    int fail_snap_valid;

    /* W2: interrupts (masked in the ISR, unmasked by the DPC) */
    u32 isr_pending[3];      /* HISR0, PCIE_HISR00, PCIE_HISR10 the ISR saw */
    rtw_irq_stats irq;
} rtw_dev;

/* ------------------------------------------------------------- helpers */

RTW_INLINE u32 rtw_ffs(u32 mask)
{
    u32 n = 0;

    if (mask == 0) {
        return 0;
    }
    while (!(mask & 1u)) {
        mask >>= 1;
        n++;
    }
    return n;
}

#define FIELD_GET32(mask, v)    (((u32)(v) & (u32)(mask)) >> rtw_ffs(mask))
#define FIELD_PREP32(mask, v)   (((u32)(v) << rtw_ffs(mask)) & (u32)(mask))

RTW_INLINE u32 rtw_replace32(u32 v, u32 field, u32 mask)
{
    return (v & ~mask) | FIELD_PREP32(mask, field);
}

RTW_INLINE u32 rtw_rd32(rtw_dev *d, u32 o) { return d->ops->rd32(d->ctx, o); }
RTW_INLINE u16 rtw_rd16(rtw_dev *d, u32 o) { return d->ops->rd16(d->ctx, o); }
RTW_INLINE u8 rtw_rd8(rtw_dev *d, u32 o) { return d->ops->rd8(d->ctx, o); }
RTW_INLINE void rtw_wr32(rtw_dev *d, u32 o, u32 v) { d->ops->wr32(d->ctx, o, v); }
RTW_INLINE void rtw_wr16(rtw_dev *d, u32 o, u16 v) { d->ops->wr16(d->ctx, o, v); }
RTW_INLINE void rtw_wr8(rtw_dev *d, u32 o, u8 v) { d->ops->wr8(d->ctx, o, v); }

RTW_INLINE void rtw_set32(rtw_dev *d, u32 o, u32 b) { rtw_wr32(d, o, rtw_rd32(d, o) | b); }
RTW_INLINE void rtw_clr32(rtw_dev *d, u32 o, u32 b) { rtw_wr32(d, o, rtw_rd32(d, o) & ~b); }
RTW_INLINE void rtw_set16(rtw_dev *d, u32 o, u16 b) { rtw_wr16(d, o, (u16)(rtw_rd16(d, o) | b)); }
RTW_INLINE void rtw_clr16(rtw_dev *d, u32 o, u16 b) { rtw_wr16(d, o, (u16)(rtw_rd16(d, o) & ~b)); }
RTW_INLINE void rtw_set8(rtw_dev *d, u32 o, u8 b) { rtw_wr8(d, o, (u8)(rtw_rd8(d, o) | b)); }
RTW_INLINE void rtw_clr8(rtw_dev *d, u32 o, u8 b) { rtw_wr8(d, o, (u8)(rtw_rd8(d, o) & ~b)); }

RTW_INLINE void rtw_mask32(rtw_dev *d, u32 o, u32 mask, u32 v)
{
    rtw_wr32(d, o, rtw_replace32(rtw_rd32(d, o), v, mask));
}

RTW_INLINE void rtw_mask16(rtw_dev *d, u32 o, u32 mask, u32 v)
{
    rtw_wr16(d, o, (u16)rtw_replace32(rtw_rd16(d, o), v, mask));
}

RTW_INLINE void rtw_mask8(rtw_dev *d, u32 o, u32 mask, u32 v)
{
    rtw_wr8(d, o, (u8)rtw_replace32(rtw_rd8(d, o), v, mask));
}

RTW_INLINE u32 rtw_rd32_mask(rtw_dev *d, u32 o, u32 mask)
{
    return FIELD_GET32(mask, rtw_rd32(d, o));
}

RTW_INLINE void rtw_delay(rtw_dev *d, u32 us) { d->ops->delay_us(d->ctx, us); }
RTW_INLINE u64 rtw_time(rtw_dev *d) { return d->ops->time_us(d->ctx); }

RTW_INLINE void rtw_wmb(rtw_dev *d)
{
    if (d->ops->wmb != 0) {
        d->ops->wmb(d->ctx);
    }
}

/*
 * One step of a bounded poll: busy-waits Interval for the first 2 ms, then
 * sleeps 1 ms at a time, so a long firmware wait does not spin a CPU.
 */
RTW_INLINE void rtw_poll_delay(rtw_dev *d, u32 interval, u32 spent)
{
    if (interval < 1000 && spent > 2000) {
        interval = 1000;
    }
    rtw_delay(d, interval ? interval : 1);
}

/*
 * read_poll_timeout(): evaluate Read into Var until Cond or Timeout_us has
 * passed; Ret is RTW_OK or RTW_ETIMEOUT. Also stops after an iteration
 * budget, in case the time source does not move.
 */
#define RTW_POLL(ret, d, var, read, cond, interval_us, timeout_us)                      \
    do {                                                                                \
        u64 _t0 = rtw_time(d);                                                          \
        u32 _n = 0, _spent = 0;                                                         \
        u32 _budget = (u32)((timeout_us) / ((interval_us) ? (interval_us) : 1u)) + 64u; \
        (ret) = RTW_ETIMEOUT;                                                           \
        for (;;) {                                                                      \
            (var) = (read);                                                             \
            if (cond) {                                                                 \
                (ret) = RTW_OK;                                                         \
                break;                                                                  \
            }                                                                           \
            _spent = (u32)(rtw_time(d) - _t0);                                          \
            if (_spent >= (u32)(timeout_us) || ++_n > _budget) {                        \
                (var) = (read);                                                         \
                if (cond) {                                                             \
                    (ret) = RTW_OK;                                                     \
                }                                                                       \
                break;                                                                  \
            }                                                                           \
            rtw_poll_delay(d, (u32)(interval_us), _spent);                              \
        }                                                                               \
    } while (RTW_ONCE)

/* rtwcore.c */
void rtw_err(rtw_dev *d, const char *fmt, ...);
void rtw_info(rtw_dev *d, const char *fmt, ...);

/*
 * rtwcore.c: the milestones, in rtw89's order. Each returns RTW_OK or an
 * error with d->step and d->last_err set, and leaves the MAC powered off
 * after a failure.
 *
 *   rtw_core_init        state, ring registers, default RX filter
 *   rtw_core_chip_setup  rtw89_chip_info_setup: power on, firmware
 *                        download, efuse, power off
 *   rtw_core_start       rtw89_core_start up to MAC init: power on,
 *                        firmware download, MAC init (W1)
 *   rtw_core_stop        stop DMA, power off
 */

/*
 * W2 (rtwpci.c): interrupts and the RX rings.
 *   rtw_pci_enable_intr / _disable_intr  HIMR (rtw89_pci_config_intr_mask)
 *   rtw_pci_isr       at DIRQL: 1 when one of our sources is pending; then
 *                     every source is masked until rtw_pci_service ends
 *   rtw_pci_service   at DISPATCH_LEVEL: clear what was seen, hand each RPQ
 *                     and RXQ buffer to Fn, give the BDs back, unmask
 * Nothing here waits.
 */
typedef void (*rtw_rx_fn)(void *ctx, u32 ch, const u8 *buf, u32 size);
void rtw_pci_enable_intr(rtw_dev *d);
void rtw_pci_disable_intr(rtw_dev *d);
int rtw_pci_isr(rtw_dev *d);
u32 rtw_pci_service(rtw_dev *d, rtw_rx_fn fn, void *ctx, u32 budget);

/* rtwrx.c: RX buffers, C2H, beacons */
typedef struct rtw_rx_pkt {
    int ok, fs, ls, long_rxdesc, mac_info_valid, crc32_err, icv_err;
    u32 tag, pkt_size, drv_info_size, pkt_type, ppdu_type, ppdu_cnt, data_rate, bw, frame_type;
    u32 offset, len;
    const u8 *data;         /* the packet (802.11 frame, C2H, PPDU status...) */
} rtw_rx_pkt;

#define RTW89_CORE_RX_TYPE_WIFI         0
#define RTW89_CORE_RX_TYPE_PPDU_STAT    1
#define RTW89_CORE_RX_TYPE_C2H          10

typedef struct rtw_c2h {
    u8 cat, cls, func;
    u16 len;
    int is_done_ack, is_rec_ack;
    u8 h2c_cat, h2c_cls, h2c_func, h2c_return, h2c_seq;
} rtw_c2h;

#define RTW_BSS_MAX 32

typedef struct rtw_bss {
    u8 bssid[6];
    u8 channel;
    u8 ssid_len;
    char ssid[33];
    u16 interval, capab;
    u32 beacons;
    int rssi;               /* dBm; -128 while unknown */
} rtw_bss;

typedef struct rtw_bss_list {
    u32 count, seen, dropped;
    rtw_bss bss[RTW_BSS_MAX];
} rtw_bss_list;

int rtw_rx_parse(const u8 *buf, u32 buf_size, rtw_rx_pkt *p);
int rtw_c2h_parse(const u8 *data, u32 len, rtw_c2h *c);
int rtw_beacon_parse(const u8 *frame, u32 len, u8 ch, rtw_bss *b);
void rtw_bss_list_add(rtw_bss_list *l, const rtw_bss *b, int rssi);

/* rtwmac.c: a firmware command once the firmware runs (rtw89_h2c_tx) */
int rtw_fw_h2c(rtw_dev *d, u8 cat, u8 cls, u8 func, int rack, int dack, const u8 *payload, u32 len);
#define RTW_H2C_CAT_MAC             0x1
#define RTW_H2C_CL_MAC_FW_OFLD      0x9
#define RTW_H2C_FUNC_OFLD_CFG       0x14

void rtw_core_init(rtw_dev *d, const rtw_hal_ops *ops, void *ctx);
void rtw_core_snapshot(rtw_dev *d, rtw_snapshot *s);
int rtw_core_chip_setup(rtw_dev *d);
int rtw_core_start(rtw_dev *d);
void rtw_core_stop(rtw_dev *d);
