# woa-rockchip

English | [简体中文](README.zh-CN.md)

[![CI](https://github.com/gahingwoo/woa-rockchip/actions/workflows/ci.yml/badge.svg)](https://github.com/gahingwoo/woa-rockchip/actions/workflows/ci.yml)
[![License: GPL-2.0](https://img.shields.io/badge/license-GPL--2.0-blue.svg)](LICENSE)

Windows on Arm drivers for Rockchip RK3576 boards (ArmSoM CM5-IO, JLCLab (LCKFB)
TaishanPi 3M, Radxa ROCK 4D), the JLCLab (LCKFB) TaishanPi 1M (RK3566) and
TaishanPi 4M (RK3588), and the WinPE image and scripts that install Windows
on the eMMC (NVMe on the ROCK 4D). The firmware comes first.

| Board | SoC | Windows 11 | Firmware | What works |
|---|---|---|---|---|
| ArmSoM CM5-IO, TaishanPi 3M, Radxa ROCK 4D | RK3576 | 23H2 at most | [edk2-rk3576 0.6.2](https://github.com/gahingwoo/edk2-rk3576/releases/tag/0.6.2) | [table below](#rk3576-boards) |
| TaishanPi 4M | RK3588 | 23H2 or later, tested on 26H2 | [edk2-rk3588 v1.1-tspi4m.1](https://github.com/gahingwoo/edk2-rk3588/releases/tag/v1.1-tspi4m.1) (pre-release) | [TaishanPi 4M](docs/boards/tspi4m-windows.md#status) |
| TaishanPi 1M | RK3566 | 23H2 or later | [quartz64_uefi v2.3-tspi1m.4](https://github.com/gahingwoo/quartz64_uefi/releases/tag/v2.3-tspi1m.4) | [TaishanPi 1M](docs/boards/tspi1m-windows.md) |

![Windows 11 on the TaishanPi 3M's DSI screen in landscape, reporting 10 touch points](docs/imgs/tspi3m-win11-touch-landscape.png)

![Windows 11 on the JLCLab (LCKFB) TaishanPi 1M (RK3566): Settings, About](docs/imgs/tspi1m-win11-about.png)

![TaishanPi 1M driving two displays under Windows 11: HDMI at 1920x1080 and its 480x800 DSI screen as an extended desktop](docs/imgs/tspi1m-win11-dual-display.png)

![Windows 11 on the TaishanPi 4M (RK3588): Edge plays a 4K H.264 film with the hardware video decoder, Task Manager shows the Mali-G610 at 7 % and 49 °C](docs/imgs/tspi4m-win11-video-4k.png)

TaishanPi 4M: 4K H.264 at 30 fps, decoded by the RK3588's video decoder. The
GPU temperature in Task Manager comes with the next driver release. Film:
[Big Buck Bunny](https://www.bigbuckbunny.org), (c) Blender Foundation,
[CC BY 3.0](https://creativecommons.org/licenses/by/3.0/).

## Install

These steps are for the RK3576 boards; the
[TaishanPi 4M](docs/boards/tspi4m-windows.md) and
[TaishanPi 1M](docs/boards/tspi1m-windows.md) have their own pages.

1. Write the edk2-rk3576 firmware to the eMMC as the whole image (ROCK 4D:
   SPI NOR and NVMe, see [its notes](docs/INSTALL.md#radxa-rock-4d)).
2. Follow [docs/INSTALL.md](docs/INSTALL.md): WinPE stick from the
   [latest release](https://github.com/gahingwoo/woa-rockchip/releases/latest),
   `install.wim` from a Windows 11 23H2 ARM64 ISO, one script.

[Maskrom Studio](https://github.com/gahingwoo/maskrom-studio) does the same
install from a PC without a stick.

Then: [using the hardware](docs/features.md),
[adding and replacing drivers](docs/drivers.md),
[troubleshooting](docs/troubleshooting.md).

## Status

### RK3576 boards

Windows 11 23H2 (22631). board-tested: seen working on that board.
CI only: builds in CI, not run on that board. not tried: not run on that
board. Use firmware [edk2-rk3576 0.6.2](https://github.com/gahingwoo/edk2-rk3576/releases/tag/0.6.2); everything here needs 0.5.0 or later.
The ROCK 4D runs Windows from its NVMe drive.

| Feature | Driver | CM5-IO | TaishanPi 3M | ROCK 4D | Note |
|---|---|---|---|---|---|
| eMMC (boot disk) | dwcsdhc | board-tested | board-tested | n/a | 32 GB CM5, 64 GB TaishanPi 3M; 64 and 128 GB CM5, 32 and 128 GB TaishanPi 3M: CI only |
| SD card | dwcmshc | board-tested | board-tested | not tried | |
| NVMe | inbox stornvme | board-tested | n/a | board-tested | ROCK 4D: the boot disk |
| USB-A | inbox usbxhci | board-tested | board-tested | not tried | |
| USB-C | inbox usbxhci | board-tested | board-tested | not tried | CM5-IO: USB 2.0. TaishanPi 3M: device attached at power-on only |
| Ethernet | dwc_eqos | board-tested | board-tested | board-tested | |
| GPIO, I2C, SPI, DMA | rk3xgpio, rk3xi2c, rk3xspi, pl330dma | board-tested | board-tested | not tried | drivers start |
| 40-pin header for apps | rk3xuart, inbox rhproxy | board-tested | board-tested | board-tested | off by default in firmware; [40-pin header](docs/pin40.md) |
| Display, framebuffer | inbox BasicDisplay | board-tested | board-tested | board-tested | one mode |
| Display, GPU | [wddm-mali](https://github.com/gahingwoo/wddm-mali) | board-tested | board-tested | board-tested | |
| Touch (DSI screen) | gt9271 | n/a | board-tested | n/a | |
| Headphone jack, microphone | rk3xi2sbus, csaudiork3x, es8323 | n/a | board-tested | board-tested | ROCK 4D: jack detect (rk3xsaradc) not tried |
| HDMI audio | the same | board-tested | board-tested | board-tested | with wddm-mali |
| Bluetooth | bcm4345bt | board-tested | board-tested | none | no voice. CM5-IO: radio up, pairing not tried |
| Wi-Fi | bcmwlwifi (Windows 11), bcmwlwdi (Windows 10) | board-tested | board-tested | none | 2.4 GHz; 5 GHz fails on one router on channel 36. ROCK 4D: no driver for its AIC8800. [wireless](docs/dev/wireless.md) |
| NPU | [woa-rockchip-npu](https://github.com/gahingwoo/woa-rockchip-npu) | board-tested | board-tested | board-tested | CM5-IO: tested on Windows 10 |
| Video decoder (VDPU383) | vdpu383 | board-tested | board-tested | board-tested | H.264, HEVC, VP9 and AV1 in Edge, Chrome and mpv, with wddm-mali |
| ADC keys | [rk3xsaradc](drivers/adc/rk3xsaradc) | board-tested | board-tested | board-tested | TaishanPi 3M: Recovery key = power button |
| Power button (RK806) | [rk806pwrkey](drivers/input/rk806pwrkey) | board-tested | n/a | board-tested | |
| Board LEDs | [rkled](drivers/leds/rkled) | n/a | board-tested | board-tested | |
| Hardware watchdog | inbox (firmware WDAT) | board-tested | board-tested | board-tested | test with [wdthang](tools/wdthang) |
| RTC, PMIC, pin controller | [null](drivers/null) | board-tested | board-tested | board-tested | no driver needed, only names the devices |
| EEPROM | [rkeeprom](drivers/misc/rkeeprom) | n/a | n/a | board-tested | |

Each result is from one board. Details: [features](docs/features.md).

### TaishanPi 4M and 1M

The [TaishanPi 4M](docs/boards/tspi4m-windows.md#status) (RK3588) and the
[TaishanPi 1M](docs/boards/tspi1m-windows.md) (RK3566) use partly other
drivers and have their own tables.

## Releases

The [latest release](https://github.com/gahingwoo/woa-rockchip/releases/latest)
has the same files for all five boards:

- `woa-rockchip-winpe-<version>.img.xz`: the WinPE image,
- `rockchip-drivers-arm64-<version>.zip`: every driver, with `install.cmd`,
- `rockchip-tools-arm64-<version>.zip`: rk-monitor and the NPU tools,
- `SHA256SUMS.txt`.

The files with `rk3576` in the name are the same files under the names used
up to 0.8.0. Take either. Use them with firmware edk2-rk3576 0.6.2 on the RK3576 boards,
quartz64_uefi v2.3-tspi1m.4 on the TaishanPi 1M and edk2-rk3588
v1.1-tspi4m.1 (a pre-release) on the TaishanPi 4M.

The [`ci`](https://github.com/gahingwoo/woa-rockchip/releases/tag/ci)
pre-release holds the WinPE image (`woa-rk3576-winpe-ci-<sha>.img.xz`), the
driver package and the tools of the latest successful build of `main`. Every successful build replaces it and
it is untested as a whole. Use a tagged release unless you need a change
that is only on `main`. Maskrom Studio's CI tier uses it.

Update from 0.7.0 and 0.8.0: 0.8.1 fixes security problems in their GPU
driver ([release notes](https://github.com/gahingwoo/woa-rockchip/releases/tag/0.8.1)).

## For developers

[Architecture](docs/dev/architecture.md), [building](docs/dev/building.md),
[debugging](docs/dev/debugging.md), [crash dumps](docs/dev/crashdump.md),
[audio](docs/dev/audio.md), [display](docs/dev/display.md),
[wireless](docs/dev/wireless.md), [video decode](docs/dev/video-decode.md),
[EC20 4G](docs/dev/ec20.md).

## Acknowledgements

Thanks to [JLC](https://jlc.com/) (嘉立创) for sponsoring the JLCLab (LCKFB) TaishanPi 3M, its MIPI DSI screen, the fan and the EC20 4G module used for this work, and to [ArmSoM](https://www.armsom.org/) for sponsoring the CM5 module and the CM5-IO board.

The ported drivers are the work of the worproject Rockchip-Windows-Drivers
authors: Mario Bălănică (SD/eMMC), CoolStar (GPIO, I2C, DMA, audio) and Doug
Cook (Ethernet), building on Microsoft's driver samples.

## License

Code written for this repository is GPL-2.0-only ([LICENSE](LICENSE)).
Releases before this change were MIT and stay MIT. The ported drivers keep
their own licences, and RK3576 changes to them are made under the same
licence as the driver they change; see [THIRD_PARTY.md](THIRD_PARTY.md).
