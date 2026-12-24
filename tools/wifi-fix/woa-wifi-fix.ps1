# woa-wifi-fix.ps1 - "Fix Wi-Fi" on a Rockchip board: finds the Wi-Fi chip,
# says what keeps it from working, puts it right and checks the result.
#
# It looks for: no driver, a disabled device, missing or damaged firmware
# files, a device that did not start, a stopped WLAN service, a radio that is
# off (airplane mode). The files come from install-firmware.ps1 (a USB stick,
# GitHub, jsDelivr; the pins and the addresses are only there). Only the Wi-Fi
# device is restarted, and only when it is not running: a second start of a
# chip that already runs its firmware has not been tried. Restarting Windows
# is asked for when that was not enough.
#
#   -Check          only look, change nothing (needs no administrator)
#   -Quiet          no message box and no question, the result as text
#   -Json           no message box and no question, stdout is one JSON object
#                   (ASCII, \u escapes)
#   -JsonFile PATH  write that object to PATH as well (for a caller that
#                   starts this elevated and cannot read its output)
#   -Dir PATH       a folder with the firmware files, instead of the drives
#   -Lang en|zh-CN  the message's language (default: Windows' own)
#
# Exit codes:  0 Wi-Fi works ("ok" or "fixed")
#              1 not fixed ("device-error", "service-off", "radio-off", "error")
#              2 firmware files missing and no source reachable ("files-missing")
#              3 Windows has to be restarted ("restart")
#              4 nothing this can install ("no-chip", "no-driver", "driver-missing")
#              5 administrator rights needed ("need-admin")
#              6 the device runs, but no network was found ("no-networks")
#              7 -Check: something to fix ("needs-fix", see "found")
#
# Without -Quiet and -Json it asks for administrator rights itself. Log:
# %WINDIR%\Logs\woa-wifi-fix.log, without network names and addresses.
#
# Windows PowerShell 5.1; saved with a UTF-8 BOM (the Chinese text).
#
# Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
# SPDX-License-Identifier: GPL-2.0-only
param(
    [switch] $Check,
    [switch] $Quiet,
    [switch] $Json,
    [string] $JsonFile = '',
    [string] $Dir = '',
    [ValidateSet('', 'en', 'zh-CN')] [string] $Lang = '',
    # The tests' stand-ins for the functions below; dot-sourced before anything runs.
    [string] $TestHooks = ''
)
$ErrorActionPreference = 'Continue'
$ProgressPreference = 'SilentlyContinue'
$Silent = $Quiet -or $Json

# From an x86 PowerShell (Windows 10 on Arm may start one) the registry, System32 and pnputil are
# not the real ones: the native PowerShell does the work.
$native = Join-Path "$env:WINDIR" 'Sysnative\WindowsPowerShell\v1.0\powershell.exe'
if (-not $TestHooks -and -not [Environment]::Is64BitProcess -and (Test-Path -LiteralPath $native)) {
    $again = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $PSCommandPath)
    foreach ($k in $PSBoundParameters.Keys) {
        $v = $PSBoundParameters[$k]
        if ($v -is [switch]) { if ($v) { $again += "-$k" } } else { $again += "-$k", $v }
    }
    & $native @again
    exit $LASTEXITCODE
}

if (-not $Lang) { $Lang = if ((Get-UICulture).Name -like 'zh*') { 'zh-CN' } else { 'en' } }
function T($en, $cn) { if ($Lang -eq 'zh-CN') { $cn } else { $en } }

$LogDir = Join-Path "$env:WINDIR" 'Logs'
$DriversDoc = T 'https://github.com/gahingwoo/woa-rockchip/blob/main/docs/update.md' 'https://github.com/gahingwoo/woa-rockchip/blob/main/docs/update.zh-CN.md'

# Chips by hardware ID. Chip: what install-firmware.ps1 -Chip takes, '' when this
# package has no driver for it; Infs: our drivers' INF names.
$Chips = @(
    @{ Match = 'SD\\VID_02D0&PID_(A9BF|4345)&FN_1'; Name = 'BCM43456'; Chip = '43456'; Infs = @('bcmwlwifi', 'bcmwlwdi') }
    @{ Match = 'SD\\VID_02D0&PID_AAE[78]&FN_1'; Name = 'BCM43752'; Chip = '43752'; Infs = @('bcmwlwifi', 'bcmwlwdi') }
    @{ Match = 'SD\\VID_02D0&PID_A9A6&FN_1'; Name = 'BCM43430'; Chip = '43430'; Infs = @('bcmwlwifi', 'bcmwlwdi') }
    @{ Match = 'PCI\\VEN_10EC&DEV_B852'; Name = 'RTL8852BE'; Chip = '8852b'; Infs = @('rtw8852bewifi') }
    @{ Match = 'USB\\VID_A69C&PID_'; Name = 'AIC8800'; Chip = ''; Infs = @() }
)
# Registry values the drivers write; none of them holds a network name, a key or an address.
$DriverValues = 'FwState', 'LastStep', 'PrevStep', 'FileStatus', 'FileMissing', 'ClmMissing', 'LastError', 'LastSdStatus',
    'FwFileVersion', 'ProbeState', 'FwFile', 'FwVersion'

# ---------------------------------------------------------------------------
# What touches Windows, each in a function of its own (-TestHooks replaces them)
# ---------------------------------------------------------------------------

function Test-Admin {
    $p = New-Object Security.Principal.WindowsPrincipal([Security.Principal.WindowsIdentity]::GetCurrent())
    return $p.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}

function Get-Devices {
    Get-CimInstance Win32_PnPEntity -ErrorAction SilentlyContinue | Where-Object { $_.Present -ne $false } | ForEach-Object {
        [pscustomobject]@{ InstanceId = $_.PNPDeviceID; Code = [int]$_.ConfigManagerErrorCode; Service = [string]$_.Service }
    }
}

function Get-DriverValues([string] $InstanceId) {
    $k = Get-Item -LiteralPath "HKLM:\SYSTEM\CurrentControlSet\Enum\$InstanceId\Device Parameters" -ErrorAction SilentlyContinue
    $o = [ordered]@{}
    if ($k) { foreach ($n in $DriverValues) { $v = $k.GetValue($n); if ($null -ne $v) { $o[$n] = if ($v -is [int]) { '0x{0:X8}' -f $v } else { [string]$v } } } }
    return $o
}

# pnputil can wait for ever on a driver that does not come back: 60 seconds, then $null.
function Invoke-Pnputil([string] $Arguments) {
    $p = Start-Process -FilePath (Join-Path $env:WINDIR 'System32\pnputil.exe') -ArgumentList $Arguments -PassThru -WindowStyle Hidden
    $null = $p.Handle
    if (-not $p.WaitForExit(60000)) { return $null }
    return $p.ExitCode
}

function Get-StagedInfs([string[]] $Infs) {
    foreach ($i in $Infs) {
        Get-ChildItem -LiteralPath (Join-Path $env:WINDIR 'System32\DriverStore\FileRepository') -Directory -Filter "$i.inf_*" -ErrorAction SilentlyContinue |
            Sort-Object LastWriteTime -Descending | Select-Object -First 1 | ForEach-Object { Join-Path $_.FullName "$i.inf" }
    }
}

function Get-FirmwareScript {
    foreach ($f in @((Join-Path $PSScriptRoot 'install-firmware.ps1'), (Join-Path $PSScriptRoot 'woa-wifi-firmware.ps1'),
                     (Join-Path "$env:WINDIR" 'Setup\Scripts\woa-wifi-firmware.ps1'))) {
        # One from before this script has no -List, and only GitHub.
        if ((Test-Path -LiteralPath $f) -and (Select-String -LiteralPath $f -Pattern '\[switch\] \$List' -Quiet)) { return $f }
    }
}

function Invoke-FirmwareScript([string[]] $Arguments) {
    $exe = (Get-Process -Id $PID).Path
    & $exe -NoProfile -ExecutionPolicy Bypass -File $FirmwareScript @Arguments 2>&1 | ForEach-Object { "$_" }
}

function Get-WlanService { Get-Service WlanSvc -ErrorAction SilentlyContinue | Select-Object Status, StartType }
function Start-WlanService {
    if ((Get-WlanService).StartType -ne 'Automatic') { Set-Service WlanSvc -StartupType Automatic }
    Start-Service WlanSvc -ErrorAction Stop
}

# Counts up at every start of Windows; the clock of a board without a battery cannot tell that.
function Get-BootId {
    (Get-ItemProperty 'HKLM:\SYSTEM\CurrentControlSet\Control\Session Manager\Memory Management\PrefetchParameters' -ErrorAction SilentlyContinue).BootId
}

$WlanSource = @'
using System;
using System.Runtime.InteropServices;
public static class WoaWlan {
    [DllImport("wlanapi.dll")] static extern int WlanOpenHandle(uint v, IntPtr r, out uint n, out IntPtr h);
    [DllImport("wlanapi.dll")] static extern int WlanCloseHandle(IntPtr h, IntPtr r);
    [DllImport("wlanapi.dll")] static extern void WlanFreeMemory(IntPtr p);
    [DllImport("wlanapi.dll")] static extern int WlanEnumInterfaces(IntPtr h, IntPtr r, out IntPtr list);
    [DllImport("wlanapi.dll")] static extern int WlanScan(IntPtr h, ref Guid g, IntPtr ssid, IntPtr ie, IntPtr r);
    [DllImport("wlanapi.dll")] static extern int WlanGetAvailableNetworkList(IntPtr h, ref Guid g, uint flags, IntPtr r, out IntPtr list);
    [DllImport("wlanapi.dll")] static extern int WlanQueryInterface(IntPtr h, ref Guid g, int op, IntPtr r, out int size, out IntPtr data, IntPtr type);
    [DllImport("wlanapi.dll")] static extern int WlanSetInterface(IntPtr h, ref Guid g, int op, int size, int[] data, IntPtr r);
    static IntPtr Open() { uint n; IntPtr h; return WlanOpenHandle(2, IntPtr.Zero, out n, out h) == 0 ? h : IntPtr.Zero; }
    // Is the interface there?
    public static bool Has(Guid g) {
        IntPtr h = Open(), l; if (h == IntPtr.Zero) return false;
        try {
            if (WlanEnumInterfaces(h, IntPtr.Zero, out l) != 0) return false;
            try {
                int n = Marshal.ReadInt32(l);
                for (int i = 0; i < n; i++) {   // GUID, 256 characters, state: 532 bytes
                    byte[] b = new byte[16]; Marshal.Copy(new IntPtr(l.ToInt64() + 8 + i * 532), b, 0, 16);
                    if (new Guid(b) == g) return true;
                }
                return false;
            } finally { WlanFreeMemory(l); }
        } finally { WlanCloseHandle(h, IntPtr.Zero); }
    }
    // 0 on, 1 switched off in software (airplane mode), 2 off by a switch, -1 not known. On = true switches it on first.
    public static int Radio(Guid g, bool on) {
        IntPtr h = Open(), d; int size; if (h == IntPtr.Zero) return -1;
        try {
            if (WlanQueryInterface(h, ref g, 4, IntPtr.Zero, out size, out d, IntPtr.Zero) != 0) return -1;
            int state = 0;
            try {
                int n = Marshal.ReadInt32(d);
                for (int i = 0; i < n && 4 + (i + 1) * 12 <= size; i++) {
                    int phy = Marshal.ReadInt32(d, 4 + i * 12), soft = Marshal.ReadInt32(d, 8 + i * 12), hard = Marshal.ReadInt32(d, 12 + i * 12);
                    if (hard == 2) state = 2;
                    else if (soft == 2) {
                        if (on && WlanSetInterface(h, ref g, 4, 12, new int[] { phy, 1, 0 }, IntPtr.Zero) == 0) continue;
                        if (state == 0) state = 1;
                    }
                }
            } finally { WlanFreeMemory(d); }
            return state;
        } finally { WlanCloseHandle(h, IntPtr.Zero); }
    }
    public static int Scan(Guid g) {
        IntPtr h = Open(); if (h == IntPtr.Zero) return -1;
        try { return WlanScan(h, ref g, IntPtr.Zero, IntPtr.Zero, IntPtr.Zero); } finally { WlanCloseHandle(h, IntPtr.Zero); }
    }
    // How many networks Windows knows of now; -5: not allowed (Windows 11 24H2 with location services off); -1: other error.
    public static int Count(Guid g) {
        IntPtr h = Open(), l; if (h == IntPtr.Zero) return -1;
        try {
            int rc = WlanGetAvailableNetworkList(h, ref g, 0, IntPtr.Zero, out l);
            if (rc != 0) return rc == 5 ? -5 : -1;
            try { return Marshal.ReadInt32(l); } finally { WlanFreeMemory(l); }
        } finally { WlanCloseHandle(h, IntPtr.Zero); }
    }
}
'@
function Get-WlanGuid([string] $InstanceId) {
    if (-not ('WoaWlan' -as [type])) { Add-Type -TypeDefinition $WlanSource }
    $a = Get-NetAdapter -IncludeHidden -ErrorAction SilentlyContinue | Where-Object { $_.PnPDeviceID -eq $InstanceId } | Select-Object -First 1
    if ($a -and [WoaWlan]::Has([guid]$a.InterfaceGuid)) { return [guid]$a.InterfaceGuid }
}
function Get-Radio($Guid) { [WoaWlan]::Radio($Guid, $false) }
function Set-RadioOn($Guid) { $null = [WoaWlan]::Radio($Guid, $true); Start-Sleep -Seconds 2; [WoaWlan]::Radio($Guid, $false) }
function Start-Scan($Guid) { $null = [WoaWlan]::Scan($Guid) }
function Get-NetworkCount($Guid) { [WoaWlan]::Count($Guid) }
function Wait-Seconds([int] $n) { Start-Sleep -Seconds $n }

# $true when the user wants Windows restarted now.
function Show-Result([string] $Text, [string] $Icon, [bool] $AskRestart) {
    Add-Type -AssemblyName System.Windows.Forms
    # Current buttons, and not stretched as a picture above 100% scaling: before the first window.
    try { (Add-Type -Name Dpi -Namespace Woa -PassThru -MemberDefinition '[DllImport("user32.dll")] public static extern bool SetProcessDPIAware();')::SetProcessDPIAware() | Out-Null } catch {}
    [System.Windows.Forms.Application]::EnableVisualStyles()
    $r = [System.Windows.Forms.MessageBox]::Show($Text, (T 'Fix Wi-Fi' '修复 Wi-Fi'), $(if ($AskRestart) { 'YesNo' } else { 'OK' }), $Icon)
    return ($AskRestart -and $r -eq 'Yes')
}
function Restart-Windows { & (Join-Path $env:WINDIR 'System32\shutdown.exe') /r /t 5 }

if ($TestHooks) { . $TestHooks }

# ---------------------------------------------------------------------------
# The log, the result
# ---------------------------------------------------------------------------

$LogFile = Join-Path $LogDir 'woa-wifi-fix.log'
$StateFile = Join-Path $LogDir 'woa-wifi-fix.last'
function Say([string] $s) {
    try { Add-Content -LiteralPath $LogFile -Value "$(Get-Date -Format 'yyyy-MM-dd HH:mm:ss') $s" -Encoding UTF8 -ErrorAction Stop } catch { }
    if ($Quiet -and -not $Json) { [Console]::Out.WriteLine($s) } elseif (-not $Silent) { Write-Host $s }
}

$R = [ordered]@{
    schema = 1; status = ''; exitCode = 1; chip = $null; driver = $null; problemCode = $null
    networks = $null; restartNeeded = $false; found = @(); done = @(); missingFiles = @(); folder = $null; stickFolder = $null
    driverValues = [ordered]@{}; message = $null; log = $LogFile
}
$Codes = @{ 'ok' = 0; 'fixed' = 0; 'files-missing' = 2; 'restart' = 3; 'no-chip' = 4; 'no-driver' = 4; 'driver-missing' = 4
            'need-admin' = 5; 'no-networks' = 6; 'needs-fix' = 7 }
$FoundText = @{
    'driver-missing' = @('The Wi-Fi driver was not installed on the device.', 'Wi-Fi 设备没有安装驱动。')
    'device-disabled' = @('The Wi-Fi device was disabled.', 'Wi-Fi 设备被禁用。')
    'files-missing' = @('The Wi-Fi firmware files were missing or damaged.', 'Wi-Fi 固件文件缺失或损坏。')
    'device-error' = @('The Wi-Fi device had not started.', 'Wi-Fi 设备没有启动。')
    'service-off' = @('The WLAN service was not running.', 'WLAN 服务没有运行。')
    'radio-off' = @('The Wi-Fi radio was off (airplane mode).', 'Wi-Fi 无线电已关闭（飞行模式）。')
}

function Complete([string] $Status) {
    $R.status = $Status
    $R.exitCode = if ($Codes.ContainsKey($Status)) { $Codes[$Status] } else { 1 }
    $R.restartNeeded = $Status -eq 'restart'
    $chip = $R.chip
    $logHint = T "Details: $LogFile" "详细信息：$LogFile"
    $main = switch ($Status) {
        'ok' { T "Wi-Fi works ($chip). Nothing needed fixing." "Wi-Fi 工作正常（$chip），没有需要修复的地方。" }
        'fixed' { T "Wi-Fi works again ($chip)." "Wi-Fi 已修复（$chip）。" }
        'needs-fix' { T "Wi-Fi ($chip) needs fixing. Run Fix Wi-Fi." "Wi-Fi（$chip）需要修复。请运行“修复 Wi-Fi”。" }
        'restart' { T 'Restart Windows to finish. Wi-Fi starts after that.' '需要重启 Windows 才能完成，重启后 Wi-Fi 会启动。' }
        'no-networks' { T "The Wi-Fi device runs ($chip), but it found no network. Check the antenna and the distance to the router." "Wi-Fi 设备工作正常（$chip），但没有搜到任何网络。请检查天线以及与路由器的距离。" }
        'files-missing' {
            $names = $R.missingFiles -join "`r`n    "
            (T "Firmware files of the $chip are missing, and no server could be reached:`r`n    $names" "缺少 $chip 的固件文件，并且连不上任何下载服务器：`r`n    $names") + "`r`n`r`n" +
            (T "Connect a network cable and run Fix Wi-Fi again." '请插上网线，再运行一次“修复 Wi-Fi”。') + "`r`n" +
            (T "Or download the files on another computer, copy them to a USB stick (its top folder or a folder `"$($R.stickFolder)`"), plug it in and run Fix Wi-Fi again. The links are in the log." "或者在另一台电脑上下载这些文件，复制到 U 盘（根目录或“$($R.stickFolder)”文件夹），插上后再运行一次“修复 Wi-Fi”。下载链接在日志里。") + "`r`n" +
            (T "Windows reads them from:`r`n    $($R.folder)" "Windows 从这里读取：`r`n    $($R.folder)") + "`r`n" + $logHint
        }
        'no-chip' { T "No Wi-Fi chip was found. On the TaishanPi 3M and the CM5-IO, turn on `"SDIO Wi-Fi`" in the firmware settings (UEFI)." '没有找到 Wi-Fi 芯片。TaishanPi 3M 和 CM5-IO 请在固件设置（UEFI）里打开“SDIO Wi-Fi”。' }
        'no-driver' { T "This board's Wi-Fi chip ($chip) has no driver for this Windows. Use a network cable or a USB Wi-Fi adapter." "这块开发板的 Wi-Fi 芯片（$chip）在此版本的 Windows 上没有驱动。请使用网线或 USB 无线网卡。" }
        'driver-missing' { T "The driver of the $chip is not installed on this Windows. Install the driver package:`r`n$DriversDoc" "此 Windows 没有安装 $chip 的驱动。请安装驱动包：`r`n$DriversDoc" }
        'need-admin' { T 'Administrator rights are needed; nothing was changed.' '需要管理员权限，未做任何修改。' }
        'radio-off' { T 'Wi-Fi is switched off and could not be switched on. Turn off airplane mode and turn on Wi-Fi in Settings.' 'Wi-Fi 处于关闭状态，并且无法打开。请在“设置”中关闭飞行模式并打开 Wi-Fi。' }
        'service-off' { (T 'The WLAN service (WlanSvc) could not be started.' '无法启动 WLAN 服务（WlanSvc）。') + "`r`n" + $logHint }
        'device-error' { (T "The Wi-Fi device ($chip) does not start (code $($R.problemCode)). Run Collect diagnostics and send us the report." "Wi-Fi 设备（$chip）无法启动（代码 $($R.problemCode)）。请运行“收集诊断信息”并把报告发给我们。") + "`r`n" + $logHint }
        default { (T 'Wi-Fi could not be fixed.' '无法修复 Wi-Fi。') + "`r`n" + $logHint }
    }
    if ($R.found.Count) {
        $main += "`r`n`r`n" + (T 'Found:' '发现的问题：') + "`r`n" + (($R.found | ForEach-Object { '- ' + (T $FoundText[$_][0] $FoundText[$_][1]) }) -join "`r`n")
    }
    if ($Status -in 'files-missing', 'needs-fix' -and (Get-Date).Year -lt 2026) { $main += "`r`n`r`n" + (T "The clock is wrong ($(Get-Date -Format 'yyyy-MM-dd')): downloads need the right date." "系统时间不对（$(Get-Date -Format 'yyyy-MM-dd')）：下载需要正确的日期。") }
    if ($null -eq $R.networks -and $Status -in 'ok', 'fixed') { $main += "`r`n`r`n" + (T 'The networks were not counted: Windows hides them while location services are off.' '没有统计网络数量：关闭定位服务时 Windows 不提供网络列表。') }
    $R.message = $main
    Say "result: $Status (exit $($R.exitCode)); found: $($R.found -join ', '); done: $($R.done -join ', '); code $($R.problemCode); networks $($R.networks)"
    if (-not $Check -and $Status -ne 'need-admin') {
        try { if ($Status -eq 'restart') { Set-Content -LiteralPath $StateFile -Value "$(Get-BootId)" -ErrorAction Stop } else { Remove-Item -LiteralPath $StateFile -Force -ErrorAction SilentlyContinue } } catch { }
    }
    if ($Json -or $JsonFile) {
        $text = $R | ConvertTo-Json -Depth 5 -Compress
        $text = [regex]::Replace($text, '[^\x00-\x7f]', { param($m) '\u{0:x4}' -f [int][char]$m.Value })
        if ($JsonFile) { try { [IO.File]::WriteAllText($JsonFile, $text) } catch { Say "$JsonFile not written: $($_.Exception.Message)" } }
        if ($Json) { [Console]::Out.WriteLine($text) }
    }
    if ($Quiet -and -not $Json) { Write-Output $main }
    if (-not $Silent) {
        $icon = if ($R.exitCode -eq 0) { 'Information' } else { 'Warning' }
        $text = if ($Status -eq 'restart') { $main + "`r`n`r`n" + (T 'Restart Windows now?' '现在重启 Windows 吗？') } else { $main }
        if (Show-Result $text $icon ($Status -eq 'restart')) { Restart-Windows }
    }
    exit $R.exitCode
}

function Find-Wifi {
    $all = @(Get-Devices)
    # A chip we have a driver for first.
    foreach ($c in $Chips) {
        $d = $all | Where-Object { $_.InstanceId -match ('^' + $c.Match) } | Select-Object -First 1
        if ($d) { return [pscustomobject]@{ Chip = $c; Device = $d } }
    }
}
# The device as it is now; waits up to $Seconds for it to run.
function Update-Device([int] $Seconds = 0) {
    for ($i = 0; ; $i += 2) {
        $n = Get-Devices | Where-Object { $_.InstanceId -eq $script:Dev.InstanceId } | Select-Object -First 1
        if ($n) { $script:Dev = $n }
        if (($n -and $n.Code -eq 0) -or $i -ge $Seconds) { break }
        Wait-Seconds 2
    }
    $R.problemCode = $script:Dev.Code
    $R.driver = $script:Dev.Service
}
function Add-Found([string] $Id) { $R.found += $Id; Say "found: $($FoundText[$Id][0])" }

# ---------------------------------------------------------------------------
# The work
# ---------------------------------------------------------------------------

if (-not $Check -and -not (Test-Admin)) {
    if ($Silent) { Complete 'need-admin' }
    $a = '-NoProfile -ExecutionPolicy Bypass -File "' + $PSCommandPath + '" -Lang ' + $Lang
    # A path that ends in \ would take the closing quote with it.
    if ($Dir) { $a += ' -Dir "' + $Dir.TrimEnd('\') + $(if ($Dir -match '^[A-Za-z]:\\?$') { '\.' }) + '"' }
    if ($JsonFile) { $a += ' -JsonFile "' + $JsonFile + '"' }
    try { $p = Start-Process -FilePath powershell.exe -Verb RunAs -ArgumentList $a -PassThru -Wait -ErrorAction Stop; exit $p.ExitCode }
    catch { Complete 'need-admin' }
}

Say "woa-wifi-fix.ps1$(if ($Check) { ' -Check' }): looking for the Wi-Fi chip"
$wifi = Find-Wifi
if (-not $wifi) { Complete 'no-chip' }
$Dev = $wifi.Device
$R.chip = $wifi.Chip.Name
Update-Device
$R.driverValues = Get-DriverValues $Dev.InstanceId
Say "$($R.chip), driver '$($Dev.Service)', code $($Dev.Code)"
foreach ($k in $R.driverValues.Keys) { Say "  $k = $($R.driverValues[$k])" }

$haveDriver = [bool]$Dev.Service -and $Dev.Code -notin 1, 18, 28, 39, 52
if (-not $wifi.Chip.Chip -and -not $haveDriver) { Complete 'no-driver' }
if (-not $haveDriver) {
    Add-Found 'driver-missing'
    $infs = @(Get-StagedInfs $wifi.Chip.Infs)
    if (-not $infs) { Complete 'driver-missing' }
}
if ($Dev.Code -eq 22) { Add-Found 'device-disabled' }
elseif ($haveDriver -and $Dev.Code -ne 0) { Add-Found 'device-error' }

# The files. A device that runs has read files it can use, whichever they are: they stay.
$fw = $null
if ($Dev.Code -ne 0 -and $wifi.Chip.Chip) {
    $FirmwareScript = Get-FirmwareScript
    if (-not $FirmwareScript) { Say 'install-firmware.ps1 (with -List) is not beside this script' }
    else {
        $list = { try { (Invoke-FirmwareScript @('-Chip', $wifi.Chip.Chip, '-List') | Select-Object -Last 1) | ConvertFrom-Json } catch { Say "-List: $($_.Exception.Message)" } }
        $fw = & $list
        if (-not $fw) { Say 'the state of the firmware files could not be read' }
        else {
            $R.folder = $fw.folder; $R.stickFolder = $fw.stickFolder
            $gone = @($fw.files | Where-Object { -not $_.ok })
            $R.missingFiles = @($gone | Where-Object { $_.required } | ForEach-Object { $_.name })
            if ($R.missingFiles.Count) { Add-Found 'files-missing' }
            if ($gone.Count -and -not $Check) {
                Say "getting $(($gone | ForEach-Object { $_.name }) -join ', ')"
                $a = @('-Chip', $wifi.Chip.Chip)
                if ($Dir) { $a += '-LocalDir', $Dir }
                Invoke-FirmwareScript $a | ForEach-Object { Say "  $_" }
                $fw = & $list
                $gone = @($fw.files | Where-Object { -not $_.ok -and $_.required })
                if (-not $fw -or $gone.Count) {
                    foreach ($g in $gone) { Say "  link: $($g.urls -join ' or ') (SHA-256 $($g.sha256))" }
                    if ($gone.Count) { $R.missingFiles = @($gone | ForEach-Object { $_.name }) }
                    Complete 'files-missing'
                }
                if ($R.missingFiles.Count) { $R.done += 'files-installed'; $R.missingFiles = @() }
            }
        }
    }
}

$pending = $false
function Invoke-Device([string] $Arguments, [string] $Done) {
    $rc = Invoke-Pnputil $Arguments
    Say "pnputil $(($Arguments -split ' ')[0]): $(if ($null -eq $rc) { 'no answer after 60 s' } else { "exit $rc" })"
    if ($null -eq $rc -or $rc -eq 3010) { $script:pending = $true }
    if ($null -ne $rc -and $rc -in 0, 3010) { $R.done += $Done }
}
if (-not $Check) {
    if (-not $haveDriver) {
        foreach ($i in $infs) { if (-not $pending) { Invoke-Device "/add-driver `"$i`" /install" 'driver-installed' } }
        Update-Device 20
        $R.done = @($R.done | Select-Object -Unique)
        if (-not $Dev.Service -and -not $pending) { Complete 'driver-missing' }
    }
    if ($Dev.Code -eq 22) { Invoke-Device "/enable-device `"$($Dev.InstanceId)`"" 'device-enabled'; Update-Device 20 }
    if ($Dev.Code -ne 0 -and -not $pending) { Invoke-Device "/restart-device `"$($Dev.InstanceId)`"" 'device-restarted'; Update-Device 20 }
    if ($Dev.Code -ne 0) {
        $R.driverValues = Get-DriverValues $Dev.InstanceId
        foreach ($k in $R.driverValues.Keys) { Say "  $k = $($R.driverValues[$k])" }
        # Windows was restarted for this once already: another restart does not help.
        $last = Get-Content -LiteralPath $StateFile -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($last -and "$(Get-BootId)" -and $last -ne "$(Get-BootId)" -and -not ($R.done -contains 'files-installed')) { Complete 'device-error' }
        Complete 'restart'
    }
}

$svc = Get-WlanService
if ("$($svc.Status)" -ne 'Running') {
    Add-Found 'service-off'
    if (-not $Check) {
        try { Start-WlanService; $R.done += 'service-started' } catch { Say "WlanSvc: $($_.Exception.Message)"; Complete 'service-off' }
    }
}
if ($Check -and $R.found.Count) { Complete 'needs-fix' }

# Windows' WLAN service takes a moment to see a device that has just started.
$guid = $null
for ($i = 0; -not $guid -and $i -lt 10; $i++) { $guid = Get-WlanGuid $Dev.InstanceId; if (-not $guid) { Wait-Seconds 2 } }
if (-not $guid) { Say 'the device runs, but the WLAN service does not list it'; if ($R.done.Count) { Complete 'restart' } else { Complete 'error' } }
$radio = Get-Radio $guid
if ($radio -gt 0) {
    Add-Found 'radio-off'
    if ($Check) { Complete 'needs-fix' }
    if ($radio -eq 1) { $radio = Set-RadioOn $guid }
    if ($radio -gt 0) { Complete 'radio-off' }
    $R.done += 'radio-on'
}
$n = 0
for ($i = 0; $n -eq 0 -and $i -lt 4; $i++) { Start-Scan $guid; Wait-Seconds 5; $n = Get-NetworkCount $guid }
if ($n -ge 0) { $R.networks = $n } else { Say "the networks could not be counted ($n)" }
if ($n -eq 0) { Complete 'no-networks' }
if ($R.found.Count) { Complete 'fixed' } else { Complete 'ok' }
