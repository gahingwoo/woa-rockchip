# 在 RK3588 板子上安装 Windows

[English](install-rk3588.md) | 简体中文

用一个 U 盘，把 Windows 11 24H2 或更新的版本装到 eMMC、SD 卡或 NVMe 硬盘上。
适用于我们的[固件](https://github.com/gahingwoo/edk2-rk3588/releases/latest)有对应映像的 RK3588 和 RK3588S 板子：
ROCK 5A、5B、5B+、5 ITX，Orange Pi 5、5 Plus、5 Pro，NanoPC-T6
和[其他板子](https://github.com/gahingwoo/edk2-rk3588/blob/master/docs/boards.zh-CN.md)。

U 盘里的驱动就是我们在 TaishanPi 4M 上运行的那些，这是我们唯一的 RK3588 板子。在别的板子上，你可能是第一个。

**安装会清空你选的整块盘。** 用不到的盘请先取下。

## 需要准备

- 装好散热片的板子、接 HDMI 的显示器、USB 键盘。
- 16 GB 或更大的 U 盘，会被清空。
- 给 Windows 用的盘，32 GB 或更大：eMMC、SD 卡或 NVMe。不能用 SATA 和 USB 硬盘：Windows 自带的 SATA 驱动在这颗芯片上会卡死。
- Windows 11 **ARM64** 的 ISO，24H2 或更新，例如[微软官网的](https://www.microsoft.com/software-download/windows11arm64)。
- [最新正式版](https://github.com/gahingwoo/woa-rockchip/releases/latest)里的 `woa-rk3588-installer-<版本>.img.xz`。

## 1. 固件

先把板子上现在的固件备份好，并弄清楚你的板子怎么进入 MaskROM 模式：这是退回去的办法。然后
[写入你这块板子的映像](https://github.com/gahingwoo/edk2-rk3588#3-flash-the-firmware)：
有 SPI 闪存就写进 SPI，没有就写到 eMMC 或 SD 卡。

*成功的标志：* 开机显示 logo 和进度条，按 Esc 能进设置。

## 2. 做 U 盘

Windows、macOS、Linux 都一样：

1. 用 [balenaEtcher](https://etcher.balena.io/) 或
   [Raspberry Pi Imager](https://www.raspberrypi.com/software/)（选“使用自定义映像”，不要额外设置）把
   `woa-rk3588-installer-<版本>.img.xz` 写进 U 盘，不用解压。
2. 拔下 U 盘，再插上。
3. 双击打开 ISO，把 `sources` 文件夹里的 `install.wim` 复制到 `WINDOWS` 盘。
4. 安全弹出 U 盘。

*成功的标志：* U 盘显示为两个盘，`WINPE` 里有几个文件夹，`WINDOWS` 里有 `install.wim`。`install.esd` 也可以。

## 3. 安装

1. 把 U 盘插到 USB 3 口，把装 Windows 的盘插好，开机。按 Esc，打开 *Boot Manager*，选 U 盘。
2. 等一分钟左右，会列出 Windows 的各个版本。输入要装的那个版本的编号，例如 Windows 11 Pro 的。
3. 然后列出各块盘，带容量和型号。输入要装 Windows 的那块盘的编号。
4. 看清它对这块盘的说明，再输入 `ERASE`。
5. 等 5 到 40 分钟，SD 卡最慢。

*成功的标志：* 显示 `DONE`。输入 `wpeutil shutdown`，拔掉 U 盘。

如果固件就在你选的盘上，它会保留。如果只找到固件的一部分，安装程序会拒绝这块盘。其他系统的引导程序（例如新 eMMC 上自带的 Linux）会被清掉。

## 4. 第一次启动

1. 开机。如果没有启动 Windows，按 Esc，在 *Boot Manager* 里选那块盘。
2. 第一次启动最多要 15 分钟，中间会重启一次。然后完成 Windows 的初始设置，不联网也可以。

*成功的标志：* 桌面右下角有“测试模式”。这是正常的：我们的驱动是测试签名的。

## 5. 显卡、视频和 NPU 驱动

联网后，在以管理员身份打开的命令提示符里运行：

    C:\rockchip-drivers\install.cmd /online rk3588
    shutdown /r /t 0

*成功的标志：* 设备管理器的“显示适配器”下有“Mali-G610”。

没有网络？RK3588 自带的以太网口已经装好驱动。如果板子用的是 PCIe 网卡，请用 USB 网卡，或装网卡厂商的驱动。

## 出了问题

| 现象 | 怎么做 |
|---|---|
| U 盘启动不了 | 换一个 USB 口。设置里 *ACPI / Device Tree* 的 *Config Table Mode* 要是 ACPI 或 Both |
| 显示 "The stick is not there" | 换一个 USB 口，重启 |
| 列表里没有 NVMe 硬盘 | 设置里 *ACPI / Device Tree* 的 *NVMe in Windows* 要是 Enabled |
| 显示 "parts of a firmware are on it" | 安装程序判断不了会毁掉什么。先备份这块盘里要用的东西，再在 Linux 里清空它 |
| 显示 "DISM could not write the image" | 把 `install.wim` 重新复制一次，或换一个 U 盘 |
| Windows 蓝屏 | 它会停在那里，方便你拍照 |
| Windows 原来正常，做完第 5 步后黑屏 | [关掉显卡驱动](https://github.com/gahingwoo/wddm-mali/blob/main/docs/RK3588-OTHER-BOARDS.zh-CN.md) |

不管成没成功，都请告诉我们：[提交 issue](https://github.com/gahingwoo/woa-rockchip/issues/new)，写上板子、盘的种类、Windows 版本号，
并附上 U 盘里的 `woa-deploy` 文件夹（`deploy.log` 和 `report`）。里面没有姓名和密码，但有硬盘的序列号。

## 退回去

- 第 5 步的驱动：运行 `C:\rockchip-drivers\install.cmd /uninstall rk3588`，然后重启。
- Windows：清空那块盘，或在上面装别的系统。安装程序没有改动其他东西。
- 固件：把第 1 步备份的写回去。

安装程序怎么做判断，给开发者看：[安装细节](dev/INSTALL.zh-CN.md#其他-rk3588-板子)。
