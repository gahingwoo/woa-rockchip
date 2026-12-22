# rk-monitor

[English](README.md) | 简体中文

RK3576 和 RK3588 板子在 Windows on Arm 下用的托盘图标。任务管理器不显示温度，23H2 上也没有 NPU；这个工具把它们
显示出来，旁边还有 CPU 和 GPU 的状态。弹窗标题是 SoC 名称，取自固件报告的处理器名。

图标显示的是最热的 ACPI 热区的温度，单位摄氏度（85 C 起变红）。鼠标悬停提示里有每个簇的 CPU 占用、温度、GPU 占用和
NPU 忙碌度。左键单击打开弹出窗口，每秒刷新一次。按住背景可以把它拖到任何位置，下次在原处打开（每个用户分别保存
`PopupX`/`PopupY`），那个显示器不在了就回到默认位置：

| 分区 | 行 | 数据来源 |
|---|---|---|
| CPU | 每个簇一行（RK3576 为 `A53`/`A72`，RK3588 为 `A55`/`A76`）：占用和频率，带 60 秒历史 | `\Processor(*)\% Processor Time`、`\Processor Information(*)\Processor Frequency` |
| CPU | 每个热区一行，按 TSADC 通道命名（RK3588：SoC、大核、小核、GPU、NPU） | `\Thermal Zone Information(*)\High Precision Temperature`（单位为十分之一开尔文）。不用 WMI 的 `MSAcpi_ThermalZoneTemperature`，它在这些板子上返回的是过时的缓存值 |
| GPU | 利用率，按引擎类型，带历史 | `\GPU Engine(*)\Utilization Percentage`，像任务管理器那样按引擎求和，只算 Mali |
| GPU | 显存 | `\GPU Adapter Memory(*)\Shared Usage` 和 `Dedicated Usage`，只算 Mali |
| GPU | 忙碌度、温度、频率、降频 | 来自 maliwddm 的 `\RK3576 GPU(*)\% busy`、`Temperature (C)`、`Clock (MHz)`、`Throttled` |
| NPU | 每个核心一行：忙碌百分比和每秒任务数，带历史 | 来自 rknpu.sys 的 `\RK3576 NPU(*)\% Busy Time`、`Jobs/sec` |
| NPU (MCDM) | 每个核心一行、内存、温度 | rknpumcdm（RK3588，24H2 及以后）没有自己的计数器组：用 `\GPU Engine(*)` 里它的引擎（`engtype_rk3588 npu core N`）、`\GPU Adapter Memory(*)\Shared Usage` 和 NPU 热区 |

GPU 这几行只统计 Mali 适配器（通过 DXGI 按名字找到）。没装 maliwddm 时 Windows 用的是微软基本渲染驱动，它在 CPU 上画图，它的引擎计数器不是 GPU 的，所以弹窗会显示 "Mali driver not installed"。

簇的划分来自 Windows 报告的效率等级；如果它对所有核心只报告一个等级，并且共有 8 个核心，就分为 0-3 和 4-7。
核心名称来自注册表里的 MIDR 部件号。

缺少某组计数器不算错误。对应的行会注明（`not reported`、`driver has no counters`），并给出注册它的命令；
rk-monitor 每 30 秒重新查找一次，所以驱动装上或注册完成后它就会用上这些计数器：

- GPU：maliwddm 驱动包（wddm-mali）里的 `maliwddm-counters.cmd install`，每次驱动更新后运行；
- NPU：rknpu 驱动包（woa-rockchip-npu，docs/PERFCOUNTERS.md）里的 `rknpu-perfcounters.ps1`，以管理员身份运行，每次驱动更新后运行。

（内核模式的计数器提供程序要用 lodctr 注册，而 INF 不能运行 lodctr。）

## 紧凑视图

一个显示关键数字的小面板：每个 CPU 簇一行（占用和频率，或 "parked"，即核心已被停放）、GPU（占用、温度、频率）、NPU（每个核心）
以及 CPU、GPU、NPU 最热的热区。点它的箭头打开完整弹窗；弹窗里的箭头再切回来。单击托盘图标或按 **Ctrl+Alt+R** 打开上次用的视图
（托盘菜单 **Open the compact view**）。

放在哪里（托盘菜单）：

- **Compact view on the desktop**：桌面图标窗口的子窗口，在所有应用程序下面，按 Win+D 后也还在；
- **Compact view always on top**：总在最前；
- **Compact view only when opened**：平时隐藏，单击托盘图标或按 Ctrl+Alt+R 时出现，再按一次关闭。

从托盘、Ctrl+Alt+R 或弹窗的箭头打开的紧凑视图在最前，切换到别的窗口后回到桌面（或关闭）。弹窗也一样。

背景半透明，跟随浅色或深色模式。可以拖到任何地方，位置按用户记住（显示器变了会留在屏幕内，那台显示器不在了就回到主屏幕右上角）。
**Compact view click-through** 让点击穿过它。右键打开托盘菜单。

Windows 停放（park）的核心算作空闲：占用 = 100 减 `% Idle Time`，因为停放的核心的 `% Processor Time` 会显示 100。

Explorer 重启后，小部件会和托盘图标一起回来。如果桌面窗口不能接受子窗口，小部件就退回为一个置底的普通窗口，
这时 Win+D 会把它隐藏。

和工具包（[../rk3576-tools](../rk3576-tools/README.zh-CN.md)）一起安装时，紧凑视图默认放在桌面上
（`HKLM\Software\RK3576\Monitor`，`Widget` = 1）；每个用户自己的选择保存在 `HKCU\Software\RK3576\Monitor`
（`WidgetPlace`：0 桌面、1 总在最前、2 打开时才显示；`CompactView`、`WidgetClickThrough`、`WidgetX`、`WidgetY`、`PopupX`、`PopupY`）。

显示设置变化后（换分辨率、插拔 HDMI），紧凑视图回到保存的位置，并留在屏幕内。`DiagLog` = 1 时，每个放置决定都记录到
`%LOCALAPPDATA%\rk-monitor\rk-monitor.log`（满 1 MiB 后改名为 `.log.1`）。

## 使用

它就是一个便携 exe：`rk-monitor.exe`。复制到任意位置运行即可；或者用 RK3576 工具包
（[../rk3576-tools](../rk3576-tools/README.zh-CN.md)）为所有用户安装，这样还会注册 GPU 和 NPU 计数器。
右键图标可以选 **Start with Windows**（随 Windows 启动：在 `HKCU\Software\Microsoft\Windows\CurrentVersion\Run` 下加一项，
指向 exe 当前所在的位置；如果安装程序已经通过登录任务为所有用户启动它，这一项会显示为已勾选并变灰）和 **Exit**（退出）。
再启动一次会打开已在运行的那个实例的弹出窗口。它跟随应用的浅色或深色模式，图标则跟随任务栏的模式。

`rk-monitor.exe --autostart`（登录任务和 Start with Windows 用的就是它）在已有实例运行时什么也不做，
5 秒后取第一个样本，第一分钟以后台优先级运行。

## 性能模式

用一个选项同时设置 CPU、GPU 和风扇，在弹窗底部和托盘菜单里（**性能模式**；英文 Windows 上是 **Performance mode**）。
默认是**原设置**，选它会恢复所有原来的值。

| | CPU（当前电源计划，接通电源时） | GPU（`GpuDvfsPreset`） | 风扇（固件的风扇模式） |
|---|---|---|---|
| 性能 | 所有核心一直全速，不停放；最热 | 1 | 性能 |
| 均衡 | 电源计划原来的值，但忙的核心直接升到全速 | 2 | 均衡 |
| 静音 | 大核最高 75 %，小核最高 78 % | 3 | 静音 |

- 每次选择时 Windows 会请求管理员权限；拒绝则不做任何更改。
- CPU 部分立即生效。GPU 和风扇需要重启 Windows；弹窗会提示，但不会自己重启任何东西。
- **作用于** 列出这块板子有的部分。GPU 需要支持 `GpuDvfsPreset` 的 maliwddm，风扇需要带风扇模式的固件；没有的部分会略过。
- “固件没有保存风扇模式”：这个固件不保存 Windows 写入的值。请在固件设置里选择风扇模式。
- 手动设置过的 GPU 选项（`GpuDvfs`）也会被替换，选**原设置**后恢复。

更改由 `rk-perfmode.exe` 完成，它必须和 `rk-monitor.exe` 放在一起。它只接受 `performance`、`balanced`、`quiet`、`off`
和 `check`，只写 [perfmode.c](../rk-perfmode/perfmode.c) 里列出的值。原来的值和状态保存在
`HKLM\SOFTWARE\RK3576\PerfMode`。CPU 的值和 [tools/perf-sched](../perf-sched/README.zh-CN.md) 相同；
开着某个模式时不要用 `perf-preset.ps1`。卸载工具包会恢复原来的值。

## 耳机

托盘菜单里的 **自动切换耳机**，默认打开：插头插进板子的 3.5 mm 耳机孔时，Rockchip 音频驱动的 "Headphones" 端点
会成为默认播放设备（控制台、多媒体和通信）；拔出时，之前的默认设备（通常是 HDMI）重新成为默认。Windows 本身
不会因为耳机孔事件在两个音频适配器之间切换默认设备。这个功能需要 es8323 和 csaudiork3x 的耳机孔检测
（[docs/dev/audio](../../docs/dev/audio.zh-CN.md)），这样端点才会在未插入和活动之间变化；它只看适配器名包含
"Rockchip" 的 Headphones 端点，从不理会 USB 或蓝牙耳机。启动时如果耳机已经插着，它会切换到耳机。

Windows 没有设置默认设备的公开 API。这里用的是未公开的 `IPolicyConfig` 接口（声音控制面板和 SoundSwitch
之类的工具用的就是它），Microsoft 可能在任何一个版本里改掉它。所以它只在 Windows 版本号 10240 到 26999 上启用
（设置 `AutoSwitchAnyBuild` = 1 可以在其他版本上试），接口创建不了时这一项会变灰，调用出错时会在本次会话中关闭这个功能，
而不是让 rk-monitor 停下。设置项：`AutoSwitchHeadphones`（1/0），以及 `AutoSwitchPrevious`，即要切回去的设备，
由 rk-monitor 自己维护。

`rk-monitor.exe --once` 以文本打印一个样本，接着列出找到了哪些计数器组，再加一行耳机切换的情况（它从不更改默认设备），
然后退出：

```
rk-monitor.exe --once > R:\rk-monitor.txt
```

## 构建

```cmd
msbuild tools\rk-monitor\rk-monitor.vcxproj /p:Configuration=Release /p:Platform=ARM64
msbuild tools\rk-perfmode\rk-perfmode.vcxproj /p:Configuration=Release /p:Platform=ARM64
```

用 C 和 Win32 写成（PDH、GDI、外壳的通知区域），另有一个 C++ 文件处理音频端点通知（MMDevice API），C 运行时静态链接。
CI 构建 ARM64 和 x64，用 `--once` 运行 x64 版本，并上传 `rk-monitor-arm64` 和 `rk-monitor-x64`。
