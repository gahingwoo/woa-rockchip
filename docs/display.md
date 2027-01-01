# Display and screens

English | [简体中文](display.zh-CN.md)

Everything here needs the graphics driver, which the
[driver package](update.md) installs. Without it Windows shows one fixed
resolution and draws on the CPU.

- **Resolution and refresh rate:** Settings, System, Display. The list is
  what your HDMI monitor offers. On the TaishanPi 1M it ends at 1920x1080.
  With driver package 0.9.2 Windows starts with the monitor's own resolution
  near 60 Hz; one you chose yourself stays.
- **Turn the picture:** Settings, System, Display, Display orientation.
- **Brightness of the DSI screen:** the slider in Settings (TaishanPi 3M and
  4M). TaishanPi 1M:
  `powershell -ExecutionPolicy Bypass -File C:\woa-tools\brightness.ps1 -Percent 40`
  as administrator.
- **Brightness of an HDMI monitor:** off by default. Turn on "Monitor brightness
  control" on the page Hardware of Rockchip Tools and restart. Then programs that
  use DDC/CI can set it, when the monitor supports that. RK3576 and RK3588.

## DSI screen and HDMI

| Board | What happens |
|---|---|
| TaishanPi 1M, 4M | both show one large desktop; touch stays on the DSI screen. The 4M needs driver package 0.9.0 for this and for plugging HDMI in later |
| TaishanPi 3M | with the DSI screen connected, HDMI stays dark |

TaishanPi 3M: to let the desktop move to HDMI while a monitor is plugged in,
run this as administrator and restart:

    reg add "HKLM\SYSTEM\CurrentControlSet\Enum\ACPI\RKCP7402\0\Device Parameters" /v HdmiHpd /t REG_DWORD /d 3 /f

TaishanPi 4M: with driver package 0.9.1, two HDMI monitors and the DSI screen
work at the same time, and Win+P has "Duplicate" too. With three displays
connected, Windows may duplicate only two of them; the third then has no signal.

## USB-C monitors

TaishanPi 4M, with a USB-C to DisplayPort adapter or a monitor with USB-C.
With driver package 0.9.0 it works without a setting, and may be plugged in
at any time; that needs firmware newer than v1.1-tspi4m.1. The panel, HDMI
and USB-C can be on together. HDMI and USB-C on two inputs of one monitor:
Windows uses one of them.

With drivers 0.9.5 and older, USB 3 devices on this port may stop working after an adapter was used there.

TaishanPi 3M: with driver package 0.9.1 and firmware newer than edk2-rk3576
0.7.1, a monitor on USB-C works without a setting, either way round, and may be
plugged in at any time.

To turn it off, as administrator, then restart (on the TaishanPi 3M the name is
`RKCP7402`, not `RKCP7410`):

    reg add "HKLM\SYSTEM\CurrentControlSet\Enum\ACPI\RKCP7410\0\Device Parameters" /v UsbcDp /t REG_DWORD /d 0 /f

## The display turns off

The monitor's backlight may stay on with a black picture. On the TaishanPi 1M
a touch does not wake the screen: use the power button.

Black screen: [something is wrong](troubleshooting.md).
