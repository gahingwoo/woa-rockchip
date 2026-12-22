<#
.SYNOPSIS
Tries to make the CPU clocks of a TaishanPi 4M get stuck, and says when.

.DESCRIPTION
Gives one core of each cluster a load of its own that keeps jumping, so that
Windows asks for many different clock changes, often on two clusters at once.
About every 20 seconds it looks whether the firmware timer that answers the
requests still ticks and whether a big core reaches 75 % of its full clock.
Each look goes tick, clock, tick, so that a low clock can be told from a
timer that stopped in between. It ends when

  the timer is gone       the clocks stay where they are until a restart
  the clock stays low     for ten looks one second apart, timer running:
                          another cause than the timer

Changes no setting. Start it after a restart, with "CPU Frequency Scaling" on.

.PARAMETER Minutes
Longest run, default 15.

.PARAMETER Out
Also write the text to this file.

.NOTES
SPDX-License-Identifier: GPL-2.0-only
#>
param([double]$Minutes = 15, [string]$Out)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'perf-common.ps1')

$cpus = [RkPerf]::Cpus()
$hi = ($cpus | Measure-Object Efficiency -Maximum).Maximum
$big = @($cpus | Where-Object { $_.Efficiency -eq $hi } | ForEach-Object { $_.Index })
# the RK3588's big cores are two clusters: the first and the last one
[int[]]$on = @(1, $big[0], $big[-1] | Sort-Object -Unique)

& {
    'provoke.time             {0:yyyy-MM-dd HH:mm:ss}, up {1} min, load on cores {2}' -f (Get-Date),
        (Num ((Get-Date) - (Get-CimInstance Win32_OperatingSystem).LastBootUpTime).TotalMinutes), ($on -join ',')
    'poll.start               {0}' -f (Get-Ticks)
    if (-not $sawTicks) { 'verdict                  no firmware timer to watch: the clocks are stuck already (restart), or this firmware has none'; return }
    $max = [RkPerf]::Reported()[$big[-1]][0]
    $w = [Diagnostics.Stopwatch]::StartNew()
    $gone = 0; $low = 0; $lows = 0; $looks = 0
    while ($gone -lt 2 -and $low -lt 10 -and $w.Elapsed.TotalMinutes -lt $Minutes) {
        # after a bad look again at once, so that one does not count
        if ($gone -or $low) { Start-Sleep 1 } else { [RkPerf]::Vary($on, 20000) }
        $now = $w.Elapsed.TotalMinutes
        $line = Get-Ticks
        $mhz = [RkPerf]::CoreMhz($big[-1], 600)
        $null = Get-Ticks
        $looks++
        if ($poll -eq 'not seen') { if (-not $gone) { $at = $now }; $gone++ } else { $gone = 0 }
        if ($mhz -lt .75 * $max -and $poll -ne 'not seen') { if (-not $low) { $lows++; $lowAt = $now }; $low++ } else { $low = 0 }
        '{0,6} min  big core {1,4} MHz  tick after: {2,-8}  before: {3} {4}' -f $now.ToString('0.0', $inv), (Num $mhz), $poll, $line, $(if ($low) { 'LOW CLOCK, TIMER RUNS' })
    }
    'provoke.looks            {0}, low clock with the timer running {1} times' -f $looks, $lows
    'verdict                  {0}' -f $(
        if ($gone -ge 2) { 'FAIL: timer gone after {0} min' -f $at.ToString('0.0', $inv) }
        elseif ($low -ge 10) { 'FAIL: clock low from {0} min on although the timer runs, so not the timer' -f $lowAt.ToString('0.0', $inv) }
        else { 'PASS: {0} min, timer running{1}' -f $w.Elapsed.TotalMinutes.ToString('0.0', $inv), $(if ($lows) { ", but the clock was low for a moment $lows times" }) })
} | Tee-Object -Variable text
if ($Out) { $text | Set-Content -LiteralPath $Out -Encoding ASCII }
