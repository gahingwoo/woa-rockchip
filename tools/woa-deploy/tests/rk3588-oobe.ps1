# rk3588-oobe.ps1 - oobe-updates.cmd and its way back, on a made-up SOFTWARE key
# and Windows folder. As administrator. .github/workflows/drivers.yml runs it.
#
# Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
# SPDX-License-Identifier: GPL-2.0-only
$ErrorActionPreference = 'Stop'
$d = (Resolve-Path (Join-Path $PSScriptRoot '..\rk3588')).Path
$sw = 'HKLM\SOFTWARE\RKOOBE'; $ps = 'HKLM:\SOFTWARE\RKOOBE'
$win = Join-Path $env:TEMP ("rkoobe-" + [guid]::NewGuid().ToString('N').Substring(0, 8))
$script:bad = 0
function Check([string]$what, [bool]$good) { Write-Host "$(if ($good) { 'ok  ' } else { 'FAIL' }) $what"; if (-not $good) { $script:bad++ } }
function Value([string]$key, [string]$name) { if (Test-Path "$ps\$key") { (Get-Item "$ps\$key").GetValue($name, $null) } }
$hooks = 'Microsoft\Windows\CurrentVersion\OOBE\TestHooks'; $setup = 'Microsoft\Windows\CurrentVersion\Setup\OOBE'; $policy = 'Policies\Microsoft\Windows\OOBE'
try {
    New-Item -ItemType Directory $win | Out-Null
    # The image has one of them already, with another value.
    reg add "$sw\$setup" /v SkipZDP /t REG_DWORD /d 0 /f | Out-Null
    reg add "$sw\$setup" /v Other /t REG_DWORD /d 5 /f | Out-Null
    cmd /c "`"$d\oobe-updates.cmd`" $sw $win"
    Check "oobe-updates.cmd: exit $LASTEXITCODE" ($LASTEXITCODE -eq 0)
    Check 'the two values are there, the one of the image is as it was' ((Value $hooks TestZDPScanTimeoutSeconds) -eq 1 -and (Value $policy AllowOOBEUpdates) -eq 0 -and (Value $setup SkipZDP) -eq 0)
    Check 'only ours are noted' ((Get-Item "$ps\Rockchip\Installer\OobeUpdates").ValueCount -eq 2)
    $sc = Get-Content "$win\Setup\Scripts\SetupComplete.cmd" -Raw
    Check 'SetupComplete.cmd makes the task' ($sc -like '*/tn rockchip-oobe-back*%SystemRoot%\Setup\Scripts\oobe-back.ps1"*' -and (Test-Path "$win\Setup\Scripts\oobe-back.ps1"))
    cmd /c "`"$d\oobe-updates.cmd`" $sw $win"
    Check 'a second time adds nothing' ((Get-Content "$win\Setup\Scripts\SetupComplete.cmd" -Raw) -eq $sc -and (Get-Item "$ps\Rockchip\Installer\OobeUpdates").ValueCount -eq 2)

    # Somebody has set the policy meanwhile: theirs stays.
    reg add "$sw\$policy" /v AllowOOBEUpdates /t REG_DWORD /d 1 /f | Out-Null
    powershell -NoProfile -ExecutionPolicy Bypass -File "$d\oobe-back.ps1" -Now -Software $ps
    Check "oobe-back.ps1: exit $LASTEXITCODE" ($LASTEXITCODE -eq 0)
    Check 'ours is gone, with its empty key' (-not (Test-Path "$ps\$hooks"))
    Check 'what others set stays' ((Value $policy AllowOOBEUpdates) -eq 1 -and (Value $setup SkipZDP) -eq 0 -and (Value $setup Other) -eq 5)
    Check 'the note is gone' (-not (Test-Path "$ps\Rockchip\Installer\OobeUpdates"))
    powershell -NoProfile -ExecutionPolicy Bypass -File "$d\oobe-back.ps1" -Now -Software $ps
    Check 'once more does nothing' ($LASTEXITCODE -eq 0 -and (Value $policy AllowOOBEUpdates) -eq 1)

    # An image with its own SetupComplete.cmd.
    Remove-Item -Recurse -Force $win; New-Item -ItemType Directory "$win\Setup\Scripts" | Out-Null
    'echo theirs' | Set-Content "$win\Setup\Scripts\SetupComplete.cmd" -Encoding ascii
    cmd /c "`"$d\oobe-updates.cmd`" $sw $win"
    $sc = Get-Content "$win\Setup\Scripts\SetupComplete.cmd" -Raw
    Check 'their SetupComplete.cmd stays, ours comes after it' ($sc -like 'echo theirs*rockchip-oobe-back*')
    # The line as Windows runs it, for real: the task, and it is taken away again.
    $line = ($sc -split "`r?`n" | Where-Object { $_ -like 'schtasks*' })
    $line | Set-Content "$win\t.cmd" -Encoding ascii
    cmd /c "$win\t.cmd"
    $t = Get-ScheduledTask -TaskName rockchip-oobe-back -ErrorAction SilentlyContinue
    Check 'Windows takes the task' ($t -and $t.Principal.UserId -eq 'SYSTEM' -and "$($t.Actions[0].Arguments)" -like '*\Setup\Scripts\oobe-back.ps1')
    Unregister-ScheduledTask -TaskName rockchip-oobe-back -Confirm:$false -ErrorAction SilentlyContinue
} finally {
    reg delete $sw /f 2>&1 | Out-Null
    Remove-Item -Recurse -Force $win -ErrorAction SilentlyContinue
}
if ($bad) { Write-Host "$bad check(s) failed"; exit 1 }
Write-Host 'the setup of Windows does not look for updates, and the desktop does'
exit 0
