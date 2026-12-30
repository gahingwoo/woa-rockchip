# Changelog

English | [简体中文](CHANGELOG.zh-CN.md)

What changed for users, newest first. Versions before 0.9.4 are on the
[releases page](https://github.com/gahingwoo/woa-rockchip/releases).

## 0.9.5

New:

- An installer for RK3588 and RK3588S boards: Windows 11 24H2 or later from a USB
  stick onto an eMMC, an SD card or an NVMe drive. A firmware on that disk stays.
  [Step by step](docs/install-rk3588.md).
- `install.cmd W:\ rk3588` puts the drivers into a Windows that is not running.

Changed:

- RK3588: Vulkan 1.4 is on by default. [What it runs, and how to switch it
  off](docs/3d.md#vulkan-on-the-rk3588).

## 0.9.4

New:

- Other RK3588 and RK3588S boards: the GPU and the video decoder also work on
  firmware that has neither, without flashing anything:
  `install.cmd /online rk3588 /gputable`.
  [What it does and does not do](tools/rk3576-drivers/README.md#a-firmware-without-the-gpu).
- Other RK3576 boards with firmware built from edk2-rk3576: the board name
  `rk3576` installs the drivers of the chip, from Windows and from WinPE.
  [Which drivers](tools/rk3576-drivers/README.md#any-other-rk3576-board).

Changed:

- `install.cmd /online` looks at the chip first. With the name of a board that has
  another chip it stops and changes nothing.
- `install.cmd /online` shows what it did, what to do now and the way back.
  The details are in a log.

Fixed:

- An update could stop at its last step ("mark-reinstall.ps1 did not run") and be
  taken back although nothing was wrong.
