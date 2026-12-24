# Windows 故障排查

[English](troubleshooting.md) | 简体中文

固件方面的问题（MaskROM、刷写、设置）见 edk2-rk3576 的[故障排查](https://edk2-rk3576.gahingwoo.com/troubleshooting.zh-CN.html)。要从 Windows 收集数据，见[调试](dev/debugging.zh-CN.md)。

## 初始设置停在白屏

0.8.0 和 0.8.1 驱动包会让首次设置停在白屏或黑屏，0.8.3 已修复。

固件是 0.7.0 或更新时：重启，在[系统列表](https://edk2-rk3576.gahingwoo.com/choose-system.zh-CN.html)里选“不使用显卡驱动，仅一次”，完成设置，然后[更新驱动](INSTALL.zh-CN.md#更新驱动)。

固件更旧时：

1. 接上 USB 键盘，按板子上的 RESET。
2. 出现第一个设置页面时按 Shift+F10，运行下面这行。如果提示要重启，运行 `shutdown /r /t 0`。

       pnputil /disable-device "ACPI\RKCP7402\0"

3. 做完初始设置。这时画面会慢一些。
4. 解压 0.8.3 或更新的[驱动包](https://github.com/gahingwoo/woa-rockchip/releases)，在这个文件夹里以管理员身份打开命令提示符，运行：

       install.cmd /online <板子>
       pnputil /enable-device "ACPI\RKCP7402\0"
       shutdown /r /t 0

`RKCP7402` 是 CM5-IO、TaishanPi 3M 和 ROCK 4D 的 GPU。

如果板上还有 Armbian，就更简单。启动 Armbian，运行：

    curl -fsSLO https://raw.githubusercontent.com/gahingwoo/woa-rockchip/main/tools/armbian/windows-gpu-off.sh
    sudo bash windows-gpu-off.sh

它只改一个文件名，关掉 Windows 的显卡驱动。重启，选择 Windows，做完初始设置，再做第 4 步，不用运行 `enable-device` 那一行：新驱动包会让显卡恢复。

## 蓝色的恢复界面

Windows 连续几次启动失败后，会显示蓝色的“恢复”或“自动修复”界面。

1. 记下界面上的错误代码和文件名。
2. 重启。在固件的[系统列表](https://edk2-rk3576.gahingwoo.com/choose-system.zh-CN.html)里选“不使用显卡驱动，仅一次”（固件 0.7.0 或更新）。
3. Windows 能启动的话，[更新驱动](INSTALL.zh-CN.md#更新驱动)。
4. 还是不行的话，文件仍在盘上。用同一块板子上的 Armbian 把文件拷出来；TaishanPi 3M 也可以用 [USB 磁盘模式](https://edk2-rk3576.gahingwoo.com/dev/usb-disk-mode.zh-CN.html)接到电脑上拷。然后带上第 1 步的代码提一个 [issue](https://github.com/gahingwoo/woa-rockchip/issues)。

不要选“重置此电脑”：它会删掉板子启动所需的驱动。

## 按 RECOVERY 键会关机

在 TaishanPi 3M 上，RECOVERY 就是电源键。固件 0.7.0 或更新时，按住 4 秒才算，短按没有反应。固件更旧时，想让它什么都不做，以管理员身份运行：

    powercfg /setacvalueindex scheme_current sub_buttons pbuttonaction 0
    powercfg /setactive scheme_current

把 0 换成 3，就恢复成关机。

## INACCESSIBLE_BOOT_DEVICE（0x7B）

第二个参数是 `0xC0000034` 时，表示 Windows 找不到系统盘的驱动。安装脚本已经处理了目前遇到的三种原因；如果用别的方法装的系统，逐一检查：

- `dwcsdhc` 必须是启动时加载。DISM 离线时只会安装启动时加载的驱动，其他的只是暂存。
- `sdstor` 必须是启动时加载。它默认是按需启动，DISM 不会像安装程序那样改它。
- `sdbus` 必须禁用。eMMC 的 `_CID` 是 `PNP0D40`，sdbus 会匹配它，而 PnP 一旦把控制器绑到 sdbus 上就会一直保持。如果已经绑上了，删除 `HKLM\SYSTEM\CurrentControlSet\Enum\ACPI\RKCP0D40` 以及 `{a0a588a4-...}` 类键下对应的项。

## "计算机意外地重新启动"

第一次启动崩溃，打断了 specialize 阶段。

1. 按 Shift+F10。
2. 打开 `regedit`。
3. 把 `HKLM\SYSTEM\Setup\Status\ChildCompletion\setup.exe` 设为 3。
4. 关闭 regedit，点确定。

## 关机要好几分钟

快速启动开着：它会休眠，而休眠经过 eMMC 驱动时会触发 WHEA 错误。运行 `powercfg /h off`。安装脚本和 `net-debug.cmd` 已经这样做了。

## 每次启动后时间都不对

JLCLab (LCKFB) TaishanPi 3M 的 RTC 里没有有效时间。

1. 把 `HKLM\SYSTEM\CurrentControlSet\Control\TimeZoneInformation\RealTimeIsUniversal` 设为 1（REG_DWORD），让 Windows 把固件时钟当作 UTC。
2. 把 Windows Time 服务设为自动启动。
3. 插着网线：固件启动时会通过 NTP 校时。

时间没校准之前，`pnputil` 会拒绝签名时间晚于板子当前时间的驱动（"not within its validity period"）；先运行 `w32tm /resync /force`。

## Windows 安装程序看不到 eMMC

这是正常的：安装程序没有 eMMC 控制器的驱动。请用 WinPE U 盘安装（见[安装](INSTALL.zh-CN.md)）。

## 用 Ventoy 做的 WinPE U 盘启动不了

不要用 Ventoy 装这个映像：它的 UDF 驱动出现了同步异常。请直接把映像写进 U 盘。

## 安装脚本在写入前停下了

- "more than one SD/eMMC disk"：取出 SD 卡，并且固件要放在 eMMC 上，不要放在卡上。
- 第一个分区不是固件：先把固件完整映像写到 eMMC。
- 映像被拒绝：不是 ARM64，或者版本号大于 25999（24H2 及以后跑不了）。

## 重装音频驱动后没声音

检查任务栏声音菜单里的默认播放设备（见[驱动](drivers.zh-CN.md#替换已经绑定并在运行的驱动)）。
