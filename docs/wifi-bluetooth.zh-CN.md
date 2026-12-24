# Wi-Fi 和蓝牙

[English](wifi-bluetooth.md) | 简体中文

| 板子 | Wi-Fi | 蓝牙 |
|---|---|---|
| ArmSoM CM5-IO | 能用，测的是 2.4 GHz | 射频能启动，没试过配对 |
| TaishanPi 3M | 能用 | 能配对、传文件；不能通话，耳机麦克风也不能用 |
| TaishanPi 1M | 能用，只有 2.4 GHz | 没试过 |
| 装了 RTL8852BE 网卡的 TaishanPi 4M | 能用；在 Windows 24H2（26100）上需要 0.9.0 驱动包 | 耳机、鼠标、键盘（0.9.0 驱动包） |
| ROCK 4D | 没有驱动 | 没有驱动 |

**TaishanPi 4M 在 Windows 26100（24H2）上：** 0.9.0 之前的驱动包里，Wi-Fi 驱动会蓝屏。遇到时先取下网卡，启动 Windows，[安装 0.9.0 或更新的驱动包](update.zh-CN.md)，再插回网卡。

## 打开

1. CM5-IO 和 TaishanPi 3M：在固件设置 *RK3576 Platform Configuration > ACPI / Device Tree* 里，把 *SDIO Wi-Fi (experimental)* 设为 Enabled。它默认关闭。
2. 插上网线，运行一次[驱动包](update.zh-CN.md)。它会下载无线模块的固件。
3. 重启。Wi-Fi 在任务栏里，蓝牙在“设置”里。

## 没有 Wi-Fi 或 Wi-Fi 不启动时

运行桌面 *Rockchip 工具*文件夹里的*修复 Wi-Fi*，或驱动包里的 `woa-wifi-fix.ps1`（右键，*使用 PowerShell 运行*）。
它会下载缺少的固件文件（GitHub 被屏蔽时也可以），并重启 Wi-Fi 设备。完全没有网络时，它会列出文件名：
在另一台电脑上下载后复制到 U 盘，插上再运行一次。

## 连不上时

- CM5-IO 和 TaishanPi 3M 的 5 GHz 连不上我们的一台用 36 信道的路由器。请用 2.4 GHz 或换一个信道。
- 插着网线时 Windows 会断开 Wi-Fi。想两个都保留，以管理员身份运行：`reg add HKLM\SOFTWARE\Policies\Microsoft\Windows\WcmSvc\GroupPolicy /v fMinimizeConnections /t REG_DWORD /d 0 /f`
- 2.4 GHz 鼠标键盘的接收器插在繁忙的 USB 3 口旁边时可能断连，换一个口。
