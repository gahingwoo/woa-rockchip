<#
.SYNOPSIS
Finds out whether the clock of the big cores gets stuck, how soon, and why.

.DESCRIPTION
Each round lets a big core sleep, then loads it, and shows side by side:

  asked      the performance Windows asked for (its event trace, percent)
  reported   the clock Windows shows
  start/end  the clock measured at the start and the end of the load
  little     the clock measured on a little core just after its sleep

A round is stuck when the load ends below 75 % of full clock. After the first
stuck round, and at the end, it looks for the ticks of the firmware timer that
answers Windows' requests on the RK3588 (500 us or 2 ms apart).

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
function Get-Ticks {
    $script:t = [RkPerf]::Ticks(400)
    # Windows can tick every 2 ms too, but then on every core, not once for all
    $script:poll = if ($t[0] -gt 300) { 'ticking' } elseif ($t[1] -ge $t[2] / 2 -or $t[2] -lt 200) { 'NOT SEEN' }
        elseif ($t[2] -lt 700) { 'slow, no requests arrive' } else { 'NOT SEEN, 2 ms is the tick of every core' }
    '{0} (pairs per second: 500us={1} 1ms={2} 2ms={3}, gaps {4}/s)' -f $poll, (N $t[0]), (N $t[1]), (N $t[2]), (N $t[3])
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
            $y = [RkPerf]::Ramp($B, 100, 500)
            $r += [pscustomobject]@{ Round = $i; Asked = $null; Reported = $y[3]; Start = $y[0]; End = $y[1]; Ms = $y[2]; Little = $x[0]; Time = Get-Date; Stuck = $y[1] -lt .75 * $max }
            if ($r[-1].Stuck -and -not $first) { $first = $r[-1]; $firstTicks = Get-Ticks }
        }
    } finally { $null = cmd /c "logman stop $trace -ets 2>&1" }
    $endTicks = Get-Ticks

    # Event 9 is one domain, 10 one core: Performance in percent
    $ids = @{}
    $ask = New-Object 'System.Collections.Generic.List[object]'
    foreach ($e in Get-WinEvent -Path $etl -Oldest -ErrorAction SilentlyContinue) {
        $ids["$($e.Id)"] = 1 + $ids["$($e.Id)"]
        if ($e.Id -ne 9 -and $e.Id -ne 10) { continue }
        $d = @{}
        foreach ($p in ([xml]$e.ToXml()).Event.EventData.Data) { $d[$p.Name] = @($d[$p.Name] | Where-Object { $_ }) + $p.'#text' }
        $mine = if ($e.Id -eq 10) { "$($d.Number)" -eq "$B" } else {
            # one mask per processor group, decimal or 0x
            $g = "$(@($d.Group)[0])"
            $g -match '^(0x[0-9a-fA-F]+|\d+)$' -and (([uint64]$g -shr $B) -band 1)
        }
        if ($mine) { $ask.Add([pscustomobject]@{ Time = $e.TimeCreated; Perf = "$(@($d.Performance)[0])"; Id = $e.Id }) }
        if (-not $sample -and $mine) { $sample = ($d.Keys | Sort-Object | ForEach-Object { "$_=$($d[$_] -join '/')" }) -join ' ' }
    }
    Remove-Item -LiteralPath $etl -Force -ErrorAction SilentlyContinue

    'round  asked  reported  start    end  ms_to_full  little'
    $k = 0; $now = 'none'
    foreach ($x in $r) {
        while ($k -lt $ask.Count -and $ask[$k].Time -le $x.Time) { $now = $ask[$k].Perf; $k++ }
        $x.Asked = $now
        '{0,5} {1,6} {2,9} {3,6} {4,6} {5,11} {6,7} {7}' -f $x.Round, $x.Asked, (N $x.Reported), (N $x.Start), (N $x.End), (N $x.Ms), (N $x.Little), $(if ($x.Stuck) { 'STUCK' })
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
    'trace.big_core           {0} requests, first: {1}' -f $ask.Count, $sample

    foreach ($e in Get-WinEvent -FilterHashtable @{ LogName = 'System'; Level = 1, 2, 3; ProviderName = 'Microsoft-Windows-Kernel-Processor-Power'; StartTime = $os.LastBootUpTime } -ErrorAction SilentlyContinue | Group-Object Id) {
        'log.event{0}  {1} times: {2}' -f $e.Name, $e.Count, (($e.Group[0].Message -split "`n")[0]).Trim()
    }

    $q = if ($s) { "$($s[-1].Asked)" } else { '' }
    'verdict                  {0}' -f $(
        if (-not $s) { 'not stuck in this run' }
        elseif ($q -notmatch '^\d+$') { 'stuck; no request of this core in the trace, so who holds it back is open' }
        elseif ([int]$q -lt 75) { "Windows asks for only $q %: look at the power plan, not the firmware" }
        elseif ($poll -like 'NOT*') { "Windows asks for $q %, and the firmware no longer looks for requests: its poll timer has stopped" }
        elseif ($poll -like 'slow*') { "Windows wants $q % but its requests do not reach the firmware, whose timer runs: Windows gave up on the channel" }
        else { "Windows asks for $q %, the firmware's timer runs, but the clock does not follow: a lost request or a failed voltage step" })
} | Tee-Object -Variable text
if ($Out) { $text | Set-Content -LiteralPath $Out -Encoding ASCII }
