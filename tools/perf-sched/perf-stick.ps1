<#
.SYNOPSIS
Finds out whether the clock of the big cores gets stuck, how soon, and why.

.DESCRIPTION
Each round lets a little core and then a big core sleep, loads it, and shows
side by side:

  asked      the performance Windows last asked for, percent (event trace)
  delivered  the clock the firmware's counters gave Windows, MHz (same trace)
  start/end  the clock measured at the start and the end of the load

A round is stuck when the load ends below 75 % of full clock. "delivered"
tells a voltage or clock step that failed (the firmware knows the clock is
low) from a firmware that no longer answers.

It also looks for the ticks of the firmware timer that answers the requests
on the RK3588: 500 us apart while requests come, 2 ms otherwise. "not seen"
only means something if the same run, or a run after a restart, saw them.

Changes no setting. Needs an administrator console, for the event trace.
Restart first: a clock that is stuck already stays stuck until then.

.PARAMETER Rounds
Default 60, about 90 seconds.

.PARAMETER Out
Also write the text to this file.

.NOTES
SPDX-License-Identifier: GPL-2.0-only
#>
param([int]$Rounds = 60, [string]$Out)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'perf-common.ps1')

$cpus = [RkPerf]::Cpus()
$hi = ($cpus | Measure-Object Efficiency -Maximum).Maximum
$lo = ($cpus | Measure-Object Efficiency -Minimum).Minimum
$B = @($cpus | Where-Object { $_.Efficiency -eq $hi })[-1].Index
$L = @($cpus | Where-Object { $_.Efficiency -eq $lo })[1].Index
$max = [RkPerf]::Reported()[$B][0]

function N($v) { ([double]$v).ToString('0', $inv) }
$script:sawTicks = $false
function Get-Ticks {
    $t = [RkPerf]::Ticks(400)
    # 2 ms: a train left over once every core's own is taken away, or on one core only.
    # Not while Windows ticks every 1 ms, which looks the same.
    $script:poll = if ($t[0] -gt 300) { 'fast' } elseif ($t[1] -lt $t[2] / 2 -and ($t[5] -ge .6 -or $t[4] -eq 1)) { 'slow' } else { 'not seen' }
    if ($poll -ne 'not seen') { $script:sawTicks = $true }
    '{0} (pairs/s 500us={1} 1ms={2} 2ms={3}; 2 ms: {4} cores tick, left over {5} %; gaps {6}/s)' -f
        $poll, (N $t[0]), (N $t[1]), (N $t[2]), (N $t[4]), (N (100 * $t[5])), (N $t[3])
}

$etl = Join-Path $env:TEMP 'rk-perf-stick.etl'
$trace = 'rk-perf-stick'
& {
    $os = Get-CimInstance Win32_OperatingSystem
    'stick.time               {0:yyyy-MM-dd HH:mm:ss}, up {1} min' -f (Get-Date), (N ((Get-Date) - $os.LastBootUpTime).TotalMinutes)
    'stick.cores              big {0} (full clock {1} MHz), little {2}' -f $B, $max, $L
    'poll.start               {0}' -f (Get-Ticks)

    # Perf and PerfDiag of Microsoft-Windows-Kernel-Processor-Power
    $null = cmd /c "logman stop $trace -ets 2>&1"
    Remove-Item -LiteralPath $etl -Force -ErrorAction SilentlyContinue
    $m = logman start $trace -p '{0f67e49f-fe51-4e9f-b490-6f2948cc6027}' 0x81 4 -o $etl -nb 16 64 -bs 256 -ets
    if ($LASTEXITCODE -ne 0) { throw "No event trace (administrator console?): $m" }

    $r = @()
    try {
        for ($i = 1; $i -le $Rounds; $i++) {
            $x = [RkPerf]::Ramp($L, 700, 30)
            $lt = Get-Date
            $y = [RkPerf]::Ramp($B, 100, 500)
            $r += [pscustomobject]@{ Round = $i; Start = $y[0]; End = $y[1]; Ms = $y[2]; Little = $x[0]; LTime = $lt; Time = Get-Date
                Stuck = $y[1] -lt .75 * $max; Asked = 'none'; Delivered = 'none'; LAsked = 'none'; LDelivered = 'none' }
            if ($r[-1].Stuck -and -not $first) { $first = $r[-1]; $firstTicks = Get-Ticks }
        }
    } finally { $null = cmd /c "logman stop $trace -ets 2>&1" }
    $endTicks = Get-Ticks

    # Event 10: a core's request, 111: what the counters say it got
    $ids = @{}; $ev = New-Object 'System.Collections.Generic.List[object]'
    foreach ($e in Get-WinEvent -Path $etl -Oldest -ErrorAction SilentlyContinue) {
        $ids["$($e.Id)"] = 1 + $ids["$($e.Id)"]
        if ($e.Id -ne 10 -and $e.Id -ne 111) { continue }
        $d = @{}
        foreach ($p in ([xml]$e.ToXml()).Event.EventData.Data) { $d[$p.Name] = $p.'#text' }
        if ("$($d.Number)" -ne "$B" -and "$($d.Number)" -ne "$L") { continue }
        $v = if ($e.Id -eq 10) { $d.Performance } elseif ($d.DeliveredFrequency) { $d.DeliveredFrequency } else { "$($d.DeliveredPerformance)%" }
        $ev.Add([pscustomobject]@{ Key = "$($d.Number)/$($e.Id)"; Time = $e.TimeCreated; Value = $v })
    }
    Remove-Item -LiteralPath $etl -Force -ErrorAction SilentlyContinue

    '       |------------------- big core -------------------|--- little core ----'
    'round  asked  delivered  start    end  ms_to_full   asked  delivered  start'
    $k = 0; $now = @{}
    foreach ($x in $r) {
        foreach ($stop in $x.LTime, $x.Time) {
            while ($k -lt $ev.Count -and $ev[$k].Time -le $stop) { $now[$ev[$k].Key] = $ev[$k].Value; $k++ }
            if ($stop -eq $x.LTime) {
                if ($now["$L/10"]) { $x.LAsked = $now["$L/10"] }
                if ($now["$L/111"]) { $x.LDelivered = $now["$L/111"] }
            }
        }
        if ($now["$B/10"]) { $x.Asked = $now["$B/10"] }
        if ($now["$B/111"]) { $x.Delivered = $now["$B/111"] }
        '{0,5} {1,6} {2,10} {3,6} {4,6} {5,11} {6,7} {7,10} {8,6} {9}' -f $x.Round, $x.Asked, $x.Delivered, (N $x.Start), (N $x.End), (N $x.Ms), $x.LAsked, $x.LDelivered, (N $x.Little), $(if ($x.Stuck) { 'STUCK' })
    }

    $s = @($r | Where-Object { $_.Stuck })
    'stick.rounds             {0} of {1} stuck' -f $s.Count, $r.Count
    'stick.changes            {0} times from free to stuck, {1} times back' -f @(1..($r.Count - 1) | Where-Object { $r[$_].Stuck -and -not $r[$_ - 1].Stuck }).Count, @(1..($r.Count - 1) | Where-Object { -not $r[$_].Stuck -and $r[$_ - 1].Stuck }).Count
    if ($first) {
        'stick.first              round {0}' -f $first.Round
        'poll.first_stuck         {0}' -f $firstTicks
    }
    'poll.end                 {0}' -f $endTicks
    'trace.events             {0}' -f (($ids.Keys | Sort-Object { [int]$_ } | ForEach-Object { "id$_=$($ids[$_])" }) -join ' ')
    'trace.requests           {0} for the big core, {1} for the little core, values {2}' -f @($ev | Where-Object { $_.Key -eq "$B/10" }).Count, @($ev | Where-Object { $_.Key -eq "$L/10" }).Count, ((@($ev | Where-Object { $_.Key -like '*/10' } | Group-Object Key, Value | ForEach-Object { "$($_.Name -replace '/10, ', ':')x$($_.Count)" })) -join ' ')

    foreach ($e in Get-WinEvent -FilterHashtable @{ LogName = 'System'; Level = 1, 2, 3; ProviderName = 'Microsoft-Windows-Kernel-Processor-Power'; StartTime = $os.LastBootUpTime } -ErrorAction SilentlyContinue | Group-Object Id) {
        'log.event{0}  {1} times: {2}' -f $e.Name, $e.Count, (($e.Group[0].Message -split "`n")[0]).Trim()
    }

    $z = if ($s) { $s[-1] }
    'verdict                  {0}' -f $(
        if (-not $s) { 'not stuck in this run' }
        elseif ("$($z.Asked)" -notmatch '^\d+$') { 'stuck; no request of this core in the trace, so who holds it back is open' }
        elseif ([int]$z.Asked -lt 75) { "Windows asks for only $($z.Asked) %: look at the power plan, not the firmware" }
        elseif ($poll -ne 'not seen') { "Windows asks for $($z.Asked) % and the firmware's timer runs, but the clock does not follow: a voltage or clock step fails, or Windows no longer sends requests" }
        elseif ($sawTicks) { "Windows asks for $($z.Asked) %, and the firmware's timer, seen earlier in this run, is gone: it has stopped" }
        else { "Windows asks for $($z.Asked) % and the clock does not follow. The firmware's timer was never seen in this run, so whether it stopped is open: restart and run this again" })
} | Tee-Object -Variable text
if ($Out) { $text | Set-Content -LiteralPath $Out -Encoding ASCII }
