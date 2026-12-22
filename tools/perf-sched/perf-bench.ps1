<#
.SYNOPSIS
Measures CPU clocks, scheduling, memory and disk of this board, as short text.

.DESCRIPTION
Changes no setting. It loads the board for about two minutes and writes a
256 MB file to the temp folder, which it removes. Close other programs first.

Clocks are measured, not read from Windows: a chain of dependent one-cycle
operations is timed. Compare two runs with -Compare.

.PARAMETER Out
Also write the text to this file.

.PARAMETER Compare
Two files written with -Out: prints the lines that differ, side by side.

.PARAMETER Repeat
Repeats of the ramp, L3 and placement tests (default 5). Medians are shown.

.PARAMETER AllCoreSeconds
Length of the all-core load (default 20).

.PARAMETER SkipDisk
Leave the disk alone.

.PARAMETER Foreground
Run only the placement test, with a window in front. Needs the desktop
session, not SSH.

.NOTES
SPDX-License-Identifier: GPL-2.0-only
#>
param([string]$Out, [string[]]$Compare, [int]$Repeat = 5, [int]$AllCoreSeconds = 20,
    [switch]$SkipDisk, [switch]$Foreground)
$ErrorActionPreference = 'Stop'

if ($Compare) {
    # powershell -File hands "a,b" over as one string
    $f = @($Compare | ForEach-Object { $_ -split ',' })
    if ($f.Count -ne 2) { throw '-Compare needs two files: -Compare before.txt,after.txt' }
    $t = foreach ($p in $f) {
        $h = @{}
        foreach ($l in Get-Content -LiteralPath $p) { if ($l -match '^(\S+)\s+(.*)$') { $h[$Matches[1]] = $Matches[2].Trim() -replace '\s+', ' ' } }
        , $h
    }
    foreach ($k in ($t[0].Keys + $t[1].Keys | Sort-Object -Unique)) {
        if ($t[0][$k] -ne $t[1][$k]) { $k; "    before  $($t[0][$k])"; "    after   $($t[1][$k])" }
    }
    return
}

. (Join-Path $PSScriptRoot 'perf-common.ps1')

function Median($v) { $s = @($v | Sort-Object); $s[[int][Math]::Floor(($s.Count - 1) / 2)] }
function Line($name, $value) { '{0,-24} {1}' -f $name, $value }
# the best of three short runs
function Bw($cores, $op) { N ((1..3 | ForEach-Object { [RkPerf]::Bandwidth($cores, $op, 400) } | Measure-Object -Maximum).Maximum) }
# The numbers of a run with a stuck clock say nothing about anything else
function Test-Stuck($c) {
    $max = [RkPerf]::Reported()[$c][0]
    $m = [RkPerf]::CoreMhz($c, 600)
    if ($m -lt .75 * $max) { 'YES: {0} of {1} MHz, restart before you compare (perf-stick.ps1 shows why)' -f (N $m '0'), $max } else { 'no' }
}
function N($v, $fmt = '0.0') { ([double]$v).ToString($fmt, $inv) }

$cpus = [RkPerf]::Cpus()
$hi = ($cpus | Measure-Object Efficiency -Maximum).Maximum
$lo = ($cpus | Measure-Object Efficiency -Minimum).Minimum
$big = @($cpus | Where-Object { $_.Efficiency -eq $hi } | ForEach-Object { $_.Index })
$little = @($cpus | Where-Object { $_.Efficiency -eq $lo } | ForEach-Object { $_.Index })
$mask = [uint64]0
foreach ($b in $big) { $mask = $mask -bor ([uint64]1 -shl $b) }
$B = $big[-1]                                              # a big core
$L = if ($little.Count -gt 1) { $little[1] } else { $little[0] }   # a little core, not core 0
$two = $hi -ne $lo

function Show-Placement($tag, $form) {
    foreach ($kind in 'steady', 'burst') {
        foreach ($q in 'default', 'high', 'eco') {
            $qn = @{ default = 0; high = 1; eco = 2 }[$q]
            $r = @(for ($i = 0; $i -lt [Math]::Min($Repeat, 3); $i++) { , [RkPerf]::Place($mask, 2, ($kind -eq 'burst'), $qn) })
            $s = 'big={0}% moves={1}' -f (N (Median ($r | ForEach-Object { $_[0] })) '0'), (N (Median ($r | ForEach-Object { $_[1] })) '0')
            if ($kind -eq 'burst') { $s += ' median={0}ms p95={1}ms' -f (N (Median ($r | ForEach-Object { $_[2] })) '0.00'), (N (Median ($r | ForEach-Object { $_[3] })) '0.00') }
            Line "$tag.$kind.$q" $s
            if ($form) { [Windows.Forms.Application]::DoEvents() }
        }
    }
}

& {
    Line 'bench.time' ('{0:yyyy-MM-dd HH:mm:ss} session {1}' -f (Get-Date), (Get-Process -Id $PID).SessionId)
    Line 'bench.big_cores' ($big -join ',')
    Line 'bench.little_cores' $(if ($two) { $little -join ',' } else { 'none, all cores are one class' })

    if ($Foreground) {
        Add-Type -AssemblyName System.Windows.Forms
        $w = New-Object Windows.Forms.Form
        $w.Text = 'perf-bench'; $w.TopMost = $true; $w.Width = 420; $w.Height = 120
        $w.Show(); $w.Activate()
        [RkPerf]::Front($w.Handle)
        for ($i = 0; $i -lt 10; $i++) { [Windows.Forms.Application]::DoEvents(); Start-Sleep -Milliseconds 100 }
        Line 'fg.window_in_front' ([RkPerf]::GetForegroundWindow() -eq $w.Handle)
        Show-Placement 'fg' $w
        $w.Close()
        return
    }

    Get-CpuSettingLines
    Line 'temp.start' (Get-Temps)
    Line 'clock.stuck_at_start' (Test-Stuck $B)

    Format-Cores 'clock.single_mhz' ($cpus | ForEach-Object { [RkPerf]::CoreMhz($_.Index, 600) })

    # From idle: how long until a core runs at its full clock
    $ramps = @(, @('big', $B))
    if ($two) { $ramps += , @('little', $L) }
    foreach ($c in $ramps) {
        $r = @(for ($i = 0; $i -lt $Repeat; $i++) { , [RkPerf]::Ramp($c[1], 1500, 700) })
        Line "ramp.$($c[0])" ('start={0}MHz full={1}MHz ms_to_full: median={2} worst={3}' -f
            (N (Median ($r | ForEach-Object { $_[0] })) '0'), (N (Median ($r | ForEach-Object { $_[1] })) '0'),
            (N (Median ($r | ForEach-Object { $_[2] }))), (N (($r | ForEach-Object { $_[2] } | Measure-Object -Maximum).Maximum)))
    }

    Show-Placement 'place' $null

    Line 'mem.big1_GBs' ('read={0} write={1} copy={2}' -f (Bw @($B) 0), (Bw @($B) 1), (Bw @($B) 2))
    if ($two) { Line 'mem.little1_GBs' ('read={0} write={1} copy={2}' -f (Bw @($L) 0), (Bw @($L) 1), (Bw @($L) 2)) }
    Line 'mem.all_big_GBs' ('read={0} write={1} copy={2}' -f (Bw $big 0), (Bw $big 1), (Bw $big 2))
    Line 'mem.big1_latency_ns' ('32K={0} 256K={1} 1536K={2} 64M={3}' -f (N ([RkPerf]::Latency($B, 32KB, 300))), (N ([RkPerf]::Latency($B, 256KB, 300))), (N ([RkPerf]::Latency($B, 1536KB, 300))), (N ([RkPerf]::Latency($B, 64MB, 500))))

    # The same big core with the little cores idle, then with one little core
    # busy (which raises the little cluster's clock).  On the RK3588 the L3
    # cache runs from that clock.
    if ($two) {
        $q = @(); $y = @()
        for ($i = 0; $i -lt $Repeat; $i++) {
            Start-Sleep -Milliseconds 700
            $q += , @([RkPerf]::Latency($B, 1536KB, 400), [RkPerf]::Latency($B, 64MB, 400), [RkPerf]::Bandwidth(@($B), 2, 400))
            [RkPerf]::LoadStart($L, $false)
            Start-Sleep -Milliseconds 700
            $y += , @([RkPerf]::Latency($B, 1536KB, 400), [RkPerf]::Latency($B, 64MB, 400), [RkPerf]::Bandwidth(@($B), 2, 400))
            [RkPerf]::LoadStop()
        }
        foreach ($s in @(@('little_idle', $q), @('little_busy', $y))) {
            Line "l3.$($s[0])" ('L3_ns={0} dram_ns={1} copy_GBs={2}' -f (N (Median ($s[1] | ForEach-Object { $_[0] }))), (N (Median ($s[1] | ForEach-Object { $_[1] }))), (N (Median ($s[1] | ForEach-Object { $_[2] }))))
        }
    }

    # What interrupts, DPCs and the firmware take from a top-priority thread,
    # while another core works in short bursts
    $s = @(foreach ($c in $cpus) {
        [RkPerf]::LoadStart($(if ($c.Index -eq $B) { $big[0] } else { $B }), $true)
        , [RkPerf]::Stall($c.Index, 1500)
        [RkPerf]::LoadStop()
    })
    Format-Cores 'stall.longest_us' ($s | ForEach-Object { $_[0] })
    Format-Cores 'stall.over_100us_per_s' ($s | ForEach-Object { $_[1] }) '0.0'
    Format-Cores 'stall.lost_pct' ($s | ForEach-Object { $_[2] }) '0.00'

    if (-not $SkipDisk) {
        $f = Join-Path $env:TEMP 'rk-perf-bench.tmp'
        try {
            $size = 256MB
            $r = [RkPerf]::Disk($f, $size, 1MB, $true, $false, 1, 0)
            Line 'disk.seq_write' "$(N $r[0]) MB/s"
            $r = [RkPerf]::Disk($f, $size, 1MB, $false, $false, 1, 3000)
            Line 'disk.seq_read' "$(N $r[0]) MB/s"
            $r = [RkPerf]::Disk($f, $size, 4096, $false, $true, 1, 3000)
            Line 'disk.rand4k_1' "$(N $r[1] '0') IOPS"
            $a = [RkPerf]::Snap()
            $r = [RkPerf]::Disk($f, $size, 4096, $false, $true, 8, 4000)
            $d = [RkPerf]::Diff($a, [RkPerf]::Snap())
            Line 'disk.rand4k_8' "$(N $r[1] '0') IOPS"
            Format-Share 'disk8' $d
        } finally { Remove-Item -LiteralPath $f -Force -ErrorAction SilentlyContinue }
    }

    Line 'clock.stuck_at_end' (Test-Stuck $B)

    # Last, because it heats the board
    Line 'temp.before_load' (Get-Temps)
    $m = [RkPerf]::AllCore($AllCoreSeconds)
    $end = Get-Temps
    Format-Cores 'clock.all_first_mhz' ($m | ForEach-Object { $_[0] })
    Format-Cores 'clock.all_last_mhz' ($m | ForEach-Object { $_[-1] })
    Line 'temp.after_load' $end
} | Tee-Object -Variable text
if ($Out) { $text | Set-Content -LiteralPath $Out -Encoding ASCII }
