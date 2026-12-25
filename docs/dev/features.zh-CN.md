# Windows 下的硬件：驱动和固件

[English](features.md) | 简体中文

各项功能在 Windows 11 23H2 下需要什么。各板的状态见[状态表](status.md)（英文）。给用户的页面：[各板能用什么](../status.zh-CN.md)。固件：[edk2-rk3576 0.5.0](https://github.com/gahingwoo/edk2-rk3576/releases/tag/0.5.0) 或更新。

## 存储、USB、以太网

| 功能 | 驱动 | 说明 |
|---|---|---|
| eMMC | `dwcsdhc` | CM5-IO 和 JLCLab (LCKFB) TaishanPi 3M 从它启动 Windows |
| SD 卡 | `dwcmshc` | 可以弹出和重新插入（CM5-IO） |
| NVMe（CM5-IO、ROCK 4D） | 系统自带 `stornvme` | ROCK 4D 从它启动 Windows |
| NVMe（TaishanPi 4M） | `rk3xnvme11` | 作为数据盘；Windows 能从它启动 |
| USB-A | 系统自带 `usbxhci` | |
| USB-C，CM5-IO | 系统自带 `usbxhci` | USB 2.0 |
| USB-C，TaishanPi 3M | 系统自带 `usbxhci` | 只有上电前插好的设备可用（USB 3，硬盘 329 MB/s）；开机后再插的设备要等下次启动才有电。要接充电器或电脑，先重启 |
| 以太网 | `dwc_eqos` | DHCP；TaishanPi 3M 上是 1 Gbps |

## 显示

没有 GPU 驱动时，系统自带的 BasicDisplay 显示固件准备好的帧缓冲：只有一个分辨率，没有热插拔，由 CPU 绘制。

装了 [wddm-mali](https://github.com/gahingwoo/wddm-mali)后，桌面由 Mali-G52 绘制，DSI 屏可以转成横屏，有亮度滑块，HDMI 支持热插拔和 HDMI 音频（DSI 屏只有 TaishanPi 3M 有）。具体设置见那个仓库。

不接显示器的板子，或者远程桌面软件：[rkvdisplay](../drivers/video/rkvdisplay/README.zh-CN.md) 是一台虚拟显示器，手动安装，默认关闭。还没有在板子上测试过。

## 触摸（TaishanPi 3M）

[gt9271](../../drivers/input/gt9271) 驱动 DSI 屏的 GT9271，十点触摸。只有接着屏幕时，固件才声明触摸控制器（`\_SB.I2C0.TCH0`，`RKCP9271`）。

## 音频（TaishanPi 3M、ROCK 4D）

- 耳机孔和耳机麦克风：rk3xi2sbus、es8323 和 csaudiork3x 1.0.0.135 或更新版本。保留已装好的 pl330dma。
- HDMI 音频：同一套驱动，并由 wddm-mali 驱动 HDMI（它的 `HdmiHpd` 为 3；除非固件用的是 DSI 屏，否则默认就是 3）。
- ROCK 4D：耳机、麦克风和 HDMI 音频用同一套驱动都能用。它的耳机孔没有检测开关，通过 rk3xsaradc 检测还没试过（见下文）。
- CM5-IO：HDMI 音频可用，需要 wddm-mali。

细节见[音频](audio.zh-CN.md)。

## 蓝牙（TaishanPi 3M、CM5-IO）

[bcm4345bt](../../drivers/bluetooth/bcm4345bt)：TaishanPi 3M 上能配对、传文件。CM5-IO（BCM4362A2）在 Windows 10 和 11 上射频能启动，没试过配对。不能通话，耳机麦克风也不能用（SCO 走的 PCM 链路没有驱动）。

驱动包的 `install.cmd` 会下载 patchram（这个文件不能随本仓库分发）；没有它，控制器跑 ROM 固件。手动安装 bcm4345bt：先用驱动附带的 `install-firmware.ps1` 下载一次（CM5-IO 加 `-Chip 4362a2`），再安装驱动包（见[驱动](drivers.zh-CN.md)）。

## 视频解码器

[vdpu383](../../drivers/video/vdpu383) 和它的测试工具 `vdpu383test` 在 TaishanPi 3M 上解码 H.264，一致性码流的输出与 FFmpeg 逐位一致；在 ROCK 4D 上也能用。需要在固件设置里打开 *Video Decoder (VDPU383)*（从 0.5.0 起默认打开）。配合 wddm-mali，Edge、Chrome、mpv 可以用它硬解 H.264、HEVC、VP9 和 AV1：见[视频解码](video-decode.zh-CN.md)。

## TaishanPi 3M 上的按键

板上有 RECOVERY 和 RESET 两个键，电源管理芯片的开机线上没有按键。

| 按键 | Windows 下 |
|---|---|
| RECOVERY | 电源按钮：短按执行"控制面板 > 电源选项 > 选择电源按钮的功能"里设定的动作 |
| RESET | 复位开发板 |

需要 edk2-rk3576 0.5.0（设置项 "ADC keys (experimental)"，这块板上默认打开）和 rk3xsaradc 驱动。开机或唤醒后要先看到按键松开，按键才生效，而且要按住两次采样（约 200 ms），所以开机时按住 RECOVERY 不会有动作。

检查：`reg query "HKLM\SYSTEM\CurrentControlSet\Enum\ACPI\RKCP0ADC\0\Device Parameters"` 应显示 `DiagKeysArmed 1`，按一下之后 `DiagHidReports` 变大。如果这个 ADC 设备碍事，关掉这个设置项，固件就不再碰 ADC。

## 其他板子的 ADC 按键和耳机插孔

[rk3xsaradc](../../drivers/adc/rk3xsaradc) 绑定 `ACPI\RKCP0ADC`（ROCK 4D 和 CM5-IO；0.6.2 及以前的固件在这两块板上隐藏了这个设置项，所以没有这个设备）。它们的 Maskrom 键成为厂商页 0xFF00 上的 HID 按键，Windows 本身不处理。ROCK 4D 的耳机插孔没有检测开关，在 ADC 通道 3 上读取，经 es8323 控制"耳机"端点。`tools/adctest` 可读任意通道。

## NPU

[woa-rockchip-npu](https://github.com/gahingwoo/woa-rockchip-npu) 在三块 RK3576 板子上都能用，在 TaishanPi 4M 上仍在开发中。

## 负载和温度

23H2 的任务管理器不显示 NPU 和温度。rk-monitor 可以：托盘图标显示最高温度，点开有弹窗，还有一个桌面挂件，显示 CPU 各簇、GPU（占用、温度、频率）、NPU 各核心和各温区。没装 maliwddm 时，GPU 一栏显示 "Mali driver not installed"。

安装[最新正式版](https://github.com/gahingwoo/woa-rockchip/releases/latest)里的工具包：解压后运行 `install.cmd`。它把 rk-monitor、`rknputest` 和 `charsiu` 命令（在系统 Path 上）放进 `%ProgramFiles%\Rockchip Tools`，让 rk-monitor 在每次登录时启动并打开挂件，并在每次驱动更新后重新注册 GPU 和 NPU 的性能计数器。`uninstall.cmd` 会全部删除。详情：[tools/rockchip-tools](../../tools/rockchip-tools/README.zh-CN.md)、[tools/rk-monitor](../../tools/rk-monitor/README.zh-CN.md)。

## 不支持

- ROCK 4D 的 Wi-Fi 和蓝牙（AIC8800D80，没有驱动）。TaishanPi 3M 和 CM5-IO 在 Windows 10 和 11 下
  可从驱动包获得 Wi-Fi，要打开固件设置项 "SDIO Wi-Fi (experimental)"（见[无线](wireless.zh-CN.md)）。
- TaishanPi 3M 上 EC20 模块的移动数据：这个固件从不回应 MBIM，RNDIS 模式不转发数据。在有移远的新固件之前，模块保持 QMI 模式（见 [EC20](ec20.zh-CN.md)）。
- TaishanPi 3M 上有效的 RTC 时间（见[故障排查](troubleshooting.zh-CN.md#每次启动后时间都不对)）。
