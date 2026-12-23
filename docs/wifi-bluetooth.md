# Wi-Fi and Bluetooth

English | [简体中文](wifi-bluetooth.zh-CN.md)

| Board | Wi-Fi | Bluetooth |
|---|---|---|
| ArmSoM CM5-IO | yes, tested at 2.4 GHz | the radio starts, pairing was not tried |
| TaishanPi 3M | yes | pairing and file transfer; no calls or headset microphone |
| TaishanPi 1M | yes, 2.4 GHz only | not tried |
| TaishanPi 4M with an RTL8852BE card | only on Windows 26H2 (build 26300) | headphones, mouse, keyboard (package 0.9.0) |
| ROCK 4D | no driver | no driver |

**TaishanPi 4M on Windows build 26100 (24H2):** the Wi-Fi driver causes a
blue screen. Do not install it there; leave the card out of the slot until a
fix is released.

## Turn it on

1. CM5-IO and TaishanPi 3M: in the firmware setup, *RK3576 Platform
   Configuration > ACPI / Device Tree*, set *SDIO Wi-Fi (experimental)* to
   Enabled. It is off by default.
2. Connect a network cable and run the [driver package](update.md) once. It
   downloads the firmware for the radio.
3. Restart. Wi-Fi is in the taskbar, Bluetooth in Settings.

## If it does not connect

- 5 GHz fails on one of our routers on channel 36 (CM5-IO and TaishanPi 3M).
  Use 2.4 GHz or another channel.
- Windows turns Wi-Fi off while a network cable is in. To keep both, as
  administrator:
  `reg add HKLM\SOFTWARE\Policies\Microsoft\Windows\WcmSvc\GroupPolicy /v fMinimizeConnections /t REG_DWORD /d 0 /f`
- A 2.4 GHz mouse or keyboard receiver next to a busy USB 3 port may drop
  out. Move it to another port.
