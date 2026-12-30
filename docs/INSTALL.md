# Install Windows

English | [简体中文](INSTALL.zh-CN.md)

The easy way is [Maskrom Studio](https://github.com/gahingwoo/maskrom-studio):
it installs Windows from a PC over USB. This page is the other way, with a
USB stick made from our WinPE image. Installing erases Windows' target disk.

## Which Windows and firmware

| Board | Windows (ARM64) | Firmware |
|---|---|---|
| CM5-IO, TaishanPi 3M | 11 23H2 (22631) or 10 22H2 | [edk2-rk3576 0.6.2](https://github.com/gahingwoo/edk2-rk3576/releases/latest) |
| ROCK 4D | 11 23H2 | the same, 0.5.0 or later |
| [TaishanPi 1M](boards/tspi1m-windows.md) | 11 23H2 | [quartz64_uefi v2.3-tspi1m.4](https://github.com/gahingwoo/quartz64_uefi/releases/latest) |
| [Other RK3588 boards](install-rk3588.md) | 11 24H2 or later | the steps are on [their own page](install-rk3588.md), with another stick |
| [TaishanPi 4M](boards/tspi4m-windows.md) | 11 23H2, then upgrade to 26H2 | [edk2-rk3588](https://github.com/gahingwoo/edk2-rk3588/releases/latest), the `tspi-4m` image |

Windows 11 24H2 and later cannot start on the CM5-IO, the TaishanPi 3M and
the ROCK 4D, nor on any other RK3576 board. Windows' own Setup does not work: it does not see the eMMC.

## You need

- The firmware on the board, written as the whole image:
  [how to flash](https://edk2-rk3576.gahingwoo.com/flash.html). On the
  TaishanPi 3M and the CM5-IO it has to be on the eMMC.
- `woa-rockchip-winpe-<version>.img.xz` from the
  [latest release](https://github.com/gahingwoo/woa-rockchip/releases/latest)
  and a USB stick with room for it and for Windows.
- `sources\install.wim` or `install.esd` from a Windows ARM64 ISO.
- A USB keyboard and a monitor.

## Steps

1. Write the WinPE image to the stick (not with Ventoy).
2. In the free space of the stick make an NTFS or exFAT partition and copy
   `install.wim` onto it.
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

## Another RK3576 board

The board needs firmware built from
[edk2-rk3576](https://github.com/gahingwoo/edk2-rk3576#from-a-new-board-to-windows-or-linux),
with ACPI on. When that firmware is on the eMMC, laid out as in our images, the
steps above install Windows there; otherwise the script stops before it erases
anything. In step 8 the board is `rk3576`.

From WinPE the same package goes into a Windows that has not started yet:

    install.cmd W:\ rk3576

[Which drivers that is](../tools/rk3576-drivers/README.md#any-other-rk3576-board).

What the script does, disk layout and notes per board:
[install details](dev/INSTALL.md).
