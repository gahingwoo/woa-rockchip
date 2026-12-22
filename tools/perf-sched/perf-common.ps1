# Dot-sourced by the perf-*.ps1 scripts.  SPDX-License-Identifier: GPL-2.0-only
if ($env:PROCESSOR_ARCHITECTURE -ne 'ARM64') {
    throw "Run this in the native ARM64 Windows PowerShell (this one is $env:PROCESSOR_ARCHITECTURE)."
}
if (-not ('RkPerf' -as [type])) {
    $src = [IO.File]::ReadAllText((Join-Path $PSScriptRoot 'perf-native.cs'))
    if ($PSVersionTable.PSVersion.Major -ge 6) {
        Add-Type -TypeDefinition $src -CompilerOptions '/unsafe', '/optimize+'
    } else {
        $cp = New-Object System.CodeDom.Compiler.CompilerParameters
        $cp.CompilerOptions = '/unsafe /optimize+'
        $cp.GenerateInMemory = $true
        [void]$cp.ReferencedAssemblies.Add('System.dll')
        Add-Type -TypeDefinition $src -CompilerParameters $cp
    }
}
$inv = [Globalization.CultureInfo]::InvariantCulture

# The CPU settings of a power plan that matter here, by powercfg's alias.
# The names ending in 1 are for the big cores (efficiency class 1), the ones
# without for the little cores, or for all cores where all are the same.
$CpuSettings = @(
    'PROCTHROTTLEMIN', 'PROCTHROTTLEMIN1', 'PROCTHROTTLEMAX', 'PROCTHROTTLEMAX1',
    'PERFINCTHRESHOLD', 'PERFINCTHRESHOLD1', 'PERFDECTHRESHOLD', 'PERFDECTHRESHOLD1',
    'PERFINCPOL', 'PERFINCPOL1', 'PERFDECPOL', 'PERFDECPOL1',
    'PERFINCTIME', 'PERFINCTIME1', 'PERFDECTIME', 'PERFDECTIME1', 'PERFCHECK',
    'CPMINCORES', 'CPMINCORES1', 'CPMAXCORES', 'CPMAXCORES1',
    'HETEROPOLICY', 'SCHEDPOLICY', 'SHORTSCHEDPOLICY',
    'HETEROCLASS0FLOORPERF', 'HETEROCLASS1INITIALPERF',
    'LATENCYHINTPERF', 'LATENCYHINTPERF1', 'SYSCOOLPOL', 'IDLEDISABLE')

# alias -> GUID, from this Windows
function Get-CpuAliases {
    $m = @{}
    foreach ($l in (& powercfg.exe /aliases)) {
        if ($l -match '^\s*([0-9a-fA-F]{8}(?:-[0-9a-fA-F]{4}){3}-[0-9a-fA-F]{12})\s+(\S+)') { $m[$Matches[2]] = [Guid]$Matches[1] }
    }
    $m
}

function Get-CpuSettingLines {
    $a = Get-CpuAliases
    $s = [RkPerf]::ActiveScheme()
    'plan.scheme              {0}' -f $s
    'plan.power_mode          {0}' -f [RkPerf]::Overlay()
    foreach ($n in $CpuSettings) {
        $v = if ($a.ContainsKey($n)) { [RkPerf]::ReadCpuSetting($s, $a[$n]) } else { -1 }
        'plan.{0,-24} {1}' -f $n, $(if ($v -lt 0) { 'n/a' } else { $v })
    }
}

# zone=temperature in C, all zones on one line.  Works without administrator
# rights through the performance counter class.
function Get-Temps {
    $z = @(Get-CimInstance Win32_PerfFormattedData_Counters_ThermalZoneInformation -ErrorAction SilentlyContinue |
        Where-Object { $_.Name -ne '_Total' } | Sort-Object Name)
    if (-not $z) { return 'n/a' }
    ($z | ForEach-Object {
        $k = if ($_.HighPrecisionTemperature) { $_.HighPrecisionTemperature / 10 } else { $_.Temperature }
        '{0}={1}' -f ($_.Name -replace '^.*\.', ''), ($k - 273.15).ToString('0.0', $inv)
    }) -join ' '
}

# One line: a name, then one number per core
function Format-Cores($name, $values, $fmt = '0') {
    '{0,-24} {1}' -f $name, (($values | ForEach-Object { ([double]$_).ToString($fmt, $inv).PadLeft(7) }) -join '')
}

function Format-Share($prefix, $d) {
    Format-Cores "$prefix.busy_pct" ($d | ForEach-Object { $_[0] }) '0.0'
    Format-Cores "$prefix.dpc_pct" ($d | ForEach-Object { $_[1] }) '0.00'
    Format-Cores "$prefix.interrupt_pct" ($d | ForEach-Object { $_[2] }) '0.00'
    Format-Cores "$prefix.interrupts_s" ($d | ForEach-Object { $_[3] })
    Format-Cores "$prefix.dpcs_s" ($d | ForEach-Object { $_[4] })
}
