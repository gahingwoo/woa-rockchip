# 其他 RK3588 和 RK3576 板子

[English](other-boards.md) | 简体中文

我们没有的板子，以及它们的哪些部分有驱动。我们自己的五块板子：[各板能用什么](status.zh-CN.md)。怎么开始：[两种装法](../README.zh-CN.md#其他-rk3588-板子两种装法)。

## 在其他 RK3588 板子上手动安装

板子上要已经有 Windows 11 24H2 或更新的版本（可以用[我们的安装程序](install-rk3588.zh-CN.md)装）。如果要刷我们的固件，先确认自己能把原来的固件写回去。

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

## RK3588 和 RK3588S

驱动是按芯片写的，不绑定某一块板。表里的“有驱动”是指：板子上有这个功能，也有对应的驱动。这张表根据固件和驱动整理，我们只在 TaishanPi 4M 上实际运行过，另外有用户在 Orange Pi 5 Pro 上使用显卡驱动。欢迎试用，并[告诉我们结果](https://github.com/gahingwoo/wddm-mali/issues/new?template=board_report.yml)。

| 板子 | 芯片 | 显卡、3D | 视频解码 | NPU | USB 2.0 | 网口 |
|---|---|---|---|---|---|---|
| Radxa ROCK 5B | RK3588 | 有驱动 | 有驱动 | 有驱动 | 有驱动 | 网卡厂家的驱动 |
| Radxa ROCK 5B+ | RK3588 | 有驱动 | 有驱动 | 有驱动 | 有驱动 | 网卡厂家的驱动 |
| Radxa ROCK 5 ITX | RK3588 | 有驱动 | 有驱动 | 有驱动 | 有驱动 | 网卡厂家的驱动 |
| Radxa ROCK 5A | RK3588S | 有驱动 | 有驱动 | 有驱动 | 有驱动 | worproject 的驱动 |
| Orange Pi 5 | RK3588S | 有驱动 | 有驱动 | 有驱动 | 有驱动 | worproject 的驱动 |
| Orange Pi 5 Plus | RK3588 | 有驱动 | 有驱动 | 有驱动 | 有驱动 | 网卡厂家的驱动 |
| Orange Pi 5 Pro | RK3588S | 有驱动 | 有驱动 | 有驱动 | 有驱动 | 还没有：Motorcomm YT6801，厂家的 Windows 驱动只有 x64 版 |
| FriendlyELEC NanoPC-T6 | RK3588 | 有驱动 | 有驱动 | 有驱动 | 有驱动 | 网卡厂家的驱动 |
| FriendlyELEC NanoPi M6 | RK3588S | 有驱动 | 有驱动 | 有驱动 | 有驱动 | worproject 的驱动 |
| FriendlyELEC NanoPi R6C | RK3588S | 有驱动 | 有驱动 | 有驱动 | 有驱动 | worproject 的驱动 |
| FriendlyELEC NanoPi R6S | RK3588S | 有驱动 | 有驱动 | 有驱动 | 有驱动 | worproject 的驱动 |
| FriendlyELEC CM3588 NAS | RK3588 | 有驱动 | 有驱动 | - | 有驱动 | 网卡厂家的驱动 |
| Firefly ROC-RK3588S-PC | RK3588S | 有驱动 | 有驱动 | 有驱动 | 有驱动 | worproject 的驱动 |
| Firefly AIO-3588Q | RK3588 | 有驱动 | 有驱动 | - | 有驱动 | worproject 的驱动 |
| Firefly ITX-3588J | RK3588 | 有驱动 | 有驱动 | - | 有驱动 | worproject 的驱动 |
| StationPC Station M3 | RK3588S | 有驱动 | 有驱动 | 有驱动 | 有驱动 | worproject 的驱动 |
| ameriDroid Indiedroid Nova | RK3588S | 有驱动 | 有驱动 | 有驱动 | 有驱动 | 网卡厂家的驱动 |
| Khadas Edge2 | RK3588S | 有驱动 | 有驱动 | - | 有驱动 | 没有网口 |
| Mixtile Blade 3 | RK3588 | 有驱动 | 有驱动 | - | 有驱动 | 网卡厂家的驱动 |
| Fydetab Duo | RK3588S | 有驱动 | 有驱动 | - | 有驱动 | 没有网口 |
| Hinlink H88K | RK3588 | 有驱动 | 有驱动 | - | 有驱动 | worproject 的驱动 |
| Mekotronics R58X | RK3588 | 有驱动 | 有驱动 | - | 有驱动 | worproject 的驱动 |
| Mekotronics R58 Mini | RK3588 | 有驱动 | 有驱动 | - | 有驱动 | worproject 的驱动 |
| BuzzTV PowerStation 6 | RK3588 | 有驱动 | 有驱动 | - | 有驱动 | worproject 的驱动 |

- [我们的固件](https://github.com/gahingwoo/edk2-rk3588/releases/latest)已经打开了这些功能，表里每块板都有自己的镜像。USB 2.0 需要 Windows 11 24H2 及以上：[一步一步来](https://github.com/gahingwoo/wddm-mali/blob/main/docs/RK3588-OTHER-BOARDS.zh-CN.md)。
- 想保留现在的固件，而它没有显卡支持？用[驱动包里的一张表](../tools/rk3576-drivers/README.zh-CN.md#固件里没有-gpu)也能用上显卡和视频解码，但速度较慢，也没有 NPU。
- USB 3 用 Windows 自带的驱动。NVMe 也是，但在 RK3588 上，Windows 用自带的 NVMe 驱动可能会卡死；[我们的安装程序](install-rk3588.zh-CN.md)会装上我们的驱动。SATA 硬盘在这颗芯片上不能用：worproject 的说明是 Windows 用自带的 SATA 驱动会在启动时卡住。SD 卡和 eMMC 用 [worproject 的驱动](https://github.com/worproject/Rockchip-Windows-Drivers)。
- 表里没有，但也是 RK3588？先要有这块板子的[固件移植](https://github.com/edk2-porting/edk2-rk3588)，然后同样的驱动就能用。

## RK3576

同样的驱动适合所有 RK3576。这些板子缺的是固件：Windows 需要专门为这块板子做的 UEFI 固件，[我们的固件](https://github.com/gahingwoo/edk2-rk3576)目前支持 CM5-IO、TaishanPi 3M 和 ROCK 4D。不要刷别的板子的固件，电压和引脚不一样。

| 板子 | 显卡、3D | 视频解码和编码 | NPU | eMMC、SD 卡 | 网口 |
|---|---|---|---|---|---|
| 100ASK DshanPi A1 | 有驱动 | 有驱动 | 有驱动 | 有驱动：eMMC、SD | 有驱动 |
| Anbernic RG Vita Pro | 有驱动 | 有驱动 | 有驱动 | 有驱动：eMMC、SD | - |
| ArmSoM Sige5 | 有驱动 | 有驱动 | 有驱动 | 有驱动：eMMC、SD | 有驱动 |
| Firefly ROC-RK3576-PC | 有驱动 | 有驱动 | 有驱动 | 有驱动：eMMC、SD | 有驱动 |
| FriendlyELEC NanoPi M5 | 有驱动 | 有驱动 | 有驱动 | 有驱动：SD | 有驱动 |
| FriendlyELEC NanoPi R76S | 有驱动 | 有驱动 | 有驱动 | 有驱动：eMMC、SD | 网卡厂家的驱动 |
| Khadas Edge-2L | 有驱动 | 有驱动 | 有驱动 | 有驱动：eMMC | 没查到 |
| Luckfox Omni3576 | 有驱动 | 有驱动 | 有驱动 | 有驱动：eMMC、SD | 没查到 |
| Vicharak Axon Lite | 有驱动 | 有驱动 | 有驱动 | 有驱动：eMMC、SD | 有驱动 |

- 每块板有什么硬件，是从主线 Linux 对它的描述里整理的。据我们所知，还没有人在这些板子上用我们的驱动跑过 Windows。
- Windows 11 最高 23H2。UFS 存储这里没有驱动。
- 有这样的板子，也会用串口？我们可以帮你移植：[告诉我们](https://github.com/gahingwoo/wddm-mali/issues/new?template=board_report.yml)。
