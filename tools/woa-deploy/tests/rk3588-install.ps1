# rk3588-install.ps1 - deploy-rk3588.cmd as a whole, onto a virtual disk with a
# firmware image on it, and what is on the disk afterwards.
#
#   rk3588-install.ps1 -Stick <folder like the stick> -Firmware <image>
#
# <Stick> has woa-deploy\ (with an x64 woadisk.exe), rk3576-drivers\ and
# sources\install.esd. As administrator; about 40 minutes and 30 GB.
#
# Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
# SPDX-License-Identifier: GPL-2.0-only
param([Parameter(Mandatory = $true)][string]$Stick, [Parameter(Mandatory = $true)][string]$Firmware, [string]$Edition = 'Windows 11 Pro')
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'rk3588-vdisk.ps1')
function Check([string]$what, [bool]$good) {
    Write-Host "$(if ($good) { 'ok  ' } else { 'FAIL' }) $what"
    if (-not $good) { $script:bad++ }
}
$script:bad = 0
$n = New-VDisk install 60000
Write-Raw $n 0 ([IO.File]::ReadAllBytes($Firmware))
$was = Read-Raw $n 0 16MB
subst K: $Stick
$env:WOA_DEPLOY_TEST = '1'
$env:WOA_PLAN_CPU = 'Rockchip RK3588S'
$env:WOA_DEPLOY_CONFIRM = 'ERASE'
$env:WOA_DEPLOY_TARGET = 'virtual'
$env:WOA_DEPLOY_INDEX = "$((Get-WindowsImage -ImagePath "$Stick\sources\install.esd" | Where-Object ImageName -eq $Edition).ImageIndex)"
cmd /c 'K:\woa-deploy\deploy-rk3588.cmd < nul 2>&1' | ForEach-Object { if ("$_".Trim() -and $_ -notmatch '^\[') { Write-Host "   | $_" } }
$rc = $LASTEXITCODE
Check "deploy-rk3588.cmd: exit $rc" ($rc -eq 0)
if ($rc) { Get-Content K:\woa-deploy\deploy.log -Tail 60; exit 1 }
Check 'the firmware is byte for byte the same' (Same-Bytes $was (Read-Raw $n 0 16MB) 17408 8MB)
$p = @(Get-Partition -DiskNumber $n | Sort-Object Offset)
$p | Format-Table PartitionNumber, Offset, Size, GptType, DriveLetter | Out-Host
Check 'four partitions, the second an EFI system partition' ($p.Count -eq 4 -and $p[1].GptType -eq '{c12a7328-f81f-11d2-ba4b-00a0c93ec93b}')
foreach ($f in 'S:\EFI\Boot\bootaa64.efi', 'S:\EFI\Microsoft\Boot\bootmgfw.efi', 'S:\EFI\Microsoft\Boot\BCD', 'W:\Windows\System32\drivers\sdstor.sys', 'W:\rockchip-drivers\install.cmd') { Check $f (Test-Path $f) }
$b = [IO.File]::ReadAllBytes('S:\EFI\Boot\bootaa64.efi')
Check 'the boot program is an ARM64 one' ([BitConverter]::ToUInt16($b, [BitConverter]::ToInt32($b, 60) + 4) -eq 0xAA64)
$bcd = @(bcdedit /store S:\EFI\Microsoft\Boot\BCD /enum '{default}') -join "`n"
Check 'test signing is on for it' ($bcd -match '(?m)^testsigning\s+Yes')
reg load HKLM\RKCHK W:\Windows\System32\config\SYSTEM | Out-Null
foreach ($s in @(@('rk3xnvme11', 0), @('stornvme', 4), @('storahci', 4), @('dwcsdhc', 0), @('dwcmshc', 0), @('rk3xgpio', 0), @('sdstor', 0), @('sdbus', 4))) {
    $v = (Get-ItemProperty "HKLM:\RKCHK\ControlSet001\Services\$($s[0])" -ErrorAction SilentlyContinue).Start
    Check "$($s[0]) Start $v, want $($s[1])" ($v -eq $s[1])
}
# The ones that wait for the check of /online.
foreach ($s in 'maliwddm', 'vdpu383', 'rknpumcdm') { Check "no $s yet" (-not (Test-Path "HKLM:\RKCHK\ControlSet001\Services\$s")) }
$tz = (Get-ItemProperty 'HKLM:\RKCHK\ControlSet001\Control\TimeZoneInformation').RealTimeIsUniversal
Check 'the clock holds UTC' ($tz -eq 1)
[gc]::Collect(); [gc]::WaitForPendingFinalizers(); reg unload HKLM\RKCHK | Out-Null
reg load HKLM\RKCHK W:\Windows\System32\config\SOFTWARE | Out-Null
$zdp = (Get-ItemProperty 'HKLM:\RKCHK\Microsoft\Windows\CurrentVersion\OOBE\TestHooks' -ErrorAction SilentlyContinue).TestZDPScanTimeoutSeconds
$pol = (Get-ItemProperty 'HKLM:\RKCHK\Policies\Microsoft\Windows\OOBE' -ErrorAction SilentlyContinue).AllowOOBEUpdates
Check 'the first setup does not look for updates' ($zdp -eq 1 -and $pol -eq 0)
[gc]::Collect(); [gc]::WaitForPendingFinalizers(); reg unload HKLM\RKCHK | Out-Null
Check 'and the way back is in place' ((Test-Path W:\Windows\Setup\Scripts\oobe-back.ps1) -and (Get-Content W:\Windows\Setup\Scripts\SetupComplete.cmd -Raw) -like '*rockchip-oobe-back*')
$tools = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$chk = "$tools\checks\real-image.ps1"
$ids = "$tools\rk3576-drivers\board-ids.tsv"
powershell -NoProfile -ExecutionPolicy Bypass -File $chk -Image W:\ -Package "$Stick\rk3576-drivers" -Board rk3588-base -Ids $ids
Check 'every base driver is where Windows looks for it' ($LASTEXITCODE -eq 0)
# The whole offline list on top: what a user with an image of his own does.
cmd /c "$Stick\rk3576-drivers\install.cmd W:\ rk3588"
Check 'install.cmd W:\ rk3588' ($LASTEXITCODE -eq 0)
powershell -NoProfile -ExecutionPolicy Bypass -File $chk -Image W:\ -Package "$Stick\rk3576-drivers" -Board rk3588 -Ids $ids
Check 'every driver of rk3588 too' ($LASTEXITCODE -eq 0)
Check 'the GPU firmware' (Test-Path W:\Windows\System32\drivers\mali_csffw.bin)
# For docs: which network adapters Windows itself drives.
Get-ChildItem W:\Windows\System32\DriverStore\FileRepository -Directory | Where-Object Name -match '^(rt|e1|e2|netr|netax|msux|usbn)' | ForEach-Object { Write-Host "   inbox network: $($_.Name)" }
subst K: /d
Remove-VDisk install
if ($bad) { Write-Host "$bad check(s) failed"; exit 1 }
Write-Host 'the installer passes'
exit 0
