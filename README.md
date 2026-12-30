# woa-rockchip: Windows 11 on Arm drivers for RK3588, RK3576 and RK3566 boards

English | [简体中文](README.zh-CN.md)

[![CI](https://github.com/gahingwoo/woa-rockchip/actions/workflows/ci.yml/badge.svg)](https://github.com/gahingwoo/woa-rockchip/actions/workflows/ci.yml)
[![License: GPL-2.0](https://img.shields.io/badge/license-GPL--2.0-blue.svg)](LICENSE)

Windows on Arm for Rockchip boards: the drivers, and a USB stick image that
installs Windows.

## Another RK3588 board: two ways to use the drivers

| You want | Take | You get |
|---|---|---|
| **To use it every day** | [Our firmware for your board](https://github.com/gahingwoo/edk2-rk3588/releases/latest) | The GPU at full speed and its temperature, protection against overheating, the video decoder, USB 2.0, and on 15 boards the NPU |
| **A first look, nothing flashed** | [The no-flash way](tools/rk3576-drivers/README.md#a-firmware-without-the-gpu): keep your edk2-rk3588 firmware and install only in Windows | The GPU at 297 MHz (desktop at 60 frames a second, 3D at about half speed), the video decoder and USB 2.0. No NPU, no GPU temperature and no protection against overheating, so fit a heatsink |

    install.cmd /online rk3588 /gputable

That is the no-flash way, from the [driver package](https://github.com/gahingwoo/woa-rockchip/releases/latest),
on Windows 11 24H2 or later. You can change to our firmware later: Windows stays.
We ran it on the TaishanPi 4M only.

## Which boards

| Support | Boards | What it means |
|---|---|---|
| **Supported** | ArmSoM CM5-IO, JLCLab (LCKFB) TaishanPi 3M, Radxa ROCK 4D (RK3576); [TaishanPi 1M](docs/boards/tspi1m-windows.md) (RK3566); [TaishanPi 4M](docs/boards/tspi4m-windows.md) (RK3588) | We have the board and repair what breaks |
| **Confirmed by a user** | Orange Pi 5 Pro (RK3588S) | We do not have it. A user runs Windows 11 25H2 with our graphics driver on it |
| **You can try** | Other RK3588 and RK3588S boards, such as ROCK 5B, Orange Pi 5 and NanoPC-T6 | Same chip, same drivers: GPU, video decoder, NPU and USB 2.0. Nobody has told us yet how it went. Download the [firmware for your board](https://github.com/gahingwoo/edk2-rk3588/releases/latest) first: [step by step](https://github.com/gahingwoo/wddm-mali/blob/main/docs/RK3588-OTHER-BOARDS.md) |
| **Needs a port** | Other RK3576 boards, such as ArmSoM Sige5 and NanoPi M5 | The drivers fit the chip, but the board needs [firmware](https://github.com/gahingwoo/edk2-rk3576) of its own first. Then install the drivers with [`rk3576`](tools/rk3576-drivers/README.md#any-other-rk3576-board) |

You tried a board? Send a short
[board report](https://github.com/gahingwoo/wddm-mali/issues/new?template=board_report.yml),
whether it works or not. A board that works moves up in this table. On boards we do not have we help as far as we can, but cannot
promise a repair.

| Chip | Windows 11 | Worth knowing |
|---|---|---|
| RK3588 | 24H2 and later, tested on 26H2 | The NPU runs language models, no other AI programs |
| RK3576 | 23H2 at most | The same for the NPU |
| RK3566 | 23H2 | No NPU driver |

### Your RK3588 board is not a TaishanPi 4M? The drivers fit it too

They are made for the chip, not for one board. "Driver" below means: the part is
in the chip or on the board, and there is a driver for it. This is read from the
firmware and the drivers. We have run them on the TaishanPi 4M only, and a user
runs the graphics driver on an Orange Pi 5 Pro. Try it and
[tell us](https://github.com/gahingwoo/wddm-mali/issues/new?template=board_report.yml).

| Board | Chip | GPU, 3D | Video decoder | NPU | USB 2.0 | Ethernet |
|---|---|---|---|---|---|---|
| Radxa ROCK 5B | RK3588 | driver | driver | driver | driver | the network chip maker's driver |
| Radxa ROCK 5B+ | RK3588 | driver | driver | driver | driver | the network chip maker's driver |
| Radxa ROCK 5 ITX | RK3588 | driver | driver | driver | driver | the network chip maker's driver |
| Radxa ROCK 5A | RK3588S | driver | driver | driver | driver | worproject's driver |
| Orange Pi 5 | RK3588S | driver | driver | driver | driver | worproject's driver |
| Orange Pi 5 Plus | RK3588 | driver | driver | driver | driver | the network chip maker's driver |
| Orange Pi 5 Pro | RK3588S | driver | driver | driver | driver | the network chip maker's driver |
| FriendlyELEC NanoPC-T6 | RK3588 | driver | driver | driver | driver | the network chip maker's driver |
| FriendlyELEC NanoPi M6 | RK3588S | driver | driver | driver | driver | worproject's driver |
| FriendlyELEC NanoPi R6C | RK3588S | driver | driver | driver | driver | worproject's driver |
| FriendlyELEC NanoPi R6S | RK3588S | driver | driver | driver | driver | worproject's driver |
| FriendlyELEC CM3588 NAS | RK3588 | driver | driver | - | driver | the network chip maker's driver |
| Firefly ROC-RK3588S-PC | RK3588S | driver | driver | driver | driver | worproject's driver |
| Firefly AIO-3588Q | RK3588 | driver | driver | - | driver | worproject's driver |
| Firefly ITX-3588J | RK3588 | driver | driver | - | driver | worproject's driver |
| StationPC Station M3 | RK3588S | driver | driver | driver | driver | worproject's driver |
| ameriDroid Indiedroid Nova | RK3588S | driver | driver | driver | driver | the network chip maker's driver |
| Khadas Edge2 | RK3588S | driver | driver | - | driver | no port |
| Mixtile Blade 3 | RK3588 | driver | driver | - | driver | the network chip maker's driver |
| Fydetab Duo | RK3588S | driver | driver | - | driver | no port |
| Hinlink H88K | RK3588 | driver | driver | - | driver | worproject's driver |
| Mekotronics R58X | RK3588 | driver | driver | - | driver | worproject's driver |
| Mekotronics R58 Mini | RK3588 | driver | driver | - | driver | worproject's driver |
| BuzzTV PowerStation 6 | RK3588 | driver | driver | - | driver | worproject's driver |

- [Our firmware](https://github.com/gahingwoo/edk2-rk3588/releases/latest) has all
  of it switched on, one image for each board of this table. The USB 2.0 ports
  need Windows 11 24H2 or later: [step by step](https://github.com/gahingwoo/wddm-mali/blob/main/docs/RK3588-OTHER-BOARDS.md).
- You want to keep the firmware you have, and it knows no GPU? The GPU and the
  video decoder also work [with a table of the driver package](tools/rk3576-drivers/README.md#a-firmware-without-the-gpu),
  more slowly and without the NPU.
- SATA and USB 3 use the drivers of Windows. So does NVMe, but on the RK3588
  Windows can freeze with its own NVMe driver. SD cards and the eMMC use
  [worproject's](https://github.com/worproject/Rockchip-Windows-Drivers).
- Not in the list, but with an RK3588? It needs a
  [firmware port](https://github.com/edk2-porting/edk2-rk3588) first, then the
  same drivers fit.

### Your board has an RK3576 too?

The same drivers fit every RK3576. What these boards miss is firmware: Windows
needs UEFI firmware made for the board, and today
[ours](https://github.com/gahingwoo/edk2-rk3576) is for the CM5-IO, the TaishanPi 3M and the ROCK 4D. Do not flash the
firmware of another board: its voltages and pins differ.

| Board | GPU, 3D | Video decoder and encoder | NPU | eMMC, SD card | Ethernet |
|---|---|---|---|---|---|
| 100ASK DshanPi A1 | driver | driver | driver | driver: eMMC, SD | driver |
| Anbernic RG Vita Pro | driver | driver | driver | driver: eMMC, SD | - |
| ArmSoM Sige5 | driver | driver | driver | driver: eMMC, SD | driver |
| Firefly ROC-RK3576-PC | driver | driver | driver | driver: eMMC, SD | driver |
| FriendlyELEC NanoPi M5 | driver | driver | driver | driver: SD | driver |
| FriendlyELEC NanoPi R76S | driver | driver | driver | driver: eMMC, SD | the network chip maker's driver |
| Khadas Edge-2L | driver | driver | driver | driver: eMMC | not checked |
| Luckfox Omni3576 | driver | driver | driver | driver: eMMC, SD | not checked |
| Vicharak Axon Lite | driver | driver | driver | driver: eMMC, SD | driver |

- What is on each board is read from its description in mainline Linux. As far as we know,
  none of these boards has run Windows with our drivers yet.
- Windows 11 23H2 at most. UFS storage has no driver here.
- You have such a board and can use a serial console? We help with the port:
  [tell us](https://github.com/gahingwoo/wddm-mali/issues/new?template=board_report.yml).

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
