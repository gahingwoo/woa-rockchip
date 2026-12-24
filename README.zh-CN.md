# woa-rockchip

[English](README.md) | 简体中文

Rockchip RK3576 开发板（ArmSoM CM5-IO、JLCLab (LCKFB) TaishanPi 3M、Radxa ROCK 4D）以及 JLCLab (LCKFB) TaishanPi 1M（RK3566）和 TaishanPi 4M（RK3588）的 Windows on Arm 驱动，以及把 Windows 装到 eMMC（ROCK 4D 上是 NVMe）上的 WinPE 映像和脚本。先装固件。

| 板子 | SoC | Windows 11 | 固件 | 能用什么 |
|---|---|---|---|---|
| ArmSoM CM5-IO、TaishanPi 3M、Radxa ROCK 4D | RK3576 | 最高 23H2 | [edk2-rk3576 0.6.2](https://github.com/gahingwoo/edk2-rk3576/releases/tag/0.6.2) | [见下表](#rk3576-板子) |
| TaishanPi 4M | RK3588 | 23H2 或更新，在 26H2 上测试 | [edk2-rk3588 v1.1-tspi4m.1](https://github.com/gahingwoo/edk2-rk3588/releases/tag/v1.1-tspi4m.1)（预发布版） | [TaishanPi 4M](docs/boards/tspi4m-windows.zh-CN.md) |
| TaishanPi 1M | RK3566 | 23H2 或更新 | [quartz64_uefi v2.3-tspi1m.4](https://github.com/gahingwoo/quartz64_uefi/releases/tag/v2.3-tspi1m.4) | [TaishanPi 1M](docs/boards/tspi1m-windows.zh-CN.md) |

![TaishanPi 3M 的 DSI 屏上横屏显示的 Windows 11，报告 10 点触摸](docs/imgs/tspi3m-win11-touch-landscape.png)

![JLCLab (LCKFB) TaishanPi 1M（RK3566）上的 Windows 11：设置，关于](docs/imgs/tspi1m-win11-about.png)

![TaishanPi 1M 在 Windows 11 下同时驱动两块屏：HDMI 1920x1080，480x800 的 DSI 屏作为扩展桌面](docs/imgs/tspi1m-win11-dual-display.png)

![TaishanPi 4M（RK3588）上的 Windows 11：Edge 用硬件解码器播放 4K H.264 影片，任务管理器显示 Mali-G610 占用 7%、49 °C](docs/imgs/tspi4m-win11-video-4k.png)

TaishanPi 4M：4K H.264、30 帧，由 RK3588 的视频解码器解码。任务管理器里的 GPU 温度从下一个驱动版本开始显示。影片：[Big Buck Bunny](https://www.bigbuckbunny.org)，(c) Blender Foundation，[CC BY 3.0](https://creativecommons.org/licenses/by/3.0/deed.zh-hans)。

## 安装

下面是 RK3576 板子的步骤；[TaishanPi 4M](docs/boards/tspi4m-windows.zh-CN.md) 和 [TaishanPi 1M](docs/boards/tspi1m-windows.zh-CN.md) 见各自的页面。

1. 把 edk2-rk3576 固件以完整映像写到 eMMC（ROCK 4D：SPI NOR 和 NVMe，见[它的说明](docs/INSTALL.zh-CN.md#radxa-rock-4d)）。
2. 按[安装说明](docs/INSTALL.zh-CN.md)操作：[最新正式版](https://github.com/gahingwoo/woa-rockchip/releases/latest)的 WinPE U 盘，Windows 11 23H2 ARM64 ISO 里的 `install.wim`，运行一个脚本。

也可以用 [Maskrom Studio](https://github.com/gahingwoo/maskrom-studio) 在电脑上直接安装，不用 U 盘。

之后：[在 Windows 下使用硬件](docs/features.zh-CN.md)、[添加和替换驱动](docs/drivers.zh-CN.md)、[故障排查](docs/troubleshooting.zh-CN.md)。

## 状态

### RK3576 板子

Windows 11 23H2（22631）。板测：在该板上实际跑通。仅 CI：CI 能编译，没在该板上跑过。没试过：没在该板上跑过。请用 [edk2-rk3576 0.6.2](https://github.com/gahingwoo/edk2-rk3576/releases/tag/0.6.2) 固件；下面所有功能都需要 0.5.0 或更新。ROCK 4D 从 NVMe 运行 Windows。

| 功能 | 驱动 | CM5-IO | TaishanPi 3M | ROCK 4D | 备注 |
|---|---|---|---|---|---|
| eMMC（系统盘） | dwcsdhc | 板测 | 板测 | 无此硬件 | 32 GB 的 CM5、64 GB 的 TaishanPi 3M；64、128 GB 的 CM5 和 32、128 GB 的 TaishanPi 3M：仅 CI |
| SD 卡 | dwcmshc | 板测 | 板测 | 没试过 | |
| NVMe | 系统自带 stornvme | 板测 | 无此硬件 | 板测 | ROCK 4D：系统盘 |
| USB-A | 系统自带 usbxhci | 板测 | 板测 | 没试过 | |
| USB-C | 系统自带 usbxhci | 板测 | 板测 | 没试过 | CM5-IO：USB 2.0。TaishanPi 3M：只认上电时已插的设备 |
| 以太网 | dwc_eqos | 板测 | 板测 | 板测 | |
| GPIO、I2C、SPI、DMA | rk3xgpio、rk3xi2c、rk3xspi、pl330dma | 板测 | 板测 | 没试过 | 驱动能启动 |
| 40 针排针供应用使用 | rk3xuart、系统自带 rhproxy | 板测 | 板测 | 板测 | 固件里默认关闭；[40 针排针](docs/pin40.zh-CN.md) |
| 显示，帧缓冲 | 系统自带 BasicDisplay | 板测 | 板测 | 板测 | 一个分辨率 |
| 显示，GPU | [wddm-mali](https://github.com/gahingwoo/wddm-mali) | 板测 | 板测 | 板测 | |
| 触摸（DSI 屏） | gt9271 | 无此硬件 | 板测 | 无此硬件 | |
| 耳机孔、麦克风 | rk3xi2sbus、csaudiork3x、es8323 | 无此硬件 | 板测 | 板测 | ROCK 4D：插拔检测（rk3xsaradc）没试过 |
| HDMI 音频 | 同上 | 板测 | 板测 | 板测 | 配合 wddm-mali |
| 蓝牙 | bcm4345bt | 板测 | 板测 | 无 | 不能通话。CM5-IO：射频启动，没试过配对 |
| Wi-Fi | bcmwlwifi（Windows 11）、bcmwlwdi（Windows 10） | 板测 | 板测 | 无 | 2.4 GHz；5 GHz 连不上某台用 36 信道的路由器。ROCK 4D：它的 AIC8800 没有驱动。[无线](docs/dev/wireless.zh-CN.md) |
| NPU | [woa-rockchip-npu](https://github.com/gahingwoo/woa-rockchip-npu) | 板测 | 板测 | 板测 | CM5-IO：在 Windows 10 上测试 |
| 视频解码器（VDPU383） | vdpu383 | 板测 | 板测 | 板测 | 配合 wddm-mali，Edge、Chrome、mpv 可硬解 H.264、HEVC、VP9、AV1 |
| ADC 按键 | [rk3xsaradc](drivers/adc/rk3xsaradc) | 板测 | 板测 | 板测 | TaishanPi 3M：Recovery 键作电源按钮 |
| 电源键（RK806） | [rk806pwrkey](drivers/input/rk806pwrkey) | 板测 | 无此硬件 | 板测 | |
| 板载指示灯 | [rkled](drivers/leds/rkled) | 无此硬件 | 板测 | 板测 | |
| 硬件看门狗 | 系统自带（固件 WDAT） | 板测 | 板测 | 板测 | 用 [wdthang](tools/wdthang) 测试 |
| RTC、PMIC、引脚控制器 | [null](drivers/null) | 板测 | 板测 | 板测 | 不需要驱动，只给设备起名 |
| EEPROM | [rkeeprom](drivers/misc/rkeeprom) | 无此硬件 | 无此硬件 | 板测 | |

每项结果都来自同一块板子。细节见[硬件功能](docs/features.zh-CN.md)。

### TaishanPi 4M 和 1M

[TaishanPi 4M](docs/boards/tspi4m-windows.zh-CN.md)（RK3588）和 [TaishanPi 1M](docs/boards/tspi1m-windows.zh-CN.md)（RK3566）用的驱动有一部分不同，状态表在各自的页面里。

## 正式版

[最新正式版](https://github.com/gahingwoo/woa-rockchip/releases/latest)的文件五块板共用：

- `woa-rockchip-winpe-<版本>.img.xz`：WinPE 映像；
- `rockchip-drivers-arm64-<版本>.zip`：全部驱动，带 `install.cmd`；
- `rockchip-tools-arm64-<版本>.zip`：rk-monitor 和 NPU 工具；
- `SHA256SUMS.txt`。

名字里带 `rk3576` 的是同样的文件，沿用 0.8.0 及以前的名字，下载哪个都行。RK3576 板子配合 edk2-rk3576 0.6.2 固件，TaishanPi 1M 配合 quartz64_uefi v2.3-tspi1m.4 固件，TaishanPi 4M 配合 edk2-rk3588 v1.1-tspi4m.1 固件（预发布版）。

[`ci`](https://github.com/gahingwoo/woa-rockchip/releases/tag/ci) 预发布版包含 `main` 最近一次成功构建的 WinPE 映像（`woa-rk3576-winpe-ci-<sha>.img.xz`）、驱动包和工具包。每次构建成功都会替换它，整体没有测试过。除非需要只在 `main` 上的改动，否则请用正式版。Maskrom Studio 的 CI 档用的就是它。

正在用 0.7.0 或 0.8.0 的请更新：0.8.1 修复了其中 GPU 驱动的安全问题（[发布说明](https://github.com/gahingwoo/woa-rockchip/releases/tag/0.8.1)，英文）。

## 开发文档

[架构](docs/dev/architecture.zh-CN.md)、[编译](docs/dev/building.zh-CN.md)、[调试](docs/dev/debugging.zh-CN.md)、[崩溃转储](docs/dev/crashdump.md)、[音频](docs/dev/audio.zh-CN.md)、[显示](docs/dev/display.zh-CN.md)、[无线](docs/dev/wireless.zh-CN.md)、[视频解码](docs/dev/video-decode.zh-CN.md)、[EC20 4G](docs/dev/ec20.zh-CN.md)。

## 致谢

感谢[嘉立创](https://jlc.com/)（JLC）赞助本项目使用的 JLCLab (LCKFB) TaishanPi 3M、MIPI DSI 屏、风扇和 EC20 4G 模块，感谢 [ArmSoM](https://www.armsom.org/) 赞助 CM5 核心板和 CM5-IO 底板。

移植来的驱动出自 worproject Rockchip-Windows-Drivers 的作者：Mario Bălănică（SD/eMMC）、CoolStar（GPIO、I2C、DMA、音频）和 Doug Cook（以太网），基于 Microsoft 的驱动示例。

## 许可证

为本仓库编写的代码采用 GPL-2.0-only（[LICENSE](LICENSE)）。在此之前的正式版是 MIT，仍保持 MIT。移植的驱动保留各自的许可证，对它们的 RK3576 改动沿用所改驱动的许可证；见 [THIRD_PARTY.md](THIRD_PARTY.zh-CN.md)。
