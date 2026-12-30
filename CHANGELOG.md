# Changelog

English | [简体中文](CHANGELOG.zh-CN.md)

What changed for users, newest first. Versions before 0.9.4 are on the
[releases page](https://github.com/gahingwoo/woa-rockchip/releases).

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
