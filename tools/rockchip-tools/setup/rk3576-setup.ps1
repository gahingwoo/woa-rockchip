# rk3576-setup.ps1 - install, finish or remove the Rockchip Tools
#
#   -Action Install -Source <dir>   copy <dir> (the bundle's files folder) to
#                                   %ProgramFiles%\Rockchip Tools, then everything below
#   -Action FirstBoot               what an offline install could not do: the
#                                   Start menu, the two tasks, the counters
#                                   (run as SYSTEM from SetupComplete.cmd)
#   -Action Uninstall               remove all of it again
#   -Action ClearOldNames           move what is left under the old names (below)
#   -Action NpuAccess               let ordinary users open the NPU (below);
#                                   runs itself as SYSTEM when it has to
#   -Action NpuAccessRemove         take that back, if this script set it
#
# What an install leaves on the system, and nothing else:
#   %ProgramFiles%\Rockchip Tools\                  the files
#   %ProgramFiles%\RK3576                           a junction to them, for scripts with the old path
#   Task Scheduler \Rockchip Tools\Rockchip Monitor  rk-monitor at every logon, any user, as
#                                                   that user, not elevated, no delay
#   HKLM\SOFTWARE\RK3576                            InstallDir, Version, Counters\ (state)
#   HKLM\SOFTWARE\RK3576\Monitor  Widget = 1        the desktop widget on by default
#                                  AutostartTask = 1 the logon task exists (rk-monitor's menu)
#   HKLM\...\Uninstall\RK3576Tools                  the entry in Settings, Apps
#   Start menu\Programs\Rockchip Tools\             four shortcuts (all users)
#   machine Path  Program Files\Rockchip Tools\npu\bin  the `charsiu` command (bin\charsiu.cmd)
#   Enum\ACPI\RKCP3576 and RKCP3588\*\Device Parameters  UserAccess = 1, only where not set,
#     and HKLM\SOFTWARE\RK3576 NpuUserAccess = 1    recording that this script set it
#   Task Scheduler \Rockchip Tools\Performance counters  SYSTEM, at start: rk3576-counters.cmd, which runs
#                                                   rk3576-counters.ps1 when a registration is missing
#   the GPU and NPU counter registrations (lodctr), and %ProgramData%\Rockchip Tools (logs)
#   nothing from rk3576-browser-gpu.ps1: its Install and Uninstall only take
#   out the --disable-direct-composition switch, task \RK3576\Browser GPU,
#   %ProgramFiles%\RK3576\browser-gpu and HKLM\SOFTWARE\RK3576\BrowserGpu
#   an earlier bundle left (../BROWSER-GPU.md)
# An offline install starts rk-monitor through the HKLM Run entry
# "Rockchip Monitor" until its first boot; the task replaces it then (Run
# entries wait for Explorer's startup delay, about 30 s; a logon task does
# not). Uninstall removes all of those, and each user's HKCU\Software\RK3576 and HKCU Run
# "Rockchip Monitor" (rk-monitor's own settings).
#
# The old names. Up to 0.8.1 all of this was called RK3576 (the folder, the
# tasks and their folder, the Run entry, %ProgramData%\RK3576) or "Rockchip"
# (the Start menu), and Maskrom Studio 0.4 made a "RK3576 Tools" folder on the
# public desktop and a task "WoA RK3576 time sync". Install and FirstBoot move
# all of it. What a running program holds, and what Maskrom Studio 0.4 makes
# after FirstBoot, is moved at the next start by the task
# \RK3576\Move to Rockchip Tools, which then deletes itself. The registry keys
# (SOFTWARE\RK3576, Uninstall\RK3576Tools) and the names of these scripts stay:
# nobody sees them, and settings and other programs' scripts depend on them.
#
# Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
# SPDX-License-Identifier: GPL-2.0-only

param(
    [ValidateSet('Install', 'FirstBoot', 'Uninstall', 'NpuAccess', 'NpuAccessRemove', 'ClearOldNames')][string]$Action,
    [string]$Source,
    [switch]$NoStart
)

$ErrorActionPreference = 'Stop'
# Windows 10 on Arm has no Arm64 Windows PowerShell: powershell.exe is the
# x86 one, and WOW64 shows it Program Files (x86) and the 32-bit view of
# HKLM\SOFTWARE. The files go to the real Program Files and the machine
# values to the 64-bit view, where offline-install.cmd and rk-monitor see
# them. On Windows 11 (Arm64 PowerShell) both are what they always were.
if ([IntPtr]::Size -eq 4 -and $env:PROCESSOR_ARCHITEW6432 -and $env:ProgramW6432) { $env:ProgramFiles = $env:ProgramW6432 }
$Hklm     = [Microsoft.Win32.RegistryKey]::OpenBaseKey('LocalMachine', 'Registry64')
# The native reg.exe (Sysnative from a 32-bit process): it loads and edits
# hives with no WOW64 view in between.
$Reg      = Join-Path $env:SystemRoot $(if ([IntPtr]::Size -eq 4 -and $env:PROCESSOR_ARCHITEW6432) { 'Sysnative\reg.exe' } else { 'System32\reg.exe' })
$Dir      = Join-Path $env:ProgramFiles 'Rockchip Tools'
$OldDir   = Join-Path $env:ProgramFiles 'RK3576'
$RunKey   = 'SOFTWARE\Microsoft\Windows\CurrentVersion\Run'
$RunName  = 'Rockchip Monitor'
$OldRunName = 'RK3576 Monitor'
$Base     = 'SOFTWARE\RK3576'
$Arp      = 'SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\RK3576Tools'
$Menu     = Join-Path $env:ProgramData 'Microsoft\Windows\Start Menu\Programs\Rockchip Tools'
# the Start menu folders of earlier bundles
$OldMenus = @('RK3576', 'Rockchip') | ForEach-Object { Join-Path $env:ProgramData "Microsoft\Windows\Start Menu\Programs\$_" }
$TaskPath = '\Rockchip Tools\'
$OldTaskPath = '\RK3576\'
$MoveTask = 'Move to Rockchip Tools'
$TaskName = 'Performance counters'
$LogonTask = 'Rockchip Monitor'
$OldLogonTask = 'RK3576 Monitor'
$LogDir   = Join-Path $env:ProgramData 'Rockchip Tools'
$OldLogDir = Join-Path $env:ProgramData 'RK3576'
$EnvKey   = 'SYSTEM\CurrentControlSet\Control\Session Manager\Environment'
# written out: Windows builds the Path of a sign-in before it knows %ProgramFiles%
$NpuBin   = Join-Path $env:ProgramFiles 'Rockchip Tools\npu\bin'
$OldNpuBin = '%ProgramFiles%\RK3576\npu\bin'
# the NPU as the firmware publishes it: RKCP3576 (RK3576), RKCP3588 (RK3588;
# rknpu.sys on 23H2 reads UserAccess, rknpumcdm on 24H2 and later ignores it)
$NpuEnums = @('HKLM:\SYSTEM\CurrentControlSet\Enum\ACPI\RKCP3576', 'HKLM:\SYSTEM\CurrentControlSet\Enum\ACPI\RKCP3588')
$NpuEnum  = $NpuEnums[0]
$Log = Join-Path $LogDir 'setup.log'
function Say([string]$m) { "$(Get-Date -Format s) $m" | Tee-Object -FilePath $Log -Append }

function Test-Admin {
    $id = [Security.Principal.WindowsIdentity]::GetCurrent()
    return (New-Object Security.Principal.WindowsPrincipal $id).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}

# HKLM\SOFTWARE values in the 64-bit view ($Base, $RunKey, $Arp)
function Set-HklmValue([string]$Sub, [string]$Name, $Value, [string]$Kind = 'String') {
    $k = $Hklm.CreateSubKey($Sub)
    try { $k.SetValue($Name, $Value, [Microsoft.Win32.RegistryValueKind]$Kind) } finally { $k.Close() }
}

function Get-HklmValue([string]$Sub, [string]$Name) {
    $k = $Hklm.OpenSubKey($Sub)
    if (-not $k) { return $null }
    try { return $k.GetValue($Name, $null, [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames) } finally { $k.Close() }
}

function Remove-HklmValue([string]$Sub, [string]$Name) {
    $k = $Hklm.OpenSubKey($Sub, $true)
    if ($k) { try { $k.DeleteValue($Name, $false) } finally { $k.Close() } }
}

function Remove-HklmKey([string]$Sub) {
    try { $Hklm.DeleteSubKeyTree($Sub, $false) } catch { }
}

function Test-System { return [Security.Principal.WindowsIdentity]::GetCurrent().IsSystem }

# ---- the charsiu command: npu\bin on the machine Path ------------------------
#
# npu\bin holds only charsiu.cmd, which runs npu\charsiu.ps1 (charsiu's
# front door from woa-rockchip-npu) with the execution policy bypassed for
# that process, so `charsiu` works in cmd and in PowerShell, elevated or not.
# The front door sets the NPU variables (CHARSIU_NPU and the rest) from
# [npu] in the user's config, with the board's defaults when there is none.
# The Path is read and written as REG_EXPAND_SZ, so other entries' variables
# are not expanded.

# One Path entry the same folder as another: variables expanded, no
# trailing backslash, quotes off, any case.
function Get-PathKey([string]$e) {
    $x = [Environment]::ExpandEnvironmentVariables($e.Trim().Trim('"')).TrimEnd('\')
    return $x.ToLowerInvariant()
}

function Add-PathEntry([string]$PathValue, [string]$Entry) {
    $k = Get-PathKey $Entry
    $parts = @(($PathValue -split ';') | Where-Object { $_ -ne '' })
    if (@($parts | Where-Object { (Get-PathKey $_) -eq $k }).Count) { return $PathValue }
    return (@($parts) + $Entry) -join ';'
}

function Remove-PathEntry([string]$PathValue, [string]$Entry) {
    $k = Get-PathKey $Entry
    return (@(($PathValue -split ';') | Where-Object { $_ -ne '' -and (Get-PathKey $_) -ne $k })) -join ';'
}

function Get-MachinePath {
    $key = $Hklm.OpenSubKey($EnvKey)
    try { return [string]$key.GetValue('Path', '', [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames) }
    finally { $key.Close() }
}

function Set-MachinePath([string]$v) {
    $key = $Hklm.OpenSubKey($EnvKey, $true)
    try { $key.SetValue('Path', $v, [Microsoft.Win32.RegistryValueKind]::ExpandString) } finally { $key.Close() }
    # Explorer reads the new Path, so the next console started from it has it
    try {
        if (-not ('Rk3576.Env' -as [type])) {
            Add-Type -Namespace Rk3576 -Name Env -MemberDefinition @'
[DllImport("user32.dll", CharSet = CharSet.Unicode)]
public static extern System.IntPtr SendMessageTimeout(System.IntPtr h, uint m, System.UIntPtr w, string l, uint f, uint t, out System.UIntPtr r);
'@
        }
        $r = [UIntPtr]::Zero
        [void][Rk3576.Env]::SendMessageTimeout([IntPtr]0xffff, 0x1A, [UIntPtr]::Zero, 'Environment', 2, 5000, [ref]$r)
    } catch { Say "  WM_SETTINGCHANGE: $($_.Exception.Message)" }
}

function Set-NpuPath {
    $old = Get-MachinePath
    $new = Remove-PathEntry $old $OldNpuBin
    # an entry with the variable is the same folder, but no console finds it
    if ($new -match '%ProgramFiles%\\Rockchip Tools\\npu\\bin') { $new = Remove-PathEntry $new $NpuBin }
    $new = Add-PathEntry $new $NpuBin
    if ($new -ceq $old) { Say "Path: $NpuBin already there"; return }
    Set-MachinePath $new
    Say "Path: $NpuBin added (charsiu in any new console)"
}

function Remove-NpuPath {
    $old = Get-MachinePath
    $new = Remove-PathEntry (Remove-PathEntry $old $OldNpuBin) $NpuBin
    if ($new -ceq $old) { return }
    Set-MachinePath $new
    Say "Path: $NpuBin removed"
}

# ---- who may open the NPU ----------------------------------------------------
#
# rknpu.sys lets only SYSTEM and administrators open \\.\RKNPU unless its
# Device Parameters\UserAccess is 1 (and the IOMMU is on), which it reads
# when the device starts, so it takes effect at the next restart. charsiu's
# own installer sets it by default as well (woa-rockchip-npu docs/use.md,
# "Who may use the NPU", with what it means on a machine with several
# users). This sets it only where no value exists: a UserAccess = 0 that
# someone chose (charsiu-install.ps1 --admin-only) stays. The Enum keys are
# SYSTEM's to write, so an administrator runs this through a one-time task.

function Get-NpuParamKeys([string]$Enum = $NpuEnum) {
    if (-not (Test-Path $Enum)) { return @() }
    return @(Get-ChildItem -Path $Enum -ErrorAction SilentlyContinue | ForEach-Object { Join-Path $_.PSPath 'Device Parameters' })
}

# 'set', 'kept 0' or 'kept 1' per instance; no instance: nothing
function Set-NpuUserAccessIn([string]$Enum) {
    $out = @()
    foreach ($dp in Get-NpuParamKeys $Enum) {
        if (-not (Test-Path $dp)) { New-Item -Path $dp -Force | Out-Null }
        $v = (Get-ItemProperty -Path $dp -Name UserAccess -ErrorAction SilentlyContinue).UserAccess
        if ($null -ne $v) { $out += "kept $v"; continue }
        New-ItemProperty -Path $dp -Name UserAccess -PropertyType DWord -Value 1 -Force | Out-Null
        $out += 'set'
    }
    return $out
}

function Remove-NpuUserAccessIn([string]$Enum) {
    $n = 0
    foreach ($dp in Get-NpuParamKeys $Enum) {
        if ((Get-ItemProperty -Path $dp -Name UserAccess -ErrorAction SilentlyContinue).UserAccess -eq 1) {
            Remove-ItemProperty -Path $dp -Name UserAccess -ErrorAction SilentlyContinue
            $n++
        }
    }
    return $n
}

# This script, as SYSTEM, once: a task that is gone again when it returns.
function Invoke-SelfAsSystem([string]$What) {
    $name = "NPU access $PID"
    $a = New-ScheduledTaskAction -Execute 'powershell.exe' `
           -Argument "-NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File `"$PSCommandPath`" -Action $What"
    $p = New-ScheduledTaskPrincipal -UserId 'SYSTEM' -LogonType ServiceAccount -RunLevel Highest
    $s = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries -ExecutionTimeLimit (New-TimeSpan -Minutes 2)
    try {
        Register-ScheduledTask -TaskPath $TaskPath -TaskName $name -Action $a -Principal $p -Settings $s -Force | Out-Null
        Start-ScheduledTask -TaskPath $TaskPath -TaskName $name
        # 0x41303: has not run yet, 0x41301: running
        for ($i = 0; $i -lt 120; $i++) {
            Start-Sleep -Milliseconds 500
            $t = Get-ScheduledTaskInfo -TaskPath $TaskPath -TaskName $name -ErrorAction SilentlyContinue
            if (-not $t) { break }
            if ($t.LastTaskResult -ne 0x41303 -and $t.LastTaskResult -ne 0x41301) { break }
        }
    } catch { Say "  $What as SYSTEM: $($_.Exception.Message)" }
    finally { Unregister-ScheduledTask -TaskPath $TaskPath -TaskName $name -Confirm:$false -ErrorAction SilentlyContinue }
}

function Set-NpuAccess {
    if (-not (Test-System)) { Invoke-SelfAsSystem 'NpuAccess'; return }
    $r = @(foreach ($e in $NpuEnums) { Set-NpuUserAccessIn $e })
    if (-not $r.Count) { Say "NPU: no ACPI\RKCP3576 or RKCP3588 device (the firmware's NPU option is off); the counter task sets UserAccess once it is there"; return }
    if ($r -contains 'set') {
        Set-HklmValue $Base NpuUserAccess 1 DWord
        Say 'NPU: UserAccess = 1, ordinary users may use it from the next restart'
    } else { Say "NPU: UserAccess left as it was ($($r -join ', '))" }
}

function Remove-NpuAccess {
    if ((Get-HklmValue $Base NpuUserAccess) -ne 1) { return }
    if (-not (Test-System)) { Invoke-SelfAsSystem 'NpuAccessRemove'; return }
    $n = 0
    foreach ($e in $NpuEnums) { $n += Remove-NpuUserAccessIn $e }
    Remove-HklmValue $Base NpuUserAccess
    Say "NPU: UserAccess taken out again ($n)"
}

# rk-monitor wherever it runs from, and every program of the installed tools
# (charsiu_serve, ...): a running one would keep its folder.
function Stop-Tools {
    $under = @("$Dir\", "$OldDir\")
    $ids = @(Get-CimInstance Win32_Process -ErrorAction SilentlyContinue | Where-Object {
        $x = [string]$_.ExecutablePath
        $_.Name -eq 'rk-monitor.exe' -or @($under | Where-Object { $x.StartsWith($_, [StringComparison]::OrdinalIgnoreCase) }).Count })
    foreach ($i in $ids) {
        Say "stopping $($i.Name) (pid $($i.ProcessId))"
        try { $p = [Diagnostics.Process]::GetProcessById([int]$i.ProcessId); $p.Kill(); [void]$p.WaitForExit(5000) } catch { Say "  $($_.Exception.Message)" }
    }
}

# The machine-wide registry values. The offline installer writes the same
# ones into a mounted image (offline-install.cmd), so they stay in step.
function Set-MachineRegistry {
    $ver = 'unknown'
    $vf = Join-Path $Dir 'VERSION.txt'
    if (Test-Path $vf) { $ver = (Get-Content $vf -TotalCount 1).Trim() }

    if ($null -eq (Get-HklmValue "$Base\Monitor" Widget)) { Set-HklmValue "$Base\Monitor" Widget 1 DWord }
    Set-HklmValue $Base InstallDir '%ProgramFiles%\Rockchip Tools' ExpandString
    Set-HklmValue $Base Version $ver

    $kb = [int]((Get-ChildItem $Dir -Recurse -File -ErrorAction SilentlyContinue | Measure-Object Length -Sum).Sum / 1024)
    $vals = @{
        DisplayName     = 'Rockchip Tools'
        DisplayVersion  = $ver
        Publisher       = 'woa-rockchip'
        InstallLocation = $Dir
        DisplayIcon     = (Join-Path $Dir 'rk-monitor.exe')
        UninstallString = '"' + (Join-Path $Dir 'setup\uninstall.cmd') + '"'
        URLInfoAbout    = 'https://github.com/gahingwoo/woa-rockchip'
    }
    foreach ($k in $vals.Keys) { Set-HklmValue $Arp $k $vals[$k] }
    foreach ($k in 'NoModify', 'NoRepair') { Set-HklmValue $Arp $k 1 DWord }
    Set-HklmValue $Arp EstimatedSize $kb DWord
    Say "registry: SOFTWARE\RK3576, Uninstall\RK3576Tools ($ver)"
}

# rk-monitor at logon: a task for the Users group (any user, in that
# user's session, not elevated), started at once, not after Explorer's
# startup delay as a Run entry is. It replaces the offline install's Run
# entry.
function Set-LogonTask {
    $exe = Join-Path $Dir 'rk-monitor.exe'
    $a = New-ScheduledTaskAction -Execute $exe -Argument '--autostart' -WorkingDirectory $Dir
    $t = New-ScheduledTaskTrigger -AtLogOn
    $p = New-ScheduledTaskPrincipal -GroupId 'S-1-5-32-545' -RunLevel Limited
    $s = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries `
           -ExecutionTimeLimit ([TimeSpan]::Zero) -MultipleInstances Parallel -Priority 6
    # an administrator who switched the task off keeps it off
    $s.Enabled = -not (@(Get-ScheduledTask -TaskPath $OldTaskPath -TaskName $OldLogonTask -ErrorAction SilentlyContinue) +
                       @(Get-ScheduledTask -TaskPath $TaskPath -TaskName $LogonTask -ErrorAction SilentlyContinue) |
                       Where-Object { $_.State -eq 'Disabled' })
    Register-ScheduledTask -TaskPath $TaskPath -TaskName $LogonTask -Action $a -Trigger $t -Principal $p `
        -Settings $s -Description 'Starts the Rockchip Monitor tray app and desktop widget at logon.' `
        -Force | Out-Null
    Set-HklmValue "$Base\Monitor" AutostartTask 1 DWord
    Remove-HklmValue $RunKey $RunName
    Remove-HklmValue $RunKey $OldRunName
    Say "task: $TaskPath$LogonTask (Users, at logon); no Run entry"
}

# Only what the earlier bundles put there: another program may use "Rockchip".
function Remove-OldMenus {
    foreach ($m in $OldMenus) {
        if (-not (Test-Path -LiteralPath $m)) { continue }
        foreach ($n in 'RK3576 Monitor', 'RK3576 tools folder', 'Uninstall RK3576 tools', 'Rockchip Monitor',
                       'Rockchip tools folder', 'Uninstall Rockchip tools', 'Charsiu chat') {
            Remove-Item -LiteralPath (Join-Path $m "$n.lnk") -Force -ErrorAction SilentlyContinue
        }
        if (-not (Get-ChildItem -LiteralPath $m -Force)) { Remove-Item -LiteralPath $m -Force -ErrorAction SilentlyContinue }
    }
}

function New-Shortcut([string]$lnk, [string]$target, [string]$arguments, [string]$desc) {
    $sh = New-Object -ComObject WScript.Shell
    $s = $sh.CreateShortcut($lnk)
    $s.TargetPath = $target
    if ($arguments) { $s.Arguments = $arguments }
    $s.WorkingDirectory = $Dir
    $s.Description = $desc
    $s.Save()
}

function Set-Shortcuts {
    Remove-OldMenus
    New-Item -ItemType Directory -Force -Path $Menu | Out-Null
    New-Shortcut (Join-Path $Menu 'Rockchip Monitor.lnk') (Join-Path $Dir 'rk-monitor.exe') '' 'CPU, GPU and NPU use and the temperatures, in the tray and on the desktop'
    New-Shortcut (Join-Path $Menu 'Rockchip Tools folder.lnk') (Join-Path $env:SystemRoot 'explorer.exe') "`"$Dir`"" 'rknputest, charsiu and the scripts'
    New-Shortcut (Join-Path $Menu 'Charsiu chat.lnk') $env:ComSpec "/k `"$(Join-Path $Dir 'npu\bin\charsiu.cmd')`"" 'A conversation with a language model on the NPU (charsiu)'
    New-Shortcut (Join-Path $Menu 'Uninstall Rockchip Tools.lnk') (Join-Path $Dir 'setup\uninstall.cmd') '' 'Remove the Rockchip Tools'
    Say "Start menu: $Menu"
}

# The task runs rk3576-counters.cmd, which starts PowerShell and the script
# only when there is something to register.
function Set-CounterTask {
    $check = Join-Path $Dir 'setup\rk3576-counters.cmd'
    $a = New-ScheduledTaskAction -Execute (Join-Path $env:SystemRoot 'System32\cmd.exe') -Argument "/d /c `"`"$check`"`""
    $t = New-ScheduledTaskTrigger -AtStartup
    $t.Delay = 'PT30S'
    $p = New-ScheduledTaskPrincipal -UserId 'SYSTEM' -LogonType ServiceAccount -RunLevel Highest
    $s = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries `
           -ExecutionTimeLimit (New-TimeSpan -Minutes 10)
    Register-ScheduledTask -TaskPath $TaskPath -TaskName $TaskName -Action $a -Trigger $t -Principal $p `
        -Settings $s -Description 'Registers the GPU and NPU performance counters again when a driver update moved them.' `
        -Force | Out-Null
    Say "task: $TaskPath$TaskName"
}

function Invoke-Counters([string[]]$extra) {
    $ErrorActionPreference = 'Continue'     # a native program's stderr is not an error here
    $script = Join-Path $Dir 'setup\rk3576-counters.ps1'
    if (-not (Test-Path $script)) { return }
    & powershell.exe -NoProfile -ExecutionPolicy Bypass -File $script @extra 2>&1 | ForEach-Object { Say "  $_" }
}

# Takes an earlier bundle's browser switch back out (BROWSER-GPU.md). Its
# own process and log; a failure here never fails the install.
function Invoke-BrowserGpu([string]$what) {
    $ErrorActionPreference = 'Continue'
    $script = Join-Path $Dir 'setup\rk3576-browser-gpu.ps1'
    if (-not (Test-Path $script)) { $script = Join-Path $Dir 'browser-gpu\rk3576-browser-gpu.ps1' }
    if (-not (Test-Path $script)) { return }
    & powershell.exe -NoProfile -ExecutionPolicy Bypass -File $script -Action $what 2>&1 | ForEach-Object { Say "  $_" }
    Say "browser GPU: $what, exit $LASTEXITCODE"
}

# ---- the old names (0.8.1 and earlier) ---------------------------------------

function Test-Link([string]$p) {
    try { return [bool]([IO.File]::GetAttributes($p) -band [IO.FileAttributes]::ReparsePoint) } catch { return $false }
}

# A folder, or only the link when it is a junction: Remove-Item -Recurse in
# Windows PowerShell 5.1 goes through a junction and empties its target.
function Remove-Tree([string]$p) {
    if (Test-Link $p) { [IO.Directory]::Delete($p, $false) }
    elseif (Test-Path -LiteralPath $p) { Remove-Item -LiteralPath $p -Recurse -Force }
}

# %ProgramFiles%\RK3576 becomes a junction to the new folder. The old folder is
# renamed first: when a program holds something in it that fails with every
# file still in place, and the old path goes on working until the next start.
function Set-OldDirLink {
    if (Test-Link $OldDir) { Remove-Tree $OldDir }
    elseif (Test-Path -LiteralPath $OldDir) {
        Remove-Tree "$OldDir.old"
        [IO.Directory]::Move($OldDir, "$OldDir.old")
    }
    New-Item -ItemType Junction -Path $OldDir -Target $Dir | Out-Null
    Say "$OldDir -> $Dir (junction, for scripts with the old path)"
    Remove-Tree "$OldDir.old"
}

function Remove-TaskFolder([string]$path) {
    try {
        $svc = New-Object -ComObject Schedule.Service
        $svc.Connect()
        $svc.GetFolder('\').DeleteFolder($path.Trim('\'), 0)
    } catch { }
}

function Remove-OldTasks([switch]$KeepMove) {
    foreach ($n in $OldLogonTask, $TaskName, $(if (-not $KeepMove) { $MoveTask })) {
        if ($n) { Unregister-ScheduledTask -TaskPath $OldTaskPath -TaskName $n -Confirm:$false -ErrorAction SilentlyContinue }
    }
    if (-not $KeepMove) { Remove-TaskFolder $OldTaskPath }
}

# Maskrom Studio's task, under its new name.
function Rename-TimeSync {
    $old = Get-ScheduledTask -TaskPath '\' -TaskName 'WoA RK3576 time sync' -ErrorAction SilentlyContinue
    if (-not $old) { return }
    try {
        if (-not (Get-ScheduledTask -TaskPath '\' -TaskName 'WoA time sync' -ErrorAction SilentlyContinue)) {
            $x = Export-ScheduledTask -TaskPath '\' -TaskName 'WoA RK3576 time sync'
            # the name is in the XML too, and SYSTEM is what it runs as
            $x = $x -replace '<URI>[^<]*</URI>', ''
            Register-ScheduledTask -TaskPath '\' -TaskName 'WoA time sync' -Xml $x -User 'SYSTEM' -Force | Out-Null
        }
        Unregister-ScheduledTask -TaskPath '\' -TaskName 'WoA RK3576 time sync' -Confirm:$false
        Say 'task: \WoA time sync (was WoA RK3576 time sync)'
    } catch { Say "  WoA time sync: $($_.Exception.Message)" }
}

# Maskrom Studio's folder on the public desktop: "RK3576 Tools" or
# "RK3576 <tools in Chinese>" (also RK3566, RK3588), and the monitor's
# shortcut in it. This file is plain ASCII, hence the character codes.
$ZhTools   = -join [char[]](0x5DE5, 0x5177)
$ZhMonitor = -join [char[]](0x76D1, 0x89C6, 0x5668)
function Rename-DesktopFolder([string]$Desktop = [Environment]::GetFolderPath('CommonDesktopDirectory')) {
    if (-not $Desktop) { return }
    foreach ($d in @(Get-ChildItem -LiteralPath $Desktop -Directory -ErrorAction SilentlyContinue | Where-Object { $_.Name -match "^RK35\d\d (Tools|$ZhTools)$" })) {
        $to = Join-Path $Desktop ('Rockchip ' + $d.Name.Substring(7))
        try {
            if (Test-Path -LiteralPath $to) {
                Get-ChildItem -LiteralPath $d.FullName -Force | Move-Item -Destination $to -Force
                Remove-Item -LiteralPath $d.FullName -Force
            } else { Rename-Item -LiteralPath $d.FullName -NewName (Split-Path -Leaf $to) }
            Say "desktop: $($d.Name) -> $(Split-Path -Leaf $to)"
        } catch { Say "  desktop folder $($d.Name): $($_.Exception.Message)"; $script:NotMoved = $true }
    }
    foreach ($t in 'Tools', $ZhTools) {
        $f = Join-Path $Desktop "Rockchip $t"
        if (-not (Test-Path -LiteralPath $f)) { continue }
        foreach ($m in 'Monitor', $ZhMonitor) {
            foreach ($l in @(Get-ChildItem -LiteralPath $f -Filter "RK35?? $m.lnk" -ErrorAction SilentlyContinue)) {
                $new = Join-Path $f "Rockchip $m.lnk"
                # WScript.Shell writes only names of the system's code page, so
                # under a plain one first: Move-Item takes any name
                $tmp = Join-Path $LogDir 'monitor.lnk'
                try {
                    New-Shortcut $tmp (Join-Path $Dir 'rk-monitor.exe') '' 'CPU, GPU and NPU use and the temperatures'
                    Move-Item -LiteralPath $tmp -Destination $new -Force
                    Remove-Item -LiteralPath $l.FullName -Force
                    Say "desktop: $($l.Name) -> $(Split-Path -Leaf $new)"
                } catch { Say "  $($l.Name): $($_.Exception.Message)"; $script:NotMoved = $true }
            }
        }
    }
}

# The old logs beside the new ones; a log that is there already wins.
function Move-OldLogs {
    if (-not (Test-Path -LiteralPath $OldLogDir)) { return }
    foreach ($f in @(Get-ChildItem -LiteralPath $OldLogDir -File -ErrorAction SilentlyContinue)) {
        $to = Join-Path $LogDir $f.Name
        if (Test-Path -LiteralPath $to) { $to = Join-Path $LogDir "old-$($f.Name)" }
        Move-Item -LiteralPath $f.FullName -Destination $to -Force -ErrorAction SilentlyContinue
    }
    Remove-Item -LiteralPath $OldLogDir -Recurse -Force -ErrorAction SilentlyContinue
}

# Maskrom Studio 0.4's woa-firstboot.ps1, which is running FirstBoot, takes
# its step for done when there is a task in \RK3576\, and runs it three times
# when there is none; its desktop folder comes after this step.
function Test-OldMaskrom {
    $f = Join-Path $env:SystemRoot 'Setup\Scripts\woa-firstboot.ps1'
    if (-not (Test-Path -LiteralPath $f)) { return $false }
    $t = [IO.File]::ReadAllText($f)
    return ($t.Contains("-TaskPath '$OldTaskPath'") -and -not $t.Contains($TaskPath))
}

function Set-MoveTask {
    $a = New-ScheduledTaskAction -Execute 'powershell.exe' `
           -Argument "-NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File `"$(Join-Path $Dir 'setup\rk3576-setup.ps1')`" -Action ClearOldNames"
    $t = New-ScheduledTaskTrigger -AtStartup
    $t.Delay = 'PT1M'
    $p = New-ScheduledTaskPrincipal -UserId 'SYSTEM' -LogonType ServiceAccount -RunLevel Highest
    $s = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries -ExecutionTimeLimit (New-TimeSpan -Minutes 10)
    Register-ScheduledTask -TaskPath $OldTaskPath -TaskName $MoveTask -Action $a -Trigger $t -Principal $p -Settings $s `
        -Description 'Moves what is left of the RK3576 tools to Rockchip Tools at the next start, then deletes itself.' -Force | Out-Null
    Say "task: $OldTaskPath$MoveTask, at the next start"
}

# Nothing here fails an install: what does not move now moves at the next start.
function Clear-OldNames([bool]$Later = $false) {
    $script:NotMoved = $false
    try { Set-OldDirLink } catch { Say "${OldDir}: $($_.Exception.Message)"; $script:NotMoved = $true }
    try { Rename-TimeSync } catch { Say "  $($_.Exception.Message)" }
    try { Rename-DesktopFolder } catch { Say "  $($_.Exception.Message)"; $script:NotMoved = $true }
    try { Move-OldLogs } catch { Say "  $($_.Exception.Message)" }
    try {
        if (-not $script:NotMoved -and -not $Later) { Remove-OldTasks } else { Set-MoveTask; Remove-OldTasks -KeepMove }
    } catch { Say "  $($_.Exception.Message)" }
}

function Complete-Setup([bool]$Later = $false) {
    Set-MachineRegistry
    Set-NpuPath
    Set-NpuAccess
    Set-Shortcuts
    Set-LogonTask
    Set-CounterTask
    Invoke-Counters @('-Force')
    Invoke-BrowserGpu 'Install'
    Clear-OldNames $Later
    Remove-HklmValue $Base FirstBootPending
}

# Every user's own rk-monitor state: loaded hives in HKEY_USERS, and the
# profiles that are not loaded, through their NTUSER.DAT.
function Remove-UserState {
    $ErrorActionPreference = 'Continue'
    $done = @{}
    $users = Get-ChildItem Registry::HKEY_USERS -ErrorAction SilentlyContinue |
             Where-Object { $_.PSChildName -match '^S-1-5-21-[\d-]+$' }
    foreach ($u in $users) {
        $root = "Registry::HKEY_USERS\$($u.PSChildName)"
        Remove-Item -Path "$root\Software\RK3576" -Recurse -Force -ErrorAction SilentlyContinue
        Remove-ItemProperty -Path "$root\Software\Microsoft\Windows\CurrentVersion\Run" -Name $RunName, $OldRunName -ErrorAction SilentlyContinue
        $done[$u.PSChildName] = $true
    }
    $plist = 'SOFTWARE\Microsoft\Windows NT\CurrentVersion\ProfileList'
    $pk = $Hklm.OpenSubKey($plist)
    $sids = if ($pk) { try { @($pk.GetSubKeyNames()) } finally { $pk.Close() } } else { @() }
    foreach ($sid in $sids) {
        if ($sid -notmatch '^S-1-5-21-' -or $done[$sid]) { continue }
        $pp = Get-HklmValue "$plist\$sid" ProfileImagePath
        if (-not $pp) { continue }
        $hive = Join-Path ([Environment]::ExpandEnvironmentVariables($pp)) 'NTUSER.DAT'
        if (-not (Test-Path $hive)) { continue }
        & $Reg load HKU\RK3576TMP "$hive" 2>&1 | Out-Null
        if ($LASTEXITCODE -ne 0) { continue }
        & $Reg delete HKU\RK3576TMP\Software\RK3576 /f 2>&1 | Out-Null
        foreach ($n in $RunName, $OldRunName) { & $Reg delete HKU\RK3576TMP\Software\Microsoft\Windows\CurrentVersion\Run /v $n /f 2>&1 | Out-Null }
        [GC]::Collect()
        & $Reg unload HKU\RK3576TMP 2>&1 | Out-Null
    }
    Say 'per-user settings removed'
}

function Start-AsUser {
    # explorer.exe starts it in the signed-in user's normal, not elevated, token
    $exe = Join-Path $Dir 'rk-monitor.exe'
    try { Start-Process -FilePath (Join-Path $env:SystemRoot 'explorer.exe') -ArgumentList "`"$exe`"" } catch { Say "start: $($_.Exception.Message)" }
}

# dot-sourced (tests\charsiu-cli.tests.ps1): the functions only
if ($MyInvocation.InvocationName -eq '.') { return }

New-Item -ItemType Directory -Force -Path $LogDir | Out-Null
if (-not $Action) { Write-Output 'rk3576-setup.ps1 -Action Install|FirstBoot|Uninstall|NpuAccess|NpuAccessRemove|ClearOldNames'; exit 2 }
if (-not (Test-Admin)) { Say 'needs to run as administrator (or SYSTEM)'; exit 1 }
Say "--- $Action"

switch ($Action) {
    'Install' {
        if (-not $Source -or -not (Test-Path (Join-Path $Source 'rk-monitor.exe'))) {
            Say "no rk-monitor.exe in '$Source'"; exit 1
        }
        # The program Rockchip Tools (gahingwoo/rockchip-tools) lies in the same
        # folder and brings all of this itself. Install would delete it.
        if (Test-Path -LiteralPath (Join-Path $Dir 'app.json')) {
            Say 'the program Rockchip Tools is installed; it has the monitor and the NPU tools. Nothing was changed'
            exit 4
        }
        $Source = (Resolve-Path $Source).Path
        Stop-Tools
        Remove-Tree $Dir
        Copy-Item -Path $Source -Destination $Dir -Recurse -Force
        Say "files: $Source -> $Dir"
        Complete-Setup
        if (-not $NoStart) { Start-AsUser }
        Say 'installed'
    }
    'FirstBoot' {
        if (-not (Test-Path (Join-Path $Dir 'rk-monitor.exe'))) { Say "no $Dir"; exit 1 }
        Complete-Setup (Test-OldMaskrom)
        Say 'first boot done'
    }
    'ClearOldNames' { Clear-OldNames }
    'NpuAccess' { Set-NpuAccess }
    'NpuAccessRemove' { Remove-NpuAccess }
    'Uninstall' {
        Stop-Tools
        Remove-NpuAccess
        Remove-NpuPath
        Invoke-Counters @('-Remove')
        Invoke-BrowserGpu 'Uninstall'
        foreach ($n in $TaskName, $LogonTask) {
            Unregister-ScheduledTask -TaskPath $TaskPath -TaskName $n -Confirm:$false -ErrorAction SilentlyContinue
        }
        Remove-TaskFolder $TaskPath
        Remove-OldTasks
        Remove-Item $Menu -Recurse -Force -ErrorAction SilentlyContinue
        Remove-OldMenus
        # the monitor's shortcut in Maskrom Studio's desktop folder; the rest there is not ours
        foreach ($n in "Tools\Rockchip Monitor.lnk", "$ZhTools\Rockchip $ZhMonitor.lnk") {
            Remove-Item -LiteralPath (Join-Path ([Environment]::GetFolderPath('CommonDesktopDirectory')) "Rockchip $n") -Force -ErrorAction SilentlyContinue
        }
        Remove-HklmValue $RunKey $RunName
        Remove-HklmValue $RunKey $OldRunName
        Remove-HklmKey $Base
        Remove-HklmKey $Arp
        # what an earlier version wrote from the x86 powershell.exe of Windows 10 on Arm
        Remove-HklmKey 'SOFTWARE\WOW6432Node\RK3576'
        Remove-HklmKey 'SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\RK3576Tools'
        Remove-UserState
        Remove-Tree $OldDir
        Remove-Tree "$OldDir.old"
        Remove-Tree $Dir
        Say 'removed'
        # the log last, with its folder
        Remove-Item $LogDir, $OldLogDir -Recurse -Force -ErrorAction SilentlyContinue
    }
}
exit 0
