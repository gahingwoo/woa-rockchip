# Wi-Fi 和蓝牙

[English](wifi-bluetooth.md) | 简体中文

| 板子 | Wi-Fi | 蓝牙 |
|---|---|---|
| ArmSoM CM5-IO | 能用，测的是 2.4 GHz | 射频能启动，没试过配对 |
| TaishanPi 3M | 能用 | 能配对、传文件；不能通话，耳机麦克风也不能用 |
| TaishanPi 1M | 能用，只有 2.4 GHz | 没试过 |
| 装了 RTL8852BE 网卡的 TaishanPi 4M | 只限 Windows 26H2（26300） | 耳机、鼠标、键盘（0.9.0 驱动包） |
| ROCK 4D | 没有驱动 | 没有驱动 |

**TaishanPi 4M 在 Windows 26100（24H2）上：** Wi-Fi 驱动会蓝屏。不要在那里安装它；修复版发布之前，先不要插这块网卡。

## 打开

1. CM5-IO 和 TaishanPi 3M：在固件设置 *RK3576 Platform Configuration > ACPI / Device Tree* 里，把 *SDIO Wi-Fi (experimental)* 设为 Enabled。它默认关闭。
2. 插上网线，运行一次[驱动包](update.zh-CN.md)。它会下载无线模块的固件。
3. 重启。Wi-Fi 在任务栏里，蓝牙在“设置”里。

## 连不上时

- CM5-IO 和 TaishanPi 3M 的 5 GHz 连不上我们的一台用 36 信道的路由器。请用 2.4 GHz 或换一个信道。
- 插着网线时 Windows 会断开 Wi-Fi。想两个都保留，以管理员身份运行：`reg add HKLM\SOFTWARE\Policies\Microsoft\Windows\WcmSvc\GroupPolicy /v fMinimizeConnections /t REG_DWORD /d 0 /f`
- 2.4 GHz 鼠标键盘的接收器插在繁忙的 USB 3 口旁边时可能断连，换一个口。
