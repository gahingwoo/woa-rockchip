/*
 * rtwcore.c - the order of the bring-up steps (rtw89 core.c:
 * rtw89_chip_info_setup, rtw89_core_start, rtw89_core_stop) and logging.
 * rtw89 is Copyright(c) 2019-2022 Realtek Corporation,
 * GPL-2.0 OR BSD-3-Clause.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "rtwcore.h"
#include "rtw89_reg_ax.h"

/*
 * A small vsnprintf for the core's own messages: %d %u %x %s %c %% with an
 * optional 0 flag and width. Freestanding, so the same in the driver and
 * the host tests.
 */
static void
rtw_vfmt(char *buf, u32 size, const char *fmt, va_list args)
{
    u32 n = 0;

#define PUTC(c)                     \
    do {                            \
        if (n + 1 < size) {         \
            buf[n++] = (char)(c);   \
        }                           \
    } while (RTW_ONCE)

    for (; *fmt != '\0'; fmt++) {
        char tmp[12];
        u32 width = 0, len = 0, v, base;
        int zero = 0, neg = 0;
        const char *str;

        if (*fmt != '%') {
            PUTC(*fmt);
            continue;
        }
        fmt++;
        if (*fmt == '0') {
            zero = 1;
            fmt++;
        }
        while (*fmt >= '0' && *fmt <= '9') {
            width = width * 10 + (u32)(*fmt - '0');
            fmt++;
        }
        switch (*fmt) {
        case 'd':
        case 'u':
        case 'x':
            if (*fmt == 'd') {
                int iv = va_arg(args, int);

                neg = iv < 0;
                v = neg ? (u32)0 - (u32)iv : (u32)iv;
            } else {
                v = va_arg(args, u32);
            }
            base = *fmt == 'x' ? 16 : 10;
            do {
                tmp[len++] = "0123456789abcdef"[v % base];
                v /= base;
            } while (v != 0 && len < sizeof(tmp));
            if (neg) {
                PUTC('-');
            }
            while (width > len + (u32)neg) {
                PUTC(zero ? '0' : ' ');
                width--;
            }
            while (len > 0) {
                PUTC(tmp[--len]);
            }
            break;
        case 's':
            str = va_arg(args, const char *);
            if (str == 0) {
                str = "(null)";
            }
            while (*str != '\0') {
                PUTC(*str++);
            }
            break;
        case 'c':
            PUTC(va_arg(args, int));
            break;
        case '\0':
            fmt--;
            break;
        default:
            PUTC(*fmt);
            break;
        }
    }
    buf[n < size ? n : size - 1] = '\0';
#undef PUTC
}

static void
rtw_vlog(rtw_dev *d, int err, const char *fmt, va_list args)
{
    char line[160];

    rtw_vfmt(line, sizeof(line), fmt, args);
    /* keep the first error: later ones are usually its echo */
    if (err && d->last_err[0] == '\0') {
        u32 i;

        for (i = 0; line[i] != '\0' && i + 1 < sizeof(d->last_err); i++) {
            d->last_err[i] = line[i];
        }
        d->last_err[i] = '\0';
    }
    if (d->ops != 0 && d->ops->log != 0) {
        d->ops->log(d->ctx, line);
    }
}

void
rtw_err(rtw_dev *d, const char *fmt, ...)
{
    va_list args;

    va_start(args, fmt);
    rtw_vlog(d, 1, fmt, args);
    va_end(args);
}

void
rtw_info(rtw_dev *d, const char *fmt, ...)
{
    va_list args;

    va_start(args, fmt);
    rtw_vlog(d, 0, fmt, args);
    va_end(args);
}

void
rtw_core_init(rtw_dev *d, const rtw_hal_ops *ops, void *ctx)
{
    d->ops = ops;
    d->ctx = ctx;
    d->step = "init";
    d->last_err[0] = '\0';
    d->powered = 0;
    d->fw_ready = 0;
    d->h2c_seq = 0;
    d->fail_snap_valid = 0;
    d->rx_fltr = DEFAULT_AX_RX_FLTR;
    rtw_pci_setup_ring_regs(d);
}

static void
rtw_power_off_after_failure(rtw_dev *d)
{
    const char *step = d->step;

    rtw_core_snapshot(d, &d->fail_snap);
    d->fail_snap_valid = 1;
    rtw_pci_disable_intr(d);
    rtw_pci_deinit(d);
    (void)rtw_mac_pwr_off(d);
    d->step = step;     /* report where it failed, not the power off */
}

/* the probe's check: a BAR that reads all ones or 0xDEADBEEF has no chip behind it */
static int
rtw_core_alive(rtw_dev *d)
{
    u32 v = rtw_rd32(d, R_AX_SYS_CFG1);

    if (v == 0xFFFFFFFFu || v == RTW89_R32_DEAD || v == RTW89_R32_EA) {
        d->step = "register window";
        rtw_err(d, "SYS_CFG1 reads 0x%08x", v);
        return RTW_EFAULT;
    }
    d->cv = (u8)FIELD_GET32(B_AX_CHIP_VER_MASK, v);
    return RTW_OK;
}

int
rtw_core_chip_setup(rtw_dev *d)
{
    int ret, power_k_valid = 0;

    ret = rtw_core_alive(d);
    if (ret) {
        return ret;
    }
    for (ret = 0; ret < RTW89_RXCH_NUM; ret++) {
        if (d->rx[ret].len == 0 || d->rx[ret].rx_va == 0 || d->rx[ret].rx_dma == 0) {
            d->step = "rings";
            rtw_err(d, "RX ring %d has no buffers", ret);
            return RTW_EINVAL;
        }
    }
    rtw_pci_init_rx_bds(d);

    d->step = "power on";
    ret = rtw_mac_pwr_on(d, 0);
    if (ret) {
        rtw_power_off_after_failure(d);
        return ret;
    }
    ret = rtw_mac_partial_init(d);
    if (!ret) {
        d->step = "efuse";
        ret = rtw_parse_efuse(d, &power_k_valid);
        d->power_k_valid = power_k_valid;
    }
    rtw_pci_mac_pre_deinit(d);
    if (ret) {
        rtw_power_off_after_failure(d);
        return ret;
    }
    /* rtw89 powers off here; the DMA engines stop first */
    rtw_pci_deinit(d);
    (void)rtw_mac_pwr_off(d);
    d->step = "chip setup done";
    return RTW_OK;
}

int
rtw_core_start(rtw_dev *d)
{
    int ret;

    ret = rtw_core_alive(d);
    if (ret) {
        return ret;
    }
    rtw_pci_init_rx_bds(d);
    d->step = "power on";
    d->h2c_seq = 0;
    ret = rtw_mac_pwr_on(d, d->power_k_valid);
    if (ret) {
        rtw_power_off_after_failure(d);
        return ret;
    }
    ret = rtw_mac_init(d);
    if (ret) {
        rtw_power_off_after_failure(d);
        return ret;
    }
    d->step = "mac init done";
    return RTW_OK;
}

void
rtw_core_stop(rtw_dev *d)
{
    if (d->powered) {
        rtw_pci_disable_intr(d);
        rtw_pci_deinit(d);
        (void)rtw_mac_pwr_off(d);
    }
}

/* registers worth recording after a milestone (read only) */
void
rtw_core_snapshot(rtw_dev *d, rtw_snapshot *s)
{
    s->sys_pw_ctrl = rtw_rd32(d, R_AX_SYS_PW_CTRL);
    s->ic_pwr_state = rtw_rd32(d, R_AX_IC_PWR_STATE);
    s->platform_enable = rtw_rd32(d, R_AX_PLATFORM_ENABLE);
    s->wcpu_fw_ctrl = rtw_rd32(d, R_AX_WCPU_FW_CTRL);
    s->dmac_func_en = rtw_rd32(d, R_AX_DMAC_FUNC_EN);
    s->cmac_func_en = rtw_rd32(d, R_AX_CMAC_FUNC_EN);
    s->hci_func_en = rtw_rd32(d, R_AX_HCI_FUNC_EN);
    s->hci_fc_ctrl = rtw_rd32(d, R_AX_HCI_FC_CTRL);
    s->pcie_init_cfg1 = rtw_rd32(d, R_AX_PCIE_INIT_CFG1);
    s->pcie_dma_stop1 = rtw_rd32(d, R_AX_PCIE_DMA_STOP1);
    s->pcie_dma_busy1 = rtw_rd32(d, R_AX_PCIE_DMA_BUSY1);
    s->ch12_idx = rtw_rd32(d, R_AX_CH12_TXBD_IDX);
    s->rxq_idx = rtw_rd32(d, R_AX_RXQ_RXBD_IDX);
    s->rpq_idx = rtw_rd32(d, R_AX_RPQ_RXBD_IDX);
    s->pub_page_info1 = rtw_rd32(d, R_AX_PUB_PAGE_INFO1);
    s->pub_page_info2 = rtw_rd32(d, R_AX_PUB_PAGE_INFO2);
    s->wde_ini = rtw_rd32(d, R_AX_WDE_INI_STATUS);
    s->ple_ini = rtw_rd32(d, R_AX_PLE_INI_STATUS);
}
