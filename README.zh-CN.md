# woa-rockchip：RK3588、RK3576、RK3566 开发板的 Windows 11 驱动

[English](README.md) | 简体中文

让 Rockchip 开发板跑 Windows on Arm：驱动，以及用来安装 Windows 的 U 盘映像。

![任务管理器的 NPU 页显示 Rockchip RK3588 NPU (MCDM) 三个核的曲线，都在工作；旁边的 Charsiu Desktop 正在回答问题](docs/imgs/tspi4m-2026-12-30-npu-mcdm.png)

*TaishanPi 4M（RK3588），Windows 11 26H2：Charsiu Desktop 用 Llama 3.2 1B 回答问题，任务管理器显示三个 NPU 核的负载。2026-12-30 用 charsiu 的开发版拍摄。*

## 从哪里开始

- **你有我们五块板子中的一块**（ArmSoM CM5-IO、Radxa ROCK 4D、TaishanPi 1M、3M、4M）：[安装驱动](#轻松安装)；还没有 Windows，先[安装 Windows](docs/INSTALL.zh-CN.md)。
- **你有其他 RK3588 板子**，例如 ROCK 5B、Orange Pi 5：[两种装法](#其他-rk3588-板子两种装法)。这些驱动我们只在 TaishanPi 4M 上运行过。
- **只想先看看**：[各板能用什么](docs/status.zh-CN.md)，[更多图片](#使用)。

## 轻松安装

板子上已经有 Windows 了？推荐用 [Rockchip Tools](https://github.com/gahingwoo/rockchip-tools/releases/latest)：图形界面，点按钮就能装，不用命令行。

1. 在板子上下载 `rockchip-tools-<版本>-windows-arm64-setup.exe` 并运行。
2. 打开 Rockchip Tools，进入**更新**，先点**立即检查**，再点**全部更新**。
3. 重启 Windows。

它会自己认出是五块板子里的哪一块，装上对应的驱动，以后有新版也会提示。其他 RK3588 板子请先看[这一页](https://github.com/gahingwoo/wddm-mali/blob/main/docs/RK3588-OTHER-BOARDS.zh-CN.md)。板子上还没有 Windows：[安装 Windows](docs/INSTALL.zh-CN.md)。

## 其他 RK3588 板子：两种装法

| 你想要 | 用哪种 | 有什么 |
|---|---|---|
| **长期用，求稳定** | [刷你那块板的我们的固件](https://github.com/gahingwoo/edk2-rk3588/releases/latest) | 显卡全速、显卡温度、过热保护、视频解码、USB 2.0，15 块板还有 NPU |
| **先体验，不刷固件** | [免刷版](tools/rk3576-drivers/README.zh-CN.md#固件里没有-gpu)：保留现在的 edk2-rk3588 固件，只在 Windows 里装 | 显卡 297 MHz（桌面每秒 60 帧，3D 大约一半速度）、视频解码、USB 2.0。没有 NPU、显卡温度和过热保护，请装散热片 |

### 其他 RK3588 板子也能轻松安装

板子上要已经有 Windows 11 24H2 或更新的版本。如果要刷我们的固件，先确认自己能把原来的固件写回去。

1. 打算长期用：[刷你那块板的我们的固件](https://github.com/gahingwoo/wddm-mali/blob/main/docs/RK3588-OTHER-BOARDS.zh-CN.md#2-下载你的板子的固件)。不刷固件就跳过这一步。
2. 在板子上从[最新版](https://github.com/gahingwoo/woa-rockchip/releases/latest)下载 `rockchip-drivers-arm64-<版本>.zip` 并解压。
3. 只需做一次：驱动是测试签名的，固件里的安全启动（Secure Boot）要关闭。以管理员身份打开命令提示符，运行 `bcdedit /set testsigning on`，然后重启。
4. 在解压出的文件夹里以管理员身份打开命令提示符，运行一行命令：

   | 你的固件 | 运行 |
   |---|---|
   | 我们的固件 | `install.cmd /online rk3588` |
   | 别的固件，不刷 | `install.cmd /online rk3588 /gputable` |

   不刷固件时，先运行 `powercfg /h off`，以后也不要再打开：休眠和快速启动必须一直关着。

5. 重启 Windows。

安装程序会先检查板子；不刷固件时，它会说明能得到什么，再请你确认。`install.cmd /uninstall rk3588` 会全部删除。以后再换成我们的固件也可以，不用重装 Windows。这两种装法我们都只在 TaishanPi 4M 上运行过。

## 支持哪些板子

| 支持级别 | 板子 | 意思 |
|---|---|---|
| **正式支持** | ArmSoM CM5-IO、JLCLab (LCKFB) TaishanPi 3M、Radxa ROCK 4D（RK3576）；[TaishanPi 1M](docs/boards/tspi1m-windows.zh-CN.md)（RK3566）；[TaishanPi 4M](docs/boards/tspi4m-windows.zh-CN.md)（RK3588） | 板子在我们手上，出问题我们修 |
| **用户确认能用** | Orange Pi 5 Pro（RK3588S） | 我们没有这块板。有用户在上面用我们的显卡驱动运行 Windows 11 25H2 |
| **可以试** | 其他 RK3588 和 RK3588S 板子，例如 ROCK 5B、Orange Pi 5、NanoPC-T6 | 同样的芯片，同样的驱动：显卡、视频解码、NPU、USB 2.0。还没有人告诉我们结果。先下载[你那块板的固件](https://github.com/gahingwoo/edk2-rk3588/releases/latest)：[一步一步来](https://github.com/gahingwoo/wddm-mali/blob/main/docs/RK3588-OTHER-BOARDS.zh-CN.md) |
| **需要移植** | 其他 RK3576 板子，例如 ArmSoM Sige5、NanoPi M5 | 驱动适合这种芯片，但板子要先有自己的[固件](https://github.com/gahingwoo/edk2-rk3576)，然后用 [`rk3576`](tools/rk3576-drivers/README.zh-CN.md#其他-rk3576-板子) 安装驱动 |

试过哪块板？不管成不成功，请填一份简短的[板子报告](https://github.com/gahingwoo/wddm-mali/issues/new?template=board_report.yml)。能用的板子会在这张表里升级。我们没有的板子，我们尽力帮忙，但不保证能修好。

| 芯片 | Windows 11 | 说明 |
|---|---|---|
| RK3588 | 24H2 及以上，在 26H2 上测试 | NPU 能运行语言模型，其他 AI 程序用不了 |
| RK3576 | 最高 23H2 | NPU 同上 |
| RK3566 | 23H2 | 没有 NPU 驱动 |

### 你的 RK3588 板子不是 TaishanPi 4M？驱动也适用

驱动是按芯片写的，不绑定某一块板。我们只在 TaishanPi 4M 上实际运行过，另外有用户在 Orange Pi 5 Pro 上使用显卡驱动。[24 块板，各自哪些部分有驱动](docs/other-boards.zh-CN.md#rk3588-和-rk3588s)。

### 你的板子也是 RK3576？

同样的驱动适合所有 RK3576，但 Windows 需要专门为这块板子做的 UEFI 固件。不要刷别的板子的固件，电压和引脚不一样。据我们所知，还没有人在这些板子上用我们的驱动跑过 Windows。[9 块板，以及它们还缺什么](docs/other-boards.zh-CN.md#rk3576)。

## 使用

- **[各板能用什么](docs/status.zh-CN.md)**
- [安装 Windows](docs/INSTALL.zh-CN.md)
- [安装和更新驱动](docs/update.zh-CN.md)
- [显示和屏幕](docs/display.zh-CN.md)
- [声音](docs/sound.zh-CN.md)
- [Wi-Fi 和蓝牙](docs/wifi-bluetooth.zh-CN.md)
- [视频播放](docs/video.zh-CN.md)、[视频编码器](docs/video-encoder.zh-CN.md)
- [3D，以及哪些程序能跑](docs/3d.zh-CN.md)：Direct3D、OpenGL、OpenCL，还有 [RK3588 上的 Vulkan 1.4](docs/3d.zh-CN.md#rk3588-上的-vulkan)，需要自己打开
- [NPU 和 AI 程序](docs/npu.zh-CN.md)
- [NVMe 硬盘](docs/nvme.zh-CN.md)
- **[出问题了](docs/troubleshooting.zh-CN.md)**

![TaishanPi 3M 的 DSI 屏上横屏显示的 Windows 11，报告 10 点触摸](docs/imgs/tspi3m-win11-touch-landscape.png)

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
