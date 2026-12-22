# CPU 调度：测量与设置

[English](README.md) | 简体中文

五个脚本，用于 RK3588、RK3576 和 RK356x 开发板上的 Windows on Arm。
把整个文件夹复制到板子上，用管理员 PowerShell 运行。

| 脚本 | 作用 |
|---|---|
| `perf-info.ps1` | 显示各个核心、电源计划的 CPU 设置，以及每个核心的负载、DPC 和中断占比。不做任何修改 |
| `perf-bench.ps1` | 测量频率、从空闲到满频的时间、线程在哪些核心上运行、内存、磁盘和温度。大约两分钟，不修改设置 |
| `perf-stick.ps1` | 用 90 秒检查大核频率是否卡住，以及卡在 Windows 还是固件。不做任何修改 |
| `perf-provoke.ps1` | 用不断变化的负载尝试触发这个问题，并给出多少分钟后出现 |
| `perf-preset.ps1` | 把当前电源计划设为 `performance`（性能）、`balanced`（均衡）或 `quiet`（静音），或恢复原值 |

## 前后对比

```
powershell -ExecutionPolicy Bypass -File perf-bench.ps1 -Out before.txt
powershell -ExecutionPolicy Bypass -File perf-preset.ps1 performance
powershell -ExecutionPolicy Bypass -File perf-bench.ps1 -Out after.txt
powershell -ExecutionPolicy Bypass -File perf-bench.ps1 -Compare before.txt,after.txt
powershell -ExecutionPolicy Bypass -File perf-preset.ps1 -Restore
```

请先在不做修改的情况下运行两次，看看数值本身的波动有多大。要测量前台程序的线程位置，
请在桌面上（不要通过 SSH）运行 `perf-bench.ps1 -Foreground`。

## 大核卡在低频

泰山派 4M：固件设置里打开“CPU Frequency Scaling”后，频率有可能不再跟随负载，直到下次重启。
`perf-bench.ps1` 会在 `clock.stuck_at_start` 和 `clock.stuck_at_end` 里指出；这时其他数值没有对比意义。
要查明原因，请重启后在管理员 PowerShell 中运行：

```
powershell -ExecutionPolicy Bypass -File perf-stick.ps1 -Out stick.txt
```

最后一行说明是哪一方限制了频率。

## 预设

| 预设 | 改变什么 |
|---|---|
| `performance` | 所有核心始终满频，不停放核心，新线程优先使用大核。发热最多，请保持风扇开启 |
| `balanced` | 使用电源计划原来的值，但核心一忙就直接升到满频 |
| `quiet` | 大核最高 75 %，小核最高 78 %；Windows 先降频，再要求提高风扇转速 |

名称与固件的“风扇模式”一致；风扇模式在固件设置里选择，或用 Rockchip Monitor 的
[性能模式](../rk-monitor/README.zh-CN.md#性能模式)，它同时设置这两项和 GPU。第一次修改之前，原值会保存到
`%ProgramData%\RK3576\perf-preset-backup.json`。不带参数运行 `perf-preset.ps1` 会显示当前设置。

频率设置需要在固件设置中打开“CPU 频率调节”（泰山派 4M）。其他板子的频率是固定的，
预设只影响核心停放和核心选择。

## 如何看 perf-bench 的结果

- `clock.*` 是实测频率，不是 Windows 报告的值。
- `ramp.*`：从空闲到满频 95 % 所需的时间。
- `place.*`：在大核上运行的时间占比。`burst` 模拟程序窗口的负载，`eco` 是 Windows 运行后台程序的方式。
- `l3.little_idle` 与 `l3.little_busy`：同一个大核，小核空闲时与忙碌时的对比。RK3588 的 L3 缓存使用小核的时钟。
- `stall.*`：中断、DPC 和固件从最高优先级线程那里占用的时间。
