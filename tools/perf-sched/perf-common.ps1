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

# The CPU settings of a power plan that matter here: name and GUID as in
# "powercfg /qh SCHEME_CURRENT SUB_PROCESSOR" (powercfg /aliases leaves the
# hidden ones out).  The names ending in 1, and HETEROCLASS1..., are for the
# big cores (efficiency class 1), the ones without for the little cores, or
# for all cores where all are the same.
$CpuSettings = [ordered]@{
    PROCTHROTTLEMIN          = '893dee8e-2bef-41e0-89c6-b55d0929964c'
    PROCTHROTTLEMIN1         = '893dee8e-2bef-41e0-89c6-b55d0929964d'
    PROCTHROTTLEMAX          = 'bc5038f7-23e0-4960-96da-33abaf5935ec'
    PROCTHROTTLEMAX1         = 'bc5038f7-23e0-4960-96da-33abaf5935ed'
    PERFINCTHRESHOLD         = '06cadf0e-64ed-448a-8927-ce7bf90eb35d'
    PERFINCTHRESHOLD1        = '06cadf0e-64ed-448a-8927-ce7bf90eb35e'
    PERFDECTHRESHOLD         = '12a0ab44-fe28-4fa9-b3bd-4b64f44960a6'
    PERFDECTHRESHOLD1        = '12a0ab44-fe28-4fa9-b3bd-4b64f44960a7'
    PERFINCPOL               = '465e1f50-b610-473a-ab58-00d1077dc418'
    PERFINCPOL1              = '465e1f50-b610-473a-ab58-00d1077dc419'
    PERFDECPOL               = '40fbefc7-2e9d-4d25-a185-0cfd8574bac6'
    PERFDECPOL1              = '40fbefc7-2e9d-4d25-a185-0cfd8574bac7'
    PERFINCTIME              = '984cf492-3bed-4488-a8f9-4286c97bf5aa'
    PERFINCTIME1             = '984cf492-3bed-4488-a8f9-4286c97bf5ab'
    PERFDECTIME              = 'd8edeb9b-95cf-4f95-a73c-b061973693c8'
    PERFDECTIME1             = 'd8edeb9b-95cf-4f95-a73c-b061973693c9'
    PERFCHECK                = '4d2b0152-7d5c-498b-88e2-34345392a2c5'
    CPMINCORES               = '0cc5b647-c1df-4637-891a-dec35c318583'
    CPMINCORES1              = '0cc5b647-c1df-4637-891a-dec35c318584'
    CPMAXCORES               = 'ea062031-0e34-4ff1-9b6d-eb1059334028'
    CPMAXCORES1              = 'ea062031-0e34-4ff1-9b6d-eb1059334029'
    HETEROPOLICY             = '7f2f5cfa-f10c-4823-b5e1-e93ae85f46b5'
    SCHEDPOLICY              = '93b8b6dc-0698-4d1c-9ee4-0644e900c85d'
    SHORTSCHEDPOLICY         = 'bae08b81-2d5e-4688-ad6a-13243356654b'
    HETEROCLASS0FLOORPERF    = 'fddc842b-8364-4edc-94cf-c17f60de1c80'
    HETEROCLASS1INITIALPERF  = '1facfc65-a930-4bc5-9f38-504ec097bbc0'
    LATENCYHINTPERF          = '619b7505-003b-4e82-b7a6-4dd29c300971'
    LATENCYHINTPERF1         = '619b7505-003b-4e82-b7a6-4dd29c300972'
    SYSCOOLPOL               = '94d3a615-a899-4ac5-ae2b-e4d8f634367f'
    IDLEDISABLE              = '5d76a2ca-e8c0-402f-a133-2158492d58ad'
}

function Get-CpuSettingLines {
    $s = [RkPerf]::ActiveScheme()
    'plan.scheme              {0}' -f $s
    'plan.power_mode          {0}' -f [RkPerf]::Overlay()
    foreach ($n in $CpuSettings.Keys) {
        $v = [RkPerf]::ReadCpuSetting($s, $CpuSettings[$n])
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

# Is the firmware timer that answers Windows' clock requests (RK3588) running?
$script:sawTicks = $false
function Get-Ticks {
    $t = [RkPerf]::Ticks(400)
    # 2 ms: a train left over once every core's own is taken away, or on one core only.
    # Not while Windows ticks every 1 ms, which looks the same.
    $script:poll = if ($t[0] -gt 300) { 'fast' } elseif ($t[1] -lt $t[2] / 2 -and ($t[5] -ge .6 -or $t[4] -eq 1)) { 'slow' } else { 'not seen' }
    if ($poll -ne 'not seen') { $script:sawTicks = $true }
    '{0} (pairs/s 500us={1} 1ms={2} 2ms={3}; 2 ms: {4} cores tick, left over {5} %; gaps {6}/s)' -f
        $poll, (Num $t[0]), (Num $t[1]), (Num $t[2]), (Num $t[4]), (Num (100 * $t[5])), (Num $t[3])
}
function Num($v) { ([double]$v).ToString('0', $inv) }
