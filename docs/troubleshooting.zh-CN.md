# 出问题了

[English](troubleshooting.md) | 简体中文

| 现象 | 怎么做 |
|---|---|
| 安装脚本停下："exactly one SD/eMMC disk" | 取出 SD 卡。固件要在 eMMC 上，不能在卡上 |
| TaishanPi 1M 上 U 盘和 Windows 都启动不了 | 固件设置 *RK356x 平台配置*：把*系统配置表模式*（System Table Selection）改为 ACPI |
| Windows 启动不了，显示 INACCESSIBLE_BOOT_DEVICE | 从 WinPE U 盘启动，运行 `E:\woa-deploy\add-drivers.cmd`，不会清除任何东西 |
| TaishanPi 4M 启动时蓝屏或卡死 | 取下 Wi-Fi 网卡和 NVMe 硬盘，启动后安装 0.9.0 或更新的驱动包。详见 [Wi-Fi](wifi-bluetooth.zh-CN.md) 和 [NVMe](nvme.zh-CN.md) |
| 更新驱动后黑屏 | 等两分钟，断电再上电。CM5-IO、TaishanPi 3M、ROCK 4D：下次启动会自动用更简单的模式。TaishanPi 4M：[把驱动关掉](https://github.com/gahingwoo/wddm-mali/blob/main/docs/RK3588-OTHER-BOARDS.zh-CN.md) |
| 驱动被拒绝："not within its validity period" | 时间不对。插上网线，以管理员身份运行 `w32tm /resync /force`，再重新安装 |
| 设备管理器里有设备没有驱动 | 再运行一次[驱动包](update.zh-CN.md)的 `install.cmd /online <板子>`，然后重启 |
| 任务栏里没有 Wi-Fi | CM5-IO、TaishanPi 3M：[在固件里打开](wifi-bluetooth.zh-CN.md#打开)。ROCK 4D 没有 Wi-Fi 驱动 |
| 没有声音 | 在任务栏的声音菜单里重新选一次输出设备 |
| 关机要好几分钟，或以蓝屏结束 | 以管理员身份运行 `powercfg /h off` |
| 一有负载就重启，或越来越慢 | 太热了：装散热片或风扇。TaishanPi 1M 还要在固件设置里把 *CPU Clock* 设为 1416 MHz |

还是不行？开一个 [issue](https://github.com/gahingwoo/woa-rockchip/issues/new)，写明板子、Windows 版本（`winver`）、固件版本和驱动包版本。

Windows 启动之前的问题、刷写、固件设置：[固件帮助](https://edk2-rk3576.gahingwoo.com/troubleshooting.zh-CN.html)。原因和更少见的问题：[开发者页面](dev/troubleshooting.zh-CN.md)。

## 每次启动后时间都不对

TaishanPi 3M 的时钟没有电池。插着网线，固件每次启动都会自动校时。如果时间正好差一个时区，以管理员身份运行一次：

    reg add HKLM\SYSTEM\CurrentControlSet\Control\TimeZoneInformation /v RealTimeIsUniversal /t REG_DWORD /d 1 /f

## 运行 `install.cmd /online` 后 Windows 起不来

用能看到这块盘的 WinPE 启动，按 Windows 所在的盘符运行：

    W:\ProgramData\RK3576\drivers\undo-storage.cmd W:

它会换回旧的存储驱动。然后重启。TaishanPi 4M 的 NVMe 要用带 `rk3xnvme11` 的 WinPE。
