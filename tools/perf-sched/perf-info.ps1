<#
.SYNOPSIS
Shows how Windows schedules the CPU cores of this board. Changes nothing.

.DESCRIPTION
Prints the cores and their classes, what the firmware told Windows about
their frequencies, the CPU settings of the active power plan, devices with
an interrupt affinity of their own, and the load, DPC and interrupt share of
every core over a few seconds. Run it while something else runs to see where
that work lands.

.PARAMETER Seconds
How long to watch the cores (default 10).

.PARAMETER Out
Also write the text to this file.

.NOTES
SPDX-License-Identifier: GPL-2.0-only
#>
param([int]$Seconds = 10, [string]$Out)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'perf-common.ps1')

& {
    $os = Get-CimInstance Win32_OperatingSystem
    $bios = Get-CimInstance Win32_BIOS
    $cs = Get-CimInstance Win32_ComputerSystem
    'sys.time                 {0:yyyy-MM-dd HH:mm:ss}' -f (Get-Date)
    'sys.board                {0} {1}' -f $cs.Manufacturer, $cs.Model
    'sys.windows              {0}' -f $os.Version
    'sys.firmware             {0} {1:yyyy-MM-dd}' -f $bios.SMBIOSBIOSVersion, $bios.ReleaseDate
    'sys.uptime_h             {0}' -f ((Get-Date) - $os.LastBootUpTime).TotalHours.ToString('0.0', $inv)
    $mem = @(Get-CimInstance Win32_PhysicalMemory)
    'sys.memory               {0} MB, SMBIOS says {1} MT/s' -f [int]($os.TotalVisibleMemorySize / 1024), (($mem | ForEach-Object { $_.ConfiguredClockSpeed }) -join '/')

    $c = [RkPerf]::Cpus()
    $r = [RkPerf]::Reported()
    Format-Cores 'core.number' ($c | ForEach-Object { $_.Index })
    Format-Cores 'core.efficiency_class' ($c | ForEach-Object { $_.Efficiency })
    Format-Cores 'core.scheduling_class' ($c | ForEach-Object { $_.Scheduling })
    Format-Cores 'core.last_level_cache' ($c | ForEach-Object { $_.Cache })
    Format-Cores 'core.parked_now' ($c | ForEach-Object { [int]$_.Parked })
    Format-Cores 'core.windows_max_mhz' ($r | ForEach-Object { $_[0] })
    Format-Cores 'core.windows_limit_mhz' ($r | ForEach-Object { $_[2] })

    # Kernel-Processor-Power 55: one event per core at boot, what fxppm found
    $e = @(Get-WinEvent -FilterHashtable @{ LogName = 'System'; ProviderName = 'Microsoft-Windows-Kernel-Processor-Power'; Id = 55; StartTime = $os.LastBootUpTime.AddMinutes(-1) } -ErrorAction SilentlyContinue)
    if (-not $e) { 'boot.event55              none' }
    foreach ($x in ($e | Sort-Object RecordId)) {
        $d = ([xml]$x.ToXml()).Event.EventData.Data
        'boot.event55              {0}' -f (($d | ForEach-Object { '{0}={1}' -f $_.Name, $_.'#text' }) -join ' ')
    }

    Get-CpuSettingLines

    # Devices whose driver or registry asks for certain cores
    $n = 0
    foreach ($dev in Get-CimInstance Win32_PnPEntity | Where-Object { $_.Present -and $_.DeviceID -match '^(ACPI|PCI)\\' }) {
        $k = "HKLM:\SYSTEM\CurrentControlSet\Enum\$($dev.DeviceID)\Device Parameters\Interrupt Management\Affinity Policy"
        $p = Get-ItemProperty -LiteralPath $k -ErrorAction SilentlyContinue
        if ($p -and $null -ne $p.DevicePolicy) {
            $n++
            $set = if ($p.AssignmentSetOverride -is [byte[]]) { [BitConverter]::ToString($p.AssignmentSetOverride) } else { $p.AssignmentSetOverride }
            'irq.policy               {0} ({1}) policy={2} set={3}' -f $dev.DeviceID, $dev.Service, $p.DevicePolicy, $set
        }
    }
    'irq.devices_with_policy  {0}' -f $n

    $a = [RkPerf]::Snap()
    $mhz = New-Object 'System.Collections.Generic.List[object]'
    for ($i = 0; $i -lt $Seconds; $i++) { Start-Sleep 1; $mhz.Add([RkPerf]::Reported()) }
    $d = [RkPerf]::Diff($a, [RkPerf]::Snap())
    'watch.seconds            {0}' -f $Seconds
    Format-Share 'watch' $d
    Format-Cores 'watch.windows_mhz_avg' (0..($c.Count - 1) | ForEach-Object { $k = $_; ($mhz | ForEach-Object { $_[$k][1] } | Measure-Object -Average).Average })
    $top = @(Get-Process | Sort-Object CPU -Descending | Select-Object -First 5 | ForEach-Object { '{0}={1}s' -f $_.ProcessName, [int]$_.CPU })
    'watch.top_cpu_since_boot {0}' -f ($top -join ' ')
    'temp                     {0}' -f (Get-Temps)
} | Tee-Object -Variable text
if ($Out) { $text | Set-Content -LiteralPath $Out -Encoding ASCII }
