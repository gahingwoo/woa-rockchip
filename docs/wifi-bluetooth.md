# Wi-Fi and Bluetooth

English | [简体中文](wifi-bluetooth.zh-CN.md)

| Board | Wi-Fi | Bluetooth |
|---|---|---|
| ArmSoM CM5-IO | yes, tested at 2.4 GHz | the radio starts, pairing was not tried |
| TaishanPi 3M | yes | pairing and file transfer; no calls or headset microphone |
| TaishanPi 1M | yes, 2.4 GHz only | not tried |
| TaishanPi 4M with an RTL8852BE card | yes; on Windows 24H2 (build 26100) with package 0.9.0 | headphones, mouse, keyboard (package 0.9.0) |
| ROCK 4D | no driver | no driver |

**TaishanPi 4M on Windows build 26100 (24H2):** the Wi-Fi driver of packages
before 0.9.0 causes a blue screen. If that happened, take the card out, start
Windows, [install 0.9.0 or later](update.md) and put the card back.

## Turn it on

1. CM5-IO and TaishanPi 3M: in the firmware setup, *RK3576 Platform
   Configuration > ACPI / Device Tree*, set *SDIO Wi-Fi (experimental)* to
   Enabled. It is off by default.
2. Connect a network cable and run the [driver package](update.md) once. It
   downloads the firmware for the radio.
3. Restart. Wi-Fi is in the taskbar, Bluetooth in Settings.

## If Wi-Fi is missing or does not start

Start *Fix Wi-Fi* in the *Rockchip Tools* folder on the desktop, or
`woa-wifi-fix.ps1` in the driver package (right-click, *Run with PowerShell*).
It downloads missing firmware files, also where GitHub is blocked, and
restarts the Wi-Fi device. Without any network, it names the files: copy them
from another computer to a USB stick, plug it in and run it again.

## If it does not connect

- 5 GHz fails on one of our routers on channel 36 (CM5-IO and TaishanPi 3M).
  Use 2.4 GHz or another channel.
- Windows turns Wi-Fi off while a network cable is in. To keep both, as
  administrator:
  `reg add HKLM\SOFTWARE\Policies\Microsoft\Windows\WcmSvc\GroupPolicy /v fMinimizeConnections /t REG_DWORD /d 0 /f`
- A 2.4 GHz mouse or keyboard receiver next to a busy USB 3 port may drop
  out. Move it to another port.
