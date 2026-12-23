# rk3xhdmirx：RK3588 的 HDMI IN（Windows on ARM）

[English](README.md) | 简体中文

JLCLab (LCKFB) TaishanPi 4M 的 HDMI 采集。这是一个 AVStream 视频采集驱动：相机应用、Teams 和浏览器通过 Media Foundation 使用它，OBS 通过 DirectShow 使用它。

**第 4 阶段。** 驱动提供 EDID（"TaishanPi 4M"：首选 1080p60，含常见 60 Hz 模式，最高 4K30），控制 HPD，锁定信号源；pin 格式的尺寸与信号源一致时（1920x1080 或 1280x720 为 60 fps，3840x2160 为 30 fps）输出 NV12 或 YUY2 的实时画面，否则输出彩条。已用 ffmpeg `-f dshow` 和 Media Foundation 测试：1080p60 和 2160p30 各 60 秒，无丢帧。暂不支持 4K60（需要 HDMI 2.0 扰码）。

## 需要

带 `\_SB.HDRX`（`ACPI\RKCPDEE0`）的固件：edk2-rk3588 的 `tspi4m-hdmirx` 分支。固件负责设置引脚、时钟和复位。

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

## 声音

默认关闭，尚未在板上测试。需要同一次构建的 pl330dma（用到它新增的采集接口），固件不用改。打开方法：

```
reg add "HKLM\SYSTEM\CurrentControlSet\Enum\ACPI\RKCPDEE0\0\Device Parameters" /v AudioIn /t REG_DWORD /d 1 /f
pnputil /restart-device "ACPI\RKCPDEE0\0"
```

信号源在发声音时，录音设备 "Line In (HDMI IN)" 为可用状态，否则显示为未插入。支持 L-PCM、2 声道、32 到 192 kHz；压缩音频（Dolby、DTS）输出静音。录音程序的采样率保持不变，信号源采样率不同时由驱动转换。`AudioIn` 为 1 时，EDID 声明最高到 192 kHz 的所有采样率；不设置时与以前一样，最高 48 kHz。

相关的值都以 `Aud` 开头：

| 值 | 录音时应为 |
|---|---|
| `AudFactory`、`AudStartStatus`、`AudDma`、`AudLastStart` | 0。`AudDma` 为 0xC00000BB：装的是旧的 pl330dma |
| `AudJack` | 信号源发声音时为 1 |
| `AudSourceRate`、`AudSourceRateRaw` | 信号源的采样率，以及由 N、CTS 和 TMDS 时钟测得的值 |
| `AudClockKhz` | 采样率的 128 倍，48 kHz 时为 6144 |
| `AudRunning` | 3（1：在采集，但静音） |
| `AudVerdict` | 0（1 静音，2 重新启动，3 无信号源） |
| `AudFrames` | 不断增加 |
| `AudFifoMin`、`AudFifoMax` | 在 32 到 1504 之间，512 左右 |
| `AudPpm` | 时钟微调量，小而稳定 |
| `AudRestarts`、`AudOverruns`、`AudStalls`、`AudLate`、`AudDropped`、`AudDmaFault` | 0 或不再增加 |

`AudioIgnoreMute` 为 1 时，接收器报告静音也继续输出，仅用于查找故障。

## 相机应用

相机应用需要 GPU 驱动提供 D3D11 视频设备（NV12 纹理、视频处理器）。在 GPU 驱动支持之前，它会报 0xA00F429F / 0x887A0004 失败。以系统内存读取帧的应用能看到画面。

## 来源

寄存器布局和操作顺序来自主线 Linux 的 `drivers/media/platform/synopsys/hdmirx`，I2S7 部分来自 `sound/soc/rockchip/rockchip_i2s_tdm.c`（GPL-2.0）。KS 部分是按 Microsoft 的 AVStream 文档编写的。`tools/hdmirx/audiotest/run.sh` 在 Linux 上测试声音部分的算法。
