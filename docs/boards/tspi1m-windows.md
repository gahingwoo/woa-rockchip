# Windows on the TaishanPi 1M

English | [简体中文](tspi1m-windows.zh-CN.md)

JLCLab (LCKFB) TaishanPi 1M: RK3566, 2 GB of memory, 16 GB eMMC. Tested with
Windows 11 23H2 (22631). [What works](../status.md)

![Windows 11 on the TaishanPi 1M: Settings, About](../imgs/tspi1m-win11-about.png)

## Before you install

1. Fit a heatsink.
2. Install the firmware
   [quartz64_uefi v2.3-tspi1m.4](https://github.com/gahingwoo/quartz64_uefi/releases/latest).
3. In the firmware setup (Esc at the boot logo) open *RK356x Platform
   Configuration*, change both, save with F10 and restart:
   - *System Table Selection*: **ACPI**. The firmware comes set to
     *Devicetree*, for Linux; Windows and the installer do not start with it.
     *ACPI + Devicetree* serves both.
   - *CPU Clock*: *Custom, 1416 MHz*. At the default 1.99 GHz without a
     heatsink the board overheats and restarts over and over.

Set both again after *Reset All Settings* or after writing the whole firmware
image.

## Install

Follow [Install Windows](../INSTALL.md), with these differences:

- Plug the stick into the USB-A port on the board itself. With Windows 11
  23H2 the stick needs an extra driver for that port, which we do not ship.
  On your Windows PC, as administrator, in a copy of this repository (`E:` is
  the stick):

      powershell -ExecutionPolicy Bypass -File tools\woa-deploy\ehci-3rdparty.ps1 -Stick E:

  It says what it downloads and asks first. The installer then asks whether
  to add it to Windows.
- Use an official Windows image. "Simplified" images from others hang in the
  first setup.
- The board id for the [driver package](../update.md) is `tspi1m`. Run it
  after the first start: it also fetches the Wi-Fi firmware.

## Good to know

- Keyboards and mice work on the top USB port only through a USB hub.
- A touch does not wake the screen. Use the power button, or set *Turn off
  display* to *Never*.
- Change firmware settings in the firmware setup: Windows cannot save them.

Preparing the image on Linux, installing without a network:
[details](../dev/boards/tspi1m-windows.md).
