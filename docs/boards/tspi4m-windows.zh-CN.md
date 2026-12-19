# JLCLab (LCKFB) TaishanPi 4M 上的 Windows

[English](tspi4m-windows.md) | 简体中文

TaishanPi 4M（RK3588）上的 Windows 11，装在 eMMC 上。还不是正式版：这是板测用的流程。
在 Windows 11 IoT Enterprise 26H2（26300）上测过。

## 需要

- eMMC 上装好 [gahingwoo/edk2-rk3588](https://github.com/gahingwoo/edk2-rk3588) 的 4M UEFI 固件。目前还没有正式版。HDMI IN 需要 2026-12-19 及以后的 master 构建的固件。
- Windows 11 23H2（22631）或更新版本。NPU 驱动按版本选择：23H2 上是 rknpu（KMDF），24H2 及更新版本上是 rknpumcdm（MCDM，任务管理器里能看到）。
- 打开测试签名（`bcdedit /set testsigning on`）。

## 安装驱动

用驱动包（`rk3576-drivers-arm64-<版本>.zip`；正式版包含 4M 之前，从
[`ci` 预发布版](https://github.com/gahingwoo/woa-rockchip/releases/tag/ci)下载），在有网络时以管理员身份运行，然后重启：

    install.cmd /online tspi4m

它还会从 linux-firmware 下载 GPU 固件（`mali_csffw.bin`）和 Wi-Fi 固件（RTL8852B）。

## 状态

板测：在这块板上看到能用。未试：在驱动包里，但没在这块板上跑过。

| 功能 | 驱动 | 状态 | 说明 |
|---|---|---|---|
| eMMC（系统盘） | dwcsdhc | 板测 | |
| SD 卡 | worproject dwcmshc | 板测 | 我们的版本不接受 RK3588 的卡槽 |
| 以太网 | dwc_eqos | 板测 | |
| USB 3 口 | 自带 usbxhci | 板测 | |
| USB 2.0 口 | 自带 usbehci、rkohci | 板测 | rkohci：键盘、鼠标等 USB 1.1 设备 |
| Wi-Fi | rtw8852bewifi | 板测 | M.2 E-key 槽里的 RTL8852BE 网卡 |
| 触摸（10.1 寸 DSI 屏） | gt9271 | 板测 | |
| GPIO、I2C、DMA | rk3xgpio、rk3xi2c、pl330dma | 板测 | 触摸和音频依赖它们 |
| GPU | [wddm-mali](https://github.com/gahingwoo/wddm-mali)（Mali-G610） | 板测 | |
| NPU，24H2 及更新版本 | [woa-rockchip-npu](https://github.com/gahingwoo/woa-rockchip-npu) rknpumcdm | 板测 | 任务管理器里能看到 |
| NPU，23H2 | woa-rockchip-npu rknpu（KMDF） | 未试 | 同一个驱动在这块板的 26H2 上跑过 |
| HDMI 音频、耳机口 | worproject rk3xi2sbus、csaudiork3x、es8323 | 板测 | |
| Recovery 键 | rk3xsaradc | 板测 | 电源键（System Power Down） |
| 状态 LED | rkled | 板测 | 心跳闪烁 |
| HDMI IN | [rk3xhdmirx](../../drivers/video/rk3xhdmirx) | 板测 | 在 OBS、ffmpeg、Edge 中作为摄像头：1080p60 和 2160p30；相机应用暂不可用（需要 GPU 驱动支持 D3D11 视频）；不支持 4K60、隔行信号和音频 |
| 蓝牙、视频解码 | 无 | | |

## 维护说明

驱动包里这块板的 id 是 `tspi4m`。它不会在这块板上装我们的 `dwcmshc`、`rk3xspi`、`rk3xi2sbus`、`csaudiork3x`
和 `es8323`：它们面向 RK3576，又和 worproject 的驱动共用 ID（[drivers.zh-CN.md](../drivers.zh-CN.md#装了-worproject-驱动的-rk3588-板子)）。
