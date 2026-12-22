# CPU scheduling: measure and set

English | [简体中文](README.zh-CN.md)

Five scripts for RK3588, RK3576 and RK356x boards under Windows on Arm.
Copy the whole folder to the board and use an administrator PowerShell.

| script | what it does |
|---|---|
| `perf-info.ps1` | shows the cores, the power plan's CPU values, and the load, DPC and interrupt share per core. Changes nothing |
| `perf-bench.ps1` | measures clocks, the time from idle to full clock, where threads run, memory, disk and temperature. Takes about two minutes and changes no setting |
| `perf-stick.ps1` | checks in 90 seconds whether the big cores' clock gets stuck, and whether Windows or the firmware holds it. Changes nothing |
| `perf-provoke.ps1` | tries to make that happen with a changing load, and says after how many minutes it did |
| `perf-preset.ps1` | sets the active power plan to `performance`, `balanced` or `quiet`, or puts the old values back |

## Before and after

```
powershell -ExecutionPolicy Bypass -File perf-bench.ps1 -Out before.txt
powershell -ExecutionPolicy Bypass -File perf-preset.ps1 performance
powershell -ExecutionPolicy Bypass -File perf-bench.ps1 -Out after.txt
powershell -ExecutionPolicy Bypass -File perf-bench.ps1 -Compare before.txt,after.txt
powershell -ExecutionPolicy Bypass -File perf-preset.ps1 -Restore
```

Run it twice without a change first, to see how much the numbers move by
themselves. For the placement of a program in front, run
`perf-bench.ps1 -Foreground` on the desktop, not over SSH.

## Big cores stuck at a low clock

TaishanPi 4M: with "CPU Frequency Scaling" on, the clocks can stop following
the load until the next restart. `perf-bench.ps1` says so in
`clock.stuck_at_start` and `clock.stuck_at_end`; its other numbers are then
not worth comparing. To see why, restart and run in an administrator
PowerShell:

```
powershell -ExecutionPolicy Bypass -File perf-stick.ps1 -Out stick.txt
```

The last line names the side that holds the clock.

## Presets

| preset | what changes |
|---|---|
| `performance` | full clock on all cores all the time, no core parked, new threads go to the big cores first. Warmest: keep the fan on |
| `balanced` | the plan's own values, but a busy core goes straight to full clock |
| `quiet` | big cores up to 75 %, little cores up to 78 %; Windows lowers clocks before it asks for more fan |

They match the firmware's Fan Mode names; set that one in setup, or use the
[performance mode](../rk-monitor/README.md#performance-mode) of Rockchip
Monitor, which sets both and the GPU. The old
values are saved to `%ProgramData%\RK3576\perf-preset-backup.json` before the
first change. Without parameters `perf-preset.ps1` shows what is set now.

Clock settings need "CPU Frequency Scaling" in the firmware setup
(TaishanPi 4M). Other boards run at a fixed clock, so there only parking and
the choice of core change.

## Reading perf-bench

- `clock.*` is measured, not what Windows reports.
- `ramp.*`: time from idle to 95 % of full clock.
- `place.*`: share of the run time on big cores. `burst` is work like that of
  a program's window, `eco` is how Windows runs background programs.
- `l3.little_idle` against `l3.little_busy`: the same big core with the
  little cores asleep and awake. On the RK3588 the L3 cache runs at the
  little cores' clock.
- `stall.*`: time that interrupts, DPCs and firmware take from a thread of
  the highest priority.
