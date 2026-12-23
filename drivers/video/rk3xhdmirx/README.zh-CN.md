# rk3xhdmirx：RK3588 的 HDMI IN（Windows on ARM）

[English](README.md) | 简体中文

JLCLab (LCKFB) TaishanPi 4M 的 HDMI 采集。这是一个 AVStream 视频采集驱动：程序通过 Media Foundation（浏览器）或 DirectShow（OBS）使用它。在 OBS、ffmpeg 和 Edge 里试过。相机应用暂时不行，见[下文](#相机应用)。

**第 4 阶段。** 驱动提供 EDID（"TaishanPi 4M"：首选 1080p60，含常见 60 Hz 模式，最高 4K30），控制 HPD，锁定信号源；pin 格式的尺寸与信号源一致时（1920x1080 或 1280x720 为 60 fps，3840x2160 为 30 fps）输出 NV12 或 YUY2 的实时画面，否则输出彩条。已用 ffmpeg `-f dshow` 和 Media Foundation 测试：1080p60 和 2160p30 各 60 秒，无丢帧。暂不支持 4K60（需要 HDMI 2.0 扰码）。

## 需要

带 `\_SB.HDRX`（`ACPI\RKCPDEE0`）的固件：edk2-rk3588 v1.1-tspi4m.1 或更新。固件负责设置引脚、时钟和复位。

## 安装

用 CI 产物 `rk3xhdmirx-signed-arm64`，以管理员身份运行，并打开测试签名：

```
certutil -addstore -f Root signer.cer
certutil -addstore -f TrustedPublisher signer.cer
pnputil /add-driver rk3xhdmirx.inf /install
```

设备管理器的“照相机”下会出现 "RK3588 HDMI IN"。

## 检查

```
reg query "HKLM\SYSTEM\CurrentControlSet\Enum\ACPI\RKCPDEE0\0\Device Parameters"
```

| 值 | 应为 |
|---|---|
| `Stage` | 2 |
| `MmioBase`、`MmioLength` | 0xfdee0000、0x6000 |
| `IrqCount`、`Irq0`..`Irq3` | 4：210、211、209，然后是 GPIO 中断 |
| `ClocksOk` | 1 |
| `GrfChipId` | 不为 0 |
| `RegPhyConfig`、`RegPhyStatus` | 不全为 0 |
| `HpdTriggerLevel` | 1 |
| `Det5vLevel` | 不接线时为 1，接上信号源后为 0 |
| `Det5vChanges` | 每插拔一次加 2 |

接上信号源后：

| 值 | 应为 |
|---|---|
| `CrReadStatus` | 0（PHY 有应答） |
| `EdidBytes`、`EdidReadbackMismatch` | 256、0 |
| `Plugged` | 1 |
| `HpdLevel`、`HpdResult` | 起作用的 HPD 电平、1 |
| `Locked`、`TimingValid` | 1、1 |
| `Mode` | 信号源的模式，例如 `1920x1080p60.000 RGB 8bpc 148500 kHz HDMI` |

信号源应该能看到一个名为 "TaishanPi 4M" 的显示器（`EdidProfile` 设为 1 则用主线的 "hdmi-4k-300" EDID，需重启设备）。如果 `HpdResult` 一直是 0，说明两种 HPD 电平下信号源都没有输出信号。

要固定 HPD 电平，在 Device Parameters 里设置 `HpdLevelOverride`（DWORD，0 或 1），然后重启设备。

## 保存一帧

```
reg add "HKLM\SYSTEM\CurrentControlSet\Enum\ACPI\RKCPDEE0\0\Device Parameters" /v CaptureRequest /t REG_DWORD /d 1 /f
```

每次用一个新值。`CaptureSeqDone` 等于这个值后，`CaptureStatus` 为 0 表示 `C:\Windows\Temp\hdmirx-frame.raw` 里就是这一帧。用 `Capture*` 的值转成 PNG：

```
python3 tools/hdmirx/raw2png.py hdmirx-frame.raw frame.png W H PIXFMT STRIDEY STRIDEUV UVOFFSET
```

## 已知限制：信号源切换到更大的画面

驱动在一帧开始的中断里检查画面大小。在这个中断执行之前，切换到更大画面的信号源仍会写进按旧大小分配的缓冲区：
按计算最多越过末尾约 1 MB，例如从 640x480 4:2:0 切到 1080p RGB。那段内存不属于驱动。
按最大画面分配缓冲区可以堵住它，但需要约 44 MB 连续内存，现在约 12 MB。

板子上没有见过，也还没有专门测过。测试方法：泰山派 4M 采集时，让信号源切换分辨率。测试之前，不要接不信任的信号源。

## 相机应用

相机应用需要 GPU 驱动提供 D3D11 视频设备（NV12 纹理、视频处理器）。在 GPU 驱动支持之前，它会报 0xA00F429F / 0x887A0004 失败。以系统内存读取帧的应用能看到画面。

## 来源

寄存器布局来自主线 Linux 的 `drivers/media/platform/synopsys/hdmirx`（GPL-2.0）。KS 部分是按 Microsoft 的 AVStream 文档编写的。
