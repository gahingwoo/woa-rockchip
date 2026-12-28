# 视频播放

[English](video.md) | 简体中文

装好[驱动包](update.zh-CN.md)后，这些程序用芯片解码视频：

| 板子 | 格式 | 测过的程序 |
|---|---|---|
| CM5-IO、TaishanPi 3M、ROCK 4D | H.264、HEVC、VP9、AV1 | Edge、Chrome、mpv |
| TaishanPi 4M | 同上 | Edge、Chrome、ffmpeg |
| TaishanPi 1M | 没有，由 CPU 解码 | |

TaishanPi 4M：需要 0.9.0 驱动包和 [v1.1-tspi4m.3](https://github.com/gahingwoo/edk2-rk3588/releases/latest) 或更新的固件，里面解码器默认打开。固件较旧时，在设置 *Device Manager > Rockchip Platform Configuration > ACPI / Device Tree* 里打开 *Video decoder (experimental)*。

## 我的视频用上了吗？

- 在 Edge 或 Chrome 里打开 `edge://gpu` 或 `chrome://gpu`，应显示 "Video Decode: Hardware accelerated"。
- mpv：启动时加 `--hwdec=d3d11va`。
- 其他程序可能仍用 CPU 解码：驱动默认只向浏览器、mpv、ffmpeg 和 VLC 提供解码器。

播放卡顿时，先看 `edge://gpu` 里的这一行。如果是 "Software only"，打开固件选项并[更新驱动](update.zh-CN.md)。

10 bit 视频（TaishanPi 4M）[默认关闭](https://github.com/gahingwoo/wddm-mali/blob/main/docs/user-settings.zh-CN.md)。用芯片录制：[视频编码器](video-encoder.zh-CN.md)。
