# The disk part of the RK3588 installer on made-up disks (virtual ones):
# woadisk.exe and the first half of deploy-rk3588.cmd. As administrator, on a
# machine whose disks may be looked at (nothing but the virtual ones is
# written). .github/workflows/drivers.yml runs it.
#
#   rk3588-disks.ps1 -Woadisk <x64 woadisk.exe> -Firmware <an edk2-rk3588 .img>
#
# Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
# SPDX-License-Identifier: GPL-2.0-only
param([Parameter(Mandatory = $true)][string]$Woadisk, [Parameter(Mandatory = $true)][string]$Firmware)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'rk3588-vdisk.ps1')
$script:bad = 0
function Check([string]$what, [bool]$good) {
    Write-Host "$(if ($good) { 'ok  ' } else { 'FAIL' }) $what"
    if (-not $good) { $script:bad++ }
}
function Tool([string]$a) {
    $o = @(cmd /c "`"$Woadisk`" $a /virtual 2>&1")
    $script:rc = $LASTEXITCODE
    $o | ForEach-Object { Write-Host "     $_" }
    return ($o -join "`n")
}
function Prepare([int]$n) {
    $o = Tool "check $n"
    if ($rc -or $o -notmatch 'id=([0-9a-f]{8})') { return 'refused' }
    $o = Tool "prepare $n $($Matches[1])"
    if ($rc) { return $o }
    'select volume S', 'format quick fs=fat32 label=System', 'select volume W', 'format quick fs=ntfs label=Windows' | Set-Content -Encoding ascii C:\dpf.txt
    diskpart /s C:\dpf.txt | Out-Null
    if ($LASTEXITCODE) { return "format: $LASTEXITCODE" }
    'x' * 100000 | Set-Content S:\a.txt; 'x' * 100000 | Set-Content W:\a.txt
    [void](Tool "finish $n")
    if ($rc) { return "finish: $rc" }
    return ''
}
function LetGo { mountvol S: /d; mountvol W: /d; $global:LASTEXITCODE = 0 }
function Parts([int]$n) {
    @(Get-Partition -DiskNumber $n | Sort-Object Offset | ForEach-Object { "$($_.Offset / 1MB):$($_.GptType)" })
}
$Esp = '{c12a7328-f81f-11d2-ba4b-00a0c93ec93b}'; $Msr = '{e3c9e316-0b5c-4db8-817d-f92df00215ae}'
$Data = '{ebd0a0a2-b9e5-4433-87c0-68b6b72699c7}'; $Linux = '{0fc63daf-8483-4772-8e79-3d69d8477de4}'
$fw = [IO.File]::ReadAllBytes($Firmware)
$FwEnd = 8MB
$table = 17408          # MBR, GPT header and 128 entries

try {
    # 1. an empty disk
    $a = New-VDisk a 60000
    $o = Tool "check $a"
    Check 'empty disk: taken, no firmware' (-not $rc -and $o -match 'fw=none')
    $o = Tool "prepare $a 00000000"
    Check 'the wrong id: refused, still empty' ($rc -eq 1 -and $o -match 'not the disk that was chosen' -and (Get-Disk -Number $a).PartitionStyle -eq 'RAW')
    $o = Prepare $a
    Check 'empty disk: prepared' ($o -eq '')
    $p = Parts $a; Write-Host "     $($p -join '  ')"
    Check 'empty disk: EFI, MSR, Windows from 16 MiB on' (($p -join ' ') -eq "16:$Esp 276:$Msr 292:$Data")
    Check 'empty disk: Windows has the rest' ((Get-Partition -DiskNumber $a | Sort-Object Offset | Select-Object -Last 1).Size -gt 59000MB)

    # 2. a second disk with the firmware image as it is released, written with dd
    LetGo
    $b = New-VDisk b 60000
    Write-Raw $b 0 $fw
    $was = Read-Raw $b 0 16MB
    $o = Tool 'list'
    Check 'two disks: both listed, the firmware named' (-not $rc -and $o -match "(?m)^  $a " -and $o -match "(?m)^  $b " -and $o -match 'holds the UEFI firmware, which stays')
    Check 'the disk of the running Windows is no target' ($o -match 'the running Windows is on it')
    $o = Tool 'find virtual'
    Check 'two disks of a kind: find names none' ($rc -eq 1 -and -not $o)
    $o = Prepare $b
    Check 'firmware on the target: prepared' ($o -eq '')
    $p = Parts $b; Write-Host "     $($p -join '  ')"
    Check 'firmware on the target: its partition, then ours' (($p -join ' ') -eq "1:$Linux 16:$Esp 276:$Msr 292:$Data")
    $u = Get-Partition -DiskNumber $b | Sort-Object Offset | Select-Object -First 1
    Check 'its partition has the size it had' ($u.Size -eq 8MB)
    Check 'the firmware is byte for byte the same' (Same-Bytes $was (Read-Raw $b 0 16MB) $table $FwEnd)

    # 3. the same disk again: a Windows with drive letters is on it
    $o = Prepare $b
    Check 'drive letters in use: refused' ($o -match 'S: or W: is in use')
    LetGo
    $o = Prepare $b
    Check 'a second installation: prepared' ($o -eq '')
    Check 'a second installation: four partitions, the firmware the same' ((Parts $b).Count -eq 4 -and (Same-Bytes $was (Read-Raw $b 0 16MB) $table $FwEnd))
    LetGo
    Remove-VDisk b

    # 4. the firmware as the TaishanPi 4M has it: 64 MiB for it, a system behind
    $b = New-VDisk c 60000
    Initialize-Disk -Number $b -PartitionStyle GPT
    Get-Partition -DiskNumber $b -ErrorAction SilentlyContinue | Remove-Partition -Confirm:$false
    New-Partition -DiskNumber $b -Offset 1MB -Size 64MB -GptType $Linux | Out-Null
    New-Partition -DiskNumber $b -UseMaximumSize -DriveLetter V | Format-Volume -FileSystem NTFS -Confirm:$false | Out-Null
    'x' * 100000 | Set-Content V:\a.txt
    $part = New-Object byte[] ($fw.Length - 0x8000)
    [Array]::Copy($fw, 0x8000, $part, 0, $part.Length)
    Write-Raw $b 0x8000 $part
    $was4 = Read-Raw $b 0 16MB
    $id4 = (Get-Partition -DiskNumber $b | Sort-Object Offset | Select-Object -First 1).Guid
    $o = Prepare $b
    $p = Parts $b; Write-Host "     $($p -join '  ')"
    Check 'a firmware partition of 64 MiB stays, ours start behind it' ($o -eq '' -and ($p -join ' ') -eq "1:$Linux 65:$Esp 325:$Msr 341:$Data")
    $u = Get-Partition -DiskNumber $b | Sort-Object Offset | Select-Object -First 1
    Check 'it is the same partition' ($u.Size -eq 64MB -and $u.Guid -eq $id4)
    Check 'the firmware is the same' (Same-Bytes $was4 (Read-Raw $b 0 16MB) $table $FwEnd)
    LetGo
    Remove-VDisk c

    # 5. a Linux with its own U-Boot
    $b = New-VDisk d 60000
    Write-Raw $b 0x8000 ([byte[]]([Text.Encoding]::ASCII.GetBytes('RKNS') + (New-Object byte[] 508)))
    $o = Tool "check $b"
    Check 'another boot loader: taken, and said' (-not $rc -and $o -match 'fw=loader')
    $o = Prepare $b
    $x = Read-Raw $b 0x8000 512
    Check 'another boot loader: prepared, and it is gone' ($o -eq '' -and -not ($x | Where-Object { $_ }))
    LetGo
    Remove-VDisk d

    # 6. half a firmware
    $b = New-VDisk e 60000
    Write-Raw $b 0 $fw
    Write-Raw $b 0x8000 (New-Object byte[] 512)
    $was2 = Read-Raw $b 0 16MB
    $o = Tool "check $b"
    Check 'half a firmware: refused' ($rc -eq 1 -and $o -match 'parts of a firmware')
    $o = Tool "prepare $b 00000000"
    Check 'half a firmware: prepare refuses too, nothing written' ($rc -eq 1 -and (Same-Bytes $was2 (Read-Raw $b 0 16MB) 0 16MB))
    Remove-VDisk e

    # 7. too small
    $b = New-VDisk f 16000
    $o = Tool "check $b"
    Check 'a 16 GB disk: refused' ($rc -eq 1 -and $o -match 'too small')
    Remove-VDisk f

    # 8. deploy-rk3588.cmd up to where it needs a Windows image
    New-Item -ItemType Directory -Force C:\st\woa-deploy, C:\st\rk3576-drivers\boards | Out-Null
    Copy-Item (Join-Path $PSScriptRoot '..\rk3588\deploy-rk3588.cmd'), $Woadisk C:\st\woa-deploy
    'dwcsdhc' | Set-Content C:\st\rk3576-drivers\boards\rk3588-base-builds.txt
    subst K: C:\st
    $env:WOA_DEPLOY_TEST = '1'; $env:WOA_DEPLOY_CONFIRM = 'ERASE'; $env:WOA_DEPLOY_INDEX = '1'
    foreach ($c in @(@('Rockchip RK3576', 'not an RK3588 board'), @('', 'not an RK3588 board'), @('Rockchip RK3588S', 'no install.wim'))) {
        $env:WOA_PLAN_CPU = $c[0]
        $o = @(cmd /c 'K:\woa-deploy\deploy-rk3588.cmd < nul 2>&1') -join "`n"
        $e = $LASTEXITCODE
        Write-Host ($o -replace '(?m)^', '     ')
        Check "deploy-rk3588.cmd on '$($c[0])': $($c[1])" ($e -eq 1 -and $o -match $c[1] -and $o -match 'Nothing was changed')
    }
    'no image' | Set-Content K:\install.wim
    $o = @(cmd /c 'K:\woa-deploy\deploy-rk3588.cmd < nul 2>&1') -join "`n"
    Check 'a broken install.wim: said, nothing changed' ($LASTEXITCODE -eq 1 -and $o -match 'DISM cannot read' -and $o -match 'Nothing was changed')
} finally {
    foreach ($n in 'WOA_DEPLOY_TEST', 'WOA_DEPLOY_CONFIRM', 'WOA_DEPLOY_INDEX', 'WOA_PLAN_CPU') { Remove-Item "env:$n" -ErrorAction SilentlyContinue }
    if (Test-Path K:\) { subst K: /d }
    foreach ($n in 'a', 'b', 'c', 'd', 'e', 'f') { Remove-VDisk $n }
}
if ($bad) { Write-Host "$bad check(s) failed"; exit 1 }
Write-Host 'all disk checks pass'
exit 0
