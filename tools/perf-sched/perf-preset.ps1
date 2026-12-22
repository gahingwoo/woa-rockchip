<#
.SYNOPSIS
CPU presets for the active Windows power plan: performance, balanced, quiet.

.DESCRIPTION
Without parameters it shows the current values and changes nothing.

The first change saves the plan's old values to
%ProgramData%\RK3576\perf-preset-backup.json. Every preset starts from those
old values, so switching between presets does not add up, and -Restore puts
all of them back. Only values for mains power (AC) are changed, only in the
plan that is active. No restart is needed. Needs an administrator console.

  performance  all cores at full clock, none parked, new threads go to the
               big cores first. Warmest: use it with the fan on.
  balanced     the plan's own values, but the clock goes straight to full
               when a core gets busy instead of step by step.
  quiet        big cores at most 75 %, little cores at most 78 % of their
               full clock, and Windows lowers clocks before it asks for
               more fan.

The clock settings need CPU frequency scaling from the firmware ("CPU
Frequency Scaling" in setup on the TaishanPi 4M). Boards without it (RK3576,
RK3566) run at a fixed clock; there only core parking and the choice of core
change.

.PARAMETER Preset
performance, balanced or quiet.

.PARAMETER Set
One or more NAME=VALUE pairs on top of the current values, for experiments,
for example -Set PROCTHROTTLEMIN=100. The names are the ones this script
shows without parameters.

.PARAMETER Restore
Puts the saved values back and deletes the backup.

.NOTES
SPDX-License-Identifier: GPL-2.0-only
#>
[CmdletBinding(DefaultParameterSetName = 'Show')]
param(
    [Parameter(ParameterSetName = 'Preset', Mandatory = $true, Position = 0)]
    [ValidateSet('performance', 'balanced', 'quiet')][string]$Preset,
    [Parameter(ParameterSetName = 'Set', Mandatory = $true)][string[]]$Set,
    [Parameter(ParameterSetName = 'Restore', Mandatory = $true)][switch]$Restore)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'perf-common.ps1')

$presets = @{
    performance = @{
        PROCTHROTTLEMIN = 100; PROCTHROTTLEMIN1 = 100; PROCTHROTTLEMAX = 100; PROCTHROTTLEMAX1 = 100
        CPMINCORES = 100; CPMINCORES1 = 100
        HETEROCLASS1INITIALPERF = 100               # a woken big core starts at full clock
        HETEROCLASS0FLOORPERF = 100                 # little cores (and the RK3588's L3) stay up with it
        SCHEDPOLICY = 2; SHORTSCHEDPOLICY = 2       # prefer performant processors
        SYSCOOLPOL = 1                              # active: fan first
    }
    balanced = @{
        PERFINCPOL = 2; PERFINCPOL1 = 2             # rocket: straight to full clock
        PERFINCTHRESHOLD = 30; PERFINCTHRESHOLD1 = 30
        PERFDECTHRESHOLD = 10; PERFDECTHRESHOLD1 = 10
        PERFINCTIME = 1; PERFINCTIME1 = 1
        HETEROCLASS1INITIALPERF = 100
    }
    quiet = @{
        PROCTHROTTLEMIN = 5; PROCTHROTTLEMIN1 = 5
        PROCTHROTTLEMAX = 78; PROCTHROTTLEMAX1 = 75 # RK3588: 1416 and 1800 MHz
        SYSCOOLPOL = 0                              # passive: clocks first
    }
}

$file = Join-Path $env:ProgramData 'RK3576\perf-preset-backup.json'
$backup = if (Test-Path -LiteralPath $file) { Get-Content -LiteralPath $file -Raw | ConvertFrom-Json }

if ($PSCmdlet.ParameterSetName -eq 'Show') {
    'backup                   {0}' -f $(if ($backup) { "$file, saved $($backup.time), preset $($backup.preset)" } else { 'none, the plan is as Windows had it' })
    Get-CpuSettingLines
    return
}

$me = New-Object Security.Principal.WindowsPrincipal ([Security.Principal.WindowsIdentity]::GetCurrent())
if (-not $me.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) { throw 'Run this in an administrator console.' }

function Write-Settings([Guid]$scheme, $values, $aliases) {
    $bad = @()
    foreach ($n in $values.Keys) {
        $e = [RkPerf]::WriteCpuSetting($scheme, [Guid]$aliases[$n], [uint32]$values[$n])
        if ($e -ne 0 -or [RkPerf]::ReadCpuSetting($scheme, [Guid]$aliases[$n]) -ne $values[$n]) { $bad += "$n (error $e)" }
    }
    # makes Windows read the changed plan
    if ([RkPerf]::ActiveScheme() -eq $scheme) {
        $e = [RkPerf]::Activate($scheme)
        if ($e -ne 0) { $bad += "activating the plan (error $e)" }
    }
    $bad
}

if ($Restore) {
    if (-not $backup) { 'Nothing to restore: no preset was applied.'; return }
    $v = @{}; $g = @{}
    foreach ($p in $backup.values.PSObject.Properties) { $v[$p.Name] = [long]$p.Value.value; $g[$p.Name] = [Guid]$p.Value.guid }
    $bad = @(Write-Settings ([Guid]$backup.scheme) $v $g)
    if ($bad) { throw "Not restored: $($bad -join ', '). The backup $file is kept." }
    Remove-Item -LiteralPath $file
    "Restored $($v.Count) settings of plan $($backup.scheme)."
    return
}

# rk-monitor's performance mode keeps its own old values of the same settings
if ((Get-ItemProperty 'HKLM:\SOFTWARE\RK3576\PerfMode\Cpu' -Name Saved -ErrorAction SilentlyContinue).Saved -eq 1) {
    throw 'Rockchip Monitor has a performance mode on. Choose "As installed" there first.'
}

$scheme = [RkPerf]::ActiveScheme()
if ($backup -and [Guid]$backup.scheme -ne $scheme) {
    throw "Plan $($backup.scheme) still has a preset. Run -Restore first, then apply it to the plan that is active now."
}
$aliases = $CpuSettings

$want = @{}
if ($Preset) { $want = $presets[$Preset] } else {
    foreach ($s in ($Set | ForEach-Object { $_ -split ',' })) {
        if ($s -notmatch '^(\w+)=(\d+)$') { throw "Not NAME=VALUE: $s" }
        if (-not $CpuSettings.Contains($Matches[1])) { throw "Unknown setting $($Matches[1]). Known: $($CpuSettings.Keys -join ' ')" }
        $want[$Matches[1].ToUpper()] = [int]$Matches[2]
    }
}

# Save the old values of everything this script can touch, before any change
if (-not $backup) {
    $vals = [ordered]@{}
    foreach ($n in $CpuSettings.Keys) {
        $x = [RkPerf]::ReadCpuSetting($scheme, $aliases[$n])
        if ($x -ge 0) { $vals[$n] = @{ guid = $aliases[$n]; value = $x } }
    }
    $backup = [pscustomobject]@{ scheme = "$scheme"; time = (Get-Date -Format s); preset = ''; values = [pscustomobject]$vals }
    [void](New-Item -ItemType Directory -Force (Split-Path $file))
}
$backup.preset = if ($Preset) { $Preset } else { 'custom' }
$backup | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath "$file.new" -Encoding ASCII
Move-Item -LiteralPath "$file.new" -Destination $file -Force

$new = @{}
foreach ($p in $backup.values.PSObject.Properties) {
    if ($want.ContainsKey($p.Name)) { $new[$p.Name] = [long]$want[$p.Name] }
    elseif ($Preset) { $new[$p.Name] = [long]$p.Value.value }
}
$skipped = @($want.Keys | Where-Object { -not $new.ContainsKey($_) })
if ($skipped) { "This Windows has no $($skipped -join ', '): left out." }
$bad = @(Write-Settings $scheme $new $aliases)
if ($bad) { throw "Not set: $($bad -join ', '). Run -Restore to go back." }
"Applied $($backup.preset). Old values: $file (perf-preset.ps1 -Restore puts them back)."
Get-CpuSettingLines
$o = [RkPerf]::Overlay()
if ($o -ne 'none' -and $o -ne "$([Guid]::Empty)") {
    'Note: a power mode other than Balanced is chosen in Settings; its own values can override these.'
}
