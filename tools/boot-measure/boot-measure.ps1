# boot-measure.ps1 - how long this start of Windows took, phase by phase, and
# what memory it uses three minutes in. Reads only; prints one JSON object.
#
#   powershell -NoProfile -ExecutionPolicy Bypass -File boot-measure.ps1 [-At 180]
#
# Run it as administrator, soon after a start: it waits until the board has
# been up -At seconds, so every run is taken at the same moment, and says so
# ("late") when it was started after that. boot-measure.sh does it from a PC.
#
# Phases are seconds from the start of the kernel. They come from the times
# processes were created, corrected for every step the clock took since: a
# board without an RTC battery starts in the past and jumps when it reaches
# a time server.
#
# Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
# SPDX-License-Identifier: GPL-2.0-only
param([int]$At = 180)

$ErrorActionPreference = 'SilentlyContinue'
$ProgressPreference = 'SilentlyContinue'
function UpSeconds { [Diagnostics.Stopwatch]::GetTimestamp() / [Diagnostics.Stopwatch]::Frequency }
$up0 = UpSeconds
$late = $up0 -gt ($At + 15)
if ($up0 -lt $At) { Start-Sleep -Milliseconds ([int](1000 * ($At - $up0))) }

$r = [ordered]@{ version = 1 }

# --- memory first, before this script's own reads move it
$m = Get-CimInstance Win32_PerfRawData_PerfOS_Memory
$os = Get-CimInstance Win32_OperatingSystem
$r.sampledAt = [math]::Round((UpSeconds), 1)
$r.late = $late
$ps = @(Get-CimInstance Win32_PerfRawData_PerfProc_Process | Where-Object { $_.Name -ne '_Total' -and $_.Name -ne 'Idle' })
$MB = { param($b) [math]::Round($b / 1MB, 1) }
$installed = (Get-CimInstance Win32_PhysicalMemory | Measure-Object Capacity -Sum).Sum
$visible = 1024 * $os.TotalVisibleMemorySize
$r.memoryMB = [ordered]@{
    installed   = & $MB $installed
    visible     = & $MB $visible
    hidden      = & $MB ($installed - $visible)
    available   = & $MB $m.AvailableBytes
    inUse       = & $MB ($visible - $m.AvailableBytes)
    committed   = & $MB $m.CommittedBytes
    nonPaged    = & $MB $m.PoolNonpagedBytes
    pagedInRam  = & $MB $m.PoolPagedResidentBytes
    driverCode  = & $MB $m.SystemDriverResidentBytes
    modified    = & $MB $m.ModifiedPageListBytes
}
$mine = $PID
$r.processes = $ps.Count
$r.svchosts = @($ps | Where-Object { $_.Name -match '^svchost' }).Count
$r.topPrivateMB = [ordered]@{}
$ps | Where-Object { $_.IDProcess -ne $mine } | ForEach-Object { $_ | Add-Member -PassThru NoteProperty Base ($_.Name -replace '#\d+$', '') } |
    Group-Object Base | ForEach-Object { [pscustomobject]@{ N = $_.Name; C = $_.Count; B = ($_.Group | Measure-Object WorkingSetPrivate -Sum).Sum } } |
    Sort-Object B -Descending | Select-Object -First 15 | ForEach-Object { $r.topPrivateMB["$($_.N) x$($_.C)"] = & $MB $_.B }

# --- the start
$k = Get-WinEvent -FilterHashtable @{ LogName = 'System'; ProviderName = 'Microsoft-Windows-Kernel-General'; Id = 12 } -MaxEvents 1
$steps = @()
if ($k) {
    # Kernel-General 1: the system time changed (NewTime, OldTime).
    $steps = @(Get-WinEvent -FilterHashtable @{ LogName = 'System'; ProviderName = 'Microsoft-Windows-Kernel-General'; Id = 1 } -MaxEvents 200 |
        Where-Object { $_.RecordId -gt $k.RecordId } | Sort-Object RecordId | ForEach-Object {
            $d = @{}; ([xml]$_.ToXml()).Event.EventData.Data | ForEach-Object { $d[$_.Name] = $_.'#text' }
            $new = [datetime]::Parse($d.NewTime).ToUniversalTime(); $old = [datetime]::Parse($d.OldTime).ToUniversalTime()
            [pscustomobject]@{ Old = $old; Step = ($new - $old).TotalSeconds }
        } | Where-Object { [math]::Abs($_.Step) -ge 0.05 })
}
$r.clockStepSeconds = [math]::Round([double](($steps | Measure-Object Step -Sum).Sum), 1)
# A time t was written in the stretch between two steps that holds it; every
# step after that stretch moves it. The first that fits is taken.
$begin = if ($k) { $k.TimeCreated.ToUniversalTime().AddMinutes(-1) } else { [datetime]::MinValue }
function Fix([datetime]$t) {
    $t = $t.ToUniversalTime()
    $from = $begin
    for ($i = 0; $i -lt $steps.Count; $i++) {
        if ($t -ge $from.AddSeconds(-0.1) -and $t -le $steps[$i].Old.AddSeconds(0.1)) {
            $add = 0.0
            for ($j = $i; $j -lt $steps.Count; $j++) { $add += $steps[$j].Step }
            return $t.AddSeconds($add)
        }
        $from = $steps[$i].Old.AddSeconds($steps[$i].Step)
    }
    return $t
}
$r.phases = [ordered]@{}
if ($k) {
    $zero = Fix $k.TimeCreated
    # Event 12 carries the start time itself (StartTime); older than the log's.
    $d = @{}; ([xml]$k.ToXml()).Event.EventData.Data | ForEach-Object { $d[$_.Name] = $_.'#text' }
    if ($d.StartTime) { $zero = Fix ([datetime]::Parse($d.StartTime)) }
    $names = [ordered]@{ smss = 'smss'; csrss = 'csrss'; wininit = 'wininit'; services = 'services'; lsass = 'lsass'; winlogon = 'winlogon'
                         sshd = 'sshd'; dwm = 'dwm'; explorer = 'explorer'; startMenu = 'StartMenuExperienceHost'; search = 'SearchHost'; rkMonitor = 'rk-monitor' }
    foreach ($n in $names.Keys) {
        $t = Get-Process -Name $names[$n] | Where-Object { $_.StartTime } | Sort-Object StartTime | Select-Object -First 1
        $r.phases[$n] = if ($t) { [math]::Round(((Fix $t.StartTime) - $zero).TotalSeconds, 1) } else { $null }
    }
}
# What the firmware says it needed before the Windows loader (ACPI FPDT).
$fw = (Get-ItemProperty 'HKLM:\SYSTEM\CurrentControlSet\Control\Session Manager\Power').FwPOSTTime
$r.firmwareMs = if ($fw) { [long]$fw } else { $null }

# --- Windows' own measurement of a start (event 100) and its slow parts
$log = 'Microsoft-Windows-Diagnostics-Performance/Operational'
$e100 = Get-WinEvent -FilterHashtable @{ LogName = $log; Id = 100 } -MaxEvents 1
$r.event100 = $null
if ($e100) {
    $d = @{}; ([xml]$e100.ToXml()).Event.EventData.Data | ForEach-Object { $d[$_.Name] = $_.'#text' }
    # of this start, not of an earlier one: it is logged about two minutes in
    if (-not $k -or ($e100.TimeCreated - $k.TimeCreated).TotalSeconds -ge 0) {
        $o = [ordered]@{}
        foreach ($n in 'BootTime', 'MainPathBootTime', 'BootKernelInitTime', 'BootDriverInitTime', 'BootDevicesInitTime', 'BootPrefetchInitTime',
                       'BootAutoChkTime', 'BootSmssInitTime', 'BootCriticalServicesInitTime', 'BootUserProfileProcessingTime',
                       'BootMachineProfileProcessingTime', 'BootExplorerInitTime', 'BootNumStartupApps', 'BootPostBootTime') {
            if ($null -ne $d[$n]) { $o[$n] = [long]$d[$n] }
        }
        $r.event100 = $o
    }
}
$r.slow = @(Get-WinEvent -FilterHashtable @{ LogName = $log; Id = 101, 102, 103, 106, 107, 108, 109, 110 } -MaxEvents 60 |
    Where-Object { $k -and $_.TimeCreated -ge $k.TimeCreated } | Select-Object -First 15 | ForEach-Object {
        $d = @{}; ([xml]$_.ToXml()).Event.EventData.Data | ForEach-Object { $d[$_.Name] = $_.'#text' }
        "$($_.Id) $($d.Name) $($d.FriendlyName): $($d.TotalTime) ms" })

# --- what explains it
# (Sysnative: Windows 10 on Arm runs this in the x86 PowerShell)
$sys = if ([IntPtr]::Size -eq 4 -and $env:PROCESSOR_ARCHITEW6432) { 'Sysnative' } else { 'System32' }
$cat = Join-Path $env:SystemRoot "$sys\CatRoot\{F750E6C3-38EE-11D1-85E5-00C04FC295EE}"
$r.catalogs = [IO.Directory]::GetFiles($cat, '*.cat').Count
$r.oemDrivers = [IO.Directory]::GetFiles((Join-Path $env:SystemRoot 'INF'), 'oem*.inf').Count
$r.kernelDebug = (Get-ItemProperty 'HKLM:\SYSTEM\CurrentControlSet\Control').SystemStartOptions -match '\bDEBUG'
$cs = Get-CimInstance Win32_ComputerSystem
$r.board = "$($cs.Manufacturer) $($cs.Model)"
$r.firmware = (Get-CimInstance Win32_BIOS).SMBIOSBIOSVersion
$r.windows = "$($os.Caption) $($os.Version)"
$r.autologon = (Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Winlogon').AutoAdminLogon -eq '1'
$r.svcSplitKB = [long](Get-ItemProperty 'HKLM:\SYSTEM\CurrentControlSet\Control').SvcHostSplitThresholdInKB
$r.drivers = [ordered]@{}
Get-CimInstance Win32_SystemDriver -Filter "State='Running'" | Where-Object { $_.Name -match '^(rk|bcm|bwl|dwc|pl330|gt9271|ft5x06|gp7101|mali|vdpu|es8|csaudio|rtw|rtk)' } |
    Sort-Object Name | ForEach-Object { $f = $_.PathName -replace '^\\\?\?\\', '' -replace '\\System32\\', "\$sys\"; $r.drivers[$_.Name] = (Get-Item -LiteralPath $f).VersionInfo.FileVersion }
$bt = Get-ChildItem 'HKLM:\SYSTEM\CurrentControlSet\Enum\ACPI' | Where-Object { $_.PSChildName -match '^RKCP43' } | Get-ChildItem | Select-Object -First 1
if ($bt) { $r.btPatchramMs = (Get-ItemProperty (Join-Path $bt.PSPath 'Device Parameters')).PatchramMs }

ConvertTo-Json -InputObject $r -Depth 5
