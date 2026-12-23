# JLCLab (LCKFB) TaishanPi 4M 上的 Windows

[English](tspi4m-windows.md) | 简体中文

TaishanPi 4M（RK3588）上的 Windows 11，装在 eMMC 上，从 0.8.0 正式版起支持。
在 Windows 11 IoT Enterprise 26H2（26300）上测过。GPU 和 NPU 驱动仍在开发中。

## 需要

- eMMC 上装好 4M UEFI 固件 [edk2-rk3588 v1.1-tspi4m.2](https://github.com/gahingwoo/edk2-rk3588/releases/tag/v1.1-tspi4m.2)（预发布版）。v1.1-tspi4m.1 也能用，但没有[固件选项](#固件选项)里新增的几项。更新方法见[固件的 README](https://github.com/gahingwoo/edk2-rk3588/blob/master/README.md#taishanpi-4m)（英文）：Windows、里面的文件和固件设置都保留。
- 要加 NVMe 硬盘，先装这个驱动包：没装时 Windows 11 会卡死在启动画面。
- Windows 11 23H2（22631）或更新版本。NPU 驱动按版本选择：23H2 上是 rknpu（KMDF），24H2 及更新版本上是 rknpumcdm（MCDM，任务管理器里能看到）。
- 打开测试签名（`bcdedit /set testsigning on`）。

## 安装驱动

用 [0.9.0 正式版](https://github.com/gahingwoo/woa-rockchip/releases/tag/0.9.0)或更新版本的驱动包（`rockchip-drivers-arm64-<版本>.zip`），在有网络时以管理员身份运行，然后重启：

    install.cmd /online tspi4m

它还会从 linux-firmware 下载 GPU 固件（`mali_csffw.bin`）以及 Wi-Fi 和蓝牙固件（RTL8852B）。

## 固件选项

在 Device Manager > Rockchip Platform Configuration > ACPI / Device Tree 里。v1.1-tspi4m.1 里只有 NPU 和
视频解码两个选项，其余的需要更新的固件。没打开对应选项时，NPU 和视频驱动什么也不做。

| 选项 | 给 Windows 什么 |
|---|---|
| NPU (experimental)、NPU Clock | NPU，750 MHz 或 1 GHz |
| Video decoder (experimental) | 硬件解码 |
| Video encoder (experimental) | [H.264 和 HEVC 编码器](../video-encoder.zh-CN.md) |
| eMMC HS200 in Windows (experimental) | 更快的 eMMC。先备份 eMMC；如果 Windows 起不来或报磁盘错误，把它关掉 |
| Hardware watchdog (experimental) | Windows 卡死约 3 分钟后自动复位 |

## USB-C 设备

用 v1.1-tspi4m.2 固件时，Windows 启动以后才插到 USB-C 口的设备没有供电，除非装了 rkusbcpd（0.9.0 起才有）。没有它时，请在开机前插好，或者在固件设置里把 *USB-C DisplayPort* 设为 Disabled（Device Manager > Rockchip Platform Configuration > USB/DP Combo PHY）。

## 状态

板测：在这块板上看到能用。未试：在驱动包里，但没在这块板上跑过。

| 功能 | 驱动 | 状态 | 说明 |
|---|---|---|---|
| eMMC（系统盘） | dwcsdhc | 板测 | HS200（实验性，固件选项，默认关闭）：板测，读 44 提到 136 MB/s，写 22 提到 121 MB/s |
| SD 卡 | worproject dwcmshc | 板测 | 我们的版本不接受 RK3588 的卡槽 |
| NVMe（PCIe 3.0 插槽） | [rk3xnvme11](../../drivers/storage/rk3xnvme) | 板测 | 作为数据盘。系统自带的 stornvme 会让 Windows 在启动时卡死；`install.cmd` 会停用它 |
| 以太网 | dwc_eqos | 板测 | |
| USB 3 口 | 自带 usbxhci | 板测 | |
| USB 2.0 口 | rkcp0d20-ehci（自带 usbehci）、rkohci | 板测 | Windows 24H2 及以上，0.9.0 正式版起。rkohci：键盘、鼠标等 USB 1.1 设备。在 23H2 上，键盘和鼠标只能用下面那个蓝色 USB 口 |
| Wi-Fi | rtw8852bewifi | 板测 | M.2 E-key 槽里的 RTL8852BE 网卡 |
| 触摸（10.1 寸 DSI 屏） | gt9271 | 板测 | |
| GPIO、I2C、DMA | rk3xgpio、rk3xi2c、pl330dma | 板测 | 触摸和音频依赖它们 |
| GPU | [wddm-mali](https://github.com/gahingwoo/wddm-mali)（Mali-G610） | 板测，开发中 | |
| 显示：DSI 屏、HDMI0、HDMI1 | wddm-mali | 板测 | 两个 HDMI 口都支持热插拔；屏幕和 HDMI 默认组成扩展桌面，触摸留在屏幕上。0.9.0 起：接了第二个显示器时屏幕也能旋转，屏幕支持复制模式（注册表 `HdmiDuplicate` 1） |
| USB-C DisplayPort | wddm-mali | 板测 | 默认关闭（注册表 `UsbcDp` 1，[设置](https://github.com/gahingwoo/wddm-mali/blob/main/docs/SETTINGS.md)）；开机前插好转接器。热插拔：`UsbcDp` 2，配合 [rkusbcpd](../dev/usbc-pd.zh-CN.md) 和比 v1.1-tspi4m.1 更新的固件 |
| NPU，24H2 及更新版本 | [woa-rockchip-npu](https://github.com/gahingwoo/woa-rockchip-npu) rknpumcdm | 板测，开发中 | 任务管理器里能看到；三个核心。固件比 v1.1-tspi4m.1 新时最高 1 GHz（固件选项 *NPU Clock*），否则 750 MHz；0.8.0 和 0.8.1 的驱动包固定 750 MHz |
| NPU，23H2 | woa-rockchip-npu rknpu（KMDF） | 未试 | 同一个驱动在这块板的 26H2 上跑过 |
| HDMI 音频、耳机口 | worproject rk3xi2sbus、csaudiork3x、es8323 | 板测 | |
| Recovery 键 | rk3xsaradc | 板测 | 电源键（System Power Down） |
| 状态 LED | rkled | 板测 | 心跳闪烁 |
| HDMI IN | [rk3xhdmirx](../../drivers/video/rk3xhdmirx) | 板测 | 在 OBS、ffmpeg、Edge 中作为摄像头：1080p60 和 2160p30；相机应用暂不可用（需要 GPU 驱动支持 D3D11 视频）；不支持 4K60、隔行信号和音频 |
| 蓝牙 | rtkbtusb（挂在自带 BthUsb 下的过滤驱动） | 板测 | RTL8852BE 网卡；耳机音频、BLE 鼠标和键盘；0.9.0 起才有 |
| 视频解码 | vdpu383、[wddm-mali](https://github.com/gahingwoo/wddm-mali)（D3D11） | 板测 | 0.9.0 起才有。Edge、Chrome、ffmpeg：H.264、HEVC Main、VP9 profile 0，固件比 v1.1-tspi4m.1 新时还有 AV1；10 bit 需设 `UmdVideo10Bit` 1。需打开它的固件选项。小于 32x32 像素的 VP9 走软件解码 |
| H.264、HEVC 视频编码 | [rkvenc](../video-encoder.zh-CN.md) | 板测，实验性 | 默认关闭：要开固件选项，加 `/optional` 安装，再运行 `encoder.ps1 -On`。ffmpeg 可用。芯片编码速度：1080p 每秒 260 帧，2160p（HEVC）66 帧 |
| 硬件看门狗 | 系统自带（固件 WDAT） | 板测 | 固件选项，默认关闭 |

## 维护说明

驱动包里这块板的 id 是 `tspi4m`。它不会在这块板上装我们的 `dwcmshc`、`rk3xspi`、`rk3xi2sbus`、`csaudiork3x`
和 `es8323`：它们面向 RK3576，又和 worproject 的驱动共用 ID（[drivers.zh-CN.md](../drivers.zh-CN.md#装了-worproject-驱动的-rk3588-板子)）。
