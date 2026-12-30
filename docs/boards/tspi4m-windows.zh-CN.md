# TaishanPi 4M 上的 Windows

[English](tspi4m-windows.md) | 简体中文

JLCLab (LCKFB) TaishanPi 4M：RK3588。用装在 eMMC 上的 Windows 11 26H2（26300）测试。[NPU](../npu.zh-CN.md) 能运行语言模型，其他 AI 程序用不了。

## 状态

[能用什么](../status.zh-CN.md)，看最后一列。

0.9.0 之前的驱动包里，Wi-Fi 驱动在 Windows 26100（24H2）上会蓝屏。

![TaishanPi 4M 上的 Edge：4K H.264 影片，media-internals 页显示硬件解码器 D3D11VideoDecoder](../imgs/tspi4m-win11-video-decoder.png)

## 安装

1. 把[最新固件](https://github.com/gahingwoo/edk2-rk3588/releases/latest)里的 `tspi-4m` 镜像写到 eMMC。
2. 按[安装 Windows](../INSTALL.zh-CN.md) 装 Windows 11 23H2。安装环境里只有一个 USB-A 口能用。没有键盘时：在 U 盘的 `woa-deploy\AUTODEPLOY.txt` 里写上 Windows 版本的编号，它会自己安装。**这时它不会询问，直接清空 eMMC。**
3. 插着网线安装[驱动包](../update.zh-CN.md)，板子名是 `tspi4m`。
4. 升级到 26H2：在 23H2 上 USB 2.0 口不能用，键盘只能插下面那个蓝色口。板子没有 TPM，所以先以管理员身份运行一次：

       reg add HKLM\SYSTEM\Setup\MoSetup /v AllowUpgradesWithUnsupportedTPMOrCPU /t REG_DWORD /d 1 /f

   然后打开官方的 26H2 ARM64 映像，运行里面的 `setup.exe`。
5. 再装一次驱动包：26H2 的 NPU 和 USB 2.0 口用的是另外的驱动。

## 固件选项

设置里的 *Device Manager > Rockchip Platform Configuration > ACPI / Device Tree*。带 * 的需要比 v1.1-tspi4m.1 更新的固件。

| 选项 | 默认 | 打开它的理由 |
|---|---|---|
| NPU (experimental) | 开 | [NPU](../npu.zh-CN.md) |
| NPU Clock * | 1 GHz | 选 750 MHz 会凉一些 |
| Video decoder (experimental) | v1.1-tspi4m.3 起默认开 | 用芯片[播放视频](../video.zh-CN.md) |
| Video encoder (experimental) * | v1.1-tspi4m.3 起默认开 | [视频编码器](../video-encoder.zh-CN.md) |
| CPU Frequency Scaling | 关 | 空闲时降低 CPU 频率。v1.1-tspi4m.1 里频率可能卡住，要重启才恢复 |
| eMMC HS200 in Windows (experimental) * | 关 | eMMC 约快三倍。先备份；如果 Windows 起不来，把它关掉 |
| Hardware watchdog (experimental) * | 关 | Windows 卡死约 3 分钟后自动重启 |

用了哪些驱动、为什么：[详细说明](../dev/boards/tspi4m-windows.zh-CN.md)。
