# woa-rockchip

[English](README.md) | 简体中文

让 Rockchip 开发板跑 Windows on Arm：驱动，以及用来安装 Windows 的 U 盘映像。

| 板子 | 芯片 | Windows 11 |
|---|---|---|
| ArmSoM CM5-IO | RK3576 | 最高 23H2 |
| JLCLab (LCKFB) TaishanPi 3M | RK3576 | 最高 23H2 |
| Radxa ROCK 4D | RK3576 | 最高 23H2 |
| 其他 RK3576 板子，[固件用 edk2-rk3576 构建](https://github.com/gahingwoo/edk2-rk3576#from-a-new-board-to-windows-or-linux) | RK3576 | 最高 23H2；有[芯片自身的驱动](tools/rk3576-drivers/README.zh-CN.md#其他-rk3576-板子)，没有 Wi-Fi、蓝牙和触摸屏 |
| JLCLab (LCKFB) [TaishanPi 1M](docs/boards/tspi1m-windows.zh-CN.md) | RK3566 | 23H2 |
| JLCLab (LCKFB) [TaishanPi 4M](docs/boards/tspi4m-windows.zh-CN.md) | RK3588 | 26H2；NPU 能运行语言模型，其他 AI 程序用不了 |
| [其他 RK3588 和 RK3588S 板子](https://github.com/gahingwoo/wddm-mali/blob/main/docs/RK3588-OTHER-BOARDS.zh-CN.md)，例如 ROCK 5B、Orange Pi 5 | RK3588 | 显卡、视频、NPU、USB 2.0。需要先有这块板子的 UEFI 固件。我们只在 TaishanPi 4M 上测过 |

![TaishanPi 3M 的 DSI 屏上横屏显示的 Windows 11，报告 10 点触摸](docs/imgs/tspi3m-win11-touch-landscape.png)

## 轻松安装

板子上已经有 Windows 了？推荐用 [Rockchip Tools](https://github.com/gahingwoo/rockchip-tools/releases/latest)：图形界面，点按钮就能装，不用命令行。

1. 在板子上下载 `rockchip-tools-<版本>-windows-arm64-setup.exe` 并运行。
2. 打开 Rockchip Tools，进入**更新**，先点**立即检查**，再点**全部更新**。
3. 重启 Windows。

它会自己认出是五块板子里的哪一块，装上对应的驱动，以后有新版也会提示。其他 RK3588 板子请先看[这一页](https://github.com/gahingwoo/wddm-mali/blob/main/docs/RK3588-OTHER-BOARDS.zh-CN.md)。板子上还没有 Windows：[安装 Windows](docs/INSTALL.zh-CN.md)。

## 使用

- **[各板能用什么](docs/status.zh-CN.md)**
- [安装 Windows](docs/INSTALL.zh-CN.md)
- [安装和更新驱动](docs/update.zh-CN.md)
- [显示和屏幕](docs/display.zh-CN.md)
- [声音](docs/sound.zh-CN.md)
- [Wi-Fi 和蓝牙](docs/wifi-bluetooth.zh-CN.md)
- [视频播放](docs/video.zh-CN.md)、[视频编码器](docs/video-encoder.zh-CN.md)
- [3D，以及哪些程序能跑](docs/3d.zh-CN.md)
- [NPU 和 AI 程序](docs/npu.zh-CN.md)
- [NVMe 硬盘](docs/nvme.zh-CN.md)
- **[出问题了](docs/troubleshooting.zh-CN.md)**

![TaishanPi 1M 在 Windows 11 下同时驱动两块屏：HDMI 1920x1080，480x800 的 DSI 屏作为扩展桌面](docs/imgs/tspi1m-win11-dual-display.png)

![TaishanPi 4M（RK3588）上的 Windows 11：Edge 用硬件解码器播放 4K H.264 影片，任务管理器显示 Mali-G610 占用 7%、49 °C](docs/imgs/tspi4m-win11-video-4k.png)

TaishanPi 4M：4K H.264、30 帧，由 RK3588 的视频解码器解码。影片：[Big Buck Bunny](https://www.bigbuckbunny.org)，(c) Blender Foundation，[CC BY 3.0](https://creativecommons.org/licenses/by/3.0/deed.zh-hans)。

## 开发

想修点什么？看[参与进来](CONTRIBUTING.zh-CN.md)：不需要 Windows 电脑，一个晚上就能编译、测试并提交。然后看[总览](docs/dev/overview.md)和全部[开发文档](docs/dev/README.md)（目录是英文，部分页面有中文）。

显卡驱动在 [wddm-mali](https://github.com/gahingwoo/wddm-mali)，NPU 驱动在 [woa-rockchip-npu](https://github.com/gahingwoo/woa-rockchip-npu)；这里的驱动包两个都有。

## 致谢

感谢[嘉立创](https://jlc.com/)（JLC）赞助本项目使用的 JLCLab (LCKFB) TaishanPi 3M、MIPI DSI 屏、风扇和 EC20 4G 模块，感谢 [ArmSoM](https://www.armsom.org/) 赞助 CM5 核心板和 CM5-IO 底板。

移植来的驱动出自 worproject Rockchip-Windows-Drivers 的作者：Mario Bălănică（SD/eMMC）、CoolStar（GPIO、I2C、DMA、音频）和 Doug Cook（以太网），基于 Microsoft 的驱动示例。

## 许可证

为本仓库编写的代码采用 GPL-2.0-only（[LICENSE](LICENSE)），文件头写明 GPL-2.0-or-later 的除外。在此之前的正式版是 MIT，仍保持 MIT。移植的驱动保留各自的许可证，对它们的 RK3576 改动沿用所改驱动的许可证；见 [THIRD_PARTY.md](THIRD_PARTY.zh-CN.md)。
