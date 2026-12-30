# woa-rockchip

English | [简体中文](README.zh-CN.md)

[![CI](https://github.com/gahingwoo/woa-rockchip/actions/workflows/ci.yml/badge.svg)](https://github.com/gahingwoo/woa-rockchip/actions/workflows/ci.yml)
[![License: GPL-2.0](https://img.shields.io/badge/license-GPL--2.0-blue.svg)](LICENSE)

Windows on Arm for Rockchip boards: the drivers, and a USB stick image that
installs Windows.

| Board | Chip | Windows 11 |
|---|---|---|
| ArmSoM CM5-IO | RK3576 | 23H2 at most |
| JLCLab (LCKFB) TaishanPi 3M | RK3576 | 23H2 at most |
| Radxa ROCK 4D | RK3576 | 23H2 at most |
| Other RK3576 boards with [firmware built from edk2-rk3576](https://github.com/gahingwoo/edk2-rk3576#from-a-new-board-to-windows-or-linux) | RK3576 | 23H2 at most; the [drivers of the chip](tools/rk3576-drivers/README.md#any-other-rk3576-board), no Wi-Fi, Bluetooth or touch screen |
| JLCLab (LCKFB) [TaishanPi 1M](docs/boards/tspi1m-windows.md) | RK3566 | 23H2 |
| JLCLab (LCKFB) [TaishanPi 4M](docs/boards/tspi4m-windows.md) | RK3588 | 26H2; the NPU runs language models, no other AI programs |
| [Other RK3588 and RK3588S boards](https://github.com/gahingwoo/wddm-mali/blob/main/docs/RK3588-OTHER-BOARDS.md), such as ROCK 5B and Orange Pi 5 | RK3588 | GPU, video, NPU and USB 2.0. The board needs UEFI firmware first. We have tested this on the TaishanPi 4M only |

![Windows 11 on the TaishanPi 3M's DSI screen in landscape, reporting 10 touch points](docs/imgs/tspi3m-win11-touch-landscape.png)

## Easy install

Windows is already running on your board? We recommend
[Rockchip Tools](https://github.com/gahingwoo/rockchip-tools/releases/latest): a program with windows and buttons, no
command line.

1. On the board, download `rockchip-tools-<version>-windows-arm64-setup.exe`
   and run it.
2. Open Rockchip Tools, go to **Updates**, choose **Check now** and then
   **Update all**.
3. Restart Windows.

It finds out which of our five boards it runs on, takes the right drivers and
tells you later when there are newer ones. For another RK3588 board, read
[this page](https://github.com/gahingwoo/wddm-mali/blob/main/docs/RK3588-OTHER-BOARDS.md)
first. No Windows on the board yet: [install Windows](docs/INSTALL.md).

## Use it

- **[What works on which board](docs/status.md)**
- [Install Windows](docs/INSTALL.md)
- [Install and update the drivers](docs/update.md)
- [Display and screens](docs/display.md)
- [Sound](docs/sound.md)
- [Wi-Fi and Bluetooth](docs/wifi-bluetooth.md)
- [Video playback](docs/video.md), [video encoder](docs/video-encoder.md)
- [3D and which programs run](docs/3d.md)
- [NPU and AI programs](docs/npu.md)
- [NVMe drives](docs/nvme.md)
- **[Something is wrong](docs/troubleshooting.md)**

![TaishanPi 1M driving two displays under Windows 11: HDMI at 1920x1080 and its 480x800 DSI screen as an extended desktop](docs/imgs/tspi1m-win11-dual-display.png)

![Windows 11 on the TaishanPi 4M (RK3588): Edge plays a 4K H.264 film with the hardware video decoder, Task Manager shows the Mali-G610 at 7 % and 49 °C](docs/imgs/tspi4m-win11-video-4k.png)

TaishanPi 4M: 4K H.264 at 30 fps, decoded by the RK3588's video decoder. Film:
[Big Buck Bunny](https://www.bigbuckbunny.org), (c) Blender Foundation,
[CC BY 3.0](https://creativecommons.org/licenses/by/3.0/).

## Change it

Want to fix something? [CONTRIBUTING](CONTRIBUTING.md): build, test and send it
in one evening, without a Windows computer. Then the
[overview](docs/dev/overview.md) and all
[developer documentation](docs/dev/README.md).

The graphics driver is in [wddm-mali](https://github.com/gahingwoo/wddm-mali),
the NPU driver in [woa-rockchip-npu](https://github.com/gahingwoo/woa-rockchip-npu);
the driver package here has both.

## Acknowledgements

Thanks to [JLC](https://jlc.com/) (嘉立创) for sponsoring the JLCLab (LCKFB) TaishanPi 3M, its MIPI DSI screen, the fan and the EC20 4G module used for this work, and to [ArmSoM](https://www.armsom.org/) for sponsoring the CM5 module and the CM5-IO board.

The ported drivers are the work of the worproject Rockchip-Windows-Drivers
authors: Mario Bălănică (SD/eMMC), CoolStar (GPIO, I2C, DMA, audio) and Doug
Cook (Ethernet), building on Microsoft's driver samples.

## License

Code written for this repository is GPL-2.0-only ([LICENSE](LICENSE)), or
GPL-2.0-or-later where a file says so.
Releases before this change were MIT and stay MIT. The ported drivers keep
their own licences, and RK3576 changes to them are made under the same
licence as the driver they change; see [THIRD_PARTY.md](THIRD_PARTY.md).
