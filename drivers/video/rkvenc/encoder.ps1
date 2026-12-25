# encoder.ps1 - the video encoder of the RK3588 or the RK3576 for Windows
# programs. H.264 is on once the driver is installed; here it is turned off
# and on again, and HEVC (RK3588) and Store apps are added. Run as
# administrator, with rkvencmft.dll and rkvencmft-tool.exe next to it.
#
#   encoder.ps1             what is installed and on. Changes nothing
#   encoder.ps1 -On         open rkvenc to every desktop program and register
#                           the H.264 and HEVC encoders for Media Foundation.
#                           Each first records a second; HEVC is left out
#                           again when that fails
#   encoder.ps1 -On -Store  also for apps from the Store and sandboxed programs
#   encoder.ps1 -Off        undo that; the driver stays installed
#   encoder.ps1 -Remove     -Off, and remove the driver too
#
# -NoDevice (for CI): -On without the device, only the registration.
# Exit: 0 done, 1 something failed, 3 not possible yet, nothing was changed.
#
# Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
# SPDX-License-Identifier: GPL-2.0-only

param([switch]$On, [switch]$Store, [switch]$Off, [switch]$Remove, [switch]$NoDevice)
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$tool = Join-Path $here 'rkvencmft-tool.exe'
$pnputil = Join-Path $env:SystemRoot 'System32\pnputil.exe'
$ids = 'RKCP0580', 'RKCP0510'      # RK3588, RK3576
$enum = $ids | ForEach-Object { "HKLM:\SYSTEM\CurrentControlSet\Enum\ACPI\$_" }
$dll = Join-Path $env:ProgramFiles 'rkvencmft\rkvencmft.dll'

function Stop-Here([string]$t, [int]$code = 1) { Write-Host $t; exit $code }
function Get-Encoder { $ids | ForEach-Object { Get-PnpDevice -InstanceId "ACPI\$_\*" -PresentOnly -ErrorAction SilentlyContinue } | Select-Object -First 1 }
# Every instance Windows knows, present or not.
function Get-Keys { @($enum | ForEach-Object { $e = $_; Get-ChildItem -LiteralPath $e -ErrorAction SilentlyContinue | ForEach-Object { "$e\$($_.PSChildName)\Device Parameters" } } | Where-Object { Test-Path -LiteralPath $_ }) }
function Get-Access([string]$key) { $v = Get-ItemProperty -LiteralPath $key -Name UserAccess -ErrorAction SilentlyContinue; if ($v) { [int]$v.UserAccess } else { 0 } }
function Invoke-Tool([string[]]$a) {
    & $tool @a | ForEach-Object { Write-Host "  $_" }
    return $LASTEXITCODE
}
# UserAccess is read when the driver starts. $true when it runs again.
function Restart-Encoder {
    $d = Get-Encoder
    if (-not $d) { return $true }
    & $pnputil /restart-device "$($d.InstanceId)" | Out-Null
    if ($LASTEXITCODE -ne 0) { return $false }
    for ($n = 0; $n -lt 20; $n++) { Start-Sleep -Seconds 1; if ((Get-Encoder).Status -eq 'OK') { return $true } }
    return $false
}
function Get-Packages {
    @(Get-ChildItem -LiteralPath (Join-Path $env:SystemRoot 'INF') -Filter 'oem*.inf' |
        Where-Object { Select-String -LiteralPath $_.FullName -Pattern 'ACPI\\RKCP0580\s*$', 'ACPI\\RKCP0510\s*$' -Quiet } | ForEach-Object { $_.Name })
}
# $true when all of it is undone.
function Undo-Encoder {
    $ok = (Invoke-Tool @('unregister')) -eq 0
    $changed = $false
    foreach ($k in Get-Keys) {
        # 0, not gone: the next driver update would turn it on again.
        if (Get-Access $k) { Set-ItemProperty -LiteralPath $k -Name UserAccess -Value 0 -Type DWord; $changed = $true }
    }
    if ($changed -and -not (Restart-Encoder)) { Write-Host 'The driver did not restart. Restart Windows to close it to programs.'; $ok = $false }
    return $ok
}

if (@($On, $Off, $Remove | Where-Object { $_ }).Count -gt 1 -or ($Store -and -not $On)) { Stop-Here 'Use one of -On [-Store], -Off and -Remove.' }
$me = New-Object Security.Principal.WindowsPrincipal ([Security.Principal.WindowsIdentity]::GetCurrent())
if (-not $me.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) { Stop-Here 'Run this from an administrator prompt.' 3 }
if (-not (Test-Path -LiteralPath $tool)) { Stop-Here "$tool is missing." 3 }

$dev = Get-Encoder
if ($On) {
    if (-not $NoDevice) {
        if (-not $dev) { Stop-Here 'No encoder: turn on "Video encoder (experimental)" in the firmware setup, start Windows and run this again.' 3 }
        $svc = "$((Get-PnpDeviceProperty -InstanceId $dev.InstanceId -KeyName DEVPKEY_Device_Service).Data)"
        if ($svc -ne 'rkvenc') { Stop-Here 'The driver is not on the device yet: run install.cmd /online with the board and /optional, restart Windows and run this again.' 3 }
        if ($dev.Status -ne 'OK') { Stop-Here "The driver does not run ($($dev.Problem)). The README of rkvenc says what to do after a hang." 3 }
    }
    $good = $false
    try {
        if (-not $NoDevice) {
            Set-ItemProperty -LiteralPath "HKLM:\SYSTEM\CurrentControlSet\Enum\$($dev.InstanceId)\Device Parameters" -Name UserAccess -Value $(if ($Store) { 2 } else { 1 }) -Type DWord
            if (-not (Restart-Encoder)) { throw 'the driver did not restart' }
        }
        if ((Invoke-Tool @('register')) -ne 0) { throw 'the encoder is not registered' }
        if (-not $NoDevice) {
            $probe = Join-Path ([IO.Path]::GetTempPath()) "rkvenc-$([guid]::NewGuid().ToString('N')).h264"
            try { if ((Invoke-Tool @('encode', $probe, '--count', '30')) -ne 0) { throw 'the first recording failed' } }
            finally { Remove-Item -LiteralPath $probe -Force -ErrorAction SilentlyContinue }
            try {
                if ((Invoke-Tool @('encode', $probe, '--count', '30', '--hevc')) -ne 0) {
                    Write-Host 'HEVC did not work and is left out. H.264 is not affected.'
                    if ((Invoke-Tool @('unregister', 'hevc')) -ne 0) { throw 'the HEVC encoder cannot be taken out' }
                }
            } finally { Remove-Item -LiteralPath $probe -Force -ErrorAction SilentlyContinue }
        }
        $good = $true
    } catch { Write-Host "Not turned on: $($_.Exception.Message)." }
    if (-not $good) { [void](Undo-Encoder); exit 1 }
    Write-Host 'The encoder is on. To turn it off: encoder.ps1 -Off'
    exit 0
}
if ($Off -or $Remove) {
    $ok = Undo-Encoder
    if ($Remove) {
        foreach ($n in Get-Packages) {
            & $pnputil /delete-driver $n /uninstall /force | Out-Null
            if (Test-Path -LiteralPath (Join-Path $env:SystemRoot "INF\$n")) { Write-Host "$n was not removed (pnputil exit $LASTEXITCODE): restart Windows and run this again."; $ok = $false }
            else { Write-Host "Removed $n." }
        }
        # Certificates of the packages for board tests (rkvenc-signed-arm64).
        # The driver package's own certificate stays: other drivers use it.
        if ($ok) {
            foreach ($s in 'Root', 'TrustedPublisher') {
                Get-ChildItem "Cert:\LocalMachine\$s" | Where-Object { $_.Subject -eq 'CN=woa-rockchip rkvenc test signing' } | Remove-Item -Force
            }
        }
        if ($dev) { Write-Host 'Turn off "Video encoder (experimental)" in the firmware setup too.' }
    }
    if (-not $ok) { exit 1 }
    Write-Host $(if ($Remove) { 'The encoder is removed.' } else { 'The encoder is off.' })
    exit 0
}

$pk = @(Get-Packages)
Write-Host "driver package:  $(if ($pk.Count) { $pk -join ', ' } else { 'not installed' })"
Write-Host "device:          $(if ($dev) { "$($dev.InstanceId), $($dev.Status)" } else { 'none: the firmware option is off' })"
$acc = 0
foreach ($k in Get-Keys) { $acc = [Math]::Max($acc, (Get-Access $k)) }
Write-Host "open to:         $(@('administrators only', 'desktop programs', 'desktop programs and Store apps')[[Math]::Min($acc, 2)])"
Write-Host "Media Foundation: $(if (Test-Path -LiteralPath 'HKLM:\SOFTWARE\Classes\CLSID\{FF41F06F-51EC-49A6-AEA7-8B8142A3A809}') { 'registered' } else { 'not registered' })"
exit 0
