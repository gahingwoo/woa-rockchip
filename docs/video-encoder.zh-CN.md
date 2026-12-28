# 视频编码器（实验性）

[English](video-encoder.md) | 简体中文

需要 0.9.0 驱动包。ffmpeg 可以用芯片录制。OBS 用不了，Edge 和 Chrome 不会用它，其他程序通常会选微软的软件编码器。

| 板子 | 格式 | |
| --- | --- | --- |
| 泰山派 3M | H.264 | 默认打开，固件要比 0.7.0 新 |
| 泰山派 4M | H.264、HEVC | 默认不装驱动 |

## 打开（泰山派 4M）

1. 固件设置 *Device Manager > Rockchip Platform Configuration > ACPI / Device Tree*：*Video encoder (experimental)*。固件 v1.1-tspi4m.3 起默认打开。
2. 以管理员身份在[驱动包](update.zh-CN.md)的文件夹里运行，然后重启：

       install.cmd /online tspi4m /optional

3. 重启后 H.264 就能用。要用 HEVC，在同一个文件夹里运行：

       powershell -ExecutionPolicy Bypass -File drivers\rkvenc\encoder.ps1 -On

## 使用

    ffmpeg -i in.mp4 -c:v h264_mf -hw_encoding 1 -profile:v 100 -b:v 6M out.mp4
    ffmpeg -i in.mp4 -c:v hevc_mf -hw_encoding 1 -b:v 4M out.mp4

HEVC 只有泰山派 4M 有，1080p 每秒约编码 260 帧。

## 关闭

运行 `encoder.ps1 -Off`；用 `-Remove` 会连驱动一起删除。如果 Windows 因为它卡死，关掉固件选项。

画质、其他程序、浏览器：[详细说明](dev/video-encoder.zh-CN.md)。
