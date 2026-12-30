# 安装和更新驱动

[English](update.md) | 简体中文

最简单的办法是用图形工具 [Rockchip Tools](https://github.com/gahingwoo/rockchip-tools/releases/latest)：在板子上运行它的安装程序，打开**更新**，点**全部更新**，然后重启。下面是命令行的做法。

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
| 其他 RK3576 板子，固件用 [edk2-rk3576](https://github.com/gahingwoo/edk2-rk3576) 构建 | `rk3576`：[装哪些驱动](../tools/rk3576-drivers/README.zh-CN.md#其他-rk3576-板子) |
| 其他 RK3588 板子 | `rk3588`，先读[这一页](https://github.com/gahingwoo/wddm-mali/blob/main/docs/RK3588-OTHER-BOARDS.zh-CN.md) |

后两行的板子，固件里没有 GPU 时：[用一张表补上 GPU](../tools/rk3576-drivers/README.zh-CN.md#固件里没有-gpu)。

重启之前什么都不会变。请尽快重启，重启之前不要在设备管理器里停用或启用显卡：Windows 会当场换掉驱动，关机可能卡住。重启两分钟后驱动包会自己检查一遍；如果还要再重启一次，会有提示。

这些驱动需要 Windows 的测试签名模式，我们的安装方式会自动打开。没打开的话：运行 `bcdedit /set testsigning on`，然后重启。安全启动必须关闭。

测试签名打开后不要再关掉。如果启动盘用的是我们的驱动（例如 RK3588 上的 NVMe），关掉后 Windows 会停在“自动修复”。

## 用哪个版本

用最新正式版。0.7.0 和 0.8.0 的显卡驱动有安全问题，0.8.1 已修复。用 0.8.0 和 0.8.1 时，新装的 Windows 可能停在[白屏](troubleshooting.zh-CN.md#初始设置停在白屏)，0.8.3 已修复。

这些页面里有些功能需要 0.9.0。如果[版本列表](https://github.com/gahingwoo/woa-rockchip/releases)里还没有它，可以用那里的 `ci` 预发布版，它是最新的构建，但整体没有测试过。

## 工具

同一个版本里的 `rockchip-tools-arm64-<版本>.zip` 带有 rk-monitor（在托盘和桌面上显示温度和负载）和用 NPU 的 [`charsiu`](npu.zh-CN.md)。解压，运行 `install.cmd`，重启。在“设置 > 应用”里可以卸载。装在 0.8.1 或更早的版本上时，它会把“RK3576”文件夹和快捷方式搬到“Rockchip Tools”。

只装一个驱动，或在不启动 Windows 的情况下安装：[驱动](dev/drivers.zh-CN.md)。
