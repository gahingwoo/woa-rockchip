# rkusbcpd

The TaishanPi 4M USB-C port under Windows: PD 2.0 (5 V source, DFP),
DisplayPort Alt Mode, hot-plug, and the USBDP PHY0 lane mapping. Binds
`ACPI\RKCP0302`. Design: [docs/dev/usbc-pd.md](../../../docs/dev/usbc-pd.md).
Not run on a board yet.

| File | What |
|---|---|
| `fusb302.c` | CC, PD, alt mode, port state machine (from the firmware's `Fusb302Lib`) |
| `udphy.c` | PHY0 set-up for a new orientation or pin, DP power, HPD bits |
| `driver.c` | KMDF: I2C, GPIO, interrupt, worker thread, `\Callback\RkUsbcPort0` |
| `test/` | `make run`: the port against a simulated FUSB302 and partner |

Install after rk3xi2c and rk3xgpio, test-signed:

```
pnputil /add-driver rkusbcpd.inf /install
```

Trace: `Pd_*` values under
`HKLM\SYSTEM\CurrentControlSet\Enum\ACPI\RKCP0302\0\Device Parameters`
(`Pd_State` 1 idle, 3 USB device, 4 DisplayPort; `Pd_Lanes`, `Pd_Pin`,
`Pd_Adopted`, `Pd_PhyApplies`). Settings there: `Usb3` (1), `UseIrq` (1),
`VbusMilliAmps` (1500), `Vconn` (1).
