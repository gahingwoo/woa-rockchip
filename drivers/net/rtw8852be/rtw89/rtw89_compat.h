/*
 * rtw89_compat.h - what rtw8852b_rfk.c of Linux rtw89 expects around it:
 * the kernel's types and bit helpers in ISO C (no statement expressions,
 * no typeof), struct rtw89_dev cut down to the members the calibrations
 * use (the names are those of rtw89's core.h), and the register access of
 * rtw89 (rtw89_phy_write32_mask and so on) sent over rtw89_bridge.h.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#pragma once

#include "rtw89_bridge.h"

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;
typedef signed char s8;
typedef short s16;
typedef int s32;
typedef long long s64;
#ifndef __cplusplus
typedef _Bool bool;
#define true 1
#define false 0
#endif
#ifndef NULL
#define NULL ((void *)0)
#endif

#define BIT(n)              (1u << (n))
#define GENMASK(h, l)       ((0xFFFFFFFFu << (l)) & (0xFFFFFFFFu >> (31 - (h))))
#define RTW89_LSB(mask)     ((u32)(mask) & ~((u32)(mask) << 1))    /* masks are one run of bits */
#define FIELD_PREP(mask, v) (((u32)(v) * RTW89_LSB(mask)) & (u32)(mask))
#define FIELD_GET(mask, v)  (((u32)(v) & (u32)(mask)) / RTW89_LSB(mask))
#define ARRAY_SIZE(a)       (sizeof(a) / sizeof((a)[0]))
#define __maybe_unused
#define fallthrough         do { } while (0)
#define unlikely(x)         (x)
#define likely(x)           (x)

static inline u32 u32_get_bits(u32 v, u32 mask) { return FIELD_GET(mask, v); }
static inline u32 u32_encode_bits(u32 v, u32 mask) { return FIELD_PREP(mask, v); }
static inline u8 u8_get_bits(u8 v, u8 mask) { return (u8)FIELD_GET(mask, v); }
static inline s32 sign_extend32(u32 v, int index) { u8 sh = (u8)(31 - index); return (s32)(v << sh) >> sh; }
/* FIELD_GET_SIGNED: the field of Mask in V, sign extended */
static inline s32 rtw89_field_signed(u32 mask, u32 v)
{
    u32 f = FIELD_GET(mask, v), top = (mask / RTW89_LSB(mask) + 1u) >> 1;

    return (f & top) != 0 ? (s32)f - (s32)(top << 1) : (s32)f;
}
#define FIELD_GET_SIGNED(mask, v) rtw89_field_signed((mask), (v))
#define EINVAL              22
#define ESRCH               3
typedef u64 ktime_t;        /* only the time a calibration took, for a debug line */
#define ktime_get()         0
#define ktime_us_delta(a, b) ((s64)0)
static inline s32 rtw89_abs(s32 v) { return v < 0 ? -v : v; }
#define abs(v)              rtw89_abs(v)
#define min(a, b)           ((a) < (b) ? (a) : (b))
#define max(a, b)           ((a) > (b) ? (a) : (b))
#define min_t(t, a, b)      ((t)(a) < (t)(b) ? (t)(a) : (t)(b))
#define max_t(t, a, b)      ((t)(a) > (t)(b) ? (t)(a) : (t)(b))
#define clamp_t(t, v, lo, hi) min_t(t, max_t(t, v, lo), hi)
#define clamp(v, lo, hi)    min(max(v, lo), hi)

static inline void *rtw89_memset(void *p, int c, u64 n)
{
    u8 *b = (u8 *)p;

    while (n-- != 0) {
        *b++ = (u8)c;
    }
    return p;
}

static inline void *rtw89_memcpy(void *d, const void *s, u64 n)
{
    u8 *a = (u8 *)d;
    const u8 *b = (const u8 *)s;

    while (n-- != 0) {
        *a++ = *b++;
    }
    return d;
}
#define memset(p, c, n)     rtw89_memset((p), (c), (u64)(n))
#define memcpy(d, s, n)     rtw89_memcpy((d), (s), (u64)(n))

/* DECLARE_EWMA(thermal, 4, 4): four fraction bits, a new value weighs a quarter */
struct ewma_thermal { u32 internal; };
static inline u32 ewma_thermal_read(const struct ewma_thermal *e) { return e->internal >> 4; }
static inline void ewma_thermal_add(struct ewma_thermal *e, u32 v)
{
    e->internal = e->internal ? ((e->internal << 2) - e->internal + (v << 4)) >> 2 : v << 4;
}

#define rtw89_debug(...)    ((void)0)
#define rtw89_warn(...)     ((void)0)
#define rtw89_err(...)      ((void)0)
#define rtw89_info(...)     ((void)0)

#include "rtw89_rfk_defs.h"

/* struct rtw89_dev of core.h: the members rtw8852b_rfk.c reads and writes */
struct rtw89_dev {
    void *bridge;               /* the driver's device, for rtw89_bridge.h */
    struct { u8 cv; } hal;
    bool dbcc_en;
    bool is_tssi_mode[RF_PATH_MAX];
    struct rtw89_chan chan;     /* rtw89_chan_get() */
    struct rtw89_iqk_info iqk;
    struct rtw89_dpk_info dpk;
    struct rtw89_dack_info dack;
    struct rtw89_tssi_info tssi;
    struct rtw89_rfk_mcc_info rfk_mcc;
    struct rtw89_fem_info fem;
    struct { struct { const struct rtw89_fw_txpwr_track_cfg *txpwr_trk; } elm_info; } fw;
    struct { struct ewma_thermal avg_thermal[RF_PATH_MAX]; } phystat;
};

static inline u32 rtw89_phy_read32_mask(struct rtw89_dev *rtwdev, u32 addr, u32 mask)
{
    return rtw89b_phy_rd(rtwdev->bridge, addr, mask);
}

static inline void rtw89_phy_write32_mask(struct rtw89_dev *rtwdev, u32 addr, u32 mask, u32 data)
{
    rtw89b_phy_wr(rtwdev->bridge, addr, mask, data);
}

static inline void rtw89_phy_write32(struct rtw89_dev *rtwdev, u32 addr, u32 data)
{
    rtw89b_phy_wr(rtwdev->bridge, addr, MASKDWORD, data);
}

static inline void rtw89_phy_write32_set(struct rtw89_dev *rtwdev, u32 addr, u32 bits)
{
    rtw89b_phy_wr(rtwdev->bridge, addr, MASKDWORD, rtw89b_phy_rd(rtwdev->bridge, addr, MASKDWORD) | bits);
}

static inline void rtw89_phy_write32_clr(struct rtw89_dev *rtwdev, u32 addr, u32 bits)
{
    rtw89b_phy_wr(rtwdev->bridge, addr, MASKDWORD, rtw89b_phy_rd(rtwdev->bridge, addr, MASKDWORD) & ~bits);
}

static inline u32 rtw89_read_rf(struct rtw89_dev *rtwdev, enum rtw89_rf_path path, u32 addr, u32 mask)
{
    return rtw89b_rf_rd(rtwdev->bridge, (u32)path, addr, mask);
}

static inline void rtw89_write_rf(struct rtw89_dev *rtwdev, enum rtw89_rf_path path, u32 addr, u32 mask, u32 data)
{
    rtw89b_rf_wr(rtwdev->bridge, (u32)path, addr, mask, data);
}

static inline void rtw89_write32(struct rtw89_dev *rtwdev, u32 addr, u32 data)
{
    rtw89b_mac_wr32(rtwdev->bridge, addr, data);
}

static inline void rtw89_fsleep(struct rtw89_dev *rtwdev, u32 us) { rtw89b_delay(rtwdev->bridge, us); }
static inline void rtw89_udelay(struct rtw89_dev *rtwdev, u32 us) { rtw89b_delay(rtwdev->bridge, us); }
static inline void rtw89_mdelay(struct rtw89_dev *rtwdev, u32 ms) { rtw89b_delay(rtwdev->bridge, ms * 1000u); }

/*
 * read_poll_timeout_atomic(op, val, cond, delay_us, timeout_us, false, args):
 * Ret is 0 when Cond came true, or -ETIMEDOUT. The kernel reads the clock;
 * here the waits are counted, which ends no earlier.
 */
#define RTW89_ETIMEDOUT 110
#define RTW89_POLL(ret, op, val, cond, delay_us, timeout_us, before, ...)   \
    do {                                                                    \
        u32 poll_left_ = (u32)(timeout_us);                                 \
        for (;;) {                                                          \
            (val) = op(__VA_ARGS__);                                        \
            if (cond) {                                                     \
                (ret) = 0;                                                  \
                break;                                                      \
            }                                                               \
            if (poll_left_ == 0) {                                          \
                (ret) = -RTW89_ETIMEDOUT;                                   \
                break;                                                      \
            }                                                               \
            rtw89b_delay(rtwdev->bridge, (u32)(delay_us));                  \
            poll_left_ = poll_left_ > (u32)(delay_us) ? poll_left_ - (u32)(delay_us) : 0;  \
        }                                                                   \
    } while (0)

static inline u32 rtw89_tssi_get_val(const s8 *ptr, u8 idx)
{
    u32 val = 0;
    u8 i, v;

    for (i = 0; i < 4; i++) {
        v = (u8)ptr[idx + i];
        val |= (u32)v << (8 * i);
    }
    return val;
}

void rtw89_rfk_parser(struct rtw89_dev *rtwdev, const struct rtw89_rfk_tbl *tbl);
#define rtw89_rfk_parser_by_cond(dev, cond, tbl_t, tbl_f)   \
    do {                                                    \
        if (cond)                                           \
            rtw89_rfk_parser((dev), (tbl_t));               \
        else                                                \
            rtw89_rfk_parser((dev), (tbl_f));               \
    } while (0)

/* chan.h, for one link */
struct rtw89_entity_conf {
    const struct rtw89_chan *chans[1];
};

static inline const struct rtw89_chan *rtw89_chan_get(struct rtw89_dev *rtwdev, enum rtw89_chanctx_idx idx)
{
    (void)idx;
    return &rtwdev->chan;
}

/* coex.h */
static inline u8 rtw89_btc_phymap(struct rtw89_dev *rtwdev, enum rtw89_phy_idx phy_idx, enum rtw89_rf_path_bit paths,
                                  enum rtw89_chanctx_idx chanctx_idx)
{
    const struct rtw89_chan *chan = rtw89_chan_get(rtwdev, chanctx_idx);

    return (u8)(FIELD_PREP(BTC_RFK_PATH_MAP, paths) | FIELD_PREP(BTC_RFK_PHY_MAP, BIT(phy_idx)) |
                FIELD_PREP(BTC_RFK_BAND_MAP, chan->band_type));
}

/*
 * rtw8852b_common.h: the baseband's test transmitter, which the TSSI
 * alignment (_tssi_alimentk) sends its packets with. Not ported: rtw89b_run
 * calls rtw8852b_tssi with hwtx_en false, which never comes here.
 */
static inline void rtw8852bx_bb_set_plcp_tx(struct rtw89_dev *rtwdev) { (void)rtwdev; }
static inline void rtw8852bx_bb_cfg_tx_path(struct rtw89_dev *rtwdev, u8 path) { (void)rtwdev; (void)path; }
static inline void rtw8852bx_bb_ctrl_rx_path(struct rtw89_dev *rtwdev, enum rtw89_rf_path_bit rx_path,
                                             const struct rtw89_chan *chan)
{
    (void)rtwdev; (void)rx_path; (void)chan;
}
static inline void rtw8852bx_bb_set_power(struct rtw89_dev *rtwdev, s16 pwr_dbm, enum rtw89_phy_idx idx)
{
    (void)rtwdev; (void)pwr_dbm; (void)idx;
}
static inline void rtw8852bx_bb_set_pmac_pkt_tx(struct rtw89_dev *rtwdev, u8 enable, u16 tx_cnt, u16 period,
                                                u16 tx_time, enum rtw89_phy_idx idx, const struct rtw89_chan *chan)
{
    (void)rtwdev; (void)enable; (void)tx_cnt; (void)period; (void)tx_time; (void)idx; (void)chan;
}
static inline void rtw8852bx_bb_backup_tssi(struct rtw89_dev *rtwdev, enum rtw89_phy_idx idx,
                                            struct rtw8852bx_bb_tssi_bak *bak)
{
    (void)rtwdev; (void)idx; (void)bak;
}
static inline void rtw8852bx_bb_restore_tssi(struct rtw89_dev *rtwdev, enum rtw89_phy_idx idx,
                                             const struct rtw8852bx_bb_tssi_bak *bak)
{
    (void)rtwdev; (void)idx; (void)bak;
}
static inline void rtw8852bx_bb_tx_mode_switch(struct rtw89_dev *rtwdev, enum rtw89_phy_idx idx, u8 mode)
{
    (void)rtwdev; (void)idx; (void)mode;
}

void rtw89_entity_get_conf(struct rtw89_dev *rtwdev, struct rtw89_entity_conf *conf);
u8 rtw89_rfk_chan_lookup(struct rtw89_dev *rtwdev, const struct rtw89_rfk_chan_desc *desc, u8 desc_nr,
                         const struct rtw89_chan *target_chan);
void rtw89_btc_ntfy_wl_rfk(struct rtw89_dev *rtwdev, u8 phy_map, enum btc_wl_rfk_type type,
                           enum btc_wl_rfk_state state);
void rtw89_chip_stop_sch_tx(struct rtw89_dev *rtwdev, u8 mac_idx, u32 *tx_en, enum rtw89_sch_tx_sel sel);
void rtw89_chip_resume_sch_tx(struct rtw89_dev *rtwdev, u8 mac_idx, u32 tx_en);
