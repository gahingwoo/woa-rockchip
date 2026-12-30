# build-stick.ps1 - the files of the RK3588 WinPE stick (docs/install-rk3588.md).
#
#   build-stick.ps1 -Package <rk3576-drivers folder> -Woadisk <woadisk.exe> -Out <folder>
#
# A stick of its own, not the one of winpe.yml, for three reasons: the RK3576
# drivers there bind the RK3588's SD slot and refuse it; WinPE needs
# rk3xnvme11 in place of stornvme here, and stornvme on the ROCK 4D; and the
# RK3588 can start a WinPE of 24H2, in which the USB 2.0 ports work too and
# whose DISM matches the Windows it installs. The RK3576 cannot.
#
# WinPE comes from Microsoft's ADK add-on (/layout, then the MSIs unpacked:
# nothing is installed). Its boot.wim gets the drivers the way an installed
# Windows gets them: install.cmd <image>\ rk3588 /base. Needs Windows with
# DISM 26100 or later, as administrator, and 10 GB.
#
# Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
# SPDX-License-Identifier: GPL-2.0-only
param(
    [Parameter(Mandatory = $true)][string]$Package,
    [Parameter(Mandatory = $true)][string]$Woadisk,
    [Parameter(Mandatory = $true)][string]$Out,
    [string]$Work = 'C:\rk3588-pe',
    # Windows PE add-on for the ADK 10.1.26100 (December 2024)
    [string]$Url = 'https://go.microsoft.com/fwlink/?linkid=2289981',
    [int]$Build = 26100
)
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$repo = (Resolve-Path (Join-Path $here '..\..\..')).Path
function Run([string]$what, [scriptblock]$do) {
    Write-Host "== $what"
    $global:LASTEXITCODE = 0
    & $do | Out-Host
    if ($LASTEXITCODE) { throw "${what}: exit $LASTEXITCODE" }
}
foreach ($f in "$Package\install.cmd", "$Package\boards\rk3588-base-builds.txt", $Woadisk) { if (-not (Test-Path $f)) { throw "no $f" } }
if (Test-Path $Out) { throw "$Out is there already" }
New-Item -ItemType Directory -Force $Work, "$Work\mount" | Out-Null

Write-Host '== download WinPE'
$setup = "$Work\adkwinpesetup.exe"
for ($i = 1; -not (Test-Path $setup); $i++) {
    try { Invoke-WebRequest -Uri $Url -OutFile $setup -UseBasicParsing } catch { if ($i -ge 5) { throw }; Start-Sleep 20 }
}
$p = Start-Process $setup -Wait -PassThru -ArgumentList '/quiet', '/norestart', '/ceip', 'off', '/layout', "$Work\layout"
if ($p.ExitCode) { throw "the ADK add-on's download: exit $($p.ExitCode)" }
foreach ($msi in Get-ChildItem "$Work\layout" -Recurse -Filter *.msi) {
    $p = Start-Process msiexec.exe -Wait -PassThru -ArgumentList '/a', "`"$($msi.FullName)`"", '/qn', "TARGETDIR=$Work\extract"
    if ($p.ExitCode) { Write-Host "   $($msi.Name): exit $($p.ExitCode), going on" }
}
$wim = Get-ChildItem "$Work\extract" -Recurse -Filter winpe.wim | Where-Object { $_.FullName -match '\\arm64\\' } | Select-Object -First 1
if (-not $wim) { throw 'no ARM64 winpe.wim in the add-on' }
$media = Join-Path $wim.Directory.Parent.FullName 'Media'
New-Item -ItemType Directory -Force "$Out\sources" | Out-Null
Copy-Item "$media\*" $Out -Recurse -Force
Copy-Item $wim.FullName "$Out\sources\boot.wim" -Force
Set-ItemProperty "$Out\sources\boot.wim" IsReadOnly $false
Remove-Item -Recurse -Force "$Work\layout", "$Work\extract"

$info = Get-WindowsImage -ImagePath "$Out\sources\boot.wim" -Index 1
Write-Host "WinPE $($info.Version), architecture $($info.Architecture)"
if (([version]$info.Version).Build -ne $Build -or $info.Architecture -ne 12) { throw "want an ARM64 WinPE $Build" }

$m = "$Work\mount"
Run 'mount' { dism /English /Mount-Image /ImageFile:"$Out\sources\boot.wim" /Index:1 /MountDir:$m | Select-Object -Last 1 }
try {
    # DISM unpacks the Windows image and the drivers there; the default is 32 MB.
    Run 'scratch space' { dism /English /Image:$m /Set-ScratchSpace:512 | Select-Object -Last 1 }
    # The drivers, stornvme and storahci off, the certificates: as into any Windows.
    $env:PSModulePath = "$env:SystemRoot\System32\WindowsPowerShell\v1.0\Modules"
    Run 'drivers' { cmd /c "`"$Package\install.cmd`" $m\ rk3588 /base" }
    foreach ($t in 'diskpart', 'dism', 'bcdboot', 'bcdedit', 'reg', 'find', 'xcopy', 'pnputil', 'ping', 'wpeutil') {
        if (-not (Test-Path "$m\Windows\System32\$t.exe")) { throw "this WinPE has no $t.exe, which the installer uses" }
    }
    # rkcp0d20-ehci is Windows' own usbehci with one setting. A usbehci that
    # does not know it crashes on the first USB 2.0 port.
    $inf = Get-ChildItem "$m\Windows\System32\DriverStore\FileRepository" -Directory -Filter 'usbport.inf_arm64_*' | Select-Object -First 1
    if (-not $inf -or -not (Test-Path "$m\Windows\INF\usbport.inf")) { throw 'this WinPE has no usbport.inf for the USB 2.0 ports' }
    $knows = @(Get-ChildItem $inf.FullName, "$m\Windows\System32\drivers" -Recurse -Include usbehci.sys, usbport.sys | Where-Object {
        [Text.Encoding]::Unicode.GetString([IO.File]::ReadAllBytes($_.FullName)).Contains('NoInterlockedOpOnCommonBuffers') })
    $knows | ForEach-Object { Write-Host "   knows NoInterlockedOpOnCommonBuffers: $($_.FullName)" }
    if (-not $knows) { throw 'the usbehci of this WinPE does not know NoInterlockedOpOnCommonBuffers: it would crash' }
    Copy-Item "$here\startnet.cmd" "$m\Windows\System32\startnet.cmd" -Force
    reg load HKLM\RKPE "$m\Windows\System32\config\SYSTEM" | Out-Null
    $s = @{}
    foreach ($n in 'rk3xnvme11', 'dwcsdhc', 'dwcmshc', 'rk3xgpio', 'stornvme', 'storahci') {
        $s[$n] = (Get-ItemProperty "HKLM:\RKPE\ControlSet001\Services\$n" -ErrorAction SilentlyContinue).Start
        Write-Host "   $n Start $($s[$n])"
    }
    [gc]::Collect(); [gc]::WaitForPendingFinalizers()
    reg unload HKLM\RKPE | Out-Null
    if ($LASTEXITCODE) { throw 'the SYSTEM hive stayed loaded' }
    if ($s['stornvme'] -ne 4 -or $s['storahci'] -ne 4) { throw 'stornvme or storahci is still on: WinPE would hang' }
    if ($s['rk3xnvme11'] -ne 0) { throw 'rk3xnvme11 is no boot driver in WinPE' }
} catch {
    dism /English /Unmount-Image /MountDir:$m /Discard | Out-Null
    throw
}
Run 'unmount' { dism /English /Unmount-Image /MountDir:$m /Commit | Select-Object -Last 1 }

$bcd = "$Out\EFI\Microsoft\Boot\BCD"
foreach ($o in 'testsigning', 'nointegritychecks') { Run "BCD $o" { bcdedit /store $bcd /set '{default}' $o on } }
bcdedit /store $bcd /enum '{default}' | Out-Host

New-Item -ItemType Directory -Force "$Out\woa-deploy", "$Out\woa-licenses" | Out-Null
Copy-Item "$here\deploy-rk3588.cmd", "$here\oobe-updates.cmd", "$here\oobe-back.ps1" "$Out\woa-deploy\"
Copy-Item $Woadisk "$Out\woa-deploy\woadisk.exe"
Copy-Item $Package "$Out\rk3576-drivers" -Recurse
Copy-Item "$repo\LICENSE", "$repo\LICENSES.txt", "$repo\THIRD_PARTY.md" "$Out\woa-licenses\"
foreach ($f in 'EFI\Boot\bootaa64.efi', 'sources\boot.wim', 'woa-deploy\woadisk.exe', 'woa-deploy\deploy-rk3588.cmd', 'woa-deploy\oobe-updates.cmd', 'woa-deploy\oobe-back.ps1') {
    if (-not (Test-Path "$Out\$f")) { throw "$f is missing" }
}
'{0:N0} MB' -f ((Get-ChildItem $Out -Recurse -File | Measure-Object Length -Sum).Sum / 1MB)
$global:LASTEXITCODE = 0
