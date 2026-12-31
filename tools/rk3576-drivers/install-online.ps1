# install-online.ps1 - install.cmd /online: put the driver package for one
# board into this running Windows without starting any of it.
#
#   install-online.ps1 -Board tspi3m|cm5io|rock4d|rk3576|tspi1m|tspi4m|rk3588 [-Optional] [-GpuTable [-Without gpu,video] [-Yes]] [-Keep] [-Window] [-Plan]
#
# 0. Every board: the chip of this computer must be the board's (chip.ps1).
#    Else it stops, exit 3, nothing changed.
#    rk3588 (any other RK3588 board) only, see rk3588.ps1: checks ARM64,
#    Windows 11, administrator, Secure Boot, test signing, the GPU's ACPI
#    device and that no other driver has it, and stops (exit 3, nothing
#    changed) with what to do. Then fetches the GPU firmware first and
#    stops if that fails, and records everything it adds for
#    uninstall-online.ps1 (install.cmd /uninstall rk3588).
#    rk3576 (any other RK3576 board) has the same checks, with the GPU of
#    that SoC and Windows from 19041, and then installs like the RK3576
#    boards with a name: no record, no firmware to fetch. Here too a device
#    that somebody else's driver runs keeps it.
#    -GpuTable (install.cmd /gputable; these two ids only) is for a firmware
#    without the GPU: gputable.ps1 checks the chip, the registers and
#    System32\acpitabl.dat, and stops like the checks above. When every
#    driver is staged, the package's ACPI table is copied to that file as the
#    last step, so the restart that starts the GPU has its driver. The table
#    has the parts the package knows for the chip (GPU, video decoder) and the
#    firmware lacks, less the ones named by -Without (install.cmd /nogpu,
#    /novideo). It says what the table does not do and asks
#    before anything changes; -Yes (/yes) answers that.
#    -Keep (/keep; these two ids only) installs like the last time: with the
#    table and its parts when ours is in place and the firmware still has no
#    GPU, else without. So an update never brings a table by itself.
#    -Window (/window; these two ids only) is for a program that asked its
#    user already: no question, test signing on (then state "restart": only
#    after a restart does this go on) and, for the table, hibernation off, and
#    one last line "##result {...}" (rk3588.ps1, Get-ResultLine).
# 0a. The clock. Windows refuses a driver signed after the time it believes
#    it is ("not within its validity period"), and a board without an RTC
#    battery can be days behind (2026-12-24, TaishanPi 4M, six days). Behind
#    the newest certificate of the package: asks a time server; without an
#    answer it sets the clock to one minute after that certificate was made.
#    The real time is later than that in any case, so the clock is less
#    wrong than before, never ahead, and the next time sync corrects the
#    rest. Stops, with nothing installed, only when it cannot be set.
# 1. Trusts certs\*.cer (Root and TrustedPublisher).
# 2. Stages every driver of boards\<board>.txt (and <board>-optional.txt with
#    -Optional): pnputil /add-driver, never /install. Nothing is loaded now.
# 3. Finds the present devices each staged INF matches (hardware or
#    compatible ID) and marks for reinstall (ConfigFlags |= 0x20,
#    CONFIGFLAG_REINSTALL) the ones with no driver or an older one than the
#    package's DriverVer. The marking runs as SYSTEM, the only account that
#    may write the Enum keys, through a one-shot scheduled task running
#    mark-reinstall.ps1. At the next boot PnP installs them from the store.
#    Never marked: the SD/eMMC hosts (dwcsdhc, dwcmshc), which the running
#    Windows may be booted from (but for one that Windows itself reports as
#    without a driver, code 28). Their packages are staged only. The
#    Ethernet adapter (dwc_eqos, dwc_eqos10) is marked like the others: a
#    remote session ends at the restart anyway. Its old package stays in the
#    store, and the boot check goes back to it when the adapter does not
#    start on the new one.
#    Devices that are not present now (a stored instance in the Enum key,
#    for example the SDIO host while the firmware's SDIO Wi-Fi is off) are
#    matched and marked the same way: a device that comes back keeps its
#    old driver binding, PnP does not choose again unless it is marked.
# 3b. The storage hosts' services (dwcsdhc, dwcmshc): their devices are
#    never marked, so after an online update the service's ImagePath still
#    named the OLD package's .sys in the DriverStore, and every device of
#    that service went on loading it. dwcmshc is one service for two
#    devices, the SD slot and the SDIO host: 2026-11-30, CM5-IO, the SDIO
#    host was reinstalled later, PnP stopped and restarted both controllers
#    on the old 11/25 image and the board died with DPC_WATCHDOG_VIOLATION.
#    So the service's ImagePath is pointed at the .sys of the package just
#    staged (its DriverStore\FileRepository folder, found by the .sys's
#    SHA-256), written as SYSTEM by mark-reinstall.ps1. At the next boot
#    every device of the service loads the new image; nothing is
#    reinstalled and nothing changes before the restart. Only when the
#    image is all that changes: the current ImagePath must be in a package
#    of the same INF, older than this one, and the two INFs must install the
#    same (IDs, service, start type, device settings). What may differ:
#    DriverVer, FeatureScore (only for ranking), the texts, and numbers
#    the new INF sets in the service's Parameters key: those are written
#    before the ImagePath, by the same task. Otherwise it is left alone and
#    says why (an offline install, install.cmd W:\ from WinPE, updates it).
#    The device is not marked instead: a boot disk whose reinstall does not
#    finish does not start Windows (0x7B). Device Manager keeps showing the
#    version of the old INF; verify-bound.log names the file that runs.
#    The way back: undo-storage.cmd in %ProgramData%\RK3576\drivers, run
#    from a WinPE that sees the disk, puts the old values back.
#    On Windows 10 the same task also removes stornvme.inf from the
#    DriverDatabase entry for PCI\CC_010802 when rk3xnvme is in the list,
#    so the NVMe controller takes rk3xnvme (see rk3xnvme's README).
#    On the TaishanPi 4M the same goes for rk3xnvme11 on Windows 11, and the
#    stornvme service, which hangs Windows on the RK3588, is disabled,
#    unless an NVMe drive runs on it now (a patched one).
# 3a. Wi-Fi (bcmwlwdi on Windows 10, bcmwlwifi on Windows 11)
#    or Bluetooth (bcm4345bt) in the list: runs install-firmware.ps1
#    -Chip 43456 (TaishanPi 3M), 43752 (CM5-IO) or 43430 (TaishanPi 1M)
#    in a native PowerShell,
#    once. It fetches the Wi-Fi files and the Bluetooth patchram.
#    The firmware is not redistributable, so it is not in the package: the
#    script downloads it from pinned commits, checks its SHA-256 and keeps
#    files already in place. Without a network it says how to run it later;
#    the drivers are staged anyway.
#    TaishanPi 4M (RK3588): maliwddm runs install-gpu-firmware.ps1
#    (mali_csffw.bin, the G610's firmware) and rtw8852bewifi runs
#    drivers\rtw8852bewifi\install-firmware.ps1 (the RTL8852B files) and
#    rtkbtusb drivers\rtkbtusb\install-firmware.ps1 (the Bluetooth patch), the
#    same way: downloaded from a pinned linux-firmware commit, SHA-256
#    checked.
# 4. Sets up the follow-up check: %ProgramData%\RK3576\drivers gets
#    expected.json (each marked device and the package DriverVer it should
#    be on after the restart, and each staged INF with its IDs and
#    DriverVer, so the check also finds a device that comes back under
#    another instance ID), verify-bound.ps1 and mark-reinstall.ps1, and
#    the SYSTEM task rk3576-drivers-verify runs verify-bound.ps1 at each boot
#    until it removes itself. A device still on its old driver is marked
#    again, once (2026-11-27: PnP selected the new maliwddm and never
#    configured it). See verify-bound.ps1.
# 4a. Audio (csaudiork3x or rk3xi2sbus in the list): a package from before
#    rk3xi2sbus named each SAI's audio child after its MMIO base left the
#    old CSAUDIO\RK&CLTR instances behind as non-present devices, and
#    Windows numbered the new endpoints after them ("Microphone (4- Rockchip
#    I2S Audio (WDM))"). The new instances only exist after the restart, so
#    the boot check removes the old ones and their non-present endpoints
#    and renumbers the endpoint names (verify-bound.ps1 step 2b). This step
#    says which instances are old (non-present with a present one on the
#    same SAI, or present under an old-style ID) and sets the follow-up
#    check up for them, also when no device is marked (install.cmd W:\
#    from WinPE, then install.cmd /online after the first boot).
# 5. Says in one line which drivers stay as they are and why, and asks for
#    a restart. Nothing else is changed.
#
# -Plan does step 3's matching, prints what would be marked and which
# service images would be pointed where, and changes nothing (no certutil,
# pnputil, registry write or scheduled task). CI runs it.
# With -Plan only, for tests: -FakeDevices F.json takes the devices from F
# instead of this Windows ([{"Id", "Name", "Ids": [...], "Present": true or
# false (default true), "Parent" (audio devices and endpoints, step 4a),
# "Driver": null or {"Inf", "Date", "Version"}, "Problem": 28 (without a
# driver), "Service" (rk3588)}]),
# -FakeSystem F.json the facts of the checks ({"Cores", "Gicd"} and, for rk3588 and rk3576, {"Arch", "Admin",
# "SecureBoot", "TestSigning", "Trace": {...}, "GpuClkR88"}) and of
# gputable.ps1 ("Uses": [{"Id", "Start", "Length"}], "Table", "Hibernation"),
# -FakeNow the time of step 0a,
# -FakeServices F.json the services' ImagePath ({"<service>": "<path>"}),
# -FakeStore DIR a folder standing in for DriverStore\FileRepository, and
# -ExpectedOut F writes the expected.json step 4 would write.
# -SkipChecks goes on past step 0's checks (CI installs on a runner
# without the hardware).
# The console has what a user needs: each driver, what went wrong, what to do
# now and the way back. Every detail (devices, services, images) is in the log;
# with -Plan it is on the console too.
# Log: install-online.log in a new %SystemRoot%\Temp\rk3576-drivers-<id>
# folder (made here, so only administrators can write to it: the SYSTEM
# task runs the copy of mark-reinstall.ps1 in it).
#
# Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
# SPDX-License-Identifier: GPL-2.0-only

param(
    [Parameter(Mandatory = $true)][string]$Board,
    [switch]$Optional,
    [switch]$GpuTable,
    [string]$Without = '',
    [switch]$Yes,
    [switch]$Keep,
    [switch]$Window,
    [switch]$Plan,
    [string]$FakeDevices,
    [string]$ExpectedOut,
    [string]$FakeServices,
    [string]$FakeStore,
    [string]$FakeSystem,
    [string]$FakeNow,
    [switch]$SkipChecks,
    # The Windows build to pick the drivers for; 0 (the default) is this
    # Windows'. For -Plan runs of another build.
    [int]$Build = 0
)
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
# Windows 10 on Arm has only an x86 Windows PowerShell, and in an x86
# process System32 is SysWOW64, which has no pnputil.exe: the first
# /add-driver failed with "The term 'pnputil' is not recognized" and nothing
# was staged (CM5-IO, Windows 10 19045, 0.6.0). Sysnative is the real
# System32 there; the system tools are called through it.
$Sys = Join-Path $env:SystemRoot 'System32'
if (-not [Environment]::Is64BitProcess) {
    $n = Join-Path $env:SystemRoot 'Sysnative'
    if (Test-Path -LiteralPath $n) { $Sys = $n }
}
function Native([string]$exe) { return (Join-Path $Sys $exe) }
$work = Join-Path $env:SystemRoot ('Temp\rk3576-drivers-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
$state = Join-Path $env:ProgramData 'RK3576\drivers'
$VerifyTask = 'rk3576-drivers-verify'
$log = @()
function Say([string]$t) { $script:log += $t; Write-Host $t }
# For the log only.
function Detail([string]$t) { $script:log += $t; if ($Plan) { Write-Host $t } }
# What a script of ours printed: on the console only when it failed.
function Tell($lines, [bool]$bad) { foreach ($l in @($lines)) { if ($bad) { Say "    $l" } else { Detail "    $l" } } }

# Drivers whose devices are never marked, and why.
$NeverMark = @{
    'dwcsdhc' = 'eMMC host: Windows may be running from it; staged only, its service image is updated instead (below)'
    'dwcmshc' = 'SD/SDIO host: Windows may be running from it; staged only, its service image is updated instead (below)'
}
# NVMe host of the TaishanPi 4M: a device without a driver or still on the
# inbox INF named here is marked; one on ours is treated as the hosts above.
$NeverMark['rk3xnvme11'] = 'NVMe host: Windows may be running from it; staged only, its service image is updated instead (below)'
$MarkIfOnInbox = @{ 'rk3xnvme11' = 'stornvme.inf' }
# Inbox INFs to take out of the DriverDatabase for an ID,
# so the package's driver is the only one Plug and Play finds for it. An
# inbox driver outranks a test-signed one whatever the ID (rk3xnvme README).
$UnmapInbox = @{
    'rk3xnvme' = 'PCI\CC_010802 stornvme.inf'
    'rk3xnvme11' = 'PCI\CC_010802 stornvme.inf'
}
# Inbox services to disable with a driver (TaishanPi 4M: see 3 at the top).
$DisableInbox = @{ 'rk3xnvme11' = 'stornvme' }
# Drivers that need firmware this package cannot carry: the chip
# install-firmware.ps1 fetches the files for, per board (the Wi-Fi files
# and the Bluetooth patchram of that module).
$WifiFirmware = @{
    'bcmwlwdi' = @{ 'tspi3m' = '43456'; 'cm5io' = '43752'; 'tspi1m' = '43430' }
    'bcm4345bt' = @{ 'tspi3m' = '43456'; 'cm5io' = '43752'; 'tspi1m' = '43430' }
    'bcmwlwifi' = @{ 'tspi3m' = '43456'; 'cm5io' = '43752'; 'tspi1m' = '43430' }
}
# Firmware per board and driver that is not the Broadcom set above: the
# script (relative to the package root) and what it puts in place.
$BoardFirmware = @{
    'tspi4m' = @(
        @{ Dir = 'maliwddm'; Script = 'install-gpu-firmware.ps1'; What = 'Mali-G610 firmware, mali_csffw.bin' }
        @{ Dir = 'rtw8852bewifi'; Script = 'drivers\rtw8852bewifi\install-firmware.ps1'; What = 'RTL8852B Wi-Fi firmware' }
        @{ Dir = 'rtkbtusb'; Script = 'drivers\rtkbtusb\install-firmware.ps1'; What = 'RTL8852B Bluetooth patch' }
    )
}
$MarkOnlyIfNoDriver = @{
    'wp-dwcmshc' = 'SD host with a driver: Windows may be running from it; staged only'
}
# Marked like the others, but with the old package as the fallback: without
# a driver nobody reaches the board over the network (verify-bound.ps1).
$Fallback = 'dwc_eqos', 'dwc_eqos10'

# One INF line without its comment (a ';' outside double quotes), trimmed.
function Remove-InfComment([string]$raw) {
    $l = ''
    $q = $false
    foreach ($c in $raw.ToCharArray()) {
        if ($c -eq '"') { $q = -not $q }
        elseif ($c -eq ';' -and -not $q) { break }
        $l += $c
    }
    $l.Trim()
}

# The parts of an INF this needs: DriverVer, the IDs of its models sections
# and the services it adds (name and binary file name).
function Read-Inf([string]$path) {
    $sec = @{}
    $cur = $null
    foreach ($raw in Get-Content -LiteralPath $path) {
        $l = Remove-InfComment $raw
        if (-not $l) { continue }
        if ($l -match '^\[(.+)\]$') {
            $cur = $Matches[1].Trim().ToLowerInvariant()
            if (-not $sec.ContainsKey($cur)) { $sec[$cur] = New-Object System.Collections.ArrayList }
            continue
        }
        if ($cur) { [void]$sec[$cur].Add($l) }
    }
    $ver = $null; $date = $null
    foreach ($l in @($sec['version'])) {
        if ($l -match '^DriverVer\s*=\s*(\d{1,2})/(\d{1,2})/(\d{4})\s*(,\s*([\d.]+))?') {
            $date = New-Object DateTime ([int]$Matches[3]), ([int]$Matches[1]), ([int]$Matches[2])
            $v = if ($Matches[5]) { $Matches[5] } else { '0.0.0.0' }
            while (($v -split '\.').Count -lt 4) { $v += '.0' }
            $ver = [version]$v
        }
    }
    $ids = New-Object System.Collections.ArrayList
    foreach ($m in @($sec['manufacturer'])) {
        if ($m -notmatch '=') { continue }
        $f = @(($m -split '=', 2)[1] -split ',' | ForEach-Object { $_.Trim() })
        $models = @($f[0])
        foreach ($dec in $f[1..($f.Count)]) { if ($dec) { $models += "$($f[0]).$dec" } }
        foreach ($ms in $models) {
            foreach ($l in @($sec[$ms.ToLowerInvariant()])) {
                if ($l -notmatch '=') { continue }
                $parts = @(($l -split '=', 2)[1] -split ',' | ForEach-Object { $_.Trim() })
                foreach ($id in $parts[1..($parts.Count)]) {
                    if ($id -and -not $ids.Contains($id.ToUpperInvariant())) { [void]$ids.Add($id.ToUpperInvariant()) }
                }
            }
        }
    }
    $str = @{}
    foreach ($l in @($sec['strings'])) {
        if ($l -match '^([^=]+?)\s*=\s*"?(.*?)"?$') { $str[$Matches[1].Trim().ToLowerInvariant()] = $Matches[2] }
    }
    $svcs = @()
    foreach ($k in @($sec.Keys)) {
        foreach ($l in @($sec[$k])) {
            if ($l -notmatch '^AddService\s*=\s*(.+)$') { continue }
            $f = @($Matches[1] -split ',' | ForEach-Object { $_.Trim().Trim('"') })
            if ($f.Count -lt 3 -or -not $f[0]) { continue }
            $n = $f[0]
            if ($n -match '^%(.+)%$' -and $str.ContainsKey($Matches[1].ToLowerInvariant())) { $n = $str[$Matches[1].ToLowerInvariant()] }
            $bin = $null
            foreach ($b in @($sec[$f[2].ToLowerInvariant()])) {
                if ($b -match '^ServiceBinary\s*=\s*(.+)$') { $bin = ($Matches[1].Trim().Trim('"') -split '\\')[-1] }
            }
            if ($bin -and -not ($svcs | Where-Object { $_.Name -eq $n })) { $svcs += [pscustomobject]@{ Name = $n; Binary = $bin } }
        }
    }
    [pscustomobject]@{ Path = $path; Date = $date; Version = $ver; Ids = @($ids); Services = @($svcs) }
}

# An INF as section -> its lines, without comments, blanks, spacing and what
# says nothing about the installed driver: DriverVer, FeatureScore (ranking
# only) and the [Strings] texts.
function Get-InfBody([string]$path) {
    $sec = @{}
    $cur = ''
    foreach ($raw in Get-Content -LiteralPath $path) {
        $l = ((Remove-InfComment $raw) -replace '\s+', ' ' -replace ' ?([=,]) ?', '$1').Trim()
        if (-not $l) { continue }
        if ($l -match '^\[(.+)\]$') { $cur = $Matches[1].Trim().ToLowerInvariant(); if (-not $sec.ContainsKey($cur)) { $sec[$cur] = @() }; continue }
        if ($cur -match '^strings(\.|$)' -or $l -match '^(DriverVer|FeatureScore)=') { continue }
        $sec[$cur] = @($sec[$cur]) + $l
    }
    $sec
}
# May the new image run under what the old INF installed? Stop: why not
# ($null: it may). Values: numbers to write under the service key first,
# the ones the new INF adds or changes in Parameters. Parameters\Device is
# the user's (ReadOnly), a device setting such as the interrupts can keep a
# boot disk from starting: both stop.
function Get-InfChange([string]$oldInf, [string]$newInf, [string]$service) {
    $a = Get-InfBody $oldInf; $b = Get-InfBody $newInf
    $svcReg = @()       # the AddReg sections of the service's install section
    foreach ($l in @($b.Values | ForEach-Object { $_ })) {
        if ($l -notmatch '^AddService=([^,]*),[^,]*,([^,]+)') { continue }
        $n = $Matches[1].Trim('"'); $install = $Matches[2].Trim().ToLowerInvariant()
        if ($n -ine $service -and -not $n.StartsWith('%')) { continue }
        foreach ($x in @($b[$install])) {
            if ($x -match '^AddReg=(.+)$') { $svcReg += @($Matches[1] -split ',' | ForEach-Object { $_.Trim().ToLowerInvariant() }) }
        }
    }
    $r = [pscustomobject]@{ Stop = $null; Values = @() }
    foreach ($s in @(@($a.Keys) + @($b.Keys) | Sort-Object -Unique)) {
        $x = @($a[$s] | Where-Object { $_ }); $y = @($b[$s] | Where-Object { $_ })
        if (($x -join "`n") -ieq ($y -join "`n")) { continue }
        $new = @($y | Where-Object { $x -notcontains $_ })
        $gone = @($x | Where-Object { $y -notcontains $_ })
        if ($svcReg -contains $s) {
            $ok = $true
            foreach ($l in $new) {
                if ($l -match '^HKR,"?(Parameters(?:\\[^",%]+)?)"?,"?([^",%]+)"?,(0x[0-9a-f]+),(0x[0-9a-f]+|\d+)$' -and
                    ([Convert]::ToInt64($Matches[3], 16) -bor 2) -eq 0x10003 -and $Matches[1] -notmatch '^Parameters\\Device(\\|$)') {
                    $v = if ($Matches[4] -like '0x*') { [Convert]::ToInt64($Matches[4], 16) } else { [long]$Matches[4] }
                    if ($v -le 0xFFFFFFFFL) {
                        $r.Values += [pscustomobject]@{ Key = $Matches[1]; Name = $Matches[2]; Value = $v; Keep = [bool]([Convert]::ToInt64($Matches[3], 16) -band 2) }
                        continue
                    }
                }
                $ok = $false; $r.Stop = "[$s] $l"; break
            }
            if ($ok) { continue }       # a line that went leaves its value, as a reinstall does
        } elseif ($new.Count) { $r.Stop = "[$s] $($new[0])" }
        elseif ($gone.Count) { $r.Stop = "[$s] without $($gone[0])" }
        else { $r.Stop = "[$s] in another order" }
        return $r
    }
    $r
}

# A DWORD under a service key now, $null when it is not there.
function Get-ServiceValue([string]$service, [string]$key, [string]$name) {
    if ($Plan) { return $null }
    $p = Get-ItemProperty -LiteralPath "HKLM:\SYSTEM\CurrentControlSet\Services\$service\$key" -Name $name -ErrorAction SilentlyContinue
    if ($null -eq $p) { return $null }
    # a DWORD above 0x7FFFFFFF comes back negative or as a UInt32, by the version of PowerShell
    return ([long]$p.$name -band 0xFFFFFFFFL)
}

# undo-storage.cmd: the storage hosts' services as they were, for a WinPE.
function Get-UndoScript($points, $values) {
    $o = @('@echo off', 'rem undo-storage.cmd W: - run from WinPE when Windows on W: does not start after',
           'rem install.cmd /online: its storage drivers go back to the image they had. The WinPE',
           'rem must see the disk: for NVMe on the TaishanPi 4M one with rk3xnvme11, not stornvme.',
           'setlocal', 'if not exist "%~1\Windows\System32\config\SYSTEM" (echo Usage: undo-storage.cmd W: & exit /b 2)',
           'reg load HKLM\RKUNDO "%~1\Windows\System32\config\SYSTEM" || exit /b 1', 'set E=0', 'set CS=',
           "for /f `"tokens=3`" %%c in ('reg query HKLM\RKUNDO\Select /v Current ^| find `"REG_DWORD`"') do set /a CS=%%c",
           'if not defined CS (echo Could not read the current control set. & set E=1 & goto :end)',
           'set S=HKLM\RKUNDO\ControlSet00%CS%\Services')
    foreach ($p in $points) { $o += "reg add `"%S%\$($p.Service)`" /v ImagePath /t REG_EXPAND_SZ /d `"$("$($p.Previous)" -replace '%', '%%')`" /f || set E=1" }
    foreach ($v in $values) {
        if ($null -eq $v.Previous) { $o += "reg delete `"%S%\$($v.Service)\$($v.Key)`" /v `"$($v.Name)`" /f >nul 2>&1" }
        else { $o += "reg add `"%S%\$($v.Service)\$($v.Key)`" /v `"$($v.Name)`" /t REG_DWORD /d $($v.Previous) /f || set E=1" }
    }
    $o + @(':end', 'reg unload HKLM\RKUNDO', 'if "%E%"=="0" echo Done. Restart.', 'exit /b %E%')
}

# A service's ImagePath as stored (not expanded), $null without the service.
# The 64-bit view: Windows 10 on Arm runs this in an x86 PowerShell.
function Get-ServiceImage([string]$name) {
    if ($FakeServices) {
        $p = $script:fakeSvc.PSObject.Properties[$name]
        if ($p) { return [string]$p.Value }
        return $null
    }
    $base = [Microsoft.Win32.RegistryKey]::OpenBaseKey([Microsoft.Win32.RegistryHive]::LocalMachine, [Microsoft.Win32.RegistryView]::Registry64)
    $k = $base.OpenSubKey("SYSTEM\CurrentControlSet\Services\$name")
    if (-not $k) { $base.Close(); return $null }
    try { return $k.GetValue('ImagePath', $null, [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames) }
    finally { $k.Close(); $base.Close() }
}

# The file an ImagePath names, as this process can open it (System32
# through $Sys: Sysnative from an x86 PowerShell).
function Resolve-ImageFile([string]$image) {
    $p = $image.Trim('"')
    if ($p.StartsWith('\??\')) { $p = $p.Substring(4) }
    $p = $p -replace '^\\SystemRoot\\', '' -replace '^%SystemRoot%\\', ''
    if ($p -match '^System32\\(.*)$') { return (Join-Path $Sys $Matches[1]) }
    if ($p -notmatch '^[A-Za-z]:\\|^\\\\') { return (Join-Path $env:SystemRoot $p) }
    $p
}

# The DriverStore copy of a package binary: the FileRepository folder
# <inf name>_* holding a file of that name with the same SHA-256. Returns
# the folder, the file and the ImagePath that names it.
function Find-StagedCopy([string]$store, [string]$infName, [string]$sys) {
    $leaf = Split-Path $sys -Leaf
    $h = (Get-FileHash -LiteralPath $sys -Algorithm SHA256).Hash
    foreach ($dir in @(Get-ChildItem -LiteralPath $store -Directory -Filter "${infName}_*" -ErrorAction SilentlyContinue)) {
        $f = Join-Path $dir.FullName $leaf
        if ((Test-Path -LiteralPath $f) -and (Get-FileHash -LiteralPath $f -Algorithm SHA256).Hash -eq $h) {
            $img = if ($FakeStore) { $f } else { "\SystemRoot\System32\DriverStore\FileRepository\$($dir.Name)\$leaf" }
            return [pscustomobject]@{ Dir = $dir.FullName; File = $f; ImagePath = $img }
        }
    }
    return $null
}

# Runs mark-reinstall.ps1 in $dir as SYSTEM (a one-shot task: only SYSTEM
# may write the Enum keys) and returns its log lines, $null if it did not run.
function Invoke-MarkTask([string]$dir) {
    $mlog = Join-Path $dir 'mark-reinstall.log'
    Remove-Item -LiteralPath $mlog -ErrorAction SilentlyContinue
    $task = 'rk3576-drivers-mark'
    # Not schtasks: it wants a start time and warns, in the language of
    # Windows, that one in the past may never come.
    $a = New-ScheduledTaskAction -Execute 'powershell.exe' -Argument "-NoProfile -ExecutionPolicy Bypass -File $dir\mark-reinstall.ps1"
    $p = New-ScheduledTaskPrincipal -UserId 'SYSTEM' -LogonType ServiceAccount -RunLevel Highest
    $s = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries
    Register-ScheduledTask -TaskName $task -Action $a -Principal $p -Settings $s -Force | Out-Null
    Start-ScheduledTask -TaskName $task
    $l = Wait-MarkLog $mlog 90
    Unregister-ScheduledTask -TaskName $task -Confirm:$false -ErrorAction SilentlyContinue
    $l
}

# The lines of a log that ends with "done" or "FAILED: ...", $null when there
# is none after $seconds. The file can be there before its text is: an empty
# one was once taken for a script that had not run, and the update undone.
function Wait-MarkLog([string]$file, [int]$seconds) {
    for ($n = 0; $n -le $seconds * 4; $n++) {
        try {
            $l = @(Get-Content -LiteralPath $file -ErrorAction Stop)
            if ($l.Count -and $l[-1] -match '^(done$|FAILED: )') { return $l }
        } catch { }
        Start-Sleep -Milliseconds 250
    }
    return $null
}

# A folder only SYSTEM and administrators may write to (the SYSTEM task runs
# the scripts in it); a user may have made %ProgramData%\RK3576 first, so its
# owner and ACL are set too.
function Set-AdminOnly([string]$dir) {
    $acl = New-Object System.Security.AccessControl.DirectorySecurity
    $acl.SetAccessRuleProtection($true, $false)
    $acl.SetOwner((New-Object System.Security.Principal.SecurityIdentifier 'S-1-5-32-544'))
    $inh = [System.Security.AccessControl.InheritanceFlags]'ContainerInherit, ObjectInherit'
    $prop = [System.Security.AccessControl.PropagationFlags]::None
    foreach ($r in @(('S-1-5-18', 'FullControl'), ('S-1-5-32-544', 'FullControl'), ('S-1-5-32-545', 'ReadAndExecute'))) {
        $sid = New-Object System.Security.Principal.SecurityIdentifier $r[0]
        $acl.AddAccessRule((New-Object System.Security.AccessControl.FileSystemAccessRule $sid, $r[1], $inh, $prop, 'Allow'))
    }
    Set-Acl -LiteralPath $dir -AclObject $acl
}

# Step 0a. $from: when the newest certificate was made (UTC); $now, $sync and
# $set: read the clock (UTC), ask a time server, set the clock (UTC).
# test_online.ps1 runs it with a made-up clock. $false: still behind.
function Repair-Clock([DateTime]$from, [scriptblock]$now, [scriptblock]$sync, [scriptblock]$set) {
    $t = & $now
    if ($t -ge $from) { return $true }
    $f = 'yyyy-MM-dd HH:mm'
    Say "The clock is behind: $($t.ToString($f)) UTC, and these drivers were signed on $($from.ToString($f)) UTC. Asking a time server..."
    try { & $sync | Out-Null } catch { }
    $t = & $now
    if ($t -ge $from) { Say "  the clock is now $($t.ToString($f)) UTC."; return $true }
    try { & $set $from.AddMinutes(1) | Out-Null } catch { Say "  $($_.Exception.Message)" }
    $t = & $now
    if ($t -ge $from) {
        Say "  no answer: set the clock to $($t.ToString($f)) UTC, one minute after the signing. It is still behind the real time until Windows reaches a time server."
        return $true
    }
    return $false
}
# When the newest certificate of the package was made, in UTC; $null without any.
function Get-SignedFrom {
    $all = @(Get-ChildItem (Join-Path $here 'certs') -Filter *.cer -ErrorAction SilentlyContinue | ForEach-Object {
        (New-Object Security.Cryptography.X509Certificates.X509Certificate2 $_.FullName).NotBefore.ToUniversalTime()
    })
    if ($all.Count) { return ($all | Sort-Object)[-1] }
    return $null
}
$SyncClock = {
    # w32tm /resync fails while the service is stopped (0x80070426), which
    # is how Windows leaves it on a PC that is in no domain.
    $ErrorActionPreference = 'Continue'
    Start-Service w32time -ErrorAction SilentlyContinue
    & (Native 'w32tm.exe') /resync /force | Out-Null
    for ($n = 0; $n -lt 10 -and [DateTime]::UtcNow -lt $signedFrom; $n++) { Start-Sleep -Seconds 1 }
}

$fake = @{}
$fakeSvc = $null
if ($FakeDevices -or $ExpectedOut -or $FakeServices -or $FakeStore -or $FakeSystem -or $FakeNow) {
    if (-not $Plan) { Write-Host '-FakeDevices, -FakeServices, -FakeStore, -FakeSystem, -FakeNow and -ExpectedOut go with -Plan only.'; exit 2 }
}
if ($FakeDevices) {
    # Windows PowerShell 5.1 passes a JSON array down the pipeline as one object.
    $arr = Get-Content -LiteralPath $FakeDevices -Raw | ConvertFrom-Json
    foreach ($f in $arr) { $fake[$f.Id] = $f }
}
if ($FakeServices) { $fakeSvc = Get-Content -LiteralPath $FakeServices -Raw | ConvertFrom-Json }

# The day of a driver, as its INF has it. Windows keeps it as midnight UTC and
# DEVPKEY_Device_DriverDate comes back in local time: west of UTC that is the
# day before (2026-12-24, TaishanPi 3M in Pacific time: every device looked
# older than its package). A date without a zone, from an INF or a file, stays.
function Get-DriverDay($v) {
    if (-not $v) { return $null }
    $d = [DateTime]$v
    if ($d.Kind -eq [DateTimeKind]::Local) { $d = $d.ToUniversalTime() }
    return $d.Date
}

function Get-DriverOf([string]$instance) {
    if ($FakeDevices) {
        $f = $fake[$instance].Driver
        if (-not $f) { return $null }
        return [pscustomobject]@{ Inf = $f.Inf; Date = (Get-DriverDay $f.Date); Version = [version]$f.Version }
    }
    $keys = 'DEVPKEY_Device_DriverInfPath', 'DEVPKEY_Device_DriverDate', 'DEVPKEY_Device_DriverVersion'
    $p = @{}
    foreach ($x in Get-PnpDeviceProperty -InstanceId $instance -KeyName $keys -ErrorAction SilentlyContinue) {
        $p[$x.KeyName] = $x.Data
    }
    $inf = $p['DEVPKEY_Device_DriverInfPath']
    if (-not $inf) { return $null }
    $ver = $null
    try { $ver = [version]$p['DEVPKEY_Device_DriverVersion'] } catch { $ver = [version]'0.0.0.0' }
    $date = Get-DriverDay $p['DEVPKEY_Device_DriverDate']
    [pscustomobject]@{ Inf = $inf; Date = $date; Version = $ver }
}

# PnP's own order between two packages for one device: the later date wins,
# then the higher version.
function Test-Newer($pkg, $cur) {
    if (-not $pkg.Date) { return $false }
    if (-not $cur.Date) { return $true }
    if ($pkg.Date -ne $cur.Date) { return $pkg.Date -gt $cur.Date }
    return $pkg.Version -gt $cur.Version
}

if (-not (Test-Path -LiteralPath (Join-Path $here "boards\$Board.txt"))) { Write-Host "There is no board $Board in this package (boards\$Board.txt)."; exit 2 }
# The target's build picks the drivers: boards\<board>-builds.txt (and
# -builds-optional.txt) give each driver the builds it is for (drivers.tsv's
# os column), boards\skipped.txt the builds a driver has nothing for yet.
# A package from before those files has the -win10 lists instead.
$build = $Build
if ($build -le 0) {
    try { $build = [int](Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion' -ErrorAction Stop).CurrentBuildNumber } catch { $build = 0 }
}
if ($build -le 0) { $build = 22000 }
$osk = if ($build -lt 22000) { '-win10' } else { '' }
$dirs = @()
$skippedMsgs = @()
$byBuild = Join-Path $here "boards\$Board-builds.txt"
if (Test-Path -LiteralPath $byBuild) {
    $lists = @($byBuild)
    if ($Optional) { $lists += Join-Path $here "boards\$Board-builds-optional.txt" }
    foreach ($f in $lists) {
        if (-not (Test-Path -LiteralPath $f)) { continue }
        foreach ($l in Get-Content -LiteralPath $f) {
            $c = $l.Trim() -split "`t"
            if ($c.Count -ge 3 -and -not $c[0].StartsWith('#') -and $build -ge [int]$c[1] -and $build -le [int]$c[2]) { $dirs += $c[0] }
        }
    }
    $sk = Join-Path $here 'boards\skipped.txt'
    if (Test-Path -LiteralPath $sk) {
        foreach ($l in Get-Content -LiteralPath $sk) {
            $c = $l -split "`t", 5
            if ($c.Count -eq 5 -and $build -ge [int]$c[1] -and $build -le [int]$c[2] -and ($c[3] -split ',') -contains $Board) {
                $skippedMsgs += "Skipped $($c[0]) ($($c[4])): it has no driver for build $build yet."
            }
        }
    }
} else {
    if (-not (Test-Path -LiteralPath (Join-Path $here "boards\$Board$osk.txt"))) { $osk = '' }
    $lists = @(Join-Path $here "boards\$Board$osk.txt")
    if ($Optional) { $lists += Join-Path $here "boards\$Board$osk-optional.txt" }
    foreach ($f in $lists) {
        if (Test-Path -LiteralPath $f) {
            $dirs += @(Get-Content -LiteralPath $f | ForEach-Object { $_.Trim() } | Where-Object { $_ -and -not $_.StartsWith('#') })
        }
    }
}
$verFile = Join-Path $here 'VERSION.txt'
$pkgVer = if (Test-Path -LiteralPath $verFile) { (Get-Content -LiteralPath $verFile -TotalCount 1).Trim() } else { 'unknown' }
Say "Rockchip driver package $pkgVer, board $Board$(if ($Plan) { ', plan only (nothing is changed)' })."
Say "Windows build $build$(if ($osk) { ': the Windows 10 drivers' } else { ': the Windows 11 drivers' })."
foreach ($m in $skippedMsgs) { Say $m }

$failed = 0
$signedFrom = Get-SignedFrom
# With -Window the last line says how it ended; without it nothing is said.
function Result([string]$state, [string[]]$codes = @()) {
    if ($Window) { Write-Host (Get-ResultLine $Board $state $codes @($(if ($gtSrc) { $add }))) }
}
function Step-Clock {
    if (-not $signedFrom) { return }
    if (Repair-Clock $signedFrom { [DateTime]::UtcNow } $SyncClock { param($t) Set-Date -Date $t.ToLocalTime() -ErrorAction Stop }) { return }
    Write-Host "Set the date and time of this Windows (it is before $($signedFrom.ToString('yyyy-MM-dd')), when these drivers were signed) and run this again. Nothing was installed."
    Result 'refused' 'clock'
    exit 1
}
if ($Plan -and $signedFrom) {
    $t = if ($FakeNow) { ([DateTimeOffset]::Parse($FakeNow, [Globalization.CultureInfo]::InvariantCulture)).UtcDateTime } else { [DateTime]::UtcNow }
    if ($t -lt $signedFrom) { Say "The clock is behind the signing of these drivers ($($signedFrom.ToString('yyyy-MM-dd HH:mm')) UTC): would ask a time server, or set the clock to one minute after it." }
}
# Step 0: the board ids that stand for any board of a SoC.
. (Join-Path $here 'chip.ps1')
$facts = if ($FakeSystem) { Get-Content -LiteralPath $FakeSystem -Raw | ConvertFrom-Json }
$chipBad = $null
if ($BoardChip.ContainsKey($Board)) { $chipBad = Get-ChipProblem $Board $(if ($FakeSystem) { $facts } else { Get-ChipFacts }) }
elseif (-not $Plan) { Write-Host "chip.ps1 does not know the chip of $Board."; exit 2 }
$r88 = $Board -eq 'rk3588'
if ($GpuTable -and -not $r88 -and $Board -ne 'rk3576') { Write-Host "/gputable is for the boards rk3588 and rk3576 only: the firmware of $Board describes its GPU."; exit 2 }
if (($Keep -or $Window) -and -not $r88 -and $Board -ne 'rk3576') { Write-Host "/keep and /window are for the boards rk3588 and rk3576 only."; exit 2 }
if ($Window) { $Yes = $true }
$gtSrc = $null
if ($r88 -or $Board -eq 'rk3576') {
    . (Join-Path $here 'rk3588.ps1')
    $gen = $Generic[$Board]
    if (-not $FakeSystem) { $facts = Get-R88System }
    # The present devices of our firmware, with the driver each has.
    $r88Devs = @()
    if ($FakeDevices) {
        foreach ($f in $fake.Values) {
            if ($f.PSObject.Properties['Present'] -and $f.Present -eq $false) { continue }
            $r88Devs += [pscustomobject]@{ Id = $f.Id; Service = "$($f.Service)"; Inf = $(if ($f.Driver) { $f.Driver.Inf } else { '' }) }
        }
    } else {
        $r88Devs = @(Get-PnpDevice -PresentOnly -ErrorAction SilentlyContinue | Where-Object { $_.InstanceId -like 'ACPI\RKCP*' } | ForEach-Object {
            $b = Get-DriverOf $_.InstanceId
            [pscustomobject]@{ Id = $_.InstanceId; Service = "$($_.Service)"; Inf = $(if ($b) { $b.Inf } else { '' }) }
        })
    }
    $gpu = $r88Devs | Where-Object { $_.Id -like "$($gen.Gpu)\*" } | Select-Object -First 1
    . (Join-Path $here 'gputable.ps1')
    $gtParts = @(Get-GtParts $here $Board)
    if ($chipBad) { $chipBad = New-Problem 'wrong_chip' $chipBad }
    if ($Keep -and -not $GpuTable) {
        $had = @(if ($FakeSystem) { Get-GtKept $facts.Record $facts.Table $Board @($r88Devs | ForEach-Object { $_.Id }) }
                 else { Get-GtKept (Read-GtRecord) (Get-GtHash (Join-Path $Sys 'acpitabl.dat')) $Board @($r88Devs | ForEach-Object { $_.Id }) })
        # What the firmware has by now needs no table; its own devices hide it.
        $own = @($r88Devs | Where-Object { -not (Test-GtDevice $_.Id) } | ForEach-Object { ($_.Id -split '\\')[1] })
        $had = @($had | Where-Object { $gtParts -contains $_ -and -not @($GtSoc[$Board].Parts[$_].Ids | Where-Object { $own -contains $_ }).Count })
        if ($had.Count) {
            $GpuTable = $true; $Yes = $true
            $Without = @($GtSoc[$Board].Parts.Keys | Where-Object { $had -notcontains $_ }) -join ','
            Say "The table of the package stays in use: $($had -join ', ')."
        }
    }
    if ($GpuTable -and -not $gtParts.Count) { Write-Host "This package has no GPU table for the $($gen.Soc). Nothing was installed or changed."; exit 2 }
    $problems = @(Get-GenericProblems $gen $facts $build $gpu ([bool]$GpuTable) ($gtParts -contains 'gpu'))
    if ($gpu -and (Test-GtDevice $gpu.Id)) { Say 'The GPU comes from the table of this package (System32\acpitabl.dat), not from the firmware.' }
    if ($GpuTable) {
        $out = @($Without -split ',' | Where-Object { $_ })
        if (@($out | Where-Object { $GtSoc['rk3588'].Parts.Keys -notcontains $_ }).Count) { Write-Host "-Without knows gpu and video, not $Without."; exit 2 }
        $want = @($gtParts | Where-Object { $out -notcontains $_ })
        if (-not $want.Count) { Write-Host "Nothing is left of the table for the $($gen.Soc): it has $($gtParts -join ', '). Nothing was installed or changed."; exit 2 }
        $gtFacts = if ($FakeSystem) { $facts } else { Get-GtSystem $Sys }
        # What the firmware has itself is not in the table. Its own devices do
        # not count as the firmware's.
        $there = @($r88Devs | Where-Object { -not (Test-GtDevice $_.Id) } | ForEach-Object { ($_.Id -split '\\')[1] })
        $add = @($want | Where-Object { -not @($GtSoc[$Board].Parts[$_].Ids | Where-Object { $there -contains $_ }).Count })
        $gtRec = if (-not $FakeSystem) { Read-GtRecord }
        $gtOurs = @(Get-ChildItem (Join-Path $here 'acpi') -Filter *.aml | ForEach-Object { Get-GtHash $_.FullName }) + @($(if ($gtRec) { $gtRec.hash })) | Where-Object { $_ }
        if (-not $add.Count) {
            $problems += New-Problem 'table_not_needed' "The firmware describes all of this already ($($want -join ', ')), so the table is not needed. Run this without /gputable."
        } else {
            $gtName = "acpi\$Board-$($add -join '-').aml"
            $gtSrc = Join-Path $here $gtName
            $gtNew = Get-GtHash $gtSrc
            if (-not $gtNew) { Write-Host "There is no $gtName in this package."; exit 2 }
            if ($facts.Arch -eq 'ARM64') { $problems += @(Get-GtProblems $Board $add $gtFacts $gtOurs (-not $chipBad)) }
        }
        # Whatever -SkipChecks says: a file of others is never replaced.
        if (-not $Plan -and $gtFacts.Table -and $gtOurs -notcontains $gtFacts.Table) { $SkipChecks = $false }
    }
    # An x86 computer has said so already.
    if ($chipBad -and $facts.Arch -eq 'ARM64') { $problems = @($chipBad) + $problems }
} else { $problems = @($chipBad | Where-Object { $_ }) }
# Asked in the window: what this can put right itself, once nothing else is in
# the way. Test signing first; it counts from the next start of Windows.
if ($Window -and $problems.Count -and -not @($problems | Where-Object { @('test_signing', 'hibernation') -notcontains $_.Code }).Count) {
    $codes = @($problems | ForEach-Object { $_.Code })
    if ($codes -contains 'hibernation') {
        Say "$(if ($Plan) { 'Would turn' } else { 'Turning' }) hibernation and fast startup off (powercfg /h off)."
        if (-not $Plan) { & (Native 'powercfg.exe') /h off | Out-Null; $gtFacts.Hibernation = [bool](Test-Path -LiteralPath "$env:SystemDrive\hiberfil.sys") }
        if ($Plan -or -not $gtFacts.Hibernation) { $problems = @($problems | Where-Object { $_.Code -ne 'hibernation' }) }
    }
    if ($codes -contains 'test_signing' -and $problems.Count -eq 1) {
        Say "$(if ($Plan) { 'Would turn' } else { 'Turning' }) test signing on (bcdedit /set testsigning on)."
        $ok = $true
        if (-not $Plan) { $o = & (Native 'bcdedit.exe') /set testsigning on 2>&1; $ok = $LASTEXITCODE -eq 0; Tell $o (-not $ok) }
        if ($ok) {
            Say 'Restart Windows, then run this again: no driver was installed yet.'
            Result 'restart' 'test_signing'
            exit $(if ($Plan) { 0 } else { 4 })
        }
    }
}
foreach ($m in $problems) { Say "$(if ($Plan) { 'Would stop: ' } else { '  - ' })$m" }
if ($Plan -and $problems.Count) { Result 'refused' @($problems | ForEach-Object { $_.Code }) }
if ($problems.Count -and -not $Plan -and -not $SkipChecks) {
    Write-Host 'Nothing was installed or changed.'
    Result 'refused' @($problems | ForEach-Object { $_.Code })
    exit 3
}
if ($gtSrc) {
    foreach ($m in Get-GtWarning $Board $add) { Say $m }
    if (-not $Plan -and -not $Yes -and -not $SkipChecks) {
        $a = ''
        try { $a = Read-Host 'Type YES to go on' } catch { }
        if ("$a".Trim() -ne 'YES') { Write-Host 'Nothing was installed or changed.'; exit 3 }
    }
}
if ($Board -eq 'rk3576') {
    # Our firmware, so our drivers; but one of somebody else stays where it is.
    # Ours are known by their services, also those of an older package.
    $infOf = @{}
    foreach ($d in $dirs) { $infOf[$d] = @(Get-ChildItem (Join-Path $here "drivers\$d") -Filter *.inf -ErrorAction SilentlyContinue | ForEach-Object { Read-Inf $_.FullName }) }
    $ourSvc = @($infOf.Values | ForEach-Object { $_ } | ForEach-Object { $_.Services } | ForEach-Object { $_.Name })
    $dirs = @(foreach ($d in $dirs) {
        $ids = @($infOf[$d] | ForEach-Object { $_.Ids })
        $other = @($r88Devs | Where-Object { $ids -contains ($_.Id -replace '\\[^\\]*$', '') -and $_.Inf -like 'oem*.inf' -and $_.Service -and $ourSvc -notcontains $_.Service })
        if ($other.Count) { Say "${d}: left out, $($other[0].Id) already has another driver ($($other[0].Service), $($other[0].Inf))." } else { $d }
    })
}
if ($r88) {
    # What is there to drive. A device the firmware does not describe (its
    # setup option is off) gets its driver from the DriverStore when it
    # comes; one that has somebody else's driver keeps it.
    $drive = @()
    $r88Names = @((Read-R88Record).packages | ForEach-Object { $_.name })
    foreach ($d in $dirs) {
        $w = $R88Devices[$d]
        $have = @($r88Devs | Where-Object { $w.Ids -contains ($_.Id -replace '\\[^\\]*$', '') })
        $other = @($have | Where-Object { -not (Test-R88Ours $_ $r88Names) })
        if ($d -ne 'maliwddm' -and $other.Count) { Say "${d}: left out, the $($w.What) already has another driver ($($other[0].Service), $($other[0].Inf))."; continue }
        if (-not $have.Count) { Detail "${d}: the firmware does not describe the $($w.What) ($($w.Ids -join ', ')); the driver waits until it does." }
        $drive += $d
    }
    $dirs = $drive
    $trace = $null; $clk = $null
    if ($FakeSystem) { $trace = $facts.Trace; $clk = $facts.GpuClkR88 }
    elseif ($gpu) {
        $k = "HKLM:\SYSTEM\CurrentControlSet\Enum\$($gpu.Id)\Device Parameters"
        $trace = Get-ItemProperty -LiteralPath "$k\maliwddm" -ErrorAction SilentlyContinue
        $v = Get-ItemProperty -LiteralPath $k -Name GpuClkR88 -ErrorAction SilentlyContinue
        if ($v) { $clk = $v.GpuClkR88 }
    }
    $r88Temp = @(Get-R88TempNote $trace $clk "$(if ($gpu) { $gpu.Id } else { "$R88Gpu\0" })")
    if ($Plan) { Say 'maliwddm: would run install-gpu-firmware.ps1 (Mali-G610 firmware, mali_csffw.bin, downloaded: not in the package) before anything else.' }
    else {
        Step-Clock      # before the download too: TLS
        # The record, before the first change.
        $rec = Read-R88Record
        $top = Split-Path -Parent $R88State
        foreach ($dir in $top, $R88State) {
            if ((Test-Path -LiteralPath $dir) -and ((Get-Item -LiteralPath $dir -Force).Attributes -band [IO.FileAttributes]::ReparsePoint)) { throw "$dir is a link" }
        }
        if (-not (Test-R88State) -and (Test-Path -LiteralPath $R88State)) { Remove-Item -LiteralPath $R88State -Recurse -Force }
        foreach ($dir in $top, $R88State) {
            if (-not (Test-Path -LiteralPath $dir)) { New-Item -ItemType Directory -Path $dir | Out-Null }
            Set-AdminOnly $dir
        }
        $rec.package = $pkgVer
        if (-not $rec.preemption) { $rec.preemption = [ordered]@{ before = Get-R88Preemption } }
        foreach ($f in 'drivers\mali_csffw.bin', 'OpenCL.dll') {
            if ($rec.files | Where-Object { $_.name -eq $f }) { continue }
            $h = Get-R88Hash (Join-Path $Sys $f)
            if ($h) { Copy-Item -LiteralPath (Join-Path $Sys $f) -Destination (Join-Path $R88State (Split-Path $f -Leaf)) -Force }
            $rec.files = @($rec.files) + [ordered]@{ name = $f; before = $h; installed = $null }
        }
        Save-R88Record $rec
        # Without its firmware the GPU does not start: first, and no driver
        # without it.
        Say 'maliwddm: install-gpu-firmware.ps1 (Mali-G610 firmware, mali_csffw.bin)...'
        $ErrorActionPreference = 'Continue'
        $o = & (Native 'WindowsPowerShell\v1.0\powershell.exe') -NoProfile -ExecutionPolicy Bypass -File (Join-Path $here 'install-gpu-firmware.ps1') 2>&1
        $rc = $LASTEXITCODE
        $ErrorActionPreference = 'Stop'
        Tell $o ($rc -ne 0)
        if ($rc -ne 0) {
            Write-Host "The GPU firmware is not installed, so nothing else was. Connect the board to a network and run this again, or copy mali_csffw.bin onto it and run: powershell -ExecutionPolicy Bypass -File `"$(Join-Path $here 'install-gpu-firmware.ps1')`" -Dir <folder>, then this again."
            Result 'failed' 'gpu_firmware'
            exit 1
        }
        ($rec.files | Where-Object { $_.name -eq 'drivers\mali_csffw.bin' }).installed = Get-R88Hash (Join-Path $Sys 'drivers\mali_csffw.bin')
        Save-R88Record $rec
    }
}
# worproject's USB 2.0 driver (usbehci_nointerlocked, from an install with
# 23H2) outranks ours, so Windows would never take ours: it stays, and
# nobody is asked for a restart that changes nothing. rk3588.ps1 does the
# same for the other RK3588 boards.
if (-not $r88 -and $dirs -contains 'rkcp0d20-ehci') {
    $b = Get-DriverOf 'ACPI\RKCP0D20\0'
    if ($b -and $b.Inf -like 'oem*.inf') {
        $text = if ($FakeDevices) { "$($fake['ACPI\RKCP0D20\0'].InfText)" } else { Get-Content -LiteralPath (Join-Path $env:SystemRoot "INF\$($b.Inf)") -Raw -ErrorAction SilentlyContinue }
        if ($text -match 'usbehci_nointerlocked') {
            Say "rkcp0d20-ehci: left out, the USB 2.0 host already has worproject's driver ($($b.Inf))."
            $dirs = @($dirs | Where-Object { $_ -ne 'rkcp0d20-ehci' })
        }
    }
}
if (-not $Plan) {
    if (-not $r88) { Step-Clock }
    foreach ($c in Get-ChildItem (Join-Path $here 'certs') -Filter *.cer) {
        # rk3588 installs none of worproject's drivers.
        if ($r88 -and $c.Name -eq 'worproject.cer') { continue }
        foreach ($store in 'Root', 'TrustedPublisher') {
            if ($r88) {
                $tp = (New-Object Security.Cryptography.X509Certificates.X509Certificate2 $c.FullName).Thumbprint
                if (-not (Test-Path -LiteralPath "Cert:\LocalMachine\$store\$tp")) {
                    $rec.certs = @($rec.certs) + [ordered]@{ store = $store; thumbprint = $tp; name = $c.Name }
                    Save-R88Record $rec
                }
            }
            & (Native 'certutil.exe') -f -addstore $store $c.FullName | Out-Null
            if ($LASTEXITCODE -ne 0) { Say "Could not trust $($c.Name) ($store, exit $LASTEXITCODE)."; $failed++ }
        }
    }
}

Detail 'Devices (present, and the ones Windows knows that are not present now)...'
if ($FakeDevices) {
    $devices = @($fake.Values | ForEach-Object {
        $pr = $true
        if ($_.PSObject.Properties['Present'] -and $_.Present -eq $false) { $pr = $false }
        $par = if ($_.PSObject.Properties['Parent']) { "$($_.Parent)" } else { '' }
        $pb = if ($_.PSObject.Properties['Problem']) { "$($_.Problem)" } else { '' }
        [pscustomobject]@{ Id = $_.Id; Name = $_.Name; Ids = @($_.Ids | ForEach-Object { $_.ToUpperInvariant() }); Present = $pr; Parent = $par; Problem = $pb }
    })
} else {
    # Without -PresentOnly: every instance under Enum, present or not.
    $devices = @(Get-PnpDevice -ErrorAction SilentlyContinue | ForEach-Object {
        $ids = @($_.HardwareID) + @($_.CompatibleID) | Where-Object { $_ } | ForEach-Object { $_.ToUpperInvariant() }
        $par = ''
        if ($_.InstanceId -like 'CSAUDIO\RK&CLTR\*' -or $_.InstanceId -like 'SWD\MMDEVAPI\*') {
            $par = "$((Get-PnpDeviceProperty -InstanceId $_.InstanceId -KeyName DEVPKEY_Device_Parent -ErrorAction SilentlyContinue).Data)"
        }
        [pscustomobject]@{ Id = $_.InstanceId; Name = $_.FriendlyName; Ids = @($ids); Present = [bool]$_.Present; Parent = $par; Problem = "$($_.Problem)" }
    })
}
Detail "  $(@($devices | Where-Object { $_.Present }).Count) present, $(@($devices | Where-Object { -not $_.Present }).Count) not present."

$mark = New-Object System.Collections.ArrayList
# Per marked device, the package INF it should be on after the restart.
# Two INFs of the package matching one device: the older of the two, since
# PnP may rank the other one's match lower.
$expect = @{}
# Every staged INF but the never-marked ones, with its IDs, for
# verify-bound.ps1: a device can come back under an instance ID it did not
# have here (2026-11-29, CM5-IO: the two SAI audio devices swapped IDs at
# the restart and one stayed on the old csaudiork3x).
$matchInfs = New-Object System.Collections.ArrayList
# The marked devices that are not present now.
$absent = @{}
# Step 3b: the services of the never-marked packages, to point at the new image.
$images = @()
# Drivers that stay as they are, for the line at the end: "dir (why)".
$stay = New-Object System.Collections.ArrayList
function Add-Stay([string]$dir, [string]$why) { $t = "$dir ($why)"; if (-not $stay.Contains($t)) { [void]$stay.Add($t) } }
# The name Windows gave each staged package (oemNN.inf).
$published = @{}
foreach ($d in $dirs) {
    $infs = @(Get-ChildItem (Join-Path $here "drivers\$d") -Filter *.inf -ErrorAction SilentlyContinue)
    if (-not $infs) { Say "${d}: no INF in drivers\$d."; $failed++; continue }
    foreach ($i in $infs) {
        if (-not $Plan) {
            if ($r88) { $r88Hash = Get-R88Hash $i.FullName; $r88Had = @(Find-R88Oem $r88Hash) }
            $o = & (Native 'pnputil.exe') /add-driver $i.FullName
            $rc = $LASTEXITCODE
            if ($rc -ne 0 -and $rc -ne 3010) {
                Say "${d}: pnputil /add-driver $($i.Name) failed (exit $rc)."
                $o | ForEach-Object { Say "    $_" }
                Add-Stay $d 'Windows refused the package, see above'
                $failed++
                continue
            }
            $m = [regex]::Match(($o -join "`n"), '(?i)\boem\d+\.inf\b')
            if ($m.Success) { $published[$d] = $m.Value }
        }
        $pkg = Read-Inf $i.FullName
        if ($r88 -and -not $Plan) {
            # Recorded only when it was not in the DriverStore before. Its
            # service too: pnputil may leave the key behind.
            $r88New = @(Find-R88Oem $r88Hash)
            if (-not $r88New.Count) { Say "${d}: no copy of $($i.Name) in $env:SystemRoot\INF, so install.cmd /uninstall cannot remove it."; $failed++ }
            foreach ($n in @($r88New | Where-Object { $r88Had -notcontains $_ })) {
                $svc = @($pkg.Services)[0]
                $img = $null
                if ($svc) { $c = Find-StagedCopy (Join-Path $Sys 'DriverStore\FileRepository') $i.Name (Join-Path $i.DirectoryName $svc.Binary); if ($c) { $img = $c.ImagePath } }
                $rec.packages = @($rec.packages) + [ordered]@{ name = $n; dir = $d; inf = $i.Name; hash = $r88Hash; service = $(if ($svc) { $svc.Name }); image = $img }
                Save-R88Record $rec
            }
        }
        $vtext = if ($pkg.Date) { '{0:MM/dd/yyyy},{1}' -f $pkg.Date, $pkg.Version } else { 'no DriverVer' }
        if ($Plan) { Say "${d}: would stage $($i.Name) ($vtext; IDs: $($pkg.Ids -join ' '))" }
        else { Say "${d}: staged $($i.Name) $($pkg.Version)"; Detail "    $vtext; IDs: $($pkg.Ids -join ' ')" }
        if (-not $NeverMark.ContainsKey($d) -and $pkg.Date) {
            [void]$matchInfs.Add([ordered]@{ dir = $d; inf = $i.Name; date = $pkg.Date.ToString('yyyy-MM-dd'); version = $pkg.Version.ToString(); ids = @($pkg.Ids) })
        }
        if ($NeverMark.ContainsKey($d)) {
            foreach ($sv in $pkg.Services) { $images += [pscustomobject]@{ Dir = $d; Inf = $i; Pkg = $pkg; Service = $sv.Name; Binary = $sv.Binary } }
        }
        foreach ($dev in $devices) {
            $hit = $false
            foreach ($id in $dev.Ids) { if ($pkg.Ids -contains $id) { $hit = $true; break } }
            if (-not $hit) { continue }
            $cur = Get-DriverOf $dev.Id
            $now = if ($cur) { '{0} {1:MM/dd/yyyy},{2}' -f (Split-Path $cur.Inf -Leaf), $cur.Date, $cur.Version } else { 'no driver' }
            if (-not $dev.Present) { $now += ', not present' }
            $what = $null
            $onInbox = $MarkIfOnInbox.ContainsKey($d) -and (-not $cur -or (Split-Path $cur.Inf -Leaf) -ieq $MarkIfOnInbox[$d])
            # Windows runs from no device that Windows says has no driver. Such
            # a device does not take a package that is only in the store.
            $bare = $dev.Present -and -not $cur -and $dev.Problem -match '^28$|FAILED_INSTALL$'
            if ($NeverMark.ContainsKey($d) -and -not $onInbox -and -not $bare) {
                $what = "not marked ($($NeverMark[$d]))"
            } elseif ($MarkOnlyIfNoDriver.ContainsKey($d) -and $cur) {
                $what = "not marked ($($MarkOnlyIfNoDriver[$d]))"
                if (Test-Newer $pkg $cur) { Add-Stay $d "on $($cur.Version): Windows may be running from it" }
            } elseif (-not $cur -or (Test-Newer $pkg $cur)) {
                $what = if ($dev.Present) { 'marked for reinstall' } else { 'marked for reinstall (not present: PnP installs it from the store when it comes back)' }
                if (-not $mark.Contains($dev.Id)) { [void]$mark.Add($dev.Id) }
                if (-not $dev.Present) { $absent[$dev.Id] = $true }
                $old = $expect[$dev.Id]
                if (-not $old -or (Test-Newer $old $pkg)) {
                    $expect[$dev.Id] = [pscustomobject]@{ Id = $dev.Id; Name = $dev.Name; Dir = $d; Inf = $i.Name; Date = $pkg.Date; Version = $pkg.Version }
                    if ($Fallback -contains $d -and $cur -and (Split-Path $cur.Inf -Leaf) -match '^oem\d+\.inf$') {
                        $expect[$dev.Id] | Add-Member NoteProperty Old "$(Split-Path $cur.Inf -Leaf)"
                    }
                }
            } else {
                $what = 'up to date'
                # The same DriverVer on another build: Windows cannot tell the
                # two apart and keeps the one it has (packages up to 0.9.0's
                # tests had 1.0.0.0 on rk3xi2c, rk3xgpio and pl330dma).
                if ($cur.Date -eq $pkg.Date -and $cur.Version -eq $pkg.Version) {
                    $sv = if (-not $FakeDevices -or $FakeServices) { @($pkg.Services)[0] }
                    $img = if ($sv) { Get-ServiceImage $sv.Name }
                    $file = if ($img) { Resolve-ImageFile $img }
                    $ours = if ($sv) { Join-Path $i.DirectoryName $sv.Binary }
                    if ($file -and (Test-Path -LiteralPath $file) -and (Test-Path -LiteralPath $ours) -and
                        (Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash -ne (Get-FileHash -LiteralPath $ours -Algorithm SHA256).Hash) {
                        $what = "the same DriverVer, but another $($sv.Binary): Windows keeps the one it has"
                        Add-Stay $d "another build with the same version $($cur.Version)"
                    }
                }
            }
            Detail "    $($dev.Id) [$now]: $what"
        }
    }
}

# 3b. The storage hosts' services: point ImagePath at the new image.
# $repoint: the ones to write (service, new ImagePath), $svcExpect: what the
# follow-up check should find.
$store = if ($FakeStore) { $FakeStore } else { Join-Path $Sys 'DriverStore\FileRepository' }
$repoint = @()
$svcExpect = @()
$svcValues = @()
foreach ($r in $images) {
    $tag = "$($r.Dir): service $($r.Service)"
    $nv = '{0:MM/dd/yyyy},{1}' -f $r.Pkg.Date, $r.Pkg.Version
    $cur = Get-ServiceImage $r.Service
    if (-not $cur) { Detail "${tag}: not installed here, nothing to point (its device's first install sets it up)."; continue }
    $oldInf = Join-Path (Split-Path -Parent (Resolve-ImageFile $cur)) $r.Inf.Name
    if (-not (Test-Path -LiteralPath $oldInf)) { Detail "${tag}: ImagePath $cur is not in a $($r.Inf.Name) package; left alone (an offline install, install.cmd W:\ from WinPE, updates it)."; Add-Stay $r.Dir 'its file is not from such a package, install it from WinPE'; continue }
    $old = Read-Inf $oldInf
    $ov = if ($old.Date) { '{0:MM/dd/yyyy},{1}' -f $old.Date, $old.Version } else { 'no DriverVer' }
    if (-not $r.Pkg.Date -or ($old.Date -and -not (Test-Newer $r.Pkg $old))) { Detail "${tag}: up to date (ImagePath $cur, $ov)."; continue }
    $chg = Get-InfChange $oldInf $r.Inf.FullName $r.Service
    if ($chg.Stop) { Detail "${tag}: left on $cur ($ov): the new INF installs something else ($($chg.Stop)); an offline install (install.cmd W:\ from WinPE) updates it."; Add-Stay $r.Dir "on $($old.Version): the new one needs an install from WinPE"; continue }
    $src = Join-Path $r.Inf.DirectoryName $r.Binary
    if (-not (Test-Path -LiteralPath $src)) { Say "${tag}: no $($r.Binary) in drivers\$($r.Dir)."; $failed++; continue }
    $to = $null
    if (-not $Plan -or $FakeStore) { $to = Find-StagedCopy $store $r.Inf.Name $src }
    if (-not $to) {
        if ($Plan) {
            $to = [pscustomobject]@{ ImagePath = "\SystemRoot\System32\DriverStore\FileRepository\$($r.Inf.Name.ToLowerInvariant())_arm64_<staged>\$($r.Binary)"; File = $null }
        } else { Say "${tag}: the staged copy of $($r.Binary) is not in $store; left on $cur."; Add-Stay $r.Dir "on $($old.Version): the new file is not in the driver store"; $failed++; continue }
    }
    if (-not $Plan) {
        # The boot loader checks the image's signature; never point a
        # service at a file that does not have a good one.
        $sig = Get-AuthenticodeSignature -LiteralPath $to.File
        if ($sig.Status -eq 'NotSigned' -or $sig.Status -eq 'HashMismatch') { Say "${tag}: $($to.File) signature: $($sig.Status); left on $cur."; Add-Stay $r.Dir "on $($old.Version): the new file has no good signature"; $failed++; continue }
    }
    if ($cur -ieq $to.ImagePath) { Detail "${tag}: up to date (ImagePath $cur)."; continue }
    Detail "${tag}: $(if ($Plan) { 'would point' } else { 'points' }) ImagePath at the new package's $($r.Binary): $($to.ImagePath) (now $cur, $ov; new $nv; the INFs install the same). At the next boot every device of $($r.Service) loads it."
    foreach ($v in $chg.Values) {
        $was = Get-ServiceValue $r.Service $v.Key $v.Name
        if ($v.Keep -and $null -ne $was) { continue }
        Detail "    $(if ($Plan) { 'would set' } else { 'sets' }) $($r.Service)\$($v.Key)\$($v.Name) = $($v.Value), as the new INF does"
        $svcValues += [pscustomobject]@{ Service = $r.Service; Key = $v.Key; Name = $v.Name; Value = $v.Value; Previous = $was }
    }
    $repoint += [pscustomobject]@{ Service = $r.Service; Image = $to.ImagePath; Previous = $cur }
    $svcExpect += [ordered]@{ service = $r.Service; dir = $r.Dir; inf = $r.Inf.Name; image = $to.ImagePath; previous = $cur
                              date = $r.Pkg.Date.ToString('yyyy-MM-dd'); version = $r.Pkg.Version.ToString() }
}

# The firmware, before the restart that starts the drivers: once per chip
# (a Wi-Fi driver and bcm4345bt on one board need the same run).
$firmware = @()
$fwChips = @{}
foreach ($d in @('bcmwlwdi', 'bcmwlwifi', 'bcm4345bt')) {
    if (($dirs -contains $d) -and $WifiFirmware[$d].ContainsKey($Board)) {
        $c = $WifiFirmware[$d][$Board]
        if (-not $fwChips.ContainsKey($c)) { $fwChips[$c] = 1; $firmware += "$d $c" }
    }
}
foreach ($fw in $firmware) {
    $d, $chip = $fw -split ' '
    $fwScript = Join-Path $here 'install-firmware.ps1'
    $later = "powershell -ExecutionPolicy Bypass -File `"$fwScript`" -Chip $chip"
    if ($Plan) { Say "${d}: would run install-firmware.ps1 -Chip $chip (Wi-Fi firmware and Bluetooth patchram, downloaded: not in the package)."; continue }
    if (-not (Test-Path -LiteralPath $fwScript)) { Say "${d}: no install-firmware.ps1 in the package; Wi-Fi will not start and Bluetooth runs its ROM firmware without these files."; $failed++; continue }
    # A native PowerShell: an x86 one (Windows 10 on Arm may start that)
    # sees System32 redirected, and the driver reads System32\drivers\brcm.
    $ps = Native 'WindowsPowerShell\v1.0\powershell.exe'
    Say "${d}: install-firmware.ps1 -Chip $chip (Wi-Fi firmware and Bluetooth patchram)..."
    # 2>&1 under 'Stop' turns the child's first stderr line into a
    # terminating error in Windows PowerShell 5.1.
    $ErrorActionPreference = 'Continue'
    $o = & $ps -NoProfile -ExecutionPolicy Bypass -File $fwScript -Chip $chip 2>&1
    $rc = $LASTEXITCODE
    $ErrorActionPreference = 'Stop'
    Tell $o ($rc -ne 0)
    if ($rc -ne 0) {
        Say "${d}: the firmware is not installed (exit $rc). The drivers are staged; Wi-Fi starts and Bluetooth loads its patchram once the files are in place: with a network, run $later and restart."
    }
}

if ($BoardFirmware.ContainsKey($Board)) {
    foreach ($f in $BoardFirmware[$Board]) {
        $d = $f.Dir
        if ($dirs -notcontains $d) { continue }
        $fwScript = Join-Path $here $f.Script
        $later = "powershell -ExecutionPolicy Bypass -File `"$fwScript`""
        if ($Plan) { Say "${d}: would run $($f.Script) ($($f.What), downloaded: not in the package)."; continue }
        if (-not (Test-Path -LiteralPath $fwScript)) { Say "${d}: no $($f.Script) in the package; $d does not start without the $($f.What)."; $failed++; continue }
        $ps = Native 'WindowsPowerShell\v1.0\powershell.exe'
        Say "${d}: $($f.Script) ($($f.What))..."
        $ErrorActionPreference = 'Continue'
        $o = & $ps -NoProfile -ExecutionPolicy Bypass -File $fwScript 2>&1
        $rc = $LASTEXITCODE
        $ErrorActionPreference = 'Stop'
        Tell $o ($rc -ne 0)
        if ($rc -ne 0) {
            Say "${d}: the $($f.What) is not installed (exit $rc). The driver is staged; with a network, run $later and restart."
        }
    }
}

# rkvenc: the INF registers the H.264 encoder for Media Foundation. One that
# encoder.ps1 -On registered in Program Files is brought to this version.
if ($dirs -contains 'rkvenc') {
    $enc = Join-Path $here 'drivers\rkvenc'
    if (Test-Path -LiteralPath (Join-Path $env:ProgramFiles 'rkvencmft\rkvencmft.dll')) {
        if ($Plan) { Say 'rkvenc: would update the registered Media Foundation encoder.' }
        else {
            $o = & (Join-Path $enc 'rkvencmft-tool.exe') register
            $rc = $LASTEXITCODE
            Tell $o ($rc -ne 0)
            if ($rc -ne 0) { Say "rkvenc: the Media Foundation encoder was not updated (exit $rc)."; $failed++ }
        }
    }
    Detail "rkvenc: experimental. H.264 encoding is on after the restart if the firmware shows the encoder (`"Video encoder (experimental)`" in its setup). To turn it off: powershell -ExecutionPolicy Bypass -File `"$(Join-Path $enc 'encoder.ps1')`" -Off"
}

$unmap = @()
foreach ($d in $dirs) { if ($UnmapInbox.ContainsKey($d)) { $unmap += $UnmapInbox[$d] } }
foreach ($u in $unmap) {
    $f = $u -split ' '
    Detail "$(if ($Plan) { 'Would remove' } else { 'Removing' }) $($f[1]) from the DriverDatabase entry for $($f[0]) (the package's driver takes that ID)."
}
foreach ($d in @($dirs | Where-Object { $DisableInbox.ContainsKey($_) })) {
    $s = $DisableInbox[$d]
    $id = ($UnmapInbox[$d] -split ' ')[0]
    $inUse = @($devices | Where-Object { $_.Present -and $_.Ids -contains $id } | Where-Object { $c = Get-DriverOf $_.Id; $c -and (Split-Path $c.Inf -Leaf) -ieq "$s.inf" })
    if ($inUse.Count) { Detail "${d}: a drive runs on $s now ($($inUse[0].Id)), so its service stays enabled."; continue }
    if ($Plan) { Say "${d}: would disable the service $s (it hangs Windows on this board)."; continue }
    $k = "HKLM:\SYSTEM\CurrentControlSet\Services\$s"
    if (-not (Test-Path -LiteralPath $k)) { Detail "${d}: no service $s here."; continue }
    try {
        if (Test-Path -LiteralPath "$k\StartOverride") { Remove-Item -LiteralPath "$k\StartOverride" -Recurse -Force }
        Set-ItemProperty -LiteralPath $k -Name Start -Value 4 -Type DWord
        Detail "${d}: disabled the service $s (it hangs Windows on this board; to undo: Start 0 in $k)."
    } catch { Say "${d}: could not disable the service ${s}: $_"; $failed++ }
}

# 4a. The audio instances an older package left behind.
$audioCleanup = $false
if ($dirs -contains 'csaudiork3x' -or $dirs -contains 'rk3xi2sbus') {
    $aud = @($devices | Where-Object { $_.Id.StartsWith('CSAUDIO\RK&CLTR\', [StringComparison]::OrdinalIgnoreCase) })
    $live = @{}
    foreach ($a in $aud) { if ($a.Present -and $a.Parent) { $live[$a.Parent.ToUpperInvariant()] = $a.Id } }
    foreach ($a in $aud) {
        $leaf = ($a.Id -split '\\')[-1]
        if (-not $a.Present -and $a.Parent -and $live.ContainsKey($a.Parent.ToUpperInvariant())) {
            $ne = @($devices | Where-Object { -not $_.Present -and $_.Parent -ieq $a.Id -and $_.Id.StartsWith('SWD\MMDEVAPI\', [StringComparison]::OrdinalIgnoreCase) }).Count
            Detail "audio: $($a.Id) is not present, $($live[$a.Parent.ToUpperInvariant()]) replaced it on $($a.Parent): the boot check removes it and its $ne non-present endpoint(s) and renumbers the endpoint names."
            $audioCleanup = $true
        } elseif ($a.Present -and $leaf -notmatch '^[0-9A-Fa-f]{8}$') {
            Detail "audio: $($a.Id) has an instance ID from before rk3xi2sbus named the audio devices after the SAI: after the restart it comes back as CSAUDIO\RK&CLTR\<SAI base>, and the boot check removes the old instance and its endpoints and renumbers the endpoint names."
            $audioCleanup = $true
        }
    }
}

# expected.json for verify-bound.ps1.
function Get-Expected {
    $devs = @($mark | ForEach-Object {
        $e = $expect[$_]
        $o = [ordered]@{ id = $e.Id; name = $e.Name; dir = $e.Dir; inf = $e.Inf
                    date = $(if ($e.Date) { $e.Date.ToString('yyyy-MM-dd') } else { '' }); version = $e.Version.ToString() }
        # Not present at the install, marked: verify-bound.ps1 says so and
        # checks it only once it is back.
        if ($script:absent[$_]) { $o['absent'] = $true }
        # Ethernet: the package to go back to, and the one to take out then.
        if ($e.PSObject.Properties['Old']) {
            $new = if ($Plan) { 'oem<staged>.inf' } else { $script:published[$e.Dir] }
            if ($new -and $new -ine $e.Old) { $o['fallback'] = [ordered]@{ new = $new; old = $e.Old } }
        }
        $o
    })
    $m = @($script:matchInfs | Where-Object { $_ })
    $sv = @($script:svcExpect | Where-Object { $_ })
    $o = [ordered]@{ package = $pkgVer; board = $Board; created = (Get-Date -Format s); gputable = @($(if ($gtSrc) { $add })); devices = $devs; match = $m; services = $sv; audio = [bool]$script:audioCleanup }
    ConvertTo-Json -InputObject $o -Depth 5
}

$followup = "at the next boot the SYSTEM task $VerifyTask checks that the $($mark.Count) marked device(s) took the new driver ($($absent.Count) not present now: checked once they are back) and that the $($repoint.Count) service(s) pointed at a new image still are (sc qc)$(if ($audioCleanup) { ', removes the audio devices an older package left behind' }), marks any device that did not once more and asks for one more restart (it restarts by itself only when nobody is signed in), then removes itself. Log: $state\verify-bound.log."

if ($r88) { foreach ($m in $r88Temp) { Say $m } }
$stayLine = if ($stay.Count) { "Drivers that stay as they are: $($stay -join '; ')." } else { 'Drivers that stay as they are: none, all are new or up to date.' }

if ($Plan) {
    Say "$($mark.Count) device(s) would be marked for reinstall ($($absent.Count) of them not present)."
    Say "$($repoint.Count) service(s) would be pointed at the new package's image."
    if ($gtSrc) { Say "GPU table: would copy $gtName to System32\acpitabl.dat." }
    Say $(if ($mark.Count -or $repoint.Count -or $audioCleanup -or $gtSrc) { "Follow-up check (would be set up): $followup" } else { 'Follow-up check: none, nothing would be marked or pointed.' })
    if ($ExpectedOut) { Get-Expected | Out-File -FilePath $ExpectedOut -Encoding utf8 }
    Say $stayLine
    exit $(if ($failed) { 1 } else { 0 })
}

function Register-Followup {
    if ($state -match '\s') { throw "the follow-up folder has a space in its path: $state" }
    $top = Split-Path -Parent $state
    foreach ($dir in $top, $state) {
        if (Test-Path -LiteralPath $dir) {
            if ((Get-Item -LiteralPath $dir -Force).Attributes -band [IO.FileAttributes]::ReparsePoint) { throw "$dir is a link" }
        } else { New-Item -ItemType Directory -Path $dir | Out-Null }
        Set-AdminOnly $dir
    }
    # undo-storage.cmd stays: a second run before the restart has nothing to point.
    Get-ChildItem -LiteralPath $state -Force | Where-Object { $_.Name -ne 'undo-storage.cmd' } | Remove-Item -Recurse -Force
    foreach ($f in 'verify-bound.ps1', 'mark-reinstall.ps1') {
        Copy-Item -LiteralPath (Join-Path $here $f) -Destination $state -Force
    }
    Get-Expected | Out-File -FilePath (Join-Path $state 'expected.json') -Encoding utf8
    '{ "retries": 0, "max": 1 }' | Out-File -FilePath (Join-Path $state 'state.json') -Encoding ascii
    Unregister-ScheduledTask -TaskName 'rk3576-drivers-restart-notice' -Confirm:$false -ErrorAction SilentlyContinue
    $a = New-ScheduledTaskAction -Execute 'powershell.exe' -Argument "-NoProfile -ExecutionPolicy Bypass -File $state\verify-bound.ps1"
    $t = New-ScheduledTaskTrigger -AtStartup
    $t.Delay = 'PT2M'
    $p = New-ScheduledTaskPrincipal -UserId 'SYSTEM' -LogonType ServiceAccount -RunLevel Highest
    $s = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries -ExecutionTimeLimit (New-TimeSpan -Minutes 30)
    Register-ScheduledTask -TaskName $VerifyTask -Action $a -Trigger $t -Principal $p -Settings $s -Force | Out-Null
}

if ($mark.Count -or $unmap.Count -or $repoint.Count) {
    # The task runs mark-reinstall.ps1 from a folder with no spaces in it.
    if ($work -match '\s') { Say "The work folder has a space in its path: $work"; exit 1 }
    New-Item -ItemType Directory -Path $work | Out-Null
    Copy-Item -LiteralPath (Join-Path $here 'mark-reinstall.ps1') -Destination $work -Force
    $mark | Out-File -FilePath (Join-Path $work 'reinstall.txt') -Encoding ascii
    if ($unmap.Count) { $unmap | Out-File -FilePath (Join-Path $work 'unmap.txt') -Encoding ascii }
    if ($repoint.Count) { $repoint | ForEach-Object { "$($_.Service)`t$($_.Image)" } | Out-File -FilePath (Join-Path $work 'images.txt') -Encoding ascii }
    if ($svcValues.Count) { $svcValues | ForEach-Object { "$($_.Service)`t$($_.Key)`t$($_.Name)`t$($_.Value)" } | Out-File -FilePath (Join-Path $work 'values.txt') -Encoding ascii }
    $ml = $null
    try { $ml = Invoke-MarkTask $work } catch { Say "$_."; $failed++; $ml = @() }
    if ($null -eq $ml) { Say 'mark-reinstall.ps1 did not run (no log after 90 s).'; $failed++ }
    elseif ($ml.Count) {
        $ml | ForEach-Object { Detail "  $_" }
        foreach ($id in $mark) {
            $k = "HKLM:\SYSTEM\CurrentControlSet\Enum\$id"
            $cf = 0
            try { $cf = [int](Get-ItemProperty -LiteralPath $k -Name ConfigFlags).ConfigFlags } catch { }
            if (-not ($cf -band 0x20)) { Say ("{0}: ConfigFlags 0x{1:x8}, the reinstall bit is not set." -f $id, $cf); $failed++ }
        }
        foreach ($u in $unmap) {
            $f = $u -split ' '
            foreach ($h in 'SYSTEM', 'DRIVERS') {
                if (Get-ItemProperty -LiteralPath "HKLM:\$h\DriverDatabase\DeviceIds\$($f[0])" -Name $f[1] -ErrorAction SilentlyContinue) {
                    Say "$($f[0]): $($f[1]) is still in the DriverDatabase in HKLM\$h."; $failed++
                }
            }
        }
        foreach ($r in $repoint) {
            $now = Get-ServiceImage $r.Service
            if ($now -ine $r.Image) { Say "service $($r.Service): ImagePath is $now, not $($r.Image)."; $failed++; continue }
            Detail "service $($r.Service): ImagePath $($r.Image), before $($r.Previous). If Windows does not start with it, from WinPE: W:\ProgramData\RK3576\drivers\undo-storage.cmd W: puts it back. Do not delete the old package, and do not delete the new package from the DriverStore while no device is bound to it: the service runs from it."
        }
    }
}
Detail "$($mark.Count) device(s) marked for reinstall ($($absent.Count) of them not present), $($repoint.Count) service(s) pointed at the new image."

# The GPU table, last: without the drivers there is nothing to start.
if ($gtSrc -and $failed) {
    Say 'GPU table: not written, because a step before it failed.'
    $gtSrc = $null
} elseif ($gtSrc) {
    try {
        $top = Split-Path -Parent $GtDir
        foreach ($dir in $top, $GtDir) {
            if (-not (Test-Path -LiteralPath $dir)) { New-Item -ItemType Directory -Path $dir | Out-Null }
            elseif ((Get-Item -LiteralPath $dir -Force).Attributes -band [IO.FileAttributes]::ReparsePoint) { throw "$dir is a link" }
            Set-AdminOnly $dir
        }
        $gtTo = Join-Path $Sys 'acpitabl.dat'
        $h = Get-GtHash $gtTo
        if ($h -and $gtOurs -notcontains $h) { throw 'there is an acpitabl.dat of others now' }
        # The record first: a file without it could not be taken out again.
        ConvertTo-Json -InputObject ([ordered]@{ format = 1; board = $Board; package = $pkgVer; hash = $gtNew; parts = @($add) }) | Out-File -FilePath $GtFile -Encoding utf8
        Copy-Item -LiteralPath $gtSrc -Destination $gtTo -Force
        if ((Get-GtHash $gtTo) -ne $gtNew) { throw 'the copy is not the same' }
        Say "GPU table: $gtName is now System32\acpitabl.dat. Windows gets its devices at the next start."
    } catch { Say "GPU table: not written ($_)."; $failed++; $gtSrc = $null }
}
if ($mark.Count -or $repoint.Count -or $audioCleanup -or $gtSrc) {
    try {
        Register-Followup
        if ($repoint.Count) { Get-UndoScript $repoint $svcValues | Out-File -FilePath (Join-Path $state 'undo-storage.cmd') -Encoding ascii }
        Detail "Follow-up check set up: $followup"
    }
    catch { Say "Could not set up the follow-up check ($_): if a device keeps its old driver after the restart, run install.cmd /online again."; $failed++ }
}

if ($stay.Count) { Say $stayLine } else { Detail $stayLine }
try {
    New-Item -ItemType Directory -Force -Path $work | Out-Null
    $log | Out-File -FilePath (Join-Path $work 'install-online.log') -Encoding utf8
} catch { }
if ($r88) {
    $rec.folders = @($rec.folders) + (Split-Path $work -Leaf)
    Save-R88Record $rec
}
# The way back, for what this run changed.
function Show-WayBack {
    if ($r88) { Write-Host 'To go back: install.cmd /uninstall rk3588, then restart. It removes only what this installed.' }
    elseif ($gtSrc) { Write-Host "To take the GPU table out: install.cmd /uninstall $Board, then restart. The drivers stay." }
    if ($gtSrc) {
        Write-Host 'If Windows does not start or the screen stays black: switch the power off and on until Automatic Repair opens, and in its'
        Write-Host 'command prompt, with the letter of the Windows drive:'
        Write-Host '    del C:\Windows\System32\acpitabl.dat'
    } elseif ($r88) {
        Write-Host 'If the screen stays black after the restart: wait two minutes, then switch the power off and on until Windows opens'
        Write-Host 'Automatic Repair (or boot a WinPE stick), and in its command prompt, with the letter of the Windows drive, turn the driver off:'
        Write-Host '    reg load HKLM\S C:\Windows\System32\config\SYSTEM'
        Write-Host '    reg add HKLM\S\ControlSet001\Services\maliwddm /v Start /t REG_DWORD /d 4 /f'
        Write-Host '    reg unload HKLM\S'
    }
    if ($repoint.Count) { Write-Host 'If Windows does not start from its disk: from WinPE, W:\ProgramData\RK3576\drivers\undo-storage.cmd W: (W: is the drive of Windows).' }
}
if ($failed) {
    Show-WayBack
    Write-Host "$failed step(s) failed (log: $work\install-online.log)."
    Result 'failed' 'step_failed'
    exit 1
}
Write-Host ''
Write-Host "Done: the Rockchip drivers $pkgVer for $Board are in Windows and start with the next restart."
Write-Host 'Now: restart Windows (shutdown /r /t 0). Until then do not disable, enable or restart a device, the graphics adapter above all.'
if ($mark.Count -or $repoint.Count -or $audioCleanup -or $gtSrc) { Write-Host 'Two minutes after it a check runs by itself, and tells you when one more restart is needed.' }
Write-Host ''
Show-WayBack
Write-Host "All details: $work\install-online.log"
Result 'done'
exit 0
