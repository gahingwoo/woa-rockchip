# JLCLab (LCKFB) TaishanPi 4M 上的 Windows

[English](tspi4m-windows.md) | 简体中文

给用户的页面：[TaishanPi 4M 上的 Windows](../../boards/tspi4m-windows.zh-CN.md)。

TaishanPi 4M（RK3588）上的 Windows 11，装在 eMMC 上，从 0.8.0 正式版起支持。
在 Windows 11 IoT Enterprise 26H2（26300）上测过。NPU 可以用 charsiu 运行语言模型，其他 AI 程序用不了。

## 需要

- eMMC 上装好 4M UEFI 固件 [edk2-rk3588 v1.1-tspi4m.2](https://github.com/gahingwoo/edk2-rk3588/releases)（预发布版）。v1.1-tspi4m.1 也能用，但没有[固件选项](#固件选项)里新增的几项。
- Windows 11 23H2（22631）或更新版本。NPU 驱动按版本选择：23H2 上是 rknpu（KMDF），24H2 及更新版本上是 rknpumcdm（MCDM，任务管理器里能看到）。
- 打开测试签名（`bcdedit /set testsigning on`）。

## 安装驱动

用 [0.9.0 正式版](https://github.com/gahingwoo/woa-rockchip/releases)或更新版本的驱动包（`rockchip-drivers-arm64-<版本>.zip`），在有网络时以管理员身份运行，然后重启：

    install.cmd /online tspi4m

它还会从 linux-firmware 下载 GPU 固件（`mali_csffw.bin`）以及 Wi-Fi 和蓝牙固件（RTL8852B）。

## 固件选项

在 Device Manager > Rockchip Platform Configuration > ACPI / Device Tree 里。v1.1-tspi4m.1 里只有 NPU 和
视频解码两个选项，其余的需要更新的固件。没打开对应选项时，NPU 和视频驱动什么也不做。

| 选项 | 给 Windows 什么 |
|---|---|
| NPU (experimental)、NPU Clock | NPU，750 MHz 或 1 GHz |
| Video decoder (experimental) | 硬件解码 |
| Video encoder (experimental) | [H.264 和 HEVC 编码器](../../video-encoder.zh-CN.md) |
| eMMC HS200 in Windows (experimental) | 更快的 eMMC。先备份 eMMC；如果 Windows 起不来或报磁盘错误，把它关掉 |
| Hardware watchdog (experimental) | Windows 卡死约 3 分钟后自动复位 |

## 状态

见[状态表](../status.md)（英文），数据在 `docs/dev/status.toml`。

## 维护说明

驱动包里这块板的 id 是 `tspi4m`。它不会在这块板上装我们的 `dwcmshc`、`rk3xspi`、`rk3xi2sbus`、`csaudiork3x`
和 `es8323`：它们面向 RK3576，又和 worproject 的驱动共用 ID（[drivers.zh-CN.md](../drivers.zh-CN.md#装了-worproject-驱动的-rk3588-板子)）。
