# TaishanPi 1M 上的 Windows

[English](tspi1m-windows.md) | 简体中文

JLCLab (LCKFB) TaishanPi 1M：RK3566，2 GB 内存，16 GB eMMC。用 Windows 11 23H2（22631）测试。[能用什么](../status.zh-CN.md)

![TaishanPi 1M 上的 Windows 11：设置，关于](../imgs/tspi1m-win11-about.png)

## 安装之前

1. 装散热片。
2. 装固件 [quartz64_uefi v2.3-tspi1m.4](https://github.com/gahingwoo/quartz64_uefi/releases/latest)。
3. 在固件设置里把 *CPU Clock* 设为 *Custom, 1416 MHz*。默认的 1.99 GHz 在没有散热片时会过热，板子会反复重启。

## 安装

按[安装 Windows](../INSTALL.zh-CN.md) 做，不同的地方：

- U 盘插在板子自己的 USB-A 口。装 Windows 11 23H2 时，U 盘上要多放一个这个口的驱动，我们不能附带。在 Windows 电脑上以管理员身份、在本仓库的副本里运行（`E:` 是 U 盘）：

      powershell -ExecutionPolicy Bypass -File tools\woa-deploy\ehci-3rdparty.ps1 -Stick E:

  它会先说明下载什么并征求同意。之后安装脚本会问要不要把它加进 Windows。
- 用官方的 Windows 映像。别人做的精简版会卡在初始设置里。
- [驱动包](../update.zh-CN.md)里这块板的名字是 `tspi1m`。第一次启动后运行一次，它还会下载 Wi-Fi 固件。

## 要知道的

- 顶部的 USB 口接键盘和鼠标要经过 USB 集线器。
- 触摸不能唤醒屏幕。请按电源键，或把“关闭显示器”设为“从不”。
- 固件设置要在固件的设置界面里改，Windows 里改了存不住。

在 Linux 上准备映像、不联网安装：[详细说明](../dev/boards/tspi1m-windows.zh-CN.md)。
