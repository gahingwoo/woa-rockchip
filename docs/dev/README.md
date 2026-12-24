# Developer documentation

Pages for people who change a driver. Some have a Chinese twin,
`NAME.zh-CN.md`. User pages: [README](../../README.md#use-it).

After a board test, change [status.toml](status.toml) and run
`python3 tools/status-table.py`: it writes the user's table and [status](status.md).
Tests without a board: [tools/checks](../../tools/checks/README.md).

| Page | What it covers |
|---|---|
| [Overview](overview.md) | start here: the map of the repository, from a change to a board |
| [Status](status.md) | every feature per board, with drivers and measured details |
| [Architecture](architecture.md) | how Windows finds the hardware, where the drivers come from |
| [Building](building.md) | building, signing, the toolchain |
| [Drivers](drivers.md) | adding or replacing one driver, offline or in a running Windows; RK3588 and worproject's drivers |
| [Driver package](../../tools/rk3576-drivers/README.md) | what `install.cmd` does, per board |
| [Tools package](../../tools/rk3576-tools/README.md), [rk-monitor](../../tools/rk-monitor/README.md) | installing, offline install, counters |
| [Install details](INSTALL.md) | the deploy script, disk layout, notes per board |
| [Troubleshooting](troubleshooting.md) | causes of the known failures |
| [Debugging](debugging.md), [crash dumps](crashdump.md) | getting data out of Windows |
| [The check before the first start](deploy-check.md) | what stops a new Windows from starting, said before the restart |
| [Hardware](features.md) | driver, firmware option and limits per feature |
| [TaishanPi 1M](boards/tspi1m-windows.md), [TaishanPi 4M](boards/tspi4m-windows.md) | board details, preparing an image on Linux |
| [Display](display.md) | the display blocks; the driver is in wddm-mali |
| [Audio](audio.md) | SAI, codecs, HDMI audio, jacks |
| [Wireless](wireless.md), [Wi-Fi driver](wifi.md), [Wi-Fi on Windows 10](wifi-win10.md) | chips, design, stages |
| [RTL8852BE](../../drivers/net/rtw8852be/README.md), [design](../../drivers/net/rtw8852be/DESIGN.md) | the TaishanPi 4M's Wi-Fi driver |
| [Video decode](video-decode.md), [vdpu383](../../drivers/video/vdpu383/README.md) | design and decoder driver |
| [Video encoder](video-encoder.md), [design](VIDEO-ENCODE.md) | programs, quality, how it is built |
| [NVMe](../../drivers/storage/rk3xnvme/README.md) | why there is a driver of our own |
| [USB-C](usbc-pd.md), [OHCI](../../drivers/usb/rkohci/DESIGN.md) | port controller, USB 1.1 host |
| [40-pin header](pin40.md) | UART, GPIO, I2C and SPI for programs |
| [Sleep and hibernation](power-states.md) | what the firmware offers, what is missing |
| [EC20](ec20.md) | the 4G modem on the TaishanPi 3M |
| [Regression suite](../../tools/regress/README.md) | one command per board |

Every driver folder under `drivers/` has a README of its own.

## Releases

The [latest release](https://github.com/gahingwoo/woa-rockchip/releases/latest)
has `rockchip-winpe-kit-<version>.zip` (our half of WinPE, see
[tools/winpe-kit](../../tools/winpe-kit/README.md)),
`rockchip-drivers-arm64-<version>.zip`, `rockchip-tools-arm64-<version>.zip`
and `SHA256SUMS.txt`. Files with `rk3576` in the name are the same files under
the names used up to 0.8.0.

The [`ci`](https://github.com/gahingwoo/woa-rockchip/releases/tag/ci)
pre-release has the WinPE kit (`rockchip-winpe-kit-ci-<sha>.zip`), the
driver package and the tools of the latest successful build of `main`. Every
successful build replaces it, and it is untested as a whole. Maskrom Studio's
CI tier uses it.
