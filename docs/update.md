# Install and update the drivers

English | [简体中文](update.zh-CN.md)

The easy way is [Rockchip Tools](https://github.com/gahingwoo/rockchip-tools/releases/latest),
a program with windows and buttons: run its setup on the board, open
**Updates**, choose **Update all**, restart. The rest of this page is the way by
command line.

One package has every driver for all five boards, the graphics and NPU
drivers included. Installing and updating are the same steps.

1. Download `rockchip-drivers-arm64-<version>.zip` from the
   [latest release](https://github.com/gahingwoo/woa-rockchip/releases/latest)
   and unpack it.
2. Connect a network cable. Some boards download firmware for Wi-Fi,
   Bluetooth or the GPU that we may not ship.
3. In that folder, in a Command Prompt opened as administrator:

       install.cmd /online <board>
       shutdown /r /t 0

| Board | `<board>` |
|---|---|
| ArmSoM CM5-IO | `cm5io` |
| TaishanPi 1M | `tspi1m` |
| TaishanPi 3M | `tspi3m` |
| TaishanPi 4M | `tspi4m` |
| Radxa ROCK 4D | `rock4d` |
| any other RK3576 board with firmware built from [edk2-rk3576](https://github.com/gahingwoo/edk2-rk3576) | `rk3576`: [what it gets](../tools/rk3576-drivers/README.md#any-other-rk3576-board) |
| any other RK3588 board | `rk3588`, after reading [this](https://github.com/gahingwoo/wddm-mali/blob/main/docs/RK3588-OTHER-BOARDS.md) |

For the last two rows, when the firmware has no GPU:
[the GPU from a table](../tools/rk3576-drivers/README.md#a-firmware-without-the-gpu).

Nothing changes until the restart. Restart soon, and until then do not disable
or enable the graphics adapter in Device Manager: Windows would change its
driver at once, and the shutdown can hang. Two minutes after it the package checks
itself; if a driver needs one more restart, a message says so.

Windows needs test signing for these drivers. Our installers turn it on. If
yours is off: `bcdedit /set testsigning on`, then restart. Secure Boot has to
be off.

Leave test signing on. A Windows that starts from a disk with one of our
drivers (NVMe on the RK3588, for example) stops in Automatic Repair without it.

## Which version

Take the latest release. 0.7.0 and 0.8.0 have a security problem in the
graphics driver, fixed in 0.8.1. With 0.8.0 and 0.8.1 a new Windows can stop
at a [white page](troubleshooting.md#white-page-in-the-first-setup), fixed in
0.8.3.

Some features in these pages need 0.9.0. If it is not in the
[list of releases](https://github.com/gahingwoo/woa-rockchip/releases) yet,
the `ci` pre-release there has the newest build; as a whole it is untested.

## Tools

`rockchip-tools-arm64-<version>.zip` from the same release adds rk-monitor
(temperatures and load in the tray and on the desktop) and
[`charsiu`](npu.md) for the NPU. Unpack it, run `install.cmd`, restart.
Remove it in Settings, Apps. Over 0.8.1 or earlier it moves the "RK3576"
folder and shortcuts to "Rockchip Tools".

One driver only, or without starting Windows: [drivers](dev/drivers.md).
