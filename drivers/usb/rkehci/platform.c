/*
 * platform.c - settings, the start guard, and what has to be true before
 * the first register access
 *
 * A register access to a USB host whose clock is gated never completes and
 * takes every CPU with it (seen with rkohci on the RK3588). So the clock
 * gates and resets of the host are read first, and the start fails (Code
 * 10) when one is wrong. Offsets and bits: Linux clk-rk3588.c, clk-rk3568.c,
 * rst-rk3588.c, phy-rockchip-inno-usb2.c.
 *
 * Settings, REG_DWORD, in HKLM\SYSTEM\CurrentControlSet\Services\rkehci\
 * Parameters for every host, or in the device's Device Parameters for one
 * (that one wins):
 *
 *  Disable            1: fail the start before anything is mapped.
 *  ProbeOnly          1: only the checks here, then fail the start.
 *  SkipPlatformCheck  1: no checks (another SoC).
 *  IgnoreOverCurrent  1: do not report over-current (a board whose
 *                        over-current input is not wired).
 *  DiagRegistry       1: write the Probe* values at start and the Diag*
 *                        counters once a second to Device Parameters.
 *  NoStartGuard       1: no start guard.
 *
 * The start guard: StartAttempts in Device Parameters is raised and flushed
 * before the controller is touched and set back to 0 after 30 seconds, or
 * at a clean stop. At 3, that is after three starts that all ended in a
 * crash or a hang, the driver refuses to start, so that a bad driver cannot
 * keep a board from booting. Set it to 0 to try again. (Shutting Windows
 * down within the 30 seconds counts as well.)
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "rkehci.h"

#define RK3588_EHCI0_BASE       0xFC800000ULL
#define RK3588_EHCI1_BASE       0xFC880000ULL
#define RK3588_CRU_BASE         0xFD7C0000ULL
#define RK3588_GATE_CON42       0x08A8
#define RK3588_SOFTRST_CON42    0x0AA8
#define RK3588_SOFTRST_CON43    0x0AAC
#define RK3588_PMU1CRU_BASE     0xFD7F0000ULL
#define RK3588_PMU1_SOFTRST_CON04 0x0A10
#define RK3588_U2PHY2_GRF       0xFD5D8000ULL
#define RK3588_U2PHY3_GRF       0xFD5DC000ULL
#define RK3588_U2PHY_CON0       0x0000          /* bit 0: clkout_ctl, off */
#define RK3588_U2PHY_CON2       0x0008          /* bit 2 phy_sus, bit 13 SIDDQ */

#define RK3566_EHCI0_BASE       0xFD800000ULL
#define RK3566_EHCI1_BASE       0xFD880000ULL
#define RK3566_CRU_BASE         0xFDD20000ULL
#define RK3566_GATE_CON16       0x0340          /* 1 hclk_usb, 2 pclk_usb, 12..15 the two hosts */
#define RK3566_SOFTRST_CON14    0x0438          /* 4..6 host 0, 7..9 host 1 */

/* ProbeResult */
#define PROBE_ROOT_GATED        0x0001u
#define PROBE_HOST_GATED        0x0002u
#define PROBE_HOST_RESET        0x0008u
#define PROBE_PHY_RESET         0x0010u
#define PROBE_PHY_SIDDQ         0x0020u
#define PROBE_PHY_SUSPENDED     0x0040u
#define PROBE_PHY_CLKOUT_FIXED  0x0100u         /* it was off, and was switched on */
#define PROBE_UNKNOWN_BASE      0x8000u

/* ---- Registry ---- */

static ULONG
RkEhciSetting(WDFKEY DriverKey, WDFKEY DeviceKey, PCWSTR Name)
{
    UNICODE_STRING n;
    ULONG v = 0, t;

    RtlInitUnicodeString(&n, Name);
    if (DriverKey != NULL && NT_SUCCESS(WdfRegistryQueryULong(DriverKey, &n, &t)))
        v = t;
    if (DeviceKey != NULL && NT_SUCCESS(WdfRegistryQueryULong(DeviceKey, &n, &t)))
        v = t;
    return v;
}

VOID
RkEhciReadConfig(PRKEHCI Hc)
{
    WDFKEY drv = NULL, dev = NULL;

    if (!NT_SUCCESS(WdfDriverOpenParametersRegistryKey(WdfGetDriver(), KEY_READ,
                                                        WDF_NO_OBJECT_ATTRIBUTES, &drv)))
        drv = NULL;
    if (!NT_SUCCESS(WdfDeviceOpenRegistryKey(Hc->Device, PLUGPLAY_REGKEY_DEVICE, KEY_READ,
                                             WDF_NO_OBJECT_ATTRIBUTES, &dev)))
        dev = NULL;

    Hc->CfgDisable = RkEhciSetting(drv, dev, L"Disable");
    Hc->CfgProbeOnly = RkEhciSetting(drv, dev, L"ProbeOnly");
    Hc->CfgSkipPlatformCheck = RkEhciSetting(drv, dev, L"SkipPlatformCheck");
    Hc->CfgDiagRegistry = RkEhciSetting(drv, dev, L"DiagRegistry");
    Hc->CfgNoStartGuard = RkEhciSetting(drv, dev, L"NoStartGuard");
    Hc->Core.IgnoreOverCurrent = RkEhciSetting(drv, dev, L"IgnoreOverCurrent") != 0;

    if (dev != NULL)
        WdfRegistryClose(dev);
    if (drv != NULL)
        WdfRegistryClose(drv);
}

static VOID
RkEhciWriteValue(PRKEHCI Hc, PCWSTR Name, ULONG Value, BOOLEAN Flush)
{
    WDFKEY key;
    UNICODE_STRING n;

    if (!NT_SUCCESS(WdfDeviceOpenRegistryKey(Hc->Device, PLUGPLAY_REGKEY_DEVICE,
                                             KEY_SET_VALUE, WDF_NO_OBJECT_ATTRIBUTES, &key)))
        return;
    RtlInitUnicodeString(&n, Name);
    (VOID)WdfRegistryAssignULong(key, &n, Value);
    if (Flush)
        (VOID)ZwFlushKey(WdfRegistryWdmGetHandle(key));
    WdfRegistryClose(key);
}

/* A value for the board tester: Device Parameters and the debugger. */
VOID
RkEhciReport(PRKEHCI Hc, PCWSTR Name, ULONG Value, BOOLEAN Flush)
{
    if (!Hc->CfgDiagRegistry && !Hc->CfgProbeOnly && !Hc->ReportNow)
        return;
    DbgPrintEx(DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL, "rkehci %I64x: %ws = 0x%08x\n",
               Hc->RegsPa, Name, Value);
    RkEhciWriteValue(Hc, Name, Value, Flush);
}

NTSTATUS
RkEhciStartGuard(PRKEHCI Hc)
{
    WDFKEY key;
    UNICODE_STRING n;
    ULONG attempts = 0;

    Hc->RunningMs = 0;
    Hc->GuardSet = FALSE;
    if (Hc->CfgNoStartGuard)
        return STATUS_SUCCESS;
    if (NT_SUCCESS(WdfDeviceOpenRegistryKey(Hc->Device, PLUGPLAY_REGKEY_DEVICE, KEY_READ,
                                            WDF_NO_OBJECT_ATTRIBUTES, &key))) {
        RtlInitUnicodeString(&n, L"StartAttempts");
        if (!NT_SUCCESS(WdfRegistryQueryULong(key, &n, &attempts)))
            attempts = 0;
        WdfRegistryClose(key);
    }
    if (attempts >= RKEHCI_MAX_ATTEMPTS) {
        DbgPrintEx(DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL,
                   "rkehci %I64x: the last %lu starts did not survive, not starting\n",
                   Hc->RegsPa, attempts);
        return STATUS_DEVICE_HARDWARE_ERROR;
    }
    Hc->GuardSet = TRUE;
    RkEhciWriteValue(Hc, L"StartAttempts", attempts + 1, TRUE);
    return STATUS_SUCCESS;
}

VOID
RkEhciClearGuard(PRKEHCI Hc)
{
    if (!Hc->GuardSet)
        return;
    Hc->GuardSet = FALSE;
    RkEhciWriteValue(Hc, L"StartAttempts", 0, TRUE);
}

VOID
RkEhciEvtReportWork(WDFWORKITEM WorkItem)
{
    PRKEHCI Hc = RkEhciFdoContext(WdfWorkItemGetParentObject(WorkItem))->Hc;

    if (Hc->RunningMs >= RKEHCI_SAFE_MS)
        RkEhciClearGuard(Hc);
    if (!Hc->CfgDiagRegistry)
        return;
    RkEhciReport(Hc, L"DiagIsrCount", Hc->IsrCount, FALSE);
    RkEhciReport(Hc, L"DiagIsrMaxPerSecond", Hc->IsrMaxPerSecond, FALSE);
    RkEhciReport(Hc, L"DiagIsrLastStatus", Hc->IsrLastStatus, FALSE);
    RkEhciReport(Hc, L"DiagStorm", Hc->Storm, FALSE);
    RkEhciReport(Hc, L"DiagHandoffs", Hc->Core.Handoffs, FALSE);
    RkEhciReport(Hc, L"DiagLostDoorbells", Hc->Core.LostDoorbells, FALSE);
    RkEhciReport(Hc, L"DiagErrors", Hc->Core.Errors, FALSE);
    RkEhciReport(Hc, L"DiagLastErrorToken", Hc->Core.LastErrorToken, TRUE);
}

/* ---- The checks ---- */

static BOOLEAN
RkEhciPeek(ULONGLONG Page, ULONG Offset, ULONG *Value)
{
    PHYSICAL_ADDRESS pa;
    PUCHAR va;

    pa.QuadPart = (LONGLONG)Page;
    va = (PUCHAR)MmMapIoSpaceEx(pa, PAGE_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    if (va == NULL)
        return FALSE;
    *Value = READ_REGISTER_ULONG((volatile ULONG *)(va + Offset));
    MmUnmapIoSpace(va, PAGE_SIZE);
    return TRUE;
}

static NTSTATUS
RkEhciCheck3588(PRKEHCI Hc, ULONG Idx, ULONG *Result)
{
    ULONGLONG grf = Idx ? RK3588_U2PHY3_GRF : RK3588_U2PHY2_GRF;
    ULONG gate, srst42, srst43, pmu, con0, con2, r = 0;

    if (!RkEhciPeek(RK3588_CRU_BASE, RK3588_GATE_CON42, &gate) ||
        !RkEhciPeek(RK3588_CRU_BASE, RK3588_SOFTRST_CON42, &srst42) ||
        !RkEhciPeek(RK3588_CRU_BASE, RK3588_SOFTRST_CON43, &srst43) ||
        !RkEhciPeek(RK3588_PMU1CRU_BASE, RK3588_PMU1_SOFTRST_CON04, &pmu) ||
        !RkEhciPeek(grf, RK3588_U2PHY_CON0, &con0) ||
        !RkEhciPeek(grf, RK3588_U2PHY_CON2, &con2))
        return STATUS_INSUFFICIENT_RESOURCES;

    if (gate & 0x000F)                      /* aclk/hclk_usb_root, aclk/hclk_usb */
        r |= PROBE_ROOT_GATED;
    if (gate & (3u << (10 + 2 * Idx)))      /* hclk_host<n>, hclk_host_arb<n> */
        r |= PROBE_HOST_GATED;
    if ((srst42 & (3u << (10 + 2 * Idx))) || (srst43 & (1u << (1 + Idx))))
        r |= PROBE_HOST_RESET;
    if (pmu & (1u << (9 + Idx)))            /* SRST_OTGPHY_U2_<2 + n> */
        r |= PROBE_PHY_RESET;
    if (con2 & (1u << 13))
        r |= PROBE_PHY_SIDDQ;
    if (con2 & (1u << 2))
        r |= PROBE_PHY_SUSPENDED;

    /*
     * The PHY's clock output, which Linux keeps on for this host. Off, it
     * may stop when a port suspends. 2 ms is Linux's wait for it.
     */
    if (!r && (con0 & 1) && !Hc->CfgProbeOnly) {
        PHYSICAL_ADDRESS pa;
        PUCHAR va;

        pa.QuadPart = (LONGLONG)grf;
        va = (PUCHAR)MmMapIoSpaceEx(pa, PAGE_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
        if (va == NULL)
            return STATUS_INSUFFICIENT_RESOURCES;
        WRITE_REGISTER_ULONG((volatile ULONG *)(va + RK3588_U2PHY_CON0), 1u << 16);
        MmUnmapIoSpace(va, PAGE_SIZE);
        EhciOsSleepMs(Hc, 2);
        r |= PROBE_PHY_CLKOUT_FIXED;
    }
    Hc->ReportNow = (r & ~PROBE_PHY_CLKOUT_FIXED) != 0;
    RkEhciReport(Hc, L"ProbeGate", gate, FALSE);
    RkEhciReport(Hc, L"ProbeReset", srst42, FALSE);
    RkEhciReport(Hc, L"ProbeReset2", srst43, FALSE);
    RkEhciReport(Hc, L"ProbePhyReset", pmu, FALSE);
    RkEhciReport(Hc, L"ProbePhyCon0", con0, FALSE);
    RkEhciReport(Hc, L"ProbePhyCon2", con2, FALSE);
    *Result = r;
    return STATUS_SUCCESS;
}

static NTSTATUS
RkEhciCheck3566(PRKEHCI Hc, ULONG Idx, ULONG *Result)
{
    ULONG gate, srst, r = 0;

    if (!RkEhciPeek(RK3566_CRU_BASE, RK3566_GATE_CON16, &gate) ||
        !RkEhciPeek(RK3566_CRU_BASE, RK3566_SOFTRST_CON14, &srst))
        return STATUS_INSUFFICIENT_RESOURCES;
    if (gate & 0x0006)
        r |= PROBE_ROOT_GATED;
    if (gate & (3u << (12 + 2 * Idx)))
        r |= PROBE_HOST_GATED;
    if (srst & (7u << (4 + 3 * Idx)))
        r |= PROBE_HOST_RESET;
    Hc->ReportNow = r != 0;
    RkEhciReport(Hc, L"ProbeGate", gate, FALSE);
    RkEhciReport(Hc, L"ProbeReset", srst, FALSE);
    *Result = r;
    return STATUS_SUCCESS;
}

NTSTATUS
RkEhciPlatformCheck(PRKEHCI Hc)
{
    ULONG result = PROBE_UNKNOWN_BASE;
    NTSTATUS status = STATUS_SUCCESS;

    switch (Hc->RegsPa) {
    case RK3588_EHCI0_BASE:
    case RK3588_EHCI1_BASE:
        status = RkEhciCheck3588(Hc, Hc->RegsPa == RK3588_EHCI1_BASE, &result);
        break;
    case RK3566_EHCI0_BASE:
    case RK3566_EHCI1_BASE:
        status = RkEhciCheck3566(Hc, Hc->RegsPa == RK3566_EHCI1_BASE, &result);
        break;
    default:
        Hc->ReportNow = TRUE;
        break;
    }
    if (NT_SUCCESS(status)) {
        RkEhciReport(Hc, L"ProbeResult", result, TRUE);
        if (result & ~PROBE_PHY_CLKOUT_FIXED)
            status = STATUS_DEVICE_POWER_FAILURE;
    }
    Hc->ReportNow = FALSE;
    return status;
}
