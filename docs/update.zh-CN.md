# 安装和更新驱动

[English](update.md) | 简体中文

一个驱动包里有五块板子的全部驱动，包括显卡和 NPU 驱动。安装和更新的步骤一样。

1. 从[最新正式版](https://github.com/gahingwoo/woa-rockchip/releases/latest)下载 `rockchip-drivers-arm64-<版本>.zip`，解压。
2. 插上网线。有些板子要下载 Wi-Fi、蓝牙或 GPU 的固件，这些文件我们不能附带。
3. 以管理员身份打开命令提示符，在解压的文件夹里运行：

       install.cmd /online <板子>
       shutdown /r /t 0

| 板子 | `<板子>` |
|---|---|
| ArmSoM CM5-IO | `cm5io` |
| TaishanPi 1M | `tspi1m` |
| TaishanPi 3M | `tspi3m` |
| TaishanPi 4M | `tspi4m` |
| Radxa ROCK 4D | `rock4d` |
| 其他 RK3588 板子 | `rk3588`，先读[这一页](https://github.com/gahingwoo/wddm-mali/blob/main/docs/RK3588-OTHER-BOARDS.zh-CN.md) |

重启之前什么都不会变。重启两分钟后驱动包会自己检查一遍；如果还要再重启一次，会有提示。

这些驱动需要 Windows 的测试签名模式，我们的安装方式会自动打开。没打开的话：运行 `bcdedit /set testsigning on`，然后重启。安全启动必须关闭。

## 用哪个版本

用最新正式版。0.7.0 和 0.8.0 的显卡驱动有安全问题，0.8.1 已修复。

这些页面里有些功能需要 0.9.0。如果[版本列表](https://github.com/gahingwoo/woa-rockchip/releases)里还没有它，可以用那里的 `ci` 预发布版，它是最新的构建，但整体没有测试过。

## 工具

同一个版本里的 `rockchip-tools-arm64-<版本>.zip` 带有 rk-monitor（在托盘和桌面上显示温度和负载）和用 NPU 的 [`charsiu`](npu.zh-CN.md)。解压，运行 `install.cmd`，重启。在“设置 > 应用”里可以卸载。

只装一个驱动，或在不启动 Windows 的情况下安装：[驱动](dev/drivers.zh-CN.md)。

## UEFI 固件

工具包里的 `firmware-update\rockchip-firmware-update.cmd` 可以在 Windows 里更新板子的 UEFI 固件：[用法和注意事项](../tools/firmware-update/README.zh-CN.md)。
