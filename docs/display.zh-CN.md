# 显示和屏幕

[English](display.md) | 简体中文

本页的功能都需要显卡驱动，[驱动包](update.zh-CN.md)会装好它。没有它时，Windows 只有一个固定分辨率，画面由 CPU 绘制。

- **分辨率和刷新率：** 设置 > 系统 > 屏幕。列表里是你的 HDMI 显示器支持的模式；TaishanPi 1M 最高 1920x1080。装 0.9.2 驱动包后，Windows 默认用显示器自己的分辨率，约 60 Hz；你自己选过的不变。
- **旋转画面：** 设置 > 系统 > 屏幕 > 显示方向。
- **DSI 屏的亮度：** 设置里的滑块（TaishanPi 3M 和 4M）。TaishanPi 1M 以管理员身份运行：`powershell -ExecutionPolicy Bypass -File C:\woa-tools\brightness.ps1 -Percent 40`
- **HDMI 显示器的亮度：** 默认关闭。在 Rockchip Tools 的“硬件”页打开“显示器亮度调节”，然后重启。显示器支持 DDC/CI 时，用 DDC/CI 的程序就能调节。适用于 RK3576 和 RK3588。

## DSI 屏和 HDMI

| 板子 | 效果 |
|---|---|
| TaishanPi 1M、4M | 两块屏组成一个扩展桌面，触摸留在 DSI 屏上。4M 要有这个功能，以及开机后再插 HDMI，都需要 0.9.0 驱动包 |
| TaishanPi 3M | 接着 DSI 屏时，HDMI 不亮 |

TaishanPi 3M：想在插上显示器时让桌面转到 HDMI，以管理员身份运行下面的命令，然后重启：

    reg add "HKLM\SYSTEM\CurrentControlSet\Enum\ACPI\RKCP7402\0\Device Parameters" /v HdmiHpd /t REG_DWORD /d 3 /f

TaishanPi 4M：装 0.9.1 驱动包后，两个 HDMI 显示器和 DSI 屏可以同时用，Win+P 里也能选“复制”。接了三块屏时，Windows 可能只复制其中两块，第三块没有信号。

## USB-C 显示器

泰山派 4M，用 USB-C 转 DisplayPort 转接器，或带 USB-C 口的显示器。驱动包 0.9.0 起不用设置就能用，随时可以插拔，但固件要比 v1.1-tspi4m.1 新。屏幕、HDMI 和 USB-C 可以同时使用。如果 HDMI 和 USB-C 接在同一台显示器的两个输入口上，Windows 只用其中一路。

驱动 0.9.5 和更早的版本：这个口用过转接器之后，USB 3 设备可能不再工作。

泰山派 3M：装 0.9.1 驱动包，并且固件比 edk2-rk3576 0.7.1 新时，USB-C 口接显示器不用设置，正反插都行，随时可以插拔。

要关闭，以管理员身份运行，然后重启（泰山派 3M 上把 `RKCP7410` 改成 `RKCP7402`）：

    reg add "HKLM\SYSTEM\CurrentControlSet\Enum\ACPI\RKCP7410\0\Device Parameters" /v UsbcDp /t REG_DWORD /d 0 /f

## 关闭显示器

显示器可能背光还亮着，只是画面全黑。在 TaishanPi 1M 上，触摸不能唤醒屏幕，请按电源键。

黑屏：见[出问题了](troubleshooting.zh-CN.md)。
