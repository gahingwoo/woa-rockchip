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
typedef signed char s8;
typedef int s32;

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

#include "rtw89/rtw89_bridge.h"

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

/*
 * W3: BB/RF state (rtwphy.c, rtwrfk.c). The tables point into the
 * firmware file (fw_file), which the caller keeps for as long as the
 * core runs.
 */
#define RTW_RF_PATHS        2
#define RTW_GAIN_BANDS      4       /* RTW89_BB_GAIN_BAND_2G, 5G_L, 5G_M, 5G_H */
#define RTW_LNA_GAIN_NUM    7
#define RTW_TIA_GAIN_NUM    2
#define RTW_RXSC_NUM_40     9
#define RTW_RXSC_NUM_80     13
#define RTW_RF_H2C_MAX      1500    /* RTW89_H2C_RF_PAGE_NUM x RTW89_H2C_RF_PAGE_SIZE */

typedef struct rtw_phy_tbl {
    const u8 *regs;         /* n pairs of little-endian {addr, data} */
    u32 n;
} rtw_phy_tbl;

/* enum rtw89_band */
#define RTW89_BAND_2G       0
#define RTW89_BAND_5G       1

/* enum rtw89_subband, the 2 GHz and 5 GHz part */
#define RTW89_CH_2G         0
#define RTW89_CH_5G_BAND_1  1
#define RTW89_CH_5G_BAND_3  3
#define RTW89_CH_5G_BAND_4  4

/* a 20 MHz channel (rtw89_chan for RTW89_CHANNEL_WIDTH_20) */
/* enum rtw89_bandwidth */
#define RTW_BW_20           0
#define RTW_BW_40           1
#define RTW_BW_80           2

typedef struct rtw_chan {
    u8 channel;             /* the primary 20 MHz channel */
    u8 center;              /* the middle of the whole width (the same at 20 MHz) */
    u8 bw;                  /* RTW_BW_* */
    u8 pri_idx;             /* enum rtw89_sc_offset: 0 at 20 MHz; 1 upper, 2 lower, 3 upmost, 4 lowest */
    u8 band;                /* RTW89_BAND_* */
    u8 subband;             /* RTW89_CH_* */
    u8 gain_band;           /* RTW89_BB_GAIN_BAND_* */
    u16 freq;               /* MHz */
} rtw_chan;

typedef struct rtw_phy_state {
    rtw_phy_tbl bb, bb_gain, radio[RTW_RF_PATHS], nctl;
    int tables_ok;

    /* rtw89_phy_bb_gain_info, the 2/5 GHz bands */
    s8 lna_gain[RTW_GAIN_BANDS][RTW_RF_PATHS][RTW_LNA_GAIN_NUM];
    s8 tia_gain[RTW_GAIN_BANDS][RTW_RF_PATHS][RTW_TIA_GAIN_NUM];
    s8 rpl_ofst_20[RTW_GAIN_BANDS][RTW_RF_PATHS];
    s8 rpl_ofst_40[RTW_GAIN_BANDS][RTW_RF_PATHS][RTW_RXSC_NUM_40];
    s8 rpl_ofst_80[RTW_GAIN_BANDS][RTW_RF_PATHS][RTW_RXSC_NUM_80];
    u32 offset_base, rssi_base;     /* R_P0_RPL1 / R_P1_RPL1 bias after the BB table */

    /* what init did, for the registry */
    u32 bb_writes, bb_gain_entries, nctl_writes;
    u32 rf_writes[RTW_RF_PATHS], rf_h2c[RTW_RF_PATHS], rf_h2c_dropped;
    int nctl_ok;
    u32 rck[RTW_RF_PATHS];
    int dack_done;
    u32 dack_timeouts;      /* bit 0/1 ADDCK S0/S1, 2/3 MSBK, 4/5 DADCK */
    u32 addck[RTW_RF_PATHS][2];
    u32 rx_dck_runs;
    u32 lck_retries, lck_timeouts;
    u32 swsi_timeouts;
    u32 iqk_runs, iqk_timeouts;
    u32 iqk_fail;           /* the last run: LOK, TX, RX of path A in bits 0..2, of path B in 4..6 */

    /* rtw89's own calibrations (rtwrfk89.c, rtw89rfk.c): their state, and what they did */
    u64 rfk89[RTW89B_WORDS];
    int rfk89_ready;
    u32 rfk89_runs, rfk89_last, rfk89_tracks, rfk89_bands;
    u32 rfk89_coex, rfk89_sch_tx;   /* coexistence notices and TX scheduler stops asked for, not done */
    u8 rfk89_thermal[2];
    rtw89b_result rfk89_res;

    rtw_chan chan;          /* the channel the radio is on (channel 0: none yet) */
    u8 rf_h2c_buf[RTW_RF_H2C_MAX * 4];  /* little-endian (addr << 20) | data words */
    u32 rf_h2c_n;
} rtw_phy_state;

/*
 * W4b (rtwtx.c): the WD pages of one TX channel. Each slot is
 * RTW_TX_SLOT_SIZE bytes of DMA-coherent memory: the WD page (descriptor,
 * wp_info, addr_info) in its first RTW_TXWD_PAGE_SIZE bytes and a copy of
 * the frame after it. A slot is busy from submit until its release report.
 */
#define RTW_TXWD_PAGE_SIZE  128     /* RTW89_PCI_TXWD_PAGE_SIZE */
#define RTW_TX_SLOT_SIZE    2560
#define RTW_TX_POOL_MAX     256

typedef struct rtw_wd_pool {
    u8 *va;
    u64 dma;
    u16 slots, next;
    u32 busy, sent, released, failed, bad_release, full;
} rtw_wd_pool;

typedef struct rtw_dev {
    const rtw_hal_ops *ops;
    void *ctx;

    u8 cv;                  /* R_AX_SYS_CFG1[15:12] */
    int powered;
    int fw_ready;

    /* firmware image to download: set by the caller (rtwfw_sections) */
    const u8 *fw_image;
    u32 fw_image_len;
    /* the whole firmware file, for the BB/RF table elements (W3) */
    const u8 *fw_file;
    u32 fw_file_len;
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

    /* W3: BB, RF, calibration */
    rtw_phy_state phy;

    /* W4b: TX pages per channel (ACH0..3, CH8, CH9; none for CH12) */
    rtw_wd_pool wd[RTW89_TXCH_NUM];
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
    int ok, fs, ls, long_rxdesc, mac_info_valid, crc32_err, icv_err, hw_dec, a1_match;
    u32 tag, pkt_size, drv_info_size, pkt_type, ppdu_type, ppdu_cnt, data_rate, gi_ltf, bw, frame_type;
    u32 offset, len;
    u32 write_size;         /* what the chip wrote into the buffer, rxbd_info included */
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

/* rtwdata.c: DMA memory is uncached, so it is read once, in 8-byte loads */
#define RTW_RX_PEEK         128u            /* a multiple of 8: descriptors and the frame's headers */
#define RTW_RX_WRITE_SIZE   GENMASK(13, 0)  /* rtw89_pci_rxbd_info: bytes the chip wrote */
void rtw_copy(u8 *dst, const u8 *src, u32 len);
void rtw_copy_in(u8 *dst, const u8 *src, u32 len);
void rtw_copy_out(u8 *dst, const u8 *src, u32 len);
u32 rtw_rx_fetch(u8 *dst, const u8 *buf, u32 size, const u8 *mac);
int rtw_c2h_parse(const u8 *data, u32 len, rtw_c2h *c);
int rtw_beacon_parse(const u8 *frame, u32 len, u8 ch, rtw_bss *b);
/* returns the entry's index, or -1 when the list is full */
int rtw_bss_list_add(rtw_bss_list *l, const rtw_bss *b, int rssi);
void rtw_bss_set_rssi(rtw_bss_list *l, int idx, int rssi);
void rtw_bss_sort(rtw_bss_list *l);     /* strongest first, unknown RSSI last */
/*
 * What the DPC does with each RXQ buffer (W2, W3): C2H done ACKs, beacons
 * and probe responses into the BSS list, and the RSSI from the PPDU
 * status packet that follows a frame with the same PPDU counter (as
 * rtw89_core_rx_pending_skb matches them).
 */
#define RTW_RX_CHANNELS_MAX 64

/*
 * W4: the beacon and probe response bodies a scan heard, for Windows' BSS
 * list (WDI wants the frame body, from the Timestamp on, without the FCS).
 * One entry per BSSID with its latest body; the DPC fills it while a scan
 * runs (rtw_rx_stats.scan set), the worker reads it once the DPC no
 * longer points at it.
 */
#define RTW_SCAN_MAX        64
#define RTW_SCAN_BODY       0xC000
#define RTW_SCAN_BODY_MAX   2304    /* the largest frame body 802.11 allows */
#define RTW_80211_HDR       24
#define RTW_FCS_LEN         4

typedef struct rtw_scan_entry {
    u8 bssid[6];
    u8 channel;
    u8 probe_resp;          /* the body is a probe response (else a beacon) */
    int rssi;               /* dBm; -128 while unknown */
    u32 off, len;           /* the body, in rtw_scan_store.body */
    u32 heard;
} rtw_scan_entry;

typedef struct rtw_scan_store {
    u32 count, body_used, dropped, too_long;
    rtw_scan_entry e[RTW_SCAN_MAX];
    u8 body[RTW_SCAN_BODY];
} rtw_scan_store;

void rtw_scan_store_reset(rtw_scan_store *s);
/*
 * A received beacon or probe response (the whole 802.11 frame with its
 * FCS, as the RX descriptor gives it). Channel: from the frame's IEs (the
 * parsed BSS). Returns the entry's index, or -1 when it did not fit.
 */
int rtw_scan_store_add(rtw_scan_store *s, const rtw_bss *b, const u8 *frame, u32 len);
void rtw_scan_store_set_rssi(rtw_scan_store *s, int idx, int rssi);

typedef struct rtw_rx_stats {
    u32 c2h, c2h_done_ack, wifi, ppdu, other, bad;
    u32 beacons, crc, ppdu_rssi, ppdu_bad, ppdu_unmatched;
    rtw_c2h last_c2h;
    u32 ra_rpts;            /* firmware RA reports (C2H cat 2 class 1 func 0) */
    u8 ra_rpt[16];          /* the last one, header included (rtw_parse_ra_rpt) */
    u8 channel;             /* the channel the radio is on, for beacons without a DS IE */
    u32 chan_idx;           /* scan index for chan_rx (>= RTW_RX_CHANNELS_MAX: none) */
    u32 chan_rx[RTW_RX_CHANNELS_MAX];
    int ppdu_bss[8];        /* BSS index + 1 of the last beacon per PPDU counter */
    int ppdu_scan[8];       /* scan store index + 1, the same way */
    rtw_bss_list bss;
    rtw_scan_store *scan;   /* W4: bodies for Windows while a scan runs, else NULL */
    /* W4b: every good 802.11 frame (beacons too), after the above; NULL: none */
    void (*frame_fn)(void *ctx, const rtw_rx_pkt *p);
    void *frame_ctx;
    /* the signal of the AP we are linked to, from the PPDU status after its frames */
    u8 link_on;
    u8 link_bssid[6];
    u8 ppdu_link[8];        /* the last frame with this PPDU counter was the AP's */
    u32 link_rssis;         /* reports taken since rtw_rx_link */
    int link_rssi16;        /* running average, 1/16 dBm */
} rtw_rx_stats;

/* follow this AP's signal; NULL: stop */
void rtw_rx_link(rtw_rx_stats *s, const u8 *bssid);

void rtw_rx_handle(rtw_rx_stats *s, const u8 *buf, u32 size);

/* the SSID (UTF-8 as sent) as NUL-terminated UTF-16; malformed bytes and controls become '?' */
u32 rtw_ssid_utf16(const rtw_bss *b, u16 *out, u32 chars);
/*
 * A PPDU status packet (RTW89_CORE_RX_TYPE_PPDU_STAT, the data after the RX
 * descriptor): the MAC info, then the PHY status header with the average
 * RSSI (rtw89_core_rx_process_mac_ppdu / _phy_ppdu). RTW_OK and *Rssi in
 * dBm, or an error when the report is not valid.
 */
int rtw_ppdu_rssi(const u8 *data, u32 len, int mac_info_valid, int *rssi_dbm);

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

/*
 * W3 (rtwphy.c, rtwrfk.c): BB/RF init from the firmware elements, coex in
 * Wi-Fi-only mode, the RF calibrations RX needs, channel setting and the
 * scan RX filter. Ported from rtw89 phy.c, rtw8852b.c, rtw8852b_common.c,
 * rtw8852b_rfk.c, mac.c. 20 MHz channels only (what a scan uses).
 */
typedef struct rtw_w3_cfg {
    int rf_h2c;     /* send the RF tables to the firmware (rtw89_phy_config_rf_reg_fw) */
    int dack;       /* DACK (with ADDCK, the ADC DC calibration) at init */
    int rx_dck;     /* 0 never, 1 at init and on a band change, 2 on every channel */
} rtw_w3_cfg;

/* the passive scan list: 2.4 GHz 1..13, 5 GHz 36..64, 100..144, 149..165 */
extern const u8 rtw_scan_channels[];
extern const u32 rtw_scan_channel_count;

int rtw_chan_make(u8 channel, rtw_chan *c);
u8 rtw_encode_chan_idx(u8 central_ch, u8 band);
u8 rtw_sco_mapping(u8 central_ch);

/*
 * The firmware element tables (BB_REG 2, BB_GAIN 3, RADIO_A 4, RADIO_B 5,
 * RF_NCTL 8) in d->fw_file.
 */
int rtw_phy_find_tables(rtw_dev *d);

/*
 * rtw89_phy_sel_headline + rtw89_phy_init_reg: the headline that matches
 * (Rfe, Cv), then every entry the if/elif/else/end branches select is
 * handed to Fn (flow-control and bypass entries included, as rtw89's
 * config functions see them). RTW_OK, RTW_EINVAL (no headline for this
 * board), or RTW_EFAULT (an else branch with no matching case: rtw89
 * stops loading there).
 */
typedef void (*rtw_phy_reg_fn)(rtw_dev *d, u32 addr, u32 data, void *ctx);
int rtw_phy_walk(rtw_dev *d, const rtw_phy_tbl *t, u8 rfe, u8 cv, rtw_phy_reg_fn fn, void *ctx);

u32 rtw_read_rf(rtw_dev *d, u32 path, u32 addr, u32 mask);
void rtw_write_rf(rtw_dev *d, u32 path, u32 addr, u32 mask, u32 data);

int rtw_phy_init(rtw_dev *d, const rtw_w3_cfg *cfg);
int rtw_set_channel(rtw_dev *d, u8 channel, const rtw_w3_cfg *cfg);
/* a 5 GHz channel at 40 or 80 MHz with Channel as its primary; RTW_EINVAL where there is none */
int rtw_chan_make_bw(u8 channel, u8 bw, rtw_chan *c);
int rtw_set_channel_bw(rtw_dev *d, u8 channel, u8 bw, const rtw_w3_cfg *cfg);
void rtw_mac_cfg_ppdu_status(rtw_dev *d, int enable);
/* Scan: accept beacons and probe responses from every BSS (On), or restore */
void rtw_scan_rx_filter(rtw_dev *d, int on, u32 override_fltr);

/* rtwrfk.c */
void rtw_rfk_rck(rtw_dev *d);
void rtw_rfk_dack(rtw_dev *d);
void rtw_rfk_rx_dck(rtw_dev *d);
/* rtwrfk89.c: rtw89's calibrations as Linux has them; What is RTW89B_* bits */
void rtw_rfk89_cfg(const rtw_dev *d, rtw89b_cfg *cfg);
void rtw_rfk89_setup(rtw_dev *d);
void rtw_rfk89_reset(rtw_dev *d);
void rtw_rfk89_run(rtw_dev *d, u32 what);
void rtw_rfk89_band(rtw_dev *d);
void rtw_rfk89_scan_end(rtw_dev *d);
void rtw_rfk89_track(rtw_dev *d);
u32 rtw_rfk_iqk(rtw_dev *d);    /* rtwiqk.c: TX and RX IQ calibration; 0, or what failed (iqk_fail) */

/*
 * W4b (rtwtx.c): TX descriptors, WD pages, submitting and releasing
 * frames, 802.11 management frames. Not used by the driver yet.
 */
#define RTW_TXWD_INFO_SIZE      24      /* struct rtw89_txwd_info */
#define RTW_TXWP_INFO_SIZE      8       /* struct rtw89_pci_tx_wp_info */
#define RTW_TXADDR_INFO_SIZE    8       /* struct rtw89_pci_tx_addr_info_32 */

/* enum rtw89_tx_qsel (the band 0 part) */
#define RTW89_TX_QSEL_BE_0      0x00
#define RTW89_TX_QSEL_BK_0      0x01
#define RTW89_TX_QSEL_VI_0      0x02
#define RTW89_TX_QSEL_VO_0      0x03
#define RTW89_TX_QSEL_BE_1      0x04
#define RTW89_TX_QSEL_BK_1      0x05
#define RTW89_TX_QSEL_VI_1      0x06
#define RTW89_TX_QSEL_VO_1      0x07
#define RTW89_TX_QSEL_BE_2      0x08
#define RTW89_TX_QSEL_BK_2      0x09
#define RTW89_TX_QSEL_VI_2      0x0a
#define RTW89_TX_QSEL_VO_2      0x0b
#define RTW89_TX_QSEL_BE_3      0x0c
#define RTW89_TX_QSEL_BK_3      0x0d
#define RTW89_TX_QSEL_VI_3      0x0e
#define RTW89_TX_QSEL_VO_3      0x0f
#define RTW89_TX_QSEL_B0_HI     0x11
#define RTW89_TX_QSEL_B0_MGMT   0x12

#define RTW89_HW_RATE_CCK1      0x0
#define RTW89_HW_RATE_OFDM6     0x4

/* release report status (RTW89_TX_DONE ...) */
#define RTW_TX_DONE             0
#define RTW_TX_RETRY_LIMIT      1
#define RTW_TX_LIFE_TIME        2
#define RTW_TX_MACID_DROP       3

/* struct rtw89_tx_desc_info, the fields the RTL8852B's descriptor carries */
typedef struct rtw_tx_desc {
    u16 pkt_size, seq, data_rate, data_retry_lowest_rate;
    u8 ch_dma, qsel, mac_id, hdr_llc_len, wp_offset, hw_ssn_sel, hw_seq_mode;
    u8 data_bw, gi_ltf, sec_type, sec_cam_idx, port, ampdu_density, ampdu_num, tx_cnt_lmt, sn;
    u8 en_wd_info, wd_page, use_rate, dis_data_fb, is_bmc, tid_indicate, agg_en, bk, sec_en, report;
    u8 tx_cnt_lmt_en, stbc, ldpc;
} rtw_tx_desc;

typedef struct rtw_rpp {
    u16 seq;
    u8 qsel, tx_status, mac_id, txch;
} rtw_rpp;

typedef void (*rtw_rpp_fn)(void *ctx, const rtw_rpp *r);

u8 rtw_qsel_to_ch(u8 qsel);
u8 rtw_tid_to_qsel(u8 tid);
/* the descriptor (body, and the info part when en_wd_info): 24 or 48 bytes */
u32 rtw_txwd_fill(const rtw_tx_desc *t, u8 *wd);
/* a WD page: descriptor, wp_info (WdSeq), one addr_info for the frame; its length */
u32 rtw_txwd_page(const rtw_tx_desc *t, u8 *page, u16 wd_seq, u64 frame_dma, u16 frame_len);
void rtw_tx_desc_mgmt(rtw_tx_desc *t, u16 len, int is_bmc, u8 band, u8 mac_id);
void rtw_tx_desc_data(rtw_tx_desc *t, u16 len, int is_bmc, u8 tid, u8 band, u8 mac_id, u16 seq);
/* Va/Dma: Slots x RTW_TX_SLOT_SIZE bytes of DMA-coherent memory for channel Ch */
int rtw_tx_pool_init(rtw_dev *d, u32 ch, u8 *va, u64 dma, u16 slots);
/* copy the frame into the next slot, write the BD, ring the doorbell; RTW_ENOSPC when full */
int rtw_tx_submit(rtw_dev *d, const rtw_tx_desc *t, const u8 *frame, u16 len);
/* an RPQ buffer: frees a slot per release report; the number of reports */
u32 rtw_tx_release(rtw_dev *d, const u8 *buf, u32 size, rtw_rpp_fn fn, void *ctx);

/* 802.11 frames (no FCS); the length, or 0 if Cap is too small */
u32 rtw_ie_put(u8 *f, u32 pos, u32 cap, u8 id, const u8 *data, u32 len);
u32 rtw_build_probe_req(u8 *f, u32 cap, const u8 *sa, const u8 *ssid, u32 ssid_len, u8 band);
u32 rtw_build_auth(u8 *f, u32 cap, const u8 *sa, const u8 *bssid, u16 alg, u16 seq, u16 status, const u8 *extra,
                   u32 extra_len);
u32 rtw_build_deauth(u8 *f, u32 cap, const u8 *sa, const u8 *bssid, u16 reason, int disassoc);
u32 rtw_build_assoc_req(u8 *f, u32 cap, const u8 *sa, const u8 *bssid, u16 capab, u16 listen, const u8 *ies,
                        u32 ies_len);

/*
 * W4b (rtwsta.c): the station in the firmware (MAC ID 0, port 0, band 0),
 * association elements, data frame conversion, a frame FIFO.
 */
#define RTW_H2C_ADDR_CAM_LEN    60      /* struct rtw89_h2c_addr_cam_v0 */
#define RTW_H2C_CMC_LEN         68      /* H2C_CMC_TBL_LEN */
#define RTW_H2C_SEC_CAM_LEN     24      /* H2C_SEC_CAM_LEN */

typedef struct rtw_sta {
    u8 mac[6], bssid[6];
    u16 aid;
    int created, assoc;
    int secured;            /* the network has keys (AKM not open) */
    u8 sec_valid;           /* address CAM security entries in use (bit n: entry n) */
    u8 sec_ent[7], sec_ent_keyid[7];
    int ptk_valid;
    u8 ptk_keyid;
    u64 tx_pn;              /* the next CCMP packet number we send */
    u16 tx_seq;
    u32 h2c_sent, h2c_errors;
    u32 edca_be;            /* the best effort EDCA parameters sent (0: the firmware's own) */
} rtw_sta;

u32 rtw_h2c_role_maintain(u8 *p, u8 upd_mode);
u32 rtw_h2c_join_info(u8 *p, int connected);
u32 rtw_h2c_addr_cam(u8 *p, const rtw_sta *s);
u32 rtw_h2c_default_cmac(u8 *t);
u32 rtw_h2c_assoc_cmac(u8 *t, int band_5g);
void rtw_edca_from_body(const u8 *body, u32 len, int band_5g, u32 val[4]);
u32 rtw_h2c_sec_cam(u8 *p, u8 idx, const u8 *key);
/* each sends its H2C commands in rtw89's order; RTW_OK or the first error */
int rtw_sta_create(rtw_dev *d, rtw_sta *s, const u8 *mac);
int rtw_sta_set_bssid(rtw_dev *d, rtw_sta *s, const u8 *bssid);
int rtw_sta_assoc(rtw_dev *d, rtw_sta *s, u16 aid, u16 beacon_int);
int rtw_sta_link_params(rtw_dev *d, rtw_sta *s, const u8 *body, u32 len, int band_5g, int cmac, int edca);
int rtw_sta_disconnect(rtw_dev *d, rtw_sta *s);
int rtw_sta_set_key(rtw_dev *d, rtw_sta *s, int pairwise, u8 keyid, const u8 *key);

const u8 *rtw_ie_find(const u8 *body, u32 len, u32 fixed, u8 id);
int rtw_body_has_wmm(const u8 *body, u32 len);
/* Akm: 0 open, 1 802.1X, 2 PSK */
int rtw_build_assoc_ies(const u8 *body, u32 len, u32 akm, const u8 *ssid, u32 ssid_len, u8 *out, u32 cap,
                        u32 *out_len);
u32 rtw_txpwr_ref_cw(int ref);
void rtw_txpwr_default(rtw_dev *d, s8 half_dbm);
u32 rtw_rx_data_native(const u8 *f, u32 len, int hw_dec, u8 *out, u32 cap);
int rtw_rx_clear_ok(const u8 *f, const u8 *native, u32 native_len, int secured);
u32 rtw_tx_data_prepare(rtw_sta *s, const u8 *f, u32 len, u8 *out, u32 cap, u16 *seq_out, int qos_tid);
int rtw_is_eapol(const u8 *f, u32 len);
/* an EAPOL-Key frame (the 4-way and group handshakes), not EAP */
int rtw_is_eapol_key(const u8 *f, u32 len);
/*
 * Nothing heard for more than Limit ms? The DPC may write Heard after the
 * worker read Now; then Heard is the later one, not 49 days old.
 */
int rtw_link_lost(u32 heard, u32 now, u32 limit);

#define RTW_FQ_SLOT 2432
typedef struct rtw_fq {
    u8 *mem;                /* Slots x RTW_FQ_SLOT bytes */
    u32 slots, head, tail, drops;
} rtw_fq;

void rtw_fq_init(rtw_fq *q, u8 *mem, u32 slots);
u32 rtw_fq_count(const rtw_fq *q);
int rtw_fq_push(rtw_fq *q, const u8 *data, u32 len, u32 tag);
const u8 *rtw_fq_peek(const rtw_fq *q, u32 *len, u32 *tag);
void rtw_fq_pop(rtw_fq *q);

/* rtwdata.c: received A-MPDU frames in order again, one buffer per block ack session */
typedef struct rtw_ro {
    u8 *mem;                /* 64 x RTW_FQ_SLOT bytes; NULL: frames pass as they come */
    u8 on, tid;
    u16 head;               /* the sequence number that goes up next */
    u32 count, old_run, gap_ms;
    u64 have;               /* bit (sequence number & 63) */
    u16 len[64];
    u8 tag[64];
    u32 gaps, holes, timeouts, old, resync;     /* counters */
} rtw_ro;

typedef void (*rtw_ro_fn)(void *ctx, const u8 *f, u32 len, u32 tag);
void rtw_ro_start(rtw_ro *ro, u8 tid, u16 ssn, rtw_ro_fn fn, void *ctx);
void rtw_ro_stop(rtw_ro *ro, rtw_ro_fn fn, void *ctx);
/* the TID of the session a received frame is reordered in, or -1: it goes up as it came */
int rtw_ro_tid(const u8 *f, u32 len);
/* a compressed block ack request to Me from Bssid: 1, with its TID and starting sequence number */
int rtw_bar_parse(const u8 *f, u32 len, const u8 *me, const u8 *bssid, u8 *tid, u16 *ssn);
void rtw_ro_rx(rtw_ro *ro, const u8 *f, u32 len, u32 tag, u32 now_ms, rtw_ro_fn fn, void *ctx);
void rtw_ro_bar(rtw_ro *ro, u16 ssn, u32 now_ms, rtw_ro_fn fn, void *ctx);
int rtw_ro_expire(rtw_ro *ro, u32 now_ms, u32 limit_ms, rtw_ro_fn fn, void *ctx);

/* rtwdata.c: at what rate and how aggregated the AP's data frames came */
typedef struct rtw_perf {
    u32 rx_frames, rx_ppdus, rx_retry, rx_agg, rx_agg_max, rx_ppdu;
    u64 rx_bytes, rx_kbps_sum;
    u8 rx_mode, rx_mcs, rx_nss, rx_bw, rx_sgi;  /* the last one's */
} rtw_perf;

u32 rtw_rate_kbps(u8 mode, u8 mcs, u8 nss, u8 bw, int sgi);
void rtw_perf_rx(rtw_perf *q, const rtw_rx_pkt *p);

/* W4c (rtwsta.c): firmware rate adaptation, block ack, duplicates */
#define RTW_RA_MODE_CCK     BIT(0)
#define RTW_RA_MODE_OFDM    BIT(1)
#define RTW_RA_MODE_HT      BIT(2)
#define RTW_RA_MODE_VHT     BIT(3)

typedef struct rtw_ra {
    u8 mode, ss_num, init_lv;
    u8 bw;                  /* RTW_BW_* */
    int sgi, stbc, ldpc;
    u64 mask;               /* rtw89 RA mask: CCK 0..3, OFDM 4..11, HT 1SS 12..19, 2SS 24..31 */
} rtw_ra;

typedef struct rtw_addba {
    u8 token, tid, amsdu;
    u16 buf_size, timeout, ssn;
} rtw_addba;

typedef struct rtw_rxdup {
    u32 valid;
    u16 sc[17];             /* per TID, 16: non-QoS */
    u32 retries, dups;
} rtw_rxdup;

void rtw_ra_from_body(const u8 *body, u32 len, int band_5g, int rssi_dbm, rtw_ra *ra);
u32 rtw_h2c_ra(u8 *p, const rtw_ra *ra);
/* the width (RTW_BW_*, at most Max) the AP runs Channel at, by its HT and VHT operation elements */
u8 rtw_width_from_body(const u8 *body, u32 len, u8 channel, u8 max);
/* the RA table for a link of that width: HT40, or VHT for 80 MHz */
void rtw_ra_wide(rtw_ra *ra, const u8 *body, u32 len, u8 bw);
/* rtw_build_assoc_ies' elements with LDPC, 40 MHz and VHT for 80 MHz added; RTW_EINVAL: no room */
int rtw_assoc_ies_add(u8 *ies, u32 cap, u32 *len, u8 bw, int ldpc);
/* VHT on this link: at 80 MHz always, below it with Phy_mode 1 on 5 GHz when the AP runs VHT at that width */
int rtw_link_vht(const u8 *body, u32 len, u8 channel, u8 bw, u32 phy_mode);
/* the two above with VHT said by the caller (rtw_link_vht), so also at 20 and 40 MHz */
void rtw_ra_mode(rtw_ra *ra, const u8 *body, u32 len, u8 bw, int vht_link);
int rtw_assoc_ies_mode(u8 *ies, u32 cap, u32 *len, u8 bw, int ldpc, int vht_link);
int rtw_sta_set_ra(rtw_dev *d, rtw_sta *s, const rtw_ra *ra);
u32 rtw_h2c_ba_cam(u8 *p, int valid, u8 entry, u8 tid, u16 ssn, u16 buf_size);
int rtw_sta_ba_cam(rtw_dev *d, rtw_sta *s, int valid, u8 entry, u8 tid, u16 ssn, u16 buf_size);
int rtw_parse_addba_req(const u8 *f, u32 len, rtw_addba *a);
u32 rtw_build_addba_resp(u8 *f, u32 cap, const u8 *sa, const u8 *bssid, const rtw_addba *a);
int rtw_rx_dup(rtw_rxdup *r, const u8 *f, u32 len);

/* CCMP replay detection: which packet numbers have been received */
#define RTW_PN_REKEY_MS 2000u

typedef struct rtw_pn_win {
    u64 top, seen;          /* the highest, and bit n: top - n was received */
    u32 rekey_ms;
    u8 rekey;               /* a new key went in, its first frame is not known yet */
} rtw_pn_win;

typedef struct rtw_rxpn {
    rtw_pn_win ptk[17];     /* per TID, 16: non-QoS */
    rtw_pn_win gtk[4];      /* per key ID */
    u8 key[5][16];          /* the group keys by key ID, 4: the pairwise key */
    u8 have;
    u32 replays;
} rtw_rxpn;

void rtw_rx_pn_key(rtw_rxpn *r, int pairwise, u8 keyid, const u8 *key, u32 now_ms);
int rtw_rx_pn_ok(rtw_rxpn *r, const u8 *f, u32 len, u32 now_ms);

/* W4c: TX block ack, the firmware's RA report */
typedef struct rtw_ra_rpt {
    u16 macid;
    u8 mode, rate, giltf, bw;
    u8 retry;               /* RETRY_RATIO, as the firmware gives it */
    u32 kbps;               /* 0 when not a legacy or HT rate */
} rtw_ra_rpt;

u32 rtw_build_addba_req(u8 *f, u32 cap, const u8 *sa, const u8 *bssid, u8 token, u8 tid, u16 buf_size, u16 ssn);
int rtw_parse_addba_resp(const u8 *f, u32 len, rtw_addba *a, u16 *status);
u8 rtw_body_ampdu_density(const u8 *body, u32 len);
int rtw_parse_ra_rpt(const u8 *c2h, u32 len, rtw_ra_rpt *r);

