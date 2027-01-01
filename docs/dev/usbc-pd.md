# USB-C hot-plug: rkusbcpd

English | [简体中文](usbc-pd.zh-CN.md)

On the TaishanPi 4M the firmware negotiates PD and DisplayPort Alt Mode once, at boot.
Under Windows nothing answers the port, so a DP adapter plugged in later (or
pulled and plugged back) gives no picture until a reboot. `rkusbcpd` runs
the port under Windows. Board-tested 2026-12-21 on the TaishanPi 4M: an adapter plugged in after boot, DP cable replug and adapter flip all bring the picture back (with wddm-mali UsbcDp 2). Needs rk3xi2c from main eeffc33 or newer.

## Choice: a small KMDF driver, not a UcmCx client

The FUSB302 is not a TCPCI chip, so `UcmTcpciCx` cannot drive it. A `UcmCx`
client would need our own PD stack anyway and adds what we do not need
(role swaps, charging UI, USB data-role switching: the port is always host).
`rkusbcpd` does only what the board lacks: PD 2.0 as a 5 V source and DFP,
VCONN, DP Alt Mode (discover, enter, configure, Attention), VBUS, the SBU
bias pins and the USBDP PHY lane mapping. USB data stays with the inbox
xHCI driver. The PD code is the firmware's `Fusb302Lib`, ported: it has
entered the alt mode on this board (2026-12-16).

## Hardware it owns

| What | Where |
|---|---|
| FUSB302 | `\_SB.I2C1` 0x22 (shared with the RK8602 NPU regulator) |
| INT_N | GPIO1_C4, edge, wakes the worker (polling is the fallback) |
| VBUS switch | GPIO2_C3 |
| SBU1/SBU2 bias | GPIO4_A0, GPIO4_A1 |
| USBDP PHY0 | PMA, PHY GRF, USB GRF (u3 port), VO0_GRF_CON0, CRU resets |

## Handover with the firmware

ACPI `\_SB.I2C1.PDC0` (`RKCP0302`) is present only when the setup option
"USB-C DisplayPort" is on (AcpiPlatformDxe sets its `_STA` to 0 otherwise).
The firmware has no runtime part, so the handover is the state it leaves:

- Idle port: FUSB302 reset, VBUS off, HPD bits 00. The driver starts watching.
- Alt mode entered: PD session left running (Rp, auto GoodCRC), DP powered,
  HPD forced high. The driver adopts it: `Soft_Reset` (resets MessageIDs,
  keeps the mode), a new contract, discovery, `DP Status`. ACK means the
  mode is still entered; `Configure` is skipped when the PHY already has
  the pin's lane count. No `Soft_Reset` answer: Hard Reset and a fresh attach.
- A USB device or a source: probed again as at boot.

## Interface to maliwddm

Named callback object `\Callback\RkUsbcPort0` (`drivers/include/rk_usbc_port.h`),
`ExNotifyCallback` from the worker thread at PASSIVE_LEVEL. Both sides open
it with `OBJ_PERMANENT` (`RK_USBC_PORT_OBJ_ATTRIBUTES`): without it the name
is gone as soon as `ExCreateCallback` returns and each driver gets its own
object. Trace: `Pd_Notifies`, `Pd_Listeners` (last `PhyPrepare`), `Pd_Queries`.

| Code | When | maliwddm |
|---|---|---|
| `StateChanged` | attach, detach, HPD, IRQ_HPD | note it, act in its poll thread |
| `PhyPrepare` | before the PHY is reset | stop PMA access, wait for HwLock, ack (no ack: put off) |
| `PhyDone` | PHY remapped, DP powered | PMA usable again; restart DP if configured |
| `Query` | maliwddm starts after rkusbcpd | rkusbcpd fills the state |

A PHY reset needs an ack from every listener; with DP powered in the PHY
and nobody listening (maliwddm `UsbcDp` 1, or not started yet at boot) it
waits. Start trace and the `Disable` kill switch: `drivers/usb/rkusbcpd/README.md`.

rkusbcpd owns the PHY and VO0 GRF (lanes, AUX polarity, HPD forced high
while the mode is entered, low otherwise). maliwddm owns DP0, VP1 and link
training; with `UsbcDp` = 2 it keeps the DP child even when nothing was
plugged in at boot and runs `MwDpStart` again on `PhyDone`.

USB3 and DP share the port: pin D is 2 DP lanes + USB3, pins C/E are 4 DP
lanes and no USB3 (the USB GRF's 0x001C is 0x1189: the port is disabled but
still counted; 0x1100 is on, 0x0188 takes the port away). Changing the
mapping resets the PHY, so a running USB3 link drops and re-trains.

## RK3576: TaishanPi 3M and CM5-IO

The FUSB302 there has the ID `ACPI\RKCP7302`. What the driver does follows
from what the firmware declares:

| `_CRS` | Setup option | `rkusbcpd` |
|---|---|---|
| I2C, INT_N, three `GpioIo` (VBUS, SBU1, SBU2) | "USB-C DisplayPort", with PD_VO1 powered | everything above, on two DP lanes (`udphy76.c`) |
| I2C, one `GpioIo` (VBUS) | "USB-C port driver" (TaishanPi 3M) | the port's 5 V only: no PD, no PHY register |

`Pd_HostOnly` in the trace says which: 1 for the 5 V only, also when the
firmware could not power PD_VO1. On the TaishanPi 3M the driver has taken over a
monitor that was plugged in at the start (2026-12-27). Setting the PHY up again
for the other orientation has not worked on a board yet.

| | TaishanPi 3M | CM5-IO |
|---|---|---|
| FUSB302 | `\_SB.I2C2` 0x22 | `\_SB.I2C0` 0x22 |
| INT_N | GPIO0_B4 | GPIO0_B4 |
| VBUS switch | GPIO0_B6 | GPIO2_B6 |
| SBU1, SBU2 bias | GPIO4_C4, GPIO4_C5 | GPIO4_C4, GPIO4_C5 |

Differences from the RK3588:

- Two DP lanes for every pin assignment, USB3 stays on the other two. So the
  PHY is set up again only when a DisplayPort plug is the other way round
  than what the PHY has: what was in the port at boot, or unflipped for an
  empty port.
- Around that reset the USB3 port of `XHC0` is disabled in the USB GRF and
  runs from the UTMI clock (0x1189), with its port count kept: a USB3 port
  without a clock answers a register read with a bus error, which Windows
  turns into a blue screen. The controller's PIPE side is in reset meanwhile
  (GUSB3PIPECTL bit 31), as in mainline's dwc3-rockchip.c: otherwise the
  PHY's LCPLL sometimes does not lock after the clock was switched. The driver
  waits 1 s for the lock, three times. If the set-up fails, the port runs at
  USB 2.0 without DisplayPort, and the next monitor plugged in gets a new one.
- What the last set-up did: `Pd_PhyStep` (0 done, 1 the reference clock is not
  24 MHz, 2 the PMA stays in reset, 3 PMA writes do not take, 4 the LCPLL does not
  lock), `Pd_PhyTries`, `Pd_PhyLockUs`, `Pd_PhyLcpll` (0xC0 set: locked), and what it
  found: `Pd_PhyGate` (PMU1CRU GATE_CON0, bits 12 and 15 gate the PHY),
  `Pd_PhyU3` (the USB3 port), `Pd_PhyPipe` (GUSB3PIPECTL).
- `Remap` (Device Parameters): 1 (default) as above; 0 never, and a monitor
  plugged in the other way round stays dark (`Pd_WrongSide` 1): turn the plug;
  2 also for a USB device, which otherwise runs at USB 2.0 speed when it is
  plugged in the other way round.
- `HostOnly` 1 (Device Parameters): the 5 V only, whatever the firmware
  declares.
- A sink the firmware already powers never loses its 5 V at the start of the
  driver: Windows may run from it. Rp from the far end (a charger, a PC)
  always means our 5 V off.

The VBUS `GpioIo` has to be `IoRestrictionNoneAndPreserve`: without
"preserve", rk3xgpio drives the pin low when the driver is updated, and a disk
on the port loses its power. On the TaishanPi 3M the bus also carries the RTC;
with either option on, the firmware's runtime services leave it alone and
Windows does not store the time in it.

## Test plan (board)

1. Firmware with the ACPI node, option on; driver installed; nothing plugged
   at boot. Trace values under the device's `Device Parameters`.
2. USB-C to DP adapter (pin C) plugged after logon, both orientations,
   n >= 5 each: picture, `Pd_State` 4, `Pd_Lanes` 4. Pull: display removed.
3. Dock (pin D): picture plus USB3 devices on the dock at SuperSpeed.
4. Booted with the adapter in: adoption without a black screen.
5. USB disk, phone charger, PC on the port: VBUS only for a sink.
6. 50 plug cycles, then shutdown and reboot clean (no WHEA).
