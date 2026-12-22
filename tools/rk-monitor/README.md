# rk-monitor

English | [简体中文](README.zh-CN.md)

A tray icon for RK3576 and RK3588 boards under Windows on Arm. Task Manager
shows no temperatures, and on 23H2 no NPU; this shows them, with CPU and GPU
state next to them. The popup's title is the SoC, read from the processor
name the firmware reports.

The icon is the hottest ACPI thermal zone in degrees Celsius (red from
85 C). Its tooltip has CPU use per cluster, the temperature, GPU use and
NPU busy. A left click opens the popup, refreshed every second. Drag it
anywhere by its background; it opens there again (per user,
`PopupX`/`PopupY`) until that monitor is gone:

| section | row | source |
|---|---|---|
| CPU | one row per cluster (`A53`/`A72` on the RK3576, `A55`/`A76` on the RK3588): use and clock, with a 60 second history | `\Processor(*)\% Processor Time`, `\Processor Information(*)\Processor Frequency` |
| CPU | one row per thermal zone, named after its TSADC channel (RK3588: SoC, big cores, little cores, GPU, NPU) | `\Thermal Zone Information(*)\High Precision Temperature` (tenths of a kelvin). Not WMI's `MSAcpi_ThermalZoneTemperature`, which returns a stale cached value on these boards |
| GPU | utilization, per engine type, with history | `\GPU Engine(*)\Utilization Percentage`, summed per engine as Task Manager does, Mali adapter only |
| GPU | memory | `\GPU Adapter Memory(*)\Shared Usage` and `Dedicated Usage`, Mali adapter only |
| GPU | busy, temperature, clock, throttling | `\RK3576 GPU(*)\% busy`, `Temperature (C)`, `Clock (MHz)`, `Throttled` from maliwddm (same set name on the RK3588). Without the temperature: the GPU thermal zone. A clock of 0 shows as not reported |
| NPU | one row per core: % busy and jobs per second, with history | `\RK3576 NPU(*)\% Busy Time`, `Jobs/sec` from rknpu.sys |
| NPU (MCDM) | one row per core, memory, temperature | rknpumcdm (RK3588, 24H2 and later) has no counter set: its engines in `\GPU Engine(*)` (`engtype_rk3588 npu core N`), its `\GPU Adapter Memory(*)\Shared Usage`, the NPU thermal zone |

GPU rows count only the Mali adapter, found by name through DXGI. Without maliwddm Windows runs Microsoft's Basic Render Driver, which draws on the CPU; its engine counters are not the GPU's, so the popup says "Mali driver not installed" instead.

The clusters come from the efficiency classes Windows reports; when it
reports one class for every core and there are 8, cores 0-3 and 4-7. The
core names come from the MIDR part number in the registry.

A counter set that is not there is not an error. The row says so (`not
reported`, `driver has no counters`) with the command that registers it,
and rk-monitor looks for it again every 30 seconds, so it picks the
counters up once the driver or the registration arrives:

- GPU: `maliwddm-counters.cmd install` from the maliwddm package
  (wddm-mali), after every driver update;
- NPU: `rknpu-perfcounters.ps1` from the rknpu package (woa-rockchip-npu,
  docs/PERFCOUNTERS.md), as administrator, after every driver update.

(Kernel-mode counter providers need lodctr, which an INF cannot run.)

## Compact view

A small panel with the key numbers: a line per CPU cluster (use and clock,
or "parked"), GPU (use, temperature, clock), NPU (per core) and the hottest
CPU, GPU and NPU zone. Its chevron opens the full popup; the popup's chevron
goes back. A tray click or **Ctrl+Alt+R** opens the view used last (tray
menu, **Open the compact view**).

Where it lives (tray menu):

- **Compact view on the desktop**: a child of the window that holds the
  desktop icons, under every application, still there after Win+D;
- **Compact view always on top**;
- **Compact view only when opened**: hidden until a tray click or
  Ctrl+Alt+R, which also closes it.

Opened from the tray, Ctrl+Alt+R or the popup's chevron, the compact view
is on top until you switch to another window; then it goes back to the
desktop (or closes). The popup closes the same way.

Its background is translucent and follows light or dark mode. Drag it
anywhere; the place is remembered per user (kept on screen if the monitor
changed, the top right of the main screen when it is gone). **Compact view
click-through** lets clicks pass through it. Right-click opens the tray
menu.

A core Windows has parked counts as idle: use is 100 minus `% Idle Time`,
because `% Processor Time` reads 100 for a parked core.

It comes back with the tray icon if Explorer restarts. If the desktop
window cannot take a child, it falls back to a bottom-most ordinary window,
which Win+D hides.

Installed with the tools ([../rk3576-tools](../rk3576-tools/README.md)),
the compact view is on the desktop by default (`HKLM\Software\RK3576\Monitor`,
`Widget` = 1); each user's choices are kept in `HKCU\Software\RK3576\Monitor`
(`WidgetPlace` 0 desktop, 1 on top, 2 when opened; `CompactView`,
`WidgetClickThrough`, `WidgetX`, `WidgetY`, `PopupX`, `PopupY`).

After a display change (a mode change, HDMI plugged or unplugged) the
compact view goes back to its saved place, kept on screen. `DiagLog` = 1
logs every placement decision to `%LOCALAPPDATA%\rk-monitor\rk-monitor.log`
(1 MiB, then `.log.1`).

## Use

It is one portable exe, `rk-monitor.exe`. Copy it anywhere and run it, or
install it for every user with the RK3576 tools bundle
([../rk3576-tools](../rk3576-tools/README.md)), which also registers the
GPU and NPU counters. Right-click the icon for **Start with Windows** (an
entry under `HKCU\Software\Microsoft\Windows\CurrentVersion\Run`, pointing
at the exe where it is now; shown checked and greyed when the installer
already starts it for all users, from its logon task) and **Exit**. A second start opens the popup of
the one already running. It follows the light or dark app mode, and the
taskbar's mode for the icon.

`rk-monitor.exe --autostart` (used by the logon task and Start with
Windows) does nothing if one is already running, takes the first sample
after 5 s and runs the first minute at background priority.

## Performance mode

One choice for the CPU, the GPU and the fan, at the bottom of the popup and
in the tray menu (**Performance mode**; 性能模式 on a Simplified Chinese
Windows). **As installed** is the default and puts every old value back.

| | CPU (active power plan, mains power) | GPU (`GpuDvfsPreset`) | fan (firmware Fan Mode) |
|---|---|---|---|
| Performance | all cores at full clock, none parked; warmest | 1 | Performance |
| Balanced | the plan's own values, but a busy core goes straight to full clock | 2 | Balanced |
| Quiet | big cores up to 75 %, little cores up to 78 % | 3 | Quiet |

- Windows asks for administrator rights at each choice. If you say no,
  nothing changes.
- The CPU part works at once. The GPU and the fan part need a restart; the
  popup says so and restarts nothing itself.
- **Applies to** lists what this board has. The GPU needs a maliwddm with
  `GpuDvfsPreset`, the fan a firmware with Fan Mode; without them that part
  is left out.
- "The firmware did not keep the fan mode": this firmware does not store
  what Windows writes. Choose Fan Mode in the firmware setup.
- A mode replaces a `GpuDvfs` set by hand; **As installed** puts it back.

The change is made by `rk-perfmode.exe`, which must be next to
`rk-monitor.exe`. It accepts only `performance`, `balanced`, `quiet`, `off`
and `check`, and writes only the values in
[perfmode.c](../rk-perfmode/perfmode.c). Old values and state are in
`HKLM\SOFTWARE\RK3576\PerfMode`. The CPU values are those of
[tools/perf-sched](../perf-sched/README.md); do not use `perf-preset.ps1`
while a mode is on. Uninstalling the tools puts the old values back.

## Headphones

Tray menu, **自动切换耳机** (auto-switch to headphones), on by default: when
a plug goes into the board's 3.5 mm jack, the "Headphones" endpoint of the
Rockchip audio driver becomes the default playback device (console,
multimedia and communications); when it comes out, the device that was the
default before (HDMI, usually) is made the default again. Windows itself does
not move the default between two audio adapters on a jack event. It needs the
jack detection of es8323 and csaudiork3x ([docs/dev/audio.md](../../docs/dev/audio.md)),
so that the endpoint goes unplugged and active; it only looks at a
Headphones endpoint whose adapter name contains "Rockchip", never at a USB or
Bluetooth headset. Started with headphones already in, it switches to them.

Windows has no public API for setting the default device. This uses the
undocumented `IPolicyConfig` interface (the one the Sound control panel and
tools such as SoundSwitch use), which Microsoft may change in any release.
So it is enabled only on Windows builds 10240 to 26999 (set
`AutoSwitchAnyBuild` = 1 to try another), the item is greyed when the
interface cannot be created, and a fault in the call turns the feature off
for the session instead of stopping rk-monitor. Settings:
`AutoSwitchHeadphones` (1/0), and `AutoSwitchPrevious`, the device to go
back to, which rk-monitor keeps itself.

`rk-monitor.exe --once` prints one sample as text, followed by which
counter sets were found and a line on the headphone switch (it never changes
the default device), and exits:

```
rk-monitor.exe --once > R:\rk-monitor.txt
```

## Build

```cmd
msbuild tools\rk-monitor\rk-monitor.vcxproj /p:Configuration=Release /p:Platform=ARM64
msbuild tools\rk-perfmode\rk-perfmode.vcxproj /p:Configuration=Release /p:Platform=ARM64
```

C and Win32 (PDH, GDI, the shell's notification area), one C++ file for the
audio endpoint notifications (MMDevice API), with the C runtime linked
statically. CI builds ARM64 and x64, runs the x64 build with `--once`, and
uploads `rk-monitor-arm64` and `rk-monitor-x64`.
