# H.264 和 HEVC 硬件编码（实验性）

[English](video-encoder.md) | 简体中文

在 JLCLab (LCKFB) TaishanPi 4M（RK3588）上，Windows 程序可以用芯片的编码器录制 H.264 和 HEVC（H.265）。这是实验功能，默认关闭。两种格式都已在这块板子上通过测试。

0.8.1 正式版里没有它。下一个正式版发布之前，请用 [`ci`](https://github.com/gahingwoo/woa-rockchip/releases/tag/ci) 构建的驱动包（整体没有测试过）。固件要比 v1.1-tspi4m.1 新。

## 打开

1. 在固件设置里打开 *Video encoder (experimental)*。
2. 以管理员身份，在[驱动包](../tools/rk3576-drivers/README.zh-CN.md)目录里运行，然后重启：

       install.cmd /online tspi4m /optional

3. 重启后，在同一目录里运行：

       powershell -ExecutionPolicy Bypass -File drivers\rkvenc\encoder.ps1 -On

这会让所有桌面程序都能打开编码器驱动。加上 `-Store`，应用商店的应用也可以。

## 哪些程序能用

| 程序 | 能否使用 |
|---|---|
| ffmpeg | 能：`-c:v h264_mf -hw_encoding 1`，HEVC 用 `hevc_mf`。两种都已板测 |
| 其他向 Media Foundation 指定要硬件编码器的程序 | 应该能，未测试 |
| 由 Windows 选择编码器的程序 | 不能：Windows 优先用微软的软件编码器，已用它的 MP4 写入器测过。相机和 Clipchamp 可能也是这样，未测试 |
| OBS 33.0.3 | 不能，它没有 Media Foundation 编码器，需要 [PR 11993](https://github.com/obsproject/obs-studio/pull/11993) 或插件 |
| Edge、Chrome | 只有加一个不安全的开关才行，见下文 |

用 ffmpeg 时请指定 profile，否则它用 baseline，同样画质需要更高码率：

    ffmpeg -i in.mp4 -c:v h264_mf -hw_encoding 1 -profile:v 100 -b:v 6M out.mp4

HEVC（Main profile，8 bit）：

    ffmpeg -i in.mp4 -c:v hevc_mf -hw_encoding 1 -b:v 4M out.mp4

普通的 8 位视频（`yuv420p`）可以直接输入，不需要 `-pix_fmt nv12`。

`encoder.ps1 -On` 会先用两种格式各录一秒；如果 HEVC 失败，它会说明并且只保留 H.264。编码器不支持 B 帧。

板上测得的编码速度，两种格式差不多：720p 每秒 570 帧，1080p 260 帧，2160p（HEVC）66 帧。在带噪点的 720p 测试画面上，同为 4 Mbit/s 时 HEVC 比 H.264 高 0.7 dB；实际效果请用自己的视频比较。

## Edge 和 Chrome

它们只加载微软签名的编码器，而我们的没有。先关掉浏览器的所有窗口，再用这个开关启动，它们才会加载：

    msedge.exe --allow-third-party-modules

**代价：** 之后任何 DLL（不只是微软的）都能加载进浏览器的沙盒进程，等于去掉了一层对恶意网站和恶意软件的防护。只用来测试，日常浏览不要用。本项目不会替你设置它。这种方式在 Edge 上用一个替身编码器测过，还没用这个编码器测过；Chrome 未测试。

## 关闭

    powershell -ExecutionPolicy Bypass -File drivers\rkvenc\encoder.ps1 -Off

把 `-Off` 换成 `-Remove` 会连驱动一起删除，之后把固件选项也关掉。不带参数运行会显示当前状态。

如果 Windows 因此卡死或崩溃，先关掉固件选项；更多说明见[驱动的 README](../drivers/video/rkvenc/README.md#if-something-goes-wrong)（英文）。工作原理见[设计文档](VIDEO-ENCODE.md)（英文）。
