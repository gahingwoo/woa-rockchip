# JLCLab (LCKFB) TaishanPi 4M 上的 Windows

[English](tspi4m-windows.md) | 简体中文

TaishanPi 4M（RK3588）上的 Windows 11，装在 eMMC 上，从 0.8.0 正式版起支持。
在 Windows 11 IoT Enterprise 26H2（26300）上测过。

## 需要

- eMMC 上装好 4M UEFI 固件 [edk2-rk3588 v1.1-tspi4m.2](https://github.com/gahingwoo/edk2-rk3588/releases/tag/v1.1-tspi4m.2)（预发布版）或更新版本。更新方法见[固件的 README](https://github.com/gahingwoo/edk2-rk3588/blob/master/README.md#taishanpi-4m)（英文）：Windows、里面的文件和固件设置都保留。
- 板上不要插 NVMe 硬盘。插着时 Windows 11 会卡死在启动画面：它自带的 NVMe 驱动在这块板上不能用。
- Windows 11 23H2（22631）或更新版本。NPU 驱动按版本选择：23H2 上是 rknpu（KMDF），24H2 及更新版本上是 rknpumcdm（MCDM，任务管理器里能看到）。
- 打开测试签名（`bcdedit /set testsigning on`）。

## 安装驱动

用 [0.8.0 正式版](https://github.com/gahingwoo/woa-rockchip/releases/tag/0.8.0)或更新版本的驱动包（`rockchip-drivers-arm64-<版本>.zip`；0.8.0 是 `rk3576-drivers-arm64-0.8.0.zip`），在有网络时以管理员身份运行，然后重启：

    install.cmd /online tspi4m

它还会从 linux-firmware 下载 GPU 固件（`mali_csffw.bin`）以及 Wi-Fi 和蓝牙固件（RTL8852B）。

## USB-C 设备

用 v1.1-tspi4m.2 固件时，Windows 启动以后才插到 USB-C 口的设备没有供电，除非装了 rkusbcpd（0.8.0 和 0.8.1 的驱动包里没有）。请在开机前插好，或者在固件设置里把 *USB-C DisplayPort* 设为 Disabled（Device Manager > Rockchip Platform Configuration > USB/DP Combo PHY）。

## 状态

板测：在这块板上看到能用。未试：在驱动包里，但没在这块板上跑过。

| 功能 | 驱动 | 状态 | 说明 |
|---|---|---|---|
| eMMC（系统盘） | dwcsdhc | 板测 | |
| SD 卡 | worproject dwcmshc | 板测 | 我们的版本不接受 RK3588 的卡槽 |
| 以太网 | dwc_eqos | 板测 | |
| USB 3 口 | 自带 usbxhci | 板测 | |
| USB 2.0 口 | rkcp0d20-ehci（自带 usbehci）、rkohci | 板测 | 24H2 及以上。rkohci：键盘、鼠标等 USB 1.1 设备。0.8.0 的驱动包漏了 rkcp0d20-ehci，没有它时以及在 23H2 上，键盘和鼠标只能用下面那个蓝色 USB 口 |
| Wi-Fi | rtw8852bewifi | 板测 | M.2 E-key 槽里的 RTL8852BE 网卡 |
| 触摸（10.1 寸 DSI 屏） | gt9271 | 板测 | |
| GPIO、I2C、DMA | rk3xgpio、rk3xi2c、pl330dma | 板测 | 触摸和音频依赖它们 |
| GPU | [wddm-mali](https://github.com/gahingwoo/wddm-mali)（Mali-G610） | 板测 | |
| 显示：DSI 屏、HDMI0、HDMI1 | wddm-mali | 板测 | 两个 HDMI 口都支持热插拔；屏幕和 HDMI 默认组成扩展桌面，触摸留在屏幕上。0.8.0 之后的驱动包：接了第二个显示器时屏幕也能旋转，屏幕支持复制模式（注册表 `HdmiDuplicate` 1） |
| USB-C DisplayPort | wddm-mali | 板测 | 默认关闭（注册表 `UsbcDp` 1，[设置](https://github.com/gahingwoo/wddm-mali/blob/main/docs/SETTINGS.md)）；开机前插好转接器。热插拔：`UsbcDp` 2，配合 [rkusbcpd](../dev/usbc-pd.zh-CN.md) 和 v1.1-tspi4m.2 固件 |
| NPU，24H2 及更新版本 | [woa-rockchip-npu](https://github.com/gahingwoo/woa-rockchip-npu) rknpumcdm | 板测 | 任务管理器里能看到。用 v1.1-tspi4m.2 固件时最高 1 GHz；0.8.0 和 0.8.1 的驱动包固定 750 MHz |
| NPU，23H2 | woa-rockchip-npu rknpu（KMDF） | 未试 | 同一个驱动在这块板的 26H2 上跑过 |
| HDMI 音频、耳机口 | worproject rk3xi2sbus、csaudiork3x、es8323 | 板测 | |
| Recovery 键 | rk3xsaradc | 板测 | 电源键（System Power Down） |
| 状态 LED | rkled | 板测 | 心跳闪烁 |
| HDMI IN | [rk3xhdmirx](../../drivers/video/rk3xhdmirx) | 板测 | 在 OBS、ffmpeg、Edge 中作为摄像头：1080p60 和 2160p30；相机应用暂不可用（需要 GPU 驱动支持 D3D11 视频）；不支持 4K60、隔行信号和音频 |
| 蓝牙 | rtkbtusb（挂在自带 BthUsb 下的过滤驱动） | 板测 | RTL8852BE 网卡；耳机音频、BLE 鼠标和键盘；0.8.0 之后的驱动包才有 |
| 视频解码 | vdpu383、[wddm-mali](https://github.com/gahingwoo/wddm-mali)（D3D11） | 板测 | 0.8.0 之后的驱动包才有。Edge、Chrome、ffmpeg：H.264、HEVC Main、VP9 profile 0，用 v1.1-tspi4m.2 固件时还有 AV1；10 bit 需设 `UmdVideo10Bit` 1。需在固件设置里打开 *ACPI / Device Tree* > *Video decoder (experimental)*。小于 32x32 像素的 VP9 走软件解码 |
| H.264、HEVC 视频编码 | [rkvenc](../video-encoder.zh-CN.md) | 板测，实验性 | 默认关闭；要用 v1.1-tspi4m.2 固件，并打开 *Video encoder (experimental)*。ffmpeg 可用。芯片编码速度：1080p 每秒 260 帧，2160p（HEVC）66 帧 |

## 维护说明

驱动包里这块板的 id 是 `tspi4m`。它不会在这块板上装我们的 `dwcmshc`、`rk3xspi`、`rk3xi2sbus`、`csaudiork3x`
和 `es8323`：它们面向 RK3576，又和 worproject 的驱动共用 ID（[drivers.zh-CN.md](../drivers.zh-CN.md#装了-worproject-驱动的-rk3588-板子)）。
