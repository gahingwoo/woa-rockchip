# nvme-next.ps1 - TaishanPi 4M, from the Windows on the eMMC, as administrator.
#   -Step Show                                     every disk, and the text -Erase needs
#   -Step Card    -Serial <s>                      ERASES the SD card in the slot, NTFS as V:
#   -Step Unlock  -Serial <s>                      allow writing (then restart)
#   -Step Write   -Serial <s>                      ERASES the drive, write test
#   -Step Install -Serial <s> -Image <wim or esd>  ERASES the drive, puts Windows on it
# <s> is the drive's serial number (Get-Disk | ft Number, SerialNumber).
# Card, Write and Install ask for the text "ERASE <model> <serial>". Over SSH
# give it as -Erase '...': it must name the disk exactly, or nothing is written.
# -Unattend: an answer file for the new Windows. The new Windows writes
# C:\nvme-boot.txt at its first start (SetupComplete.cmd).
#   -Step Reset -Serial <s>                        that Windows back to before its first start
# Fewer drivers: shorten rk3576-drivers\boards\tspi4m-builds.txt before Install.
# keep.txt beside this script: serial numbers of drives never to be written.
# -VirtualDisk <n> instead of -Serial: a mounted VHD, asked nothing (CI).
#
# Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
# SPDX-License-Identifier: GPL-2.0-only
param(
    [Parameter(Mandatory = $true)][ValidateSet('Show', 'Card', 'Unlock', 'Write', 'Install', 'Reset')][string]$Step,
    [string]$Serial, [int]$VirtualDisk = -1,
    [string]$Image, [string]$Edition = 'Windows 11 Pro', [int]$Minutes = 10,
    [string]$Erase, [string]$Unattend
)
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$Keep = @(Get-Content (Join-Path $here 'keep.txt') -ErrorAction SilentlyContinue | ForEach-Object { $_.Trim() } | Where-Object { $_ })
$Serial = $Serial.Trim()
if (-not $Serial -and $VirtualDisk -lt 0 -and $Step -ne 'Show') { throw 'say which drive: -Serial' }
if ($Serial -and $Keep -contains $Serial) { throw "$Serial is in keep.txt and stays read only." }
$param = 'HKLM:\SYSTEM\CurrentControlSet\Services\rk3xnvme11\Parameters\Device'

# One line: on the console at once, and written through to trail.txt beside
# this script, so the last stage is known whatever happens to the output.
function Mark([string]$t) {
    $l = "$(Get-Date -Format HH:mm:ss) $t"
    [Console]::Out.WriteLine($l); [Console]::Out.Flush()
    $f = New-Object IO.FileStream (Join-Path $here 'trail.txt'), 'Append', 'Write', 'ReadWrite', 4096, 'WriteThrough'
    try { $x = [Text.Encoding]::UTF8.GetBytes("$l`r`n"); $f.Write($x, 0, $x.Length); $f.Flush($true) } finally { $f.Close() }
}
# How the rest of Windows is doing: starting a process, a small write to C:.
function Get-Pulse {
    $t = [Diagnostics.Stopwatch]::StartNew(); cmd /c exit; $p = $t.ElapsedMilliseconds
    $t.Restart(); $f = New-Object IO.FileStream (Join-Path $here 'pulse.tmp'), 'Create', 'Write', 'None', 4096, 'WriteThrough'
    $f.Write((New-Object byte[] 4096), 0, 4096); $f.Flush($true); $f.Close(); $w = $t.ElapsedMilliseconds
    $o = Get-CimInstance Win32_OperatingSystem
    $c = Get-CimInstance Win32_PerfFormattedData_PerfOS_Processor -Filter "Name='_Total'"
    "process start $p ms, 4 KiB to the system disk $w ms, free memory $([int]($o.FreePhysicalMemory / 1024)) MB, CPU $($c.PercentProcessorTime)%, DPC $($c.PercentDPCTime)%, interrupts $($c.PercentInterruptTime)%"
}
function Get-Target {
    if ($VirtualDisk -ge 0) {
        $v = Get-Disk -Number $VirtualDisk
        if ($v.BusType -ne 'File Backed Virtual') { throw "disk $VirtualDisk is no virtual disk" }
        return $v
    }
    $all = @(Get-Disk | Where-Object { "$($_.SerialNumber)".Trim() -eq $Serial })
    if ($all.Count -ne 1) { throw "$($all.Count) disks with serial $Serial" }
    $d = $all[0]
    if ($d.IsBoot -or $d.IsSystem) { throw 'this Windows runs from that disk' }
    if ($Step -eq 'Card') {
        if ($d.BusType -notin 'SD', 'MMC') { throw "disk $($d.Number) is on $($d.BusType), not an SD card" }
        return $d
    }
    $pnp = (Get-CimInstance Win32_DiskDrive -Filter "Index=$($d.Number)").PNPDeviceID
    $parent = (Get-PnpDeviceProperty -InstanceId $pnp -KeyName DEVPKEY_Device_Parent).Data
    $svc = (Get-PnpDevice -InstanceId $parent).Service
    if ($svc -ne 'rk3xnvme11') { throw "disk $($d.Number) is on $svc, not rk3xnvme11" }
    $d
}
function EraseText($d) { "ERASE $("$($d.FriendlyName)".Trim()) $("$($d.SerialNumber)".Trim())" }
function Confirm-Erase($d) {
    Write-Host "Disk $($d.Number): $($d.FriendlyName), $([int]($d.Size / 1e9)) GB, serial $Serial. EVERYTHING on it will be erased."
    $want = EraseText $d
    if ($VirtualDisk -lt 0 -or $Erase) {
        $said = if ($Erase) { $Erase } else { Read-Host "Type this to go on: $want" }
        if ($said -cne $want) { throw "stopped, nothing written: the text for this disk is '$want'" }
    }
    if ($d.IsReadOnly) { Set-Disk -Number $d.Number -IsReadOnly $false }
    if ($d.IsOffline) { Set-Disk -Number $d.Number -IsOffline $false }
    if ((Get-Disk -Number $d.Number).IsReadOnly) { throw 'still read only: run -Step Unlock and restart first' }
    Mark "disk $($d.Number): clear"
    if ((Get-Disk -Number $d.Number).PartitionStyle -ne 'RAW') { Clear-Disk -Number $d.Number -RemoveData -RemoveOEM -Confirm:$false }
    if ((Get-Disk -Number $d.Number).PartitionStyle -eq 'RAW') { Initialize-Disk -Number $d.Number -PartitionStyle GPT }
}
function Show-Events($from) {
    $e = @(Get-WinEvent -FilterHashtable @{ LogName = 'System'; StartTime = $from } -ErrorAction SilentlyContinue |
        Where-Object { $_.ProviderName -match 'rk3xnvme|stornvme|storport|^disk$|Ntfs' -and $_.Level -in 1, 2, 3 })
    "storage errors and warnings: $($e.Count)"
    $e | ForEach-Object { "  $($_.TimeCreated) $($_.ProviderName) $($_.Id) $(($_.Message -split "`n")[0])" }
}

if ($Step -eq 'Show') {
    foreach ($x in Get-Disk | Sort-Object Number) {
        "$($x.Number)  $($x.BusType)  $([int]($x.Size / 1e9)) GB  boot $($x.IsBoot)  offline $($x.IsOffline)  read only $($x.IsReadOnly)  serial '$("$($x.SerialNumber)".Trim())'"
        "     $(EraseText $x)"
    }
    exit 0
}
if ($Step -eq 'Card') {
    $d = Get-Target
    if (Test-Path V:\) { throw 'V: is in use' }
    Confirm-Erase $d
    New-Partition -DiskNumber $d.Number -UseMaximumSize -DriveLetter V | Format-Volume -FileSystem NTFS -NewFileSystemLabel IMAGES -Confirm:$false | Out-Null
    'READY: V: is the SD card.'
    exit 0
}
if ($Step -eq 'Unlock') {
    $d = Get-Target
    Set-ItemProperty $param ReadOnly 0 -Type DWord
    "Disk $($d.Number) can be written after a restart. Put no other drive in. To protect again: ReadOnly 1 in $param."
    exit 0
}

$start = Get-Date
$d = Get-Target
if ($Step -eq 'Reset') {
    # The registry of before the first start; the files setup added stay and do no harm.
    if ($d.IsReadOnly) { throw 'the disk is read only' }
    $p = @(Get-Partition -DiskNumber $d.Number | Where-Object Type -eq 'Basic' | Sort-Object Size -Descending)[0]
    if (-not $p.DriveLetter -or $p.DriveLetter -eq [char]0) { $p | Set-Partition -NewDriveLetter W; $w = 'W:' } else { $w = "$($p.DriveLetter):" }
    if (-not (Test-Path "$w\fresh-config\SYSTEM")) { throw "no $w\fresh-config: install again" }
    $cfg = "$w\Windows\System32\config"
    Get-ChildItem $cfg -File -Force | Where-Object { $_.Name -match '^(SYSTEM|SOFTWARE|DRIVERS|SAM|SECURITY|DEFAULT|COMPONENTS|BBI|ELAM)(\.LOG\d?|\{.*)?$' } | Remove-Item -Force
    Copy-Item "$w\fresh-config\*" $cfg -Force
    if (Test-Path "$w\Windows\Panther") { Rename-Item "$w\Windows\Panther" "Panther-$(Get-Date -Format HHmmss)" }
    if ((Get-FileHash "$cfg\SYSTEM").Hash -ne (Get-FileHash "$w\fresh-config\SYSTEM").Hash) { throw 'the SYSTEM hive was not put back' }
    'READY: that Windows is as before its first start. An answer file has to be copied again.'
    exit 0
}
if ($Step -eq 'Write') {
    foreach ($l in 'N') { if (Test-Path "${l}:\") { throw "${l}: is in use" } }
    Confirm-Erase $d
    Mark 'format N:'
    New-Partition -DiskNumber $d.Number -UseMaximumSize -DriveLetter N | Format-Volume -FileSystem NTFS -NewFileSystemLabel NVMETEST -Confirm:$false | Out-Null
    # 1: 4 GiB of random data, read back after the disk went off line, so not from the cache.
    Mark "formatted; before the load: $(Get-Pulse)"
    $rng = [Security.Cryptography.RandomNumberGenerator]::Create(); $b = New-Object byte[] 4194304
    $sha = [Security.Cryptography.SHA256]::Create(); $t = [Diagnostics.Stopwatch]::StartNew()
    $f = New-Object IO.FileStream 'N:\big.bin', 'Create', 'Write', 'None', 4194304, 'WriteThrough'
    for ($i = 0; $i -lt 1024; $i++) { $rng.GetBytes($b); [void]$sha.TransformBlock($b, 0, $b.Length, $null, 0); $f.Write($b, 0, $b.Length); if ($i % 256 -eq 255) { Mark "written $(($i + 1) / 256) GiB" } }
    $f.Flush($true); $f.Close(); [void]$sha.TransformFinalBlock($b, 0, 0); $want = [BitConverter]::ToString($sha.Hash) -replace '-'
    Mark "4 GiB written in $([int]$t.Elapsed.TotalSeconds) s; disk off line and on again"
    Set-Disk -Number $d.Number -IsOffline $true; Start-Sleep 3; Set-Disk -Number $d.Number -IsOffline $false; Start-Sleep 5
    if (-not (Test-Path N:\big.bin)) { Get-Partition -DiskNumber $d.Number | Where-Object Type -eq Basic | Set-Partition -NewDriveLetter N; Start-Sleep 3 }
    $got = (Get-FileHash N:\big.bin).Hash
    "big file: $(if ($got -eq $want) { 'PASS' } else { "FAIL $got, want $want" })"
    # 2: four writers and readers at once.
    Mark "load for $Minutes minutes"
    $jobs = 1..4 | ForEach-Object {
        Start-Job -ArgumentList $_, $Minutes -ScriptBlock {
            param($n, $min)
            # Below the rest of Windows: a slow pulse is then not the CPU load's doing.
            [Diagnostics.Process]::GetCurrentProcess().PriorityClass = 'BelowNormal'
            $end = (Get-Date).AddMinutes($min); $r = New-Object Random $n; $bad = 0; $rounds = 0
            while ((Get-Date) -lt $end) {
                $b = New-Object byte[] ($r.Next(1, 64) * 1048576); $r.NextBytes($b); $p = "N:\load-$n-$($rounds % 8).bin"
                [IO.File]::WriteAllBytes($p, $b)
                $h = [Security.Cryptography.SHA256]::Create(); $w = [BitConverter]::ToString($h.ComputeHash($b))
                if ([BitConverter]::ToString($h.ComputeHash([IO.File]::ReadAllBytes($p))) -ne $w) { $bad++ }
                $rounds++
            }
            "writer ${n}: $rounds files, $bad bad"
        }
    }
    while (@($jobs | Where-Object State -eq 'Running').Count) { [void](Wait-Job $jobs -Timeout 20); Mark (Get-Pulse) }
    $jobs | Receive-Job; $jobs | Remove-Job
    Mark 'load done; TRIM'
    # 3: TRIM.
    Remove-Item N:\load-*.bin
    Optimize-Volume -DriveLetter N -ReTrim -Verbose 4>&1 | Select-Object -Last 3
    Mark 'TRIM done; reading the big file again'
    "big file again: $(if ((Get-FileHash N:\big.bin).Hash -eq $want) { 'PASS' } else { 'FAIL' })"
    Show-Events $start
    Mark 'write test finished'
    "Expected hash after a restart: $want  (Get-FileHash N:\big.bin)"
    exit 0
}

# Install
$pkg = Join-Path $here 'rk3576-drivers\install.cmd'     # the driver package, unpacked beside this script
if (-not (Test-Path $pkg)) { throw "no $pkg" }
if (-not $Image -or -not (Test-Path $Image)) { throw 'no -Image' }
$ix = @(Get-WindowsImage -ImagePath $Image | Where-Object ImageName -eq $Edition)
if ($ix.Count -ne 1) { Get-WindowsImage -ImagePath $Image | Format-Table ImageIndex, ImageName; throw "no '$Edition' in $Image" }
foreach ($l in 'S', 'W') { if (Test-Path "${l}:\") { throw "${l}: is in use" } }
if ($Unattend -and -not (Test-Path $Unattend)) { throw "no $Unattend" }
Confirm-Erase $d
Get-Partition -DiskNumber $d.Number -ErrorAction SilentlyContinue | Remove-Partition -Confirm:$false
New-Partition -DiskNumber $d.Number -Size 260MB -GptType '{c12a7328-f81f-11d2-ba4b-00a0c93ec93b}' -DriveLetter S | Format-Volume -FileSystem FAT32 -NewFileSystemLabel ESP -Confirm:$false | Out-Null
New-Partition -DiskNumber $d.Number -Size 16MB -GptType '{e3c9e316-0b5c-4db8-817d-f92df00215ae}' | Out-Null
New-Partition -DiskNumber $d.Number -UseMaximumSize -DriveLetter W | Format-Volume -FileSystem NTFS -NewFileSystemLabel WinNVMe -Confirm:$false | Out-Null
$ErrorActionPreference = 'Continue'
# DISM's temporary files beside nothing else: C: may have too little room.
New-Item -ItemType Directory -Force W:\scratch | Out-Null
$t = [Diagnostics.Stopwatch]::StartNew()
Mark 'apply the image'
dism /English /Apply-Image /ImageFile:"$Image" /Index:$($ix[0].ImageIndex) /ApplyDir:W:\ /ScratchDir:W:\scratch ; if ($LASTEXITCODE) { throw "apply: $LASTEXITCODE" }
Remove-Item -Recurse -Force W:\scratch
"image applied in $([int]$t.Elapsed.TotalMinutes) min"
Mark 'image applied; drivers'
cmd /c "`"$pkg`" W:\ tspi4m"; if ($LASTEXITCODE) { throw "install.cmd: $LASTEXITCODE" }
Mark 'boot files'
bcdboot W:\Windows /s S: /f UEFI; if ($LASTEXITCODE) { throw 'bcdboot' }
bcdedit /store S:\EFI\Microsoft\Boot\BCD /set '{default}' testsigning on; if ($LASTEXITCODE) { throw 'testsigning' }
New-Item -ItemType Directory -Force S:\EFI\Boot | Out-Null
Copy-Item S:\EFI\Microsoft\Boot\bootmgfw.efi S:\EFI\Boot\bootaa64.efi -Force
New-Item -ItemType Directory -Force W:\Windows\Setup\Scripts | Out-Null
@'
@echo off
> C:\nvme-boot.txt (
  echo first start %DATE% %TIME%
  ver
  sc query rk3xnvme11
  reg query HKLM\SYSTEM\CurrentControlSet\Services\stornvme /v Start
  reg query HKLM\SYSTEM\CurrentControlSet\Control /v FirmwareBootDevice
)
'@ | Set-Content -Encoding ascii W:\Windows\Setup\Scripts\SetupComplete.cmd
if ($Unattend) { New-Item -ItemType Directory -Force W:\Windows\Panther | Out-Null; Copy-Item $Unattend W:\Windows\Panther\unattend.xml }
reg load HKLM\NVSW W:\Windows\System32\config\SOFTWARE | Out-Null
reg add HKLM\NVSW\Microsoft\Windows\CurrentVersion\OOBE /v BypassNRO /t REG_DWORD /d 1 /f | Out-Null
reg unload HKLM\NVSW | Out-Null
reg load HKLM\NVSY W:\Windows\System32\config\SYSTEM | Out-Null
$ok = $true
foreach ($x in @(@('rk3xnvme11', 0), @('stornvme', 4))) {
    $v = (Get-ItemProperty "HKLM:\NVSY\ControlSet001\Services\$($x[0])" -ErrorAction SilentlyContinue).Start
    "$($x[0]) Start $v, wants $($x[1])"; if ($v -ne $x[1]) { $ok = $false }
}
# A blue screen stays on the screen, with its parameters.
# No hibernation and no Fast Startup until they have passed on a board.
foreach ($x in @(@('Power', 'HibernateEnabled'), @('Power', 'HibernateEnabledDefault'), @('Session Manager\Power', 'HiberbootEnabled'))) {
    reg add "HKLM\NVSY\ControlSet001\Control\$($x[0])" /v $x[1] /t REG_DWORD /d 0 /f | Out-Null
    if ($LASTEXITCODE) { throw "$($x[1])" }
}
foreach ($x in @(@('AutoReboot', 0), @('DisplayParameters', 1))) { reg add HKLM\NVSY\ControlSet001\Control\CrashControl /v $x[0] /t REG_DWORD /d $x[1] /f | Out-Null }
[gc]::Collect(); [gc]::WaitForPendingFinalizers(); reg unload HKLM\NVSY | Out-Null
if ($LASTEXITCODE) { throw 'the SYSTEM hive stayed loaded' }
# For -Step Reset.
New-Item -ItemType Directory -Force W:\fresh-config | Out-Null
Copy-Item W:\Windows\System32\config\* W:\fresh-config -Force -ErrorAction SilentlyContinue
if (-not (Test-Path W:\fresh-config\SYSTEM)) { throw 'no copy of the hives' }
Get-Partition -DiskNumber $d.Number | Where-Object DriveLetter -eq 'S' | Remove-PartitionAccessPath -AccessPath 'S:\'
Show-Events $start
if ($ok) { "all done in $([int]$t.Elapsed.TotalMinutes) min"; 'READY: restart, and in the boot menu choose the NVMe drive (not "Windows Boot Manager" of the eMMC).' } else { 'NOT READY: do not start from it.'; exit 1 }
