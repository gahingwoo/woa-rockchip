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

## RK3576: the port's 5 V

On the TaishanPi 3M and the CM5-IO nothing watches the port under Windows:
only a device plugged in before power-on gets its 5 V. Their FUSB302 has the
ID `ACPI\RKCP7302`, and for it `rkusbcpd` is a host port and no more: it
looks at CC every 200 ms, switches VBUS on for a sink and off when it leaves,
and never for a charger or a PC. No PD, no DisplayPort, no PHY register: the
lanes stay as the firmware set them, so a USB 3 device plugged in later the
other way round runs at USB 2.0 speed. Off by default (`install.cmd
/optional`), checked against a simulated chip only, not on a board.

The firmware has to publish the device; none does today. `_CRS` has the
`I2cSerialBusV2` and one `GpioIo`, the VBUS switch; no interrupt is needed.

| | TaishanPi 3M | CM5-IO |
|---|---|---|
| FUSB302 | `\_SB.I2C2` 0x22 | `\_SB.I2C0` 0x22 |
| VBUS switch | GPIO0_B6 | GPIO2_B6 |

The VBUS `GpioIo` has to be `IoRestrictionNoneAndPreserve`: without
"preserve", rk3xgpio drives the pin low when the driver is updated, and a disk
on the port loses its power. On the TaishanPi 3M the bus also carries the RTC,
which the firmware's runtime services read without asking Windows: a
collision costs one reading here, but the time read may be wrong.

## Test plan (board)

1. Firmware with the ACPI node, option on; driver installed; nothing plugged
   at boot. Trace values under the device's `Device Parameters`.
2. USB-C to DP adapter (pin C) plugged after logon, both orientations,
   n >= 5 each: picture, `Pd_State` 4, `Pd_Lanes` 4. Pull: display removed.
3. Dock (pin D): picture plus USB3 devices on the dock at SuperSpeed.
4. Booted with the adapter in: adoption without a black screen.
5. USB disk, phone charger, PC on the port: VBUS only for a sink.
6. 50 plug cycles, then shutdown and reboot clean (no WHEA).
