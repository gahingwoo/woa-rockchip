# rkusbcpd

The TaishanPi 4M USB-C port under Windows: PD 2.0 (5 V source, DFP),
DisplayPort Alt Mode, hot-plug, and the USBDP PHY0 lane mapping. Binds
`ACPI\RKCP0302`. Design: [docs/dev/usbc-pd.md](../../../docs/dev/usbc-pd.md).
On the TaishanPi 3M and the CM5-IO (`ACPI\RKCP7302`) it does the same with two
DP lanes when the firmware's "USB-C DisplayPort" is on, and else only switches
the port's 5 V (`Pd_HostOnly` 1). Not tried on those boards.
Board-tested 2026-12-21 on the TaishanPi 4M: an adapter plugged in after boot, DP cable replug and adapter flip all bring the picture back (with wddm-mali UsbcDp 2). Needs rk3xi2c from main eeffc33 or newer.

| File | What |
|---|---|
| `fusb302.c` | CC, PD, alt mode, port state machine (from the firmware's `Fusb302Lib`) |
| `udphy.c` | PHY0 set-up for a new orientation or pin, DP power, HPD bits |
| `udphy76.c` | the same for the RK3576, always two DP lanes |
| `driver.c` | KMDF: I2C, GPIO, interrupt, worker thread, `\Callback\RkUsbcPort0` |
| `test/` | `make run`: the port against a simulated FUSB302 and partner |

Install after rk3xi2c and rk3xgpio, test-signed:

```
pnputil /add-driver rkusbcpd.inf /install
```

Trace: `Pd_*` values under
`HKLM\SYSTEM\CurrentControlSet\Enum\ACPI\RKCP0302\0\Device Parameters`
(RK3576: `RKCP7302`)
(`Pd_State` 1 idle, 3 USB device, 4 DisplayPort; `Pd_Lanes`, `Pd_Pin`,
`Pd_Adopted`, `Pd_PhyApplies`; RK3576: `Pd_PhyStep` and the other values of the
last PHY set-up, see the design document; RK3588: `Pd_U3AtStart` the USB3 port
as the firmware left it: 0x1100 on, 0x1189 or 0x0188 off; `Pd_Usb3Allowed` 1:
rkusbcpd may turn it on). Settings there: `Usb3` (1), `UseIrq` (1),
`VbusMilliAmps` (1500; RK3576 900), `Vconn` (1), `PhyWithoutAck` (0); RK3576
only: `Remap` (1), `HostOnly` (0), see the design document.

How far a start got, written to disk at each step so it survives a crash:
`HKLM\SYSTEM\CurrentControlSet\Services\rkusbcpd\Parameters` `Stage`,
`Status`, `Loads`, `Prepares` (the stage numbers are in `driver.c`'s header).

Kill switch: `Disable` = 1 (REG_DWORD) in that `Parameters` key (or in
`Device Parameters`). The device starts and nothing is opened or touched.
From WinRE: `reg load HKLM\S C:\Windows\System32\config\SYSTEM`, set
`HKLM\S\ControlSet001\Services\rkusbcpd\Parameters\Disable`, `reg unload HKLM\S`.

`NoPhy` = 1 (same places): PD and the alt mode run, the PHY registers are
only read (no PHY set-up, no USB GRF, CRU or VO0 GRF write, no HPD forcing).
`Pd_PhySkips` counts what was left out.

I2C tests (in `Device Parameters`): `PollMs` = n polls every n ms in any
state (0: per state). `I2cHammer` = n adds n reads of the FUSB302 ID
register per poll, I2C traffic with no PD logic behind it.

The PHY is reset for a new lane mapping only when every display driver
listening on `\Callback\RkUsbcPort0` acked, and never while DP is powered
in the PHY with no listener (maliwddm `UsbcDp` 1, or not started yet).
