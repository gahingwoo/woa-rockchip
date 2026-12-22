# rkehci

USB 2.0 (EHCI) host controller driver on UCX for the USB 2.0 hosts of the
RK3566 and RK3588 (`ACPI\RKCP0D20`), the pair of [rkohci](../rkohci/README.md).
Experimental: it passes its tests against a simulated controller and has not
been on a board.

| Windows | USB 2.0 ports |
|---|---|
| 19041 to 26099 (Windows 10 2004 to Windows 11 23H2) | rkehci, on request: `install.cmd /online <board> /optional` |
| 26100 and later (24H2) | the inbox driver with [rkcp0d20-ehci](../rkcp0d20-ehci/README.md); `rkehci.inf` has no device there |

`rkehci24h2.inf` is the same driver for 24H2 and later, only in the
`rkehci-signed-arm64` CI artifact, for whoever wants to test it there.

A keyboard or mouse plugged straight into a USB 2.0 port is a USB 1.1 device:
it goes to the companion controller and needs rkohci (RK3588). Behind a USB
2.0 hub it works through rkehci. Webcams and USB sound (isochronous transfers)
work through it as well, a full speed headset behind a USB 2.0 hub included.

## Go back

`pnputil /enum-drivers /class USB` names the `oemNN.inf` of rkehci;
`pnputil /delete-driver oemNN.inf /uninstall` and a restart remove it. After
three starts that ended in a crash the driver refuses to start (Code 10) until
`StartAttempts` in the device's `Device Parameters` is 0 again.

Settings are in [platform.c](platform.c), the design, what is tested and what
is missing in [DESIGN.md](DESIGN.md).
