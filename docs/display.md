# Display and screens

English | [简体中文](display.zh-CN.md)

Everything here needs the graphics driver, which the
[driver package](update.md) installs. Without it Windows shows one fixed
resolution and draws on the CPU.

- **Resolution and refresh rate:** Settings, System, Display. The list is
  what your HDMI monitor offers. On the TaishanPi 1M it ends at 1920x1080.
- **Turn the picture:** Settings, System, Display, Display orientation.
- **Brightness of the DSI screen:** the slider in Settings (TaishanPi 3M and
  4M). TaishanPi 1M:
  `powershell -ExecutionPolicy Bypass -File C:\woa-tools\brightness.ps1 -Percent 40`
  as administrator.

## DSI screen and HDMI

| Board | What happens |
|---|---|
| TaishanPi 1M, 4M | both show one large desktop; touch stays on the DSI screen. The 4M needs driver package 0.9.0 for this and for plugging HDMI in later |
| TaishanPi 3M | with the DSI screen connected, HDMI stays dark |

TaishanPi 3M: to let the desktop move to HDMI while a monitor is plugged in,
run this as administrator and restart:

    reg add "HKLM\SYSTEM\CurrentControlSet\Enum\ACPI\RKCP7402\0\Device Parameters" /v HdmiHpd /t REG_DWORD /d 3 /f

TaishanPi 4M: Win+P works for "PC screen only", "Extend" and "Second screen
only". "Duplicate" is [off by default](https://github.com/gahingwoo/wddm-mali/blob/main/docs/user-settings.md).

## USB-C monitors

Tested on the TaishanPi 4M only, with a USB-C to DisplayPort adapter, and
off by default. It needs driver package 0.9.0. Turn it on as administrator and restart:

    reg add "HKLM\SYSTEM\CurrentControlSet\Enum\ACPI\RKCP7410\0\Device Parameters" /v UsbcDp /t REG_DWORD /d 1 /f

With 1, plug the adapter in before power-on. With 2 it may be plugged in at
any time; that needs firmware newer than v1.1-tspi4m.1. Use two displays at
most: with three, HDMI and USB-C stay dark. USB 3 devices on this port may
stop working after an adapter was used there.

## The display turns off

The monitor's backlight may stay on with a black picture. On the TaishanPi 1M
a touch does not wake the screen: use the power button.

Black screen: [something is wrong](troubleshooting.md).
