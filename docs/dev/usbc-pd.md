# USB-C hot-plug (TaishanPi 4M): rkusbcpd

English | [简体中文](usbc-pd.zh-CN.md)

Today the firmware negotiates PD and DisplayPort Alt Mode once, at boot.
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
lanes and no USB3 (the u3 port is disabled in the USB GRF). Changing the
mapping resets the PHY, so a running USB3 link drops and re-trains.

## Test plan (board)

1. Firmware with the ACPI node, option on; driver installed; nothing plugged
   at boot. Trace values under the device's `Device Parameters`.
2. USB-C to DP adapter (pin C) plugged after logon, both orientations,
   n >= 5 each: picture, `Pd_State` 4, `Pd_Lanes` 4. Pull: display removed.
3. Dock (pin D): picture plus USB3 devices on the dock at SuperSpeed.
4. Booted with the adapter in: adoption without a black screen.
5. USB disk, phone charger, PC on the port: VBUS only for a sink.
6. 50 plug cycles, then shutdown and reboot clean (no WHEA).
