/*
 * platform.c - what has to be true before the first OHCI register access,
 * and the registry switches that keep the driver off the hardware
 *
 * An OHCI register access on the RK3588 whose clock is not running never
 * completes: the bus transaction stalls, and every CPU with it. No
 * bugcheck, no KD break-in. That is what the first version of this driver
 * did to the TaishanPi 4M the moment it loaded. So before the controller
 * is touched, this file reads (and only reads, unless told otherwise) the
 * registers that decide whether the access can complete:
 *
 *  CRU CLKGATE_CON42/43   aclk/hclk_usb(_root), hclk_host<n>,
 *                         hclk_host_arb<n>, utmi_ohci_clk48_host<n>
 *                         (clk-rk3588.c, RK3588.h; a set bit gates)
 *  CRU SOFTRST_CON42/43   the same blocks' resets (a set bit asserts)
 *  PMU1CRU SOFTRST_CON04  SRST_OTGPHY_U2_<n> (rst-rk3588.c)
 *  USB2PHY GRF CON0 bit 0 clkout_ctl: phy-rockchip-inno-usb2.c clears it
 *                         when ohci-platform enables the <&u2phy2/3>
 *                         clock; set, the PHY may stop its PLL (and the
 *                         OHCI 48 MHz clock) whenever the port suspends
 *  USB2PHY GRF CON2       bit 13 SIDDQ (analog off), bit 2 phy_sus
 *
 * clkout_ctl is the one this driver fixes itself (as Linux does by holding
 * the PHY clock), unless PhyClockOn is 0. Anything else wrong fails the
 * start (Code 10) and writes every value to the registry.
 *
 * Switches (REG_DWORD), in HKLM\SYSTEM\CurrentControlSet\Services\rkohci\
 * Parameters for both controllers, or in the device's Device Parameters
 * key for one (that one wins):
 *
 *  Disable            1: fail the start before any register is mapped.
 *  DiagRegistry       1: write the Probe* values, ProbeStage (flushed
 *                        before each step that can stall) and, once a
 *                        second, the Diag* counters and DiagPortHistory
 *                        to Device Parameters. Off by default.
 *  BringUp            1: board bring-up. Implies DiagRegistry and makes
 *                        ProbeOnly count; without it ProbeOnly is ignored
 *                        (a bring-up package set ProbeOnly = 1 by default).
 *  ProbeOnly          1: the checks above, read-only; fail the start.
 *                     2: also apply the PHY clock fix and read the OHCI
 *                        registers once each; fail the start.
 *  PhyClockOn         0: never write the PHY GRF (default 1).
 *  SkipPlatformCheck  1: none of the checks (another SoC).
 *
 * Registry values also go to the debugger (DbgPrintEx, IHVDRIVER, error
 * level) when they are written.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "rkohci.h"

#define RK3588_OHCI0_BASE       0xFC840000ULL
#define RK3588_OHCI1_BASE       0xFC8C0000ULL

#define RK3588_CRU_BASE         0xFD7C0000ULL
#define CRU_GATE_CON42          0x08A8
#define CRU_GATE_CON43          0x08AC
#define CRU_SOFTRST_CON42       0x0AA8
#define CRU_SOFTRST_CON43       0x0AAC

#define RK3588_PMU1CRU_BASE     0xFD7F0000ULL
#define PMU1CRU_SOFTRST_CON04   0x0A10

#define RK3588_U2PHY2_GRF       0xFD5D8000ULL   /* usb_host0: OHC0, EHC0 */
#define RK3588_U2PHY3_GRF       0xFD5DC000ULL   /* usb_host1: OHC1, EHC1 */
#define U2PHY_GRF_CON0          0x0000
#define U2PHY_GRF_CON2          0x0008
#define U2PHY_GRF_LS            0x00C0          /* host port utmi_ls, bits 10:9 */
#define U2PHY_CON0_CLKOUT_OFF   (1u << 0)
#define U2PHY_CON2_PHY_SUS      (1u << 2)
#define U2PHY_CON2_SIDDQ        (1u << 13)

#define CRU_GATE42_USB_ROOT     0x000Fu         /* aclk/hclk_usb_root, aclk/hclk_usb */

/* Map one page of device memory, read-write, uncached. */
static PUCHAR
OhciMapPage(ULONGLONG Pa)
{
    PHYSICAL_ADDRESS p;

    p.QuadPart = (LONGLONG)Pa;
    return (PUCHAR)MmMapIoSpaceEx(p, PAGE_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
}

static ULONG
OhciPeek(PUCHAR Va, ULONG Off)
{
    return READ_REGISTER_ULONG((volatile ULONG *)(Va + Off));
}

/* ---- Registry ---- */

static BOOLEAN
OhciQueryDword(WDFKEY Key, PCWSTR Name, ULONG *Value)
{
    UNICODE_STRING n;

    if (Key == NULL)
        return FALSE;
    RtlInitUnicodeString(&n, Name);
    return NT_SUCCESS(WdfRegistryQueryULong(Key, &n, Value));
}

static ULONG
OhciSetting(WDFKEY DriverKey, WDFKEY DeviceKey, PCWSTR Name, ULONG Default)
{
    ULONG v = Default;

    (VOID)OhciQueryDword(DriverKey, Name, &v);
    (VOID)OhciQueryDword(DeviceKey, Name, &v);
    return v;
}

VOID
OhciReadConfig(POHCI_CONTROLLER Hc)
{
    WDFKEY drv = NULL, dev = NULL;

    if (!NT_SUCCESS(WdfDriverOpenParametersRegistryKey(WdfGetDriver(), KEY_READ,
                                                        WDF_NO_OBJECT_ATTRIBUTES, &drv)))
        drv = NULL;
    if (!NT_SUCCESS(WdfDeviceOpenRegistryKey(Hc->Device, PLUGPLAY_REGKEY_DEVICE, KEY_READ,
                                             WDF_NO_OBJECT_ATTRIBUTES, &dev)))
        dev = NULL;

    Hc->CfgDisable = OhciSetting(drv, dev, L"Disable", 0);
    Hc->CfgBringUp = OhciSetting(drv, dev, L"BringUp", 0);
    Hc->CfgDiagRegistry = Hc->CfgBringUp || OhciSetting(drv, dev, L"DiagRegistry", 0);
    Hc->CfgProbeOnly = Hc->CfgBringUp ? OhciSetting(drv, dev, L"ProbeOnly", 0) : 0;
    Hc->CfgPhyClockOn = OhciSetting(drv, dev, L"PhyClockOn", 1);
    Hc->CfgSkipPlatformCheck = OhciSetting(drv, dev, L"SkipPlatformCheck", 0);

    if (dev != NULL)
        WdfRegistryClose(dev);
    if (drv != NULL)
        WdfRegistryClose(drv);
}

/* One Probe* value in Device Parameters and on the debugger. */
VOID
OhciReport(POHCI_CONTROLLER Hc, PCWSTR Name, ULONG Value, BOOLEAN Flush)
{
    WDFKEY key;
    UNICODE_STRING n;

    if (!Hc->CfgDiagRegistry && !Hc->ReportNow)
        return;
    DbgPrintEx(DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL, "rkohci %I64x: %ws = 0x%08x\n",
               Hc->RegsPa, Name, Value);
    if (!NT_SUCCESS(WdfDeviceOpenRegistryKey(Hc->Device, PLUGPLAY_REGKEY_DEVICE,
                                             KEY_SET_VALUE, WDF_NO_OBJECT_ATTRIBUTES, &key)))
        return;
    RtlInitUnicodeString(&n, Name);
    (VOID)WdfRegistryAssignULong(key, &n, Value);
    if (Flush)
        (VOID)ZwFlushKey(WdfRegistryWdmGetHandle(key));
    WdfRegistryClose(key);
}

/*
 * DiagPortHistory: the port event ring, oldest first, as REG_BINARY pairs
 * of little-endian ULONGs (event, HcRhPortStatus); see OHCI_HIST_*.
 */
static VOID
OhciReportHistory(POHCI_CONTROLLER Hc)
{
    ULONG ring[OHCI_HIST_COUNT][2];
    ULONG next = (ULONG)Hc->HistNext, n, i, j;
    UNICODE_STRING name;
    WDFKEY key;

    if (!Hc->CfgDiagRegistry)
        return;
    n = min(next, (ULONG)OHCI_HIST_COUNT);
    if (n == 0)
        return;
    for (i = 0; i < n; i++) {
        j = (next - n + i) % OHCI_HIST_COUNT;
        ring[i][0] = Hc->Hist[j][0];
        ring[i][1] = Hc->Hist[j][1];
    }
    if (!NT_SUCCESS(WdfDeviceOpenRegistryKey(Hc->Device, PLUGPLAY_REGKEY_DEVICE,
                                             KEY_SET_VALUE, WDF_NO_OBJECT_ATTRIBUTES, &key)))
        return;
    RtlInitUnicodeString(&name, L"DiagPortHistory");
    (VOID)WdfRegistryAssignValue(key, &name, REG_BINARY, n * sizeof(ring[0]), ring);
    WdfRegistryClose(key);
}

/* Before a step that can stall the bus: on disk before it is tried. */
VOID
OhciStage(POHCI_CONTROLLER Hc, ULONG Stage)
{
    Hc->Stage = Stage;
    OhciReport(Hc, L"ProbeStage", Stage, TRUE);
}

/*
 * Once a second from the watchdog: the last stage and the interrupt
 * counters, flushed, so they survive a hang that comes later.
 */
VOID
OhciEvtReportWork(WDFWORKITEM WorkItem)
{
    POHCI_CONTROLLER Hc = OhciFdoContext(WdfWorkItemGetParentObject(WorkItem))->Hc;

    OhciReport(Hc, L"DiagIsrCount", Hc->IsrCount, FALSE);
    OhciReport(Hc, L"DiagIsrUnclaimed", Hc->IsrUnclaimed, FALSE);
    OhciReport(Hc, L"DiagIsrMaxPerSecond", Hc->IsrMaxPerSecond, FALSE);
    OhciReport(Hc, L"DiagIsrLastStatus", Hc->IsrLastStatus, FALSE);
    OhciReport(Hc, L"DiagDpcCount", Hc->DpcCount, FALSE);
    OhciReport(Hc, L"DiagStorm", Hc->Storm, FALSE);
    OhciReport(Hc, L"DiagStormStatus", Hc->StormStatus, FALSE);
    OhciReport(Hc, L"DiagStormEnable", Hc->StormEnable, FALSE);
    OhciReport(Hc, L"DiagPortNotifies", Hc->PortNotifies, FALSE);
    OhciReport(Hc, L"DiagPortEvents", (ULONG)Hc->HistNext, FALSE);
    OhciReportHistory(Hc);
    OhciReport(Hc, L"ProbeStage", Hc->Stage, TRUE);
}

/* ---- The checks ---- */

NTSTATUS
OhciPlatformCheck(POHCI_CONTROLLER Hc)
{
    PUCHAR cru = NULL, pmucru = NULL, grf = NULL;
    ULONG idx, gate42, gate43, srst42, srst43, pmusrst4, con0, con2, ls;
    ULONG result = 0, fatal;
    NTSTATUS status = STATUS_SUCCESS;

    if (Hc->RegsPa == RK3588_OHCI0_BASE) {
        idx = 0;
    } else if (Hc->RegsPa == RK3588_OHCI1_BASE) {
        idx = 1;
    } else {
        Hc->ReportNow = TRUE;
        OhciReport(Hc, L"ProbeResult", OHCI_PROBE_UNKNOWN_BASE, TRUE);
        Hc->ReportNow = FALSE;
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }

    OhciStage(Hc, OHCI_STAGE_PLATFORM);

    cru = OhciMapPage(RK3588_CRU_BASE);
    pmucru = OhciMapPage(RK3588_PMU1CRU_BASE);
    grf = OhciMapPage(idx == 0 ? RK3588_U2PHY2_GRF : RK3588_U2PHY3_GRF);
    if (cru == NULL || pmucru == NULL || grf == NULL) {
        status = STATUS_INSUFFICIENT_RESOURCES;
        goto out;
    }

    gate42 = OhciPeek(cru, CRU_GATE_CON42) & 0xFFFF;
    gate43 = OhciPeek(cru, CRU_GATE_CON43) & 0xFFFF;
    srst42 = OhciPeek(cru, CRU_SOFTRST_CON42) & 0xFFFF;
    srst43 = OhciPeek(cru, CRU_SOFTRST_CON43) & 0xFFFF;
    pmusrst4 = OhciPeek(pmucru, PMU1CRU_SOFTRST_CON04) & 0xFFFF;
    con0 = OhciPeek(grf, U2PHY_GRF_CON0) & 0xFFFF;
    con2 = OhciPeek(grf, U2PHY_GRF_CON2) & 0xFFFF;
    ls = OhciPeek(grf, U2PHY_GRF_LS);

    if (gate42 & CRU_GATE42_USB_ROOT)
        result |= OHCI_PROBE_USB_ROOT_GATED;
    if (gate42 & (3u << (10 + 2 * idx)))
        result |= OHCI_PROBE_HCLK_GATED;
    if (idx == 0 ? (gate42 & (1u << 15)) : (gate43 & 1u))
        result |= OHCI_PROBE_CLK48_GATED;
    if ((srst42 & (3u << (10 + 2 * idx))) ||
        (idx == 0 ? (srst42 & (1u << 15)) : (srst43 & 1u)) ||
        (srst43 & (1u << (1 + idx))))
        result |= OHCI_PROBE_HOST_RESET;
    if (pmusrst4 & (1u << (9 + idx)))
        result |= OHCI_PROBE_PHY_RESET;
    if (con2 & U2PHY_CON2_SIDDQ)
        result |= OHCI_PROBE_PHY_SIDDQ;
    if (con2 & U2PHY_CON2_PHY_SUS)
        result |= OHCI_PROBE_PHY_SUSPENDED;
    if (con0 & U2PHY_CON0_CLKOUT_OFF)
        result |= OHCI_PROBE_PHY_CLKOUT_OFF;

    /* Every start with DiagRegistry; otherwise only when something is off. */
    Hc->ReportNow = result != 0;
    OhciReport(Hc, L"ProbeCruGate42", gate42, FALSE);
    OhciReport(Hc, L"ProbeCruGate43", gate43, FALSE);
    OhciReport(Hc, L"ProbeCruSrst42", srst42, FALSE);
    OhciReport(Hc, L"ProbeCruSrst43", srst43, FALSE);
    OhciReport(Hc, L"ProbePmu1CruSrst4", pmusrst4, FALSE);
    OhciReport(Hc, L"ProbePhyCon0", con0, FALSE);
    OhciReport(Hc, L"ProbePhyCon2", con2, FALSE);
    OhciReport(Hc, L"ProbePhyLineState", (ls >> 9) & 3, FALSE);

    /*
     * The one thing the driver puts right itself: what phy-rockchip-inno-
     * usb2 does when ohci-platform enables the PHY clock. 2 ms is the
     * driver's wait for utmi_clk after a PHY power-on.
     */
    if ((result & OHCI_PROBE_PHY_CLKOUT_OFF) && Hc->CfgPhyClockOn && Hc->CfgProbeOnly != 1 &&
        !(result & ~OHCI_PROBE_PHY_CLKOUT_OFF)) {
        LARGE_INTEGER t;

        WRITE_REGISTER_ULONG((volatile ULONG *)(grf + U2PHY_GRF_CON0),
                             U2PHY_CON0_CLKOUT_OFF << 16);
        t.QuadPart = -20000;    /* 2 ms */
        KeDelayExecutionThread(KernelMode, FALSE, &t);
        con0 = OhciPeek(grf, U2PHY_GRF_CON0) & 0xFFFF;
        OhciReport(Hc, L"ProbePhyCon0After", con0, FALSE);
        if (!(con0 & U2PHY_CON0_CLKOUT_OFF))
            result |= OHCI_PROBE_PHY_CLKOUT_FIXED;
    }

    OhciReport(Hc, L"ProbeResult", result, TRUE);
    Hc->ReportNow = FALSE;

    fatal = result & ~(OHCI_PROBE_PHY_CLKOUT_OFF | OHCI_PROBE_PHY_CLKOUT_FIXED);
    if ((result & OHCI_PROBE_PHY_CLKOUT_OFF) && !(result & OHCI_PROBE_PHY_CLKOUT_FIXED))
        fatal |= OHCI_PROBE_PHY_CLKOUT_OFF;
    if (fatal != 0 && Hc->CfgProbeOnly != 1)
        status = STATUS_DEVICE_POWER_FAILURE;

out:
    if (grf != NULL)
        MmUnmapIoSpace(grf, PAGE_SIZE);
    if (pmucru != NULL)
        MmUnmapIoSpace(pmucru, PAGE_SIZE);
    if (cru != NULL)
        MmUnmapIoSpace(cru, PAGE_SIZE);
    return status;
}

/* ProbeOnly 2: each OHCI register once, each read staged first. */
VOID
OhciProbeRegisters(POHCI_CONTROLLER Hc)
{
    static const struct { ULONG Reg; PCWSTR Name; } regs[] = {
        { OHCI_REVISION,          L"ProbeHcRevision" },
        { OHCI_CONTROL,           L"ProbeHcControl" },
        { OHCI_COMMAND_STATUS,    L"ProbeHcCommandStatus" },
        { OHCI_INTERRUPT_STATUS,  L"ProbeHcInterruptStatus" },
        { OHCI_INTERRUPT_ENABLE,  L"ProbeHcInterruptEnable" },
        { OHCI_FM_INTERVAL,       L"ProbeHcFmInterval" },
        { OHCI_FM_NUMBER,         L"ProbeHcFmNumber" },
        { OHCI_RH_DESCRIPTOR_A,   L"ProbeHcRhDescriptorA" },
        { OHCI_RH_STATUS,         L"ProbeHcRhStatus" },
        { OHCI_RH_PORT_STATUS(1), L"ProbeHcRhPortStatus1" },
    };
    ULONG i;

    for (i = 0; i < RTL_NUMBER_OF(regs); i++) {
        OhciStage(Hc, OHCI_STAGE_REG_READ + i);
        OhciReport(Hc, regs[i].Name, OhciRead(Hc, regs[i].Reg), FALSE);
    }
    OhciStage(Hc, OHCI_STAGE_REG_READ_DONE);
}
