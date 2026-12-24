/*
 * w1.c - milestone W1 on Windows: give the portable core (rtwmac.c,
 * rtwpci.c, rtwcore.c) register access, delays and DMA memory, then run
 *
 *   rtw_core_chip_setup  power on, firmware download over CH12, efuse,
 *                        power off (rtw89_chip_info_setup)
 *   rtw_core_start       power on, firmware download, MAC init
 *
 * and record every result under Device Parameters. StopAfter (REG_SZ:
 * probe, W1, W2, W3; default W2) says how far it goes; at StopAfter W1
 * the MAC is powered off again once the values are written, W2 and W3
 * continue at D0 entry (w2.c, w3.c) and power off there.
 *
 * DMA memory: every BD ring, every RX buffer and the firmware command
 * slots are WDF common buffers, which Windows maps uncached for this
 * non-coherent (_CCA 0) device, so neither side reads stale lines.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include <ntddk.h>
#include <wdmguid.h>

#include "rtw8852be.h"

#pragma alloc_text(PAGE, RtwReadStage)
#pragma alloc_text(PAGE, RtwW1Run)
#pragma alloc_text(PAGE, RtwW1Release)

/* ------------------------------------------------------------ HAL ops */

static u32
HalRd32(void *c, u32 o)
{
    PRTW_DEVICE_CONTEXT ctx = (PRTW_DEVICE_CONTEXT)c;

    if (ctx->Mmio == NULL || (SIZE_T)o + 4 > ctx->MmioLength) {
        return 0xFFFFFFFF;
    }
    return READ_REGISTER_ULONG((volatile ULONG *)(ctx->Mmio + o));
}

static u16
HalRd16(void *c, u32 o)
{
    PRTW_DEVICE_CONTEXT ctx = (PRTW_DEVICE_CONTEXT)c;

    if (ctx->Mmio == NULL || (SIZE_T)o + 2 > ctx->MmioLength) {
        return 0xFFFF;
    }
    return READ_REGISTER_USHORT((volatile USHORT *)(ctx->Mmio + o));
}

static u8
HalRd8(void *c, u32 o)
{
    PRTW_DEVICE_CONTEXT ctx = (PRTW_DEVICE_CONTEXT)c;

    if (ctx->Mmio == NULL || (SIZE_T)o + 1 > ctx->MmioLength) {
        return 0xFF;
    }
    return READ_REGISTER_UCHAR((volatile UCHAR *)(ctx->Mmio + o));
}

static void
HalWr32(void *c, u32 o, u32 v)
{
    PRTW_DEVICE_CONTEXT ctx = (PRTW_DEVICE_CONTEXT)c;

    if (ctx->Mmio != NULL && (SIZE_T)o + 4 <= ctx->MmioLength) {
        WRITE_REGISTER_ULONG((volatile ULONG *)(ctx->Mmio + o), v);
    }
}

static void
HalWr16(void *c, u32 o, u16 v)
{
    PRTW_DEVICE_CONTEXT ctx = (PRTW_DEVICE_CONTEXT)c;

    if (ctx->Mmio != NULL && (SIZE_T)o + 2 <= ctx->MmioLength) {
        WRITE_REGISTER_USHORT((volatile USHORT *)(ctx->Mmio + o), v);
    }
}

static void
HalWr8(void *c, u32 o, u8 v)
{
    PRTW_DEVICE_CONTEXT ctx = (PRTW_DEVICE_CONTEXT)c;

    if (ctx->Mmio != NULL && (SIZE_T)o + 1 <= ctx->MmioLength) {
        WRITE_REGISTER_UCHAR((volatile UCHAR *)(ctx->Mmio + o), v);
    }
}

static int
HalCfgRd8(void *c, u32 o, u8 *v)
{
    PRTW_DEVICE_CONTEXT ctx = (PRTW_DEVICE_CONTEXT)c;

    if (!ctx->BusValid) {
        return -1;
    }
    return ctx->Bus.GetBusData(ctx->Bus.Context, PCI_WHICHSPACE_CONFIG, v, o, 1) == 1 ? 0 : -1;
}

static int
HalCfgWr8(void *c, u32 o, u8 v)
{
    PRTW_DEVICE_CONTEXT ctx = (PRTW_DEVICE_CONTEXT)c;

    if (!ctx->BusValid) {
        return -1;
    }
    return ctx->Bus.SetBusData(ctx->Bus.Context, PCI_WHICHSPACE_CONFIG, &v, o, 1) == 1 ? 0 : -1;
}

static void
HalDelay(void *c, u32 us)
{
    LARGE_INTEGER t;

    UNREFERENCED_PARAMETER(c);
    if (us < 1000) {
        KeStallExecutionProcessor(us);
    } else {
        t.QuadPart = -(LONGLONG)us * 10;
        (VOID)KeDelayExecutionThread(KernelMode, FALSE, &t);
    }
}

static u64
HalTime(void *c)
{
    LARGE_INTEGER f, n;

    UNREFERENCED_PARAMETER(c);
    n = KeQueryPerformanceCounter(&f);
    if (f.QuadPart <= 0) {
        return 0;
    }
    return (u64)(n.QuadPart / f.QuadPart) * 1000000ull + (u64)(n.QuadPart % f.QuadPart) * 1000000ull / (u64)f.QuadPart;
}

static void
HalWmb(void *c)
{
    UNREFERENCED_PARAMETER(c);
    KeMemoryBarrier();
}

static void
HalLog(void *c, const char *line)
{
    UNREFERENCED_PARAMETER(c);
    DbgPrintEx(DPFLTR_IHVNETWORK_ID, DPFLTR_INFO_LEVEL, "rtw8852be: %s\n", line);
}

static const rtw_hal_ops RtwHalOps = {
    HalRd32, HalRd16, HalRd8, HalWr32, HalWr16, HalWr8, HalCfgRd8, HalCfgWr8, HalDelay, HalTime, HalWmb, HalLog,
};

/* ------------------------------------------------------------- registry */

ULONG
RtwReadStage(_In_ PRTW_DEVICE_CONTEXT Ctx)
{
    WCHAR buf[16];

    PAGED_CODE();

    if (!NT_SUCCESS(RtwRegQueryString(Ctx, L"StopAfter", buf, ARRAYSIZE(buf)))) {
        return RTW_STAGE_W2;    /* the INF sets it; a missing value means the default */
    }
    if (_wcsicmp(buf, L"probe") == 0) {
        return RTW_STAGE_PROBE;
    }
    if (_wcsicmp(buf, L"W2") == 0) {
        return RTW_STAGE_W2;
    }
    if (_wcsicmp(buf, L"W3") == 0) {
        return RTW_STAGE_W3;
    }
    return RTW_STAGE_W1;
}

static PCWSTR
ErrName(int e)
{
    switch (e) {
    case RTW_OK: return L"ok";
    case RTW_EPERM: return L"EPERM";
    case RTW_ENOENT: return L"ENOENT";
    case RTW_EFAULT: return L"EFAULT";
    case RTW_EBUSY: return L"EBUSY";
    case RTW_EINVAL: return L"EINVAL";
    case RTW_ENOSPC: return L"ENOSPC";
    case RTW_ENOTSUP: return L"ENOTSUP";
    case RTW_ETIMEOUT: return L"ETIMEDOUT";
    default: return L"?";
    }
}

/* a step result: "<step>: <errno name> (<first error message>)" */
static VOID
RecordResult(_In_ PRTW_DEVICE_CONTEXT Ctx, _In_ PCWSTR Name, _In_ int Ret)
{
    rtw_dev *d = &Ctx->Core;

    RtwRegULong(Ctx, Name, (ULONG)Ret);
    if (Ret == RTW_OK) {
        return;
    }
    RtwRegString(Ctx, L"W1Error", L"%S: %s (%S)", d->step != NULL ? d->step : "?", ErrName(Ret), d->last_err);
}

static VOID
RecordEfuse(_In_ PRTW_DEVICE_CONTEXT Ctx)
{
    rtw_dev *d = &Ctx->Core;

    RtwRegString(Ctx, L"EfuseMac", L"%02X:%02X:%02X:%02X:%02X:%02X", d->mac_addr[0], d->mac_addr[1],
                 d->mac_addr[2], d->mac_addr[3], d->mac_addr[4], d->mac_addr[5]);
    RtwRegULong(Ctx, L"EfuseAutoload", (ULONG)d->efuse_valid);
    RtwRegULong(Ctx, L"EfuseRfeType", d->rfe_type);
    RtwRegULong(Ctx, L"EfuseXtalCap", d->xtal_cap);
    RtwRegString(Ctx, L"EfuseCountry", L"%02X %02X", d->country[0], d->country[1]);
    RtwRegString(Ctx, L"EfuseSecure", L"%02X %02X (FF FF: no secure boot)", d->efuse_sec[0], d->efuse_sec[1]);
    RtwRegULong(Ctx, L"EfusePowerK", (ULONG)d->power_k_valid);
}

static VOID
RecordSnapshot(_In_ PRTW_DEVICE_CONTEXT Ctx, _In_ PCWSTR Name)
{
    rtw_snapshot s;

    /* after a failure: what the core saved before it powered the MAC off */
    if (Ctx->Core.fail_snap_valid) {
        s = Ctx->Core.fail_snap;
    } else {
        rtw_core_snapshot(&Ctx->Core, &s);
    }
    RtwRegString(Ctx, Name,
                 L"pw %08X pwrst %08X plat %08X fw %08X dmac %08X cmac %08X hci %08X fc %08X "
                 L"init1 %08X stop1 %08X busy1 %08X ch12 %08X rxq %08X rpq %08X pub %08X/%08X wde %08X ple %08X",
                 s.sys_pw_ctrl, s.ic_pwr_state, s.platform_enable, s.wcpu_fw_ctrl, s.dmac_func_en,
                 s.cmac_func_en, s.hci_func_en, s.hci_fc_ctrl, s.pcie_init_cfg1, s.pcie_dma_stop1,
                 s.pcie_dma_busy1, s.ch12_idx, s.rxq_idx, s.rpq_idx, s.pub_page_info1, s.pub_page_info2,
                 s.wde_ini, s.ple_ini);
}

/* ------------------------------------------------------------ DMA memory */

#define RTW_W1_RING_STRIDE  4096u   /* every ring 4 KiB aligned (256 is what the chip needs) */

static NTSTATUS
AllocDma(_In_ PRTW_DEVICE_CONTEXT Ctx)
{
    rtw_dev *d = &Ctx->Core;
    PHYSICAL_ADDRESS la;
    PUCHAR va;
    ULONG i, ch, n, slot = 0, below4g = 1;
    NTSTATUS status;

    /* BD rings: seven TX (ACH0..3, CH8, CH9, CH12) and RXQ, RPQ */
    n = RTW89_TXCH_NUM + RTW89_RXCH_NUM;
    status = WdfCommonBufferCreate(Ctx->Dma, n * RTW_W1_RING_STRIDE, WDF_NO_OBJECT_ATTRIBUTES, &Ctx->BdRings);
    if (!NT_SUCCESS(status)) {
        Ctx->BdRings = NULL;
        return status;
    }
    va = (PUCHAR)WdfCommonBufferGetAlignedVirtualAddress(Ctx->BdRings);
    la = WdfCommonBufferGetAlignedLogicalAddress(Ctx->BdRings);
    RtlZeroMemory(va, n * RTW_W1_RING_STRIDE);
    if (la.QuadPart & 0xFF) {
        return STATUS_DATATYPE_MISALIGNMENT;
    }
    for (ch = 0; ch < RTW89_TXCH_NUM; ch++, slot++) {
        if (!(RTW_TXCH_USED_MASK & BIT(ch))) {
            continue;
        }
        d->tx[ch].va = va + slot * RTW_W1_RING_STRIDE;
        d->tx[ch].dma = (u64)la.QuadPart + slot * RTW_W1_RING_STRIDE;
        d->tx[ch].len = RTW_TXBD_NUM;
    }
    for (ch = 0; ch < RTW89_RXCH_NUM; ch++, slot++) {
        d->rx[ch].va = va + slot * RTW_W1_RING_STRIDE;
        d->rx[ch].dma = (u64)la.QuadPart + slot * RTW_W1_RING_STRIDE;
        d->rx[ch].len = (u16)(ch == RTW89_RXCH_RPQ && Ctx->RxBdNum > RTW_W1_RPQ_BDS ? RTW_W1_RPQ_BDS : Ctx->RxBdNum);
        d->rx[ch].rx_va = Ctx->RxVa[ch];
        d->rx[ch].rx_dma = Ctx->RxDma[ch];
        d->rx[ch].rx_buf_size = RTW_RX_BUF_SIZE;
    }
    if ((u64)la.QuadPart + n * RTW_W1_RING_STRIDE > 0x100000000ull) {
        below4g = 0;
    }

    /* firmware command slots */
    status = WdfCommonBufferCreate(Ctx->Dma, RTW_H2C_SLOTS * RTW_H2C_SLOT_SIZE, WDF_NO_OBJECT_ATTRIBUTES,
                                   &Ctx->H2cBuf);
    if (!NT_SUCCESS(status)) {
        Ctx->H2cBuf = NULL;
        return status;
    }
    d->h2c_va = (u8 *)WdfCommonBufferGetAlignedVirtualAddress(Ctx->H2cBuf);
    d->h2c_dma = (u64)WdfCommonBufferGetAlignedLogicalAddress(Ctx->H2cBuf).QuadPart;
    RtlZeroMemory(d->h2c_va, RTW_H2C_SLOTS * RTW_H2C_SLOT_SIZE);
    if (d->h2c_dma + RTW_H2C_SLOTS * RTW_H2C_SLOT_SIZE > 0x100000000ull) {
        below4g = 0;
    }

    /* one buffer per RX BD */
    for (ch = 0; ch < RTW89_RXCH_NUM; ch++) {
        for (i = 0; i < d->rx[ch].len; i++) {
            status = WdfCommonBufferCreate(Ctx->Dma, RTW_RX_BUF_SIZE, WDF_NO_OBJECT_ATTRIBUTES,
                                           &Ctx->RxBuf[ch][i]);
            if (!NT_SUCCESS(status)) {
                Ctx->RxBuf[ch][i] = NULL;
                if (i < 64 && i < Ctx->RxBdNum) {
                    return status;
                }
                d->rx[ch].len = (u16)i;     /* memory in pieces: a shorter ring works too */
                break;
            }
            Ctx->RxVa[ch][i] = (u8 *)WdfCommonBufferGetAlignedVirtualAddress(Ctx->RxBuf[ch][i]);
            Ctx->RxDma[ch][i] = (u64)WdfCommonBufferGetAlignedLogicalAddress(Ctx->RxBuf[ch][i]).QuadPart;
            RtlZeroMemory(Ctx->RxVa[ch][i], RTW_RX_BUF_SIZE);
            if (Ctx->RxDma[ch][i] + RTW_RX_BUF_SIZE > 0x100000000ull) {
                below4g = 0;
            }
        }
    }

    RtwRegString(Ctx, L"W1Dma", L"rings 0x%I64X (%u x 4 KiB), H2C 0x%I64X (%u x %u B), RX %u + %u x %u B, below 4G %u",
                 la.QuadPart, n, d->h2c_dma, RTW_H2C_SLOTS, RTW_H2C_SLOT_SIZE, d->rx[RTW89_RXCH_RXQ].len,
                 d->rx[RTW89_RXCH_RPQ].len, RTW_RX_BUF_SIZE, below4g);
    /* the PCIe address registers take 36 bits; the 32-bit profile keeps everything below 4 GiB */
    return STATUS_SUCCESS;
}

static VOID
FreeDma(_In_ PRTW_DEVICE_CONTEXT Ctx)
{
    ULONG ch, i;

    for (ch = 0; ch < RTW89_RXCH_NUM; ch++) {
        for (i = 0; i < RTW_W1_RXBD_MAX; i++) {
            if (Ctx->RxBuf[ch][i] != NULL) {
                WdfObjectDelete(Ctx->RxBuf[ch][i]);
                Ctx->RxBuf[ch][i] = NULL;
                Ctx->RxVa[ch][i] = NULL;
            }
        }
    }
    if (Ctx->H2cBuf != NULL) {
        WdfObjectDelete(Ctx->H2cBuf);
        Ctx->H2cBuf = NULL;
    }
    if (Ctx->BdRings != NULL) {
        WdfObjectDelete(Ctx->BdRings);
        Ctx->BdRings = NULL;
    }
    RtlZeroMemory(Ctx->Core.tx, sizeof(Ctx->Core.tx));
    RtlZeroMemory(Ctx->Core.rx, sizeof(Ctx->Core.rx));
    Ctx->Core.h2c_va = NULL;
}

/* -------------------------------------------------------------------- W1 */

VOID
RtwW1Run(_In_ PRTW_DEVICE_CONTEXT Ctx)
{
    rtw_dev *d = &Ctx->Core;
    ULONG n;
    u64 t0;
    int ret;
    NTSTATUS status;

    PAGED_CODE();

    if (Ctx->Stage < RTW_STAGE_W1) {
        RtwRegString(Ctx, L"W1State", L"skipped (StopAfter = probe)");
        return;
    }
    if (!Ctx->ChipAlive || Ctx->Dma == NULL || !Ctx->FwSelected) {
        RtwRegString(Ctx, L"W1State", L"skipped: %s", !Ctx->ChipAlive ? L"chip not readable"
                                                   : (Ctx->Dma == NULL ? L"no DMA enabler" : L"no firmware for this cut"));
        return;
    }

    RtwRegString(Ctx, L"W1State", L"running");
    RtwRegString(Ctx, L"W1Error", L"");

    if (!NT_SUCCESS(RtwRegQueryULong(Ctx, L"RxBdNum", &n)) || n < RTW_W1_RXBD_MIN || n > RTW_W1_RXBD_MAX) {
        n = Ctx->SpeedUp ? RTW_W1_RXBD_MAX : RTW_W1_RXBD_DEFAULT;
    }
    Ctx->RxBdNum = n;

    rtw_core_init(d, &RtwHalOps, Ctx);
    d->efuse_phy = Ctx->EfusePhy;
    d->efuse_log = Ctx->EfuseLog;
    d->fw_image = Ctx->FwFile + Ctx->FwImageOffset;
    d->fw_image_len = Ctx->FwImageLen;
    d->fw_file = Ctx->FwFile;           /* W3 reads the BB/RF table elements from it */
    d->fw_file_len = Ctx->FwFileLen;
    if (rtwfw_sections(d->fw_image, d->fw_image_len, &d->fw) != RTWFW_OK) {
        RtwRegString(Ctx, L"W1State", L"failed: firmware image layout (rtwfw error %d)", d->fw.err);
        return;
    }
    RtwRegString(Ctx, L"FwPlan", L"header %u bytes (sent %u), %u sections: %u/%u/%u bytes", d->fw.hdr_len,
                 d->fw.send_hdr_len, d->fw.sections, d->fw.section[0].len,
                 d->fw.sections > 1 ? d->fw.section[1].len : 0, d->fw.sections > 2 ? d->fw.section[2].len : 0);

    status = AllocDma(Ctx);
    RtwRegULong(Ctx, L"W1DmaStatus", (ULONG)status);
    if (!NT_SUCCESS(status)) {
        RtwRegString(Ctx, L"W1State", L"failed: DMA memory 0x%08X", status);
        FreeDma(Ctx);
        return;
    }

    /* config space for the PHY rate and L1 bytes (rtw89_pci_auto_refclk_cal) */
    status = WdfFdoQueryForInterface(Ctx->Device, &GUID_BUS_INTERFACE_STANDARD, (PINTERFACE)&Ctx->Bus,
                                     sizeof(Ctx->Bus), 1, NULL);
    Ctx->BusValid = NT_SUCCESS(status);

    t0 = HalTime(Ctx);
    RtwRegString(Ctx, L"LastStep", L"W1 chip setup");
    ret = rtw_core_chip_setup(d);
    RecordResult(Ctx, L"ChipSetupStatus", ret);
    RtwRegULong(Ctx, L"FwDlTries", d->fwdl_tries);
    RtwRegULong(Ctx, L"FwDlStatus", d->fwdl_status);
    RtwRegULong(Ctx, L"H2cSent", d->h2c_sent);
    RtwRegULong(Ctx, L"ChipSetupMs", (ULONG)((HalTime(Ctx) - t0) / 1000));
    if (ret != RTW_OK) {
        if (d->fw_pc[0] != 0) {
            RtwRegString(Ctx, L"FwPc", L"%08X %08X %08X %08X", d->fw_pc[0], d->fw_pc[1], d->fw_pc[2], d->fw_pc[3]);
        }
        RecordSnapshot(Ctx, L"W1Regs");
        RtwRegString(Ctx, L"W1State", L"failed in chip setup (MAC powered off)");
        goto out;
    }
    RecordEfuse(Ctx);

    RtwRegString(Ctx, L"LastStep", L"W1 MAC init");
    t0 = HalTime(Ctx);
    ret = rtw_core_start(d);
    RecordResult(Ctx, L"MacInitStatus", ret);
    RtwRegULong(Ctx, L"FwDlTries", d->fwdl_tries);
    RtwRegULong(Ctx, L"H2cSent", d->h2c_sent);
    RtwRegULong(Ctx, L"MacInitMs", (ULONG)((HalTime(Ctx) - t0) / 1000));
    RtwRegString(Ctx, L"HfcPages", L"public %u (g0 used %u, g1 used %u), ACH0 aval %u, CH8 aval %u",
                 d->hfc.pub_aval, d->hfc.g0_used, d->hfc.g1_used, d->hfc.ch_aval[0], d->hfc.ch_aval[8]);
    RecordSnapshot(Ctx, L"W1Regs");
    if (ret != RTW_OK) {
        if (d->fw_pc[0] != 0) {
            RtwRegString(Ctx, L"FwPc", L"%08X %08X %08X %08X", d->fw_pc[0], d->fw_pc[1], d->fw_pc[2], d->fw_pc[3]);
        }
        RtwRegString(Ctx, L"W1State", L"failed in MAC init (MAC powered off)");
        goto out;
    }
    RtwRegString(Ctx, L"W1State", L"mac init done");

out:
    /* W2 continues from here when it is the stop point; W1 ends powered off. */
    if (Ctx->Stage == RTW_STAGE_W1 || ret != RTW_OK) {
        rtw_core_stop(d);
        RtwRegString(Ctx, L"PowerState", L"%s", d->powered ? L"on" : L"off");
    }
    if (Ctx->BusValid) {
        Ctx->Bus.InterfaceDereference(Ctx->Bus.Context);
        Ctx->BusValid = FALSE;
    }
    if (!d->powered) {
        FreeDma(Ctx);
    }
}

VOID
RtwW1Release(_In_ PRTW_DEVICE_CONTEXT Ctx)
{
    PAGED_CODE();

    if (Ctx->Core.ops != NULL && Ctx->Core.powered) {
        rtw_core_stop(&Ctx->Core);
    }
    FreeDma(Ctx);
}
