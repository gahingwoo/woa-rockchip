/*
 * rtwh2c.c - byte-level framing the firmware command channel uses: the TX
 * WD body in front of every CH12 packet and the H2C header
 * (rtw89_core_fill_txdesc for RTW89_CORE_TX_TYPE_FWCMD,
 * rtw89_h2c_pkt_set_hdr_fwdl). Pure functions: tools/rtwfwtest checks them.
 *
 * Layouts from Linux rtw89 (core.c, fw.c, txrx.h), Copyright(c) 2019-2022
 * Realtek Corporation, GPL-2.0 OR BSD-3-Clause.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "rtwcore.h"

void
rtw_put_le32(u8 *p, u32 v)
{
    p[0] = (u8)v;
    p[1] = (u8)(v >> 8);
    p[2] = (u8)(v >> 16);
    p[3] = (u8)(v >> 24);
}

void
rtw_put_le16(u8 *p, u16 v)
{
    p[0] = (u8)v;
    p[1] = (u8)(v >> 8);
}

u32
rtw_get_le32(const u8 *p)
{
    return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}

u16
rtw_get_le16(const u8 *p)
{
    return (u16)(p[0] | (p[1] << 8));
}

u32
rtw_h2c_build(u8 *buf, const u8 *payload, u32 len, int with_hdr, int fwdl, u8 cat, u8 cls, u8 func, u8 seq,
              u32 ack)
{
    u32 i, pkt = len + (with_hdr ? RTW_H2C_HDR_LEN : 0);
    u8 *p = buf + RTW_TXWD_BODY_SIZE;

    for (i = 0; i < RTW_TXWD_BODY_SIZE; i++) {
        buf[i] = 0;
    }
    /*
     * rtw89_core_tx_update_h2c_info: ch_dma RTW89_DMA_H2C, no WD page;
     * pkt_size is the H2C packet without this descriptor.
     */
    rtw_put_le32(buf + 0, FIELD_PREP32(RTW89_TXWD_BODY0_CHANNEL_DMA, RTW89_DMA_H2C) |
                          (fwdl ? RTW89_TXWD_BODY0_FW_DL : 0));
    rtw_put_le32(buf + 8, FIELD_PREP32(RTW89_TXWD_BODY2_TXPKT_SIZE, pkt));

    if (with_hdr) {
        rtw_put_le32(p, FIELD_PREP32(H2C_HDR_DEL_TYPE_MASK, FWCMD_TYPE_H2C) | FIELD_PREP32(H2C_HDR_CAT_MASK, cat) |
                        FIELD_PREP32(H2C_HDR_CLASS_MASK, cls) | FIELD_PREP32(H2C_HDR_FUNC_MASK, func) |
                        FIELD_PREP32(H2C_HDR_H2C_SEQ_MASK, seq));
        rtw_put_le32(p + 4, FIELD_PREP32(H2C_HDR_TOTAL_LEN_MASK, len + RTW_H2C_HDR_LEN) |
                            (ack & (H2C_HDR_REC_ACK | H2C_HDR_DONE_ACK)));
        p += RTW_H2C_HDR_LEN;
    }
    for (i = 0; i < len; i++) {
        p[i] = payload[i];
    }
    return RTW_TXWD_BODY_SIZE + pkt;
}
