<#
.SYNOPSIS
Tries to make the CPU clocks of a TaishanPi 4M get stuck, and says when.

.DESCRIPTION
Gives one core of each cluster a load of its own that keeps jumping, so that
Windows asks for many different clock changes, often on two clusters at once.
About every 20 seconds it looks whether the firmware timer that answers the
requests still ticks. It stops when the timer is gone: the clocks then stay
where they are until the next restart.

Changes no setting. Start it after a restart. To compare two firmware
versions, note the minutes of several runs on the old one, then run the new
one for at least five times their average.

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
    $w = [Diagnostics.Stopwatch]::StartNew()
    $gone = 0
    while ($gone -lt 2 -and $w.Elapsed.TotalMinutes -lt $Minutes) {
        [RkPerf]::Vary($on, $(if ($gone) { 500 } else { 20000 }))
        $line = Get-Ticks
        # twice in a row, so that one bad look does not count
        if ($poll -eq 'not seen') { if (-not $gone) { $at = $w.Elapsed.TotalMinutes }; $gone++ } else { $gone = 0 }
        '{0,6} min  big core {1,4} MHz  {2}' -f $w.Elapsed.TotalMinutes.ToString('0.0', $inv), (Num ([RkPerf]::CoreMhz($big[-1], 300))), $line
    }
    'verdict                  {0}' -f $(if ($gone -ge 2) { 'timer gone after {0} min' -f $at.ToString('0.0', $inv) } else { 'timer still running after {0} min' -f $w.Elapsed.TotalMinutes.ToString('0.0', $inv) })
} | Tee-Object -Variable text
if ($Out) { $text | Set-Content -LiteralPath $Out -Encoding ASCII }
