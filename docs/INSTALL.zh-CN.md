# 安装 Windows

[English](INSTALL.md) | 简体中文

最简单的办法是用 [Maskrom Studio](https://github.com/gahingwoo/maskrom-studio)：在电脑上通过 USB 给板子装 Windows。本页是另一种办法：用我们的 WinPE 映像做一个 U 盘。安装会清空 Windows 要装的那块盘。

## 用哪个 Windows 和固件

| 板子 | Windows（ARM64） | 固件 |
|---|---|---|
| CM5-IO、TaishanPi 3M | 11 23H2（22631）或 10 22H2 | [edk2-rk3576 0.6.2](https://github.com/gahingwoo/edk2-rk3576/releases/latest) |
| ROCK 4D | 11 23H2 | 同上，0.5.0 或更新 |
| [TaishanPi 1M](boards/tspi1m-windows.zh-CN.md) | 11 23H2 | [quartz64_uefi v2.3-tspi1m.4](https://github.com/gahingwoo/quartz64_uefi/releases/latest) |
| [其他 RK3588 板子](install-rk3588.zh-CN.md) | 11 24H2 或更新 | 步骤在[单独一页](install-rk3588.zh-CN.md)，用另一个 U 盘 |
| [TaishanPi 4M](boards/tspi4m-windows.zh-CN.md) | 先装 11 23H2，再升级到 26H2 | [edk2-rk3588](https://github.com/gahingwoo/edk2-rk3588/releases/latest) 里的 `tspi-4m` 镜像 |

Windows 11 24H2 及以后的版本在 CM5-IO、TaishanPi 3M、ROCK 4D 和其他 RK3576 板子上都启动不了。Windows 自带的安装程序也用不了：它看不到 eMMC。

## 需要准备

- 板子上已写入固件的完整映像：[怎么刷](https://edk2-rk3576.gahingwoo.com/flash.zh-CN.html)。TaishanPi 3M 和 CM5-IO 的固件必须在 eMMC 上。
- [最新正式版](https://github.com/gahingwoo/woa-rockchip/releases/latest)里的 `woa-rockchip-winpe-<版本>.img.xz`，以及装得下它和 Windows 的 U 盘。
- Windows ARM64 ISO 里的 `sources\install.wim` 或 `install.esd`。
- USB 键盘和显示器。

## 步骤

1. 把 WinPE 映像写进 U 盘（不要用 Ventoy）。
2. 在 U 盘的剩余空间里建一个 NTFS 或 exFAT 分区，把 `install.wim` 复制进去。
3. 取出板子上的 SD 卡，把 U 盘插到 USB-A 口。
4. 上电，打开启动菜单，从 U 盘启动。
5. 等屏幕上显示盘符，然后用这个盘符运行：

       E:\woa-deploy\deploy-windows.cmd

6. 提示时输入 `ERASE`。
7. 完成后拔掉 U 盘，重启。初始设置不联网也能完成。桌面上有“测试模式”是正常的。
8. [安装驱动包](update.zh-CN.md)。

中途停下或启动不了：见[出问题了](troubleshooting.zh-CN.md)。

## Radxa ROCK 4D

这块板没有 eMMC：固件在 SPI 闪存里，Windows 装在 NVMe 硬盘上。上面的脚本只会装到 eMMC，所以请用 [Maskrom Studio](https://github.com/gahingwoo/maskrom-studio) 加一张 SD 卡来装。它在 Windows 下没有 Wi-Fi 和蓝牙，请用网线。

## 其他 RK3576 板子

板子要有用 [edk2-rk3576](https://github.com/gahingwoo/edk2-rk3576#from-a-new-board-to-windows-or-linux) 构建的固件，并打开 ACPI。固件在 eMMC 上、布局和我们的映像一样时，上面的步骤会把 Windows 装到 eMMC；否则脚本会在清空任何内容之前停下。第 8 步的板子名写 `rk3576`。

也可以在 WinPE 里把同一个包装进还没启动过的 Windows：

    install.cmd W:\ rk3576

[装哪些驱动](../tools/rk3576-drivers/README.zh-CN.md#其他-rk3576-板子)。

脚本做了什么、磁盘布局和各板说明：[安装细节](dev/INSTALL.zh-CN.md)。
