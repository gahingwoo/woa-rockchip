# rkohci design note

An OHCI 1.0a host controller driver for Windows on ARM64, so that USB 1.1
keyboards and mice work on the RK3588 USB 2.0 hosts. Windows ships no OHCI
driver for ARM64 (worproject Rockchip-Windows-Drivers issue #5).

**Status: board runs on 2026-12-16 hung the SoC after D0Entry; the cause (ISR) is fixed but the fix is not board-tested.** It builds in CI. Every
statement below about behaviour is from the specifications and the
headers, not from a measurement.

## Verdict: UCX can carry it

The driver is a KMDF client of the USB host controller extension
(ucx01000), like the inbox usbxhci.

- Microsoft documents UCX for "custom non-xHCI hardware". The driver
  uses the WDK's `km\ucx\1.4` headers and links its stub (named
  `ucxstub.lib` in WDK 26100, `Ucx01000.lib` in the documentation),
  which binds ucx01000.sys at load.
- `ROOTHUB_INFO` takes `NumberOf20Ports` and `NumberOf30Ports`
  separately, so a root hub with USB 2.0 ports only (and here one port)
  is expressible. `EVT_UCX_ROOTHUB_GET_30PORT_INFO` gets an empty list.
- usbhub3 already handles full and low speed devices on root hub USB 2.0
  ports: every xHCI controller has them. Speed comes from the port
  status (low speed bit, high speed bit, neither = full speed) and
  reaches the driver as `UCXUSBDEVICE_INFO.DeviceSpeed`.
- OHCI's `HcRhPortStatus` has the bit layout of a USB 2.0 hub's
  `wPortStatus` and `wPortChange`, so the hub class requests map almost
  one to one onto it (roothub.c).
- Two mismatches, both handled: `CONTROLLER_TYPE` knows only xHCI and
  software xHCI (the driver says xHCI), and UCX expects the controller to
  address devices itself, as an xHCI Address Device command does, so the
  driver sends SET_ADDRESS on the default pipe and then moves the ED to
  the new address (usbdevice.c, transfer.c).

If UCX turned out not to accept it on a board, the fallback is a USBPORT
miniport: usbport.sys ships on ARM64 (usbehci is one), but the miniport
interface is undocumented. UDE (udecx) would mean emulating each attached
device and is not a fit.

## Hardware (TaishanPi 4M)

| ACPI | MMIO | GIC | Partner | PHY | Goes to |
|---|---|---|---|---|---|
| OHC0 | 0xFC840000 | 248 (SPI 216) | EHC0 0xFC800000 | u2phy2 | the USB 2.0 lines of the Type-A port whose SuperSpeed lines are combphy2 (usb_host2_xhci, SuperSpeed only) |
| OHC1 | 0xFC8C0000 | 251 (SPI 219) | EHC1 0xFC880000 | u2phy3 | the onboard USB 2.0 hub: the two USB 2.0 Type-A ports and the M.2 E-key |

From the board DT (`rk3588-lckfb-tspi-4m.dts`): u2phy3_host is commented
"connected to the onboard USB 2.0 hub", and u2phy2_host is the only other
USB 2.0 host PHY. The u2phy2 to combphy2 connector pairing is by
elimination; the schematic was not checked.

What this means:

- The combphy2 Type-A port: a USB 1.1 keyboard lands on OHC0 directly.
  This is the port the driver is for.
- The hub ports: a high-speed hub reaches full and low speed devices
  through its own transaction translator, driven by EHCI split
  transactions. OHC1 then sees only the hub, and only when EHCI does not
  take it. On those ports a working EHCI (rkcp0d20-ehci on 24H2) fixes
  keyboards, not this driver. If the hub chip is full speed only, OHC1
  matters there too. The hub's part number was not checked.
- Clocks: OHCI and EHCI share HCLK_HOST, HCLK_HOST_ARB, ACLK_USB and the
  PHY's output clock (`<&u2phy2>`). Board, 2026-12-16: all gates open,
  no reset asserted, PHY clkout_ctl already 0, and every OHCI register
  reads back sanely (ProbeOnly 2). Clocks were not the problem.
- The hang was the ISR: it tested MIE in `HcInterruptStatus &
  HcInterruptEnable`, but MIE exists only in the enable register
  (status bit 31 is reserved), so it never claimed an interrupt. The SF
  interrupt OhciStart enables fires within 1 ms of KMDF connecting the
  line, and the level interrupt then came back forever on the CPU it
  was routed to (proc 0 still answered KD). Fixed; the ISR also counts
  entries and disables every source past 5000 a second.
- Companion routing: EHCI `CONFIGFLAG` = 1 routes every port to EHCI. A
  full or low speed device reaches OHCI only when the EHCI driver sets
  `PORT_OWNER` for it, which needs usbehci running (and `N_CC` > 0 in
  `HCSPARAMS`). With EHCI driverless (problem code 28, as in WinPE) and
  UEFI having left `CONFIGFLAG` at 1, OHCI never sees the device. For a
  first test, hide EHC0 or clear `CONFIGFLAG` in firmware at
  ExitBootServices.

## Before the first register access (platform.c)

EvtPrepareHardware reads the registry switches, then the CRU gates and
resets of its host, the PHY reset in PMU1CRU and the PHY GRF, all
read-only, and fails the start (Code 10) if anything is off. The one
fix it applies itself is clearing clkout_ctl, as Linux does. Every value
goes to `Device Parameters` (`Probe*`) and to the debugger. `ProbeStage`
is flushed to disk before each step that can stall.

Switches, REG_DWORD in `HKLM\SYSTEM\CurrentControlSet\Services\rkohci\Parameters`
(both controllers) or the device's `Device Parameters` (one controller):

| Value | Meaning |
|---|---|
| Disable = 1 | fail the start before anything is mapped |
| ProbeOnly = 1 | checks only, read-only, fail the start (the INF's default) |
| ProbeOnly = 2 | also the clkout_ctl fix and one read of each OHCI register, fail the start |
| ProbeOnly = 0 | start the controller |
| PhyClockOn = 0 | never write the PHY GRF |
| SkipPlatformCheck = 1 | no checks (not an RK3588) |

Once started, a work item writes `ProbeStage` and `DiagIsrCount`,
`DiagIsrUnclaimed`, `DiagIsrMaxPerSecond`, `DiagIsrLastStatus`,
`DiagDpcCount`, `DiagStorm`, `DiagStormStatus`, `DiagStormEnable` once a
second, flushed. ProbeStage values are in rkohci.h (`OHCI_STAGE_*`): 0x50
D0Entry, 0x51 USB reset, 0x55 operational, 0x57 D0Entry done, 0x60
interrupt connected, 0x61 first ISR, 0x62 first DPC, 0x70 root hub info,
0x71 port status, 0x80 first port change, 0xE0 storm cap tripped.

Port events: `DiagPortHistory` (REG_BINARY) is the last 32 root hub
events, oldest first, each two little-endian ULONGs: event (bits 31:24
code, 23:16 selector or argument, 15:0 milliseconds) and HcRhPortStatus1
at that moment. Codes: 1 GetPortStatus returned a new value (the value is
the second ULONG), 2 SetPortFeature, 3 ClearPortFeature (selector: 4
reset, 16 C_CONNECTION, 17 C_ENABLE, 20 C_RESET), 4 RHSC, 5 watchdog
found a missed change, 6 status bitmap sent to the hub (map in 23:16),
7 reset timer saw the reset end (23:16 = 1 if it notified), 8 reset
still running after 500 ms. `DiagPortNotifies` counts
UcxRootHubPortChanged calls, `DiagPortEvents` all events.

`ProbeResult` bits: 0x1 USB root clocks gated, 0x2 hclk_host gated,
0x4 utmi_ohci_clk48 gated, 0x8 host reset asserted, 0x10 PHY reset
asserted, 0x20 PHY SIDDQ, 0x40 PHY forced suspend, 0x80 clkout_ctl was
set, 0x100 the driver cleared it, 0x8000 unknown MMIO base.

Firmware (edk2-rk3588 tspi4m-i2c-fix 6c400a4) now opens those CRU gates
and clears clkout_ctl on both host PHYs at load and at ExitBootServices,
so with it the driver should find `ProbeResult` 0.

## Firmware

OHC0 and OHC1 now have `_HID` RKCP0D21 (edk2-rk3588 Usb2Host.asl, local
commit on tspi4m-board). ACPI has no OHCI PNP ID (PNP0D10/0D15 are xHCI,
PNP0D20/0D25 EHCI), so there is no generic `_CID`. PRP0001 moved to
`_CID`, where Linux still binds "generic-ohci" from `_DSD`. `_CLS` stays
0C0310. Older firmware with `_HID` PRP0001 is not bound by this INF.

## DMA

`_CCA` 0: every common buffer is uncached, and Windows 10 maps it as
Device memory. One common buffer (packet profile, so below 4 GiB, as OHCI
is a 32-bit master) holds the HCCA, 128 EDs, 512 TDs, an 8-byte setup
slot per ED and 32 bounce pages, about 150 KiB. It is touched only through
`rk_devmem.h` (aligned 32-bit loads and stores, RkDevZero, RkDevCopy),
with no interlocked operations (the usbehci fault on this SoC), and a
`DSB SY` before a descriptor is handed over by a register write.

Client buffers are not mapped for DMA: data goes through the pipe's bounce
page by copy. Control transfers carry at most 4096 data bytes; bulk and
interrupt transfers go in 4096-byte chunks.

## Schedule

- A skip-flagged dummy ED heads the control list and the bulk list, and
  63 dummies form the periodic tree (intervals 1 to 32 ms). Head
  registers never change after start; an ED is always unlinked from a
  predecessor in memory and keeps its own NextED until reclaimed.
- An unlinked ED, or the TDs of a cancelled transfer, are reused only
  after `HcFmNumber` has moved on, seen from the SOF interrupt, which is
  enabled only while something waits (OHCI 5.2.7.1.2).
- One URB per endpoint at a time (sequential queues). The ED's dummy TD
  becomes the transfer's first TD and a new dummy is appended.
- The ISR masks MIE only. The DPC reads the HCCA done head while WDH is
  still set (so the controller cannot overwrite it), then clears WDH.
  RHSC is masked until the hub has cleared every change bit, as Linux
  does, with a 100 ms watchdog that also enforces URB timeouts.
- A TD retired with an error halts the ED: the rest of the transfer is
  dropped. A control ED is unhalted at once; others wait for
  `EVT_UCX_ENDPOINT_RESET`.

## Written, and how far

| Part | State |
|---|---|
| Bind RKCP0D21, map MMIO, check HcRevision 1.0 | written |
| USB reset, HcCommandStatus.HCR, HCCA, FmInterval, Operational, port power | written |
| Root hub: port status, reset, enable, suspend bit, power, change bits, status change bitmap | written |
| Device enable, SET_ADDRESS, update (bMaxPacketSize0), reset, disable | written |
| Control transfers (SETUP, DATA up to 4096, STATUS, short IN) | written |
| Interrupt transfers (periodic tree, toggle carry, chunks) | written |
| Bulk transfers | written as a by-product, slow (one page per round trip) |
| Cancel, purge, abort, URB timeout, endpoint reset | written |
| Isochronous | not written: endpoints accepted, never scheduled, URBs fail |
| Selective suspend, remote wake, D3 with devices attached | not written (capability queries say no) |
| Periodic bandwidth accounting | not written |
| Controller reset after an unrecoverable error | registers only, schedule kept |

## Open risks

1. Companion handoff: usbehci on ARM64 may never set `PORT_OWNER`
   (ACPI EHCI, no PCI companion discovery), and with EHCI driverless the
   ports stay routed to EHCI. Check on the board first, with EHC0 hidden.
2. UCX may treat `ControllerTypeXhci` as more than a label for a root hub
   with only USB 2.0 ports and no TT. Not documented either way.
3. `WdfIoQueuePurge` is assumed to cancel the request the driver holds
   (it is marked cancelable). If it does not, purge waits until the
   transfer ends by itself (an interrupt IN may never end).
4. UCX 1.4 is assumed present on every Windows that the INF allows
   (16299 and later); only 24H2 on the 4M matters now, and nothing was
   run on any.
5. The RK3588 OHCI's own quirks are unknown: Linux needs none for it, but
   frame interval and RHSC behaviour are untested.
6. Interrupt TDs all ask for an interrupt (DI 0). Fine for a keyboard and
   a mouse; heavy bulk traffic would raise many.

## Board test

With KD attached and the package from CI. Firmware 6c400a4 first, or the
driver's own fix is the one under test.

1. If Windows does not boot because the old rkohci is installed: WinRE
   command prompt, `reg load HKLM\S C:\Windows\System32\config\SYSTEM`,
   `reg add HKLM\S\ControlSet001\Services\rkohci\Parameters /v Disable /t REG_DWORD /d 1 /f`,
   `reg unload HKLM\S`. The old driver ignores Disable, so also set
   `Services\rkohci` Start to 4 there, and back to 3 after the update.
2. Install the new package (`pnputil /add-driver rkohci.inf /install`).
   ProbeOnly is 1: nothing but CRU, PMU1CRU and PHY GRF reads. Read
   `reg query "HKLM\SYSTEM\CurrentControlSet\Enum\ACPI\RKCP0D21\0\Device Parameters"`
   (and `\1`). Expected with firmware 6c400a4: ProbeResult 0,
   ProbePhyCon0 bit 0 clear. With older firmware: ProbeResult 0x80.
3. ProbeOnly 0, `pnputil /restart-device "ACPI\RKCP0D21\0"`, KD
   attached. Expected: Started, a "USB Root Hub (USB 3.0)" under it,
   ProbeStage 0x71 or more, DiagStorm 0, DiagIsrUnclaimed 0 or small,
   DiagIsrMaxPerSecond around 1000 at most. If it hangs anyway, rescue,
   set Disable, and read ProbeStage and the Diag values.
4. A USB 1.1 keyboard on the combphy2 Type-A port. First run
   (cb64d68): connect seen, then "Port Reset Failed". RHSC stays masked
   while any change bit is set, so the PRSC at the end of a reset could
   go unseen; a reset timer (10 ms polls) and the watchdog now report
   such changes. Read DiagPortHistory for the sequence.
