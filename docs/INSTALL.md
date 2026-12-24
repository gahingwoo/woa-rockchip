# Install Windows

English | [简体中文](INSTALL.zh-CN.md)

The easy way is [Maskrom Studio](https://github.com/gahingwoo/maskrom-studio):
it installs Windows from a PC over USB. This page is the other way, with a
USB stick with WinPE. Installing erases Windows' target disk.

## Which Windows and firmware

| Board | Windows (ARM64) | Firmware |
|---|---|---|
| CM5-IO, TaishanPi 3M | 11 23H2 (22631) or 10 22H2 | [edk2-rk3576 0.6.2](https://github.com/gahingwoo/edk2-rk3576/releases/latest) |
| ROCK 4D | 11 23H2 | the same, 0.5.0 or later |
| [TaishanPi 1M](boards/tspi1m-windows.md) | 11 23H2 | [quartz64_uefi v2.3-tspi1m.4](https://github.com/gahingwoo/quartz64_uefi/releases/latest) |
| [TaishanPi 4M](boards/tspi4m-windows.md) | 11 23H2, then upgrade to 26H2 | [edk2-rk3588, newest `tspi4m` release](https://github.com/gahingwoo/edk2-rk3588/releases) |

Windows 11 24H2 and later cannot start on the CM5-IO, the TaishanPi 3M and
the ROCK 4D. Windows' own Setup does not work: it does not see the eMMC.

## You need

- The firmware on the board, written as the whole image:
  [how to flash](https://edk2-rk3576.gahingwoo.com/flash.html). On the
  TaishanPi 3M and the CM5-IO it has to be on the eMMC.
- A Windows ARM64 ISO, and [Maskrom Studio](https://github.com/gahingwoo/maskrom-studio) 0.5.0 or
  later: it makes WinPE from the ISO.
- A USB stick with room for WinPE (700 MB) and for Windows.
- A USB keyboard and a monitor.

## Steps

1. In Maskrom Studio, Advanced mode, choose the board and **WinPE USB stick**,
   then the stick and the ISO.
2. In the free space of the stick make an NTFS or exFAT partition and copy
   `sources\install.wim` (or `install.esd`) from the ISO onto it.
3. Take any SD card out of the board. Plug the stick into a USB-A port.
4. Power on, open the boot menu and start the stick.
5. Wait for the drive letter to appear, then run, with that letter:

       E:\woa-deploy\deploy-windows.cmd

6. Type `ERASE` when it asks.
7. When it is done, take the stick out and restart. Windows can be set up
   without a network. "Test Mode" on the desktop is normal.
8. [Install the driver package](update.md).

If it stops or does not start: [something is wrong](troubleshooting.md).

## Radxa ROCK 4D

The board has no eMMC: the firmware goes into its SPI flash and Windows onto
an NVMe drive. The script above installs only to an eMMC, so use
[Maskrom Studio](https://github.com/gahingwoo/maskrom-studio) with an SD
card. It has no Wi-Fi or Bluetooth in Windows: use a network cable.

What the script does, disk layout and notes per board:
[install details](dev/INSTALL.md).
