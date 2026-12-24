# Shrink-ForArmbian.ps1 against a virtual disk with the layout that
# deploy-windows.cmd makes: firmware partition from sector 64, EFI, MSR,
# Windows (NTFS, rest of the disk). Needs administrator rights; CI runs it on
# a Windows runner (.github/workflows/shrink-test.yml). Windows PowerShell 5.1.
# The VHDX is expandable (20 GB nominal, a few hundred MB on the host).
$ErrorActionPreference = 'Stop'
$tool = Join-Path $PSScriptRoot '..\Shrink-ForArmbian.ps1'
$work = Join-Path $env:TEMP ('woa-shrink-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
[void](New-Item -ItemType Directory -Path $work)
$vhd = Join-Path $work 'emmc.vhdx'
$script:fail = 0
$MiB = 1MB; $GiB = 1GB

function Check([bool]$ok, [string]$what) {
    if ($ok) { Write-Host "ok   $what" } else { $script:fail++; Write-Host "FAIL $what" }
}
function Dp([string[]]$lines) {
    $f = Join-Path $work 'dp.txt'
    Set-Content -LiteralPath $f -Value $lines -Encoding ASCII
    $ErrorActionPreference = 'Continue'
    $o = (& diskpart.exe /s $f 2>&1 | Out-String)
    if ($LASTEXITCODE -ne 0) { Write-Host $o; $ErrorActionPreference = 'Stop'; throw 'diskpart failed' }
}
function Table([int]$n) {
    (Get-Partition -DiskNumber $n | Sort-Object Offset | ForEach-Object { '{0}:{1}:{2}:{3}' -f $_.PartitionNumber, $_.Offset, $_.Size, $_.GptType }) -join ' '
}
function Others([int]$n, [int]$skip) {
    # The table without the Windows partition's size: what must never change.
    (Get-Partition -DiskNumber $n | Sort-Object Offset | ForEach-Object {
        if ($_.PartitionNumber -eq $skip) { '{0}:{1}' -f $_.PartitionNumber, $_.Offset } else { '{0}:{1}:{2}:{3}' -f $_.PartitionNumber, $_.Offset, $_.Size, $_.GptType }
    }) -join ' '
}
function Tool([string[]]$a) {
    $ErrorActionPreference = 'Continue'
    $log = Join-Path $work ('log-' + [guid]::NewGuid().ToString('N').Substring(0, 6) + '.txt')
    $o = (& powershell.exe -NoProfile -ExecutionPolicy Bypass -File $tool @a -LogPath $log 2>&1 | Out-String)
    $rc = $LASTEXITCODE
    Write-Host ('--- ' + ($a -join ' ') + " -> exit $rc")
    Write-Host $o
    if (Test-Path $log) { Get-Content $log | Select-Object -Last 15 | ForEach-Object { Write-Host "    log: $_" } }
    return $rc
}

try {
    Dp @("create vdisk file=`"$vhd`" maximum=20480 type=expandable", 'attach vdisk', 'convert gpt')
    $disk = Get-Disk | Where-Object { $_.Location -eq $vhd -or $_.FriendlyName -match 'Virtual Disk' } | Sort-Object Number | Select-Object -Last 1
    $n = $disk.Number
    Write-Host "virtual disk is disk $n, $($disk.Size) bytes"
    # convert gpt may leave an MSR at the start; our layout puts the firmware there.
    foreach ($old in @(Get-Partition -DiskNumber $n -ErrorAction SilentlyContinue)) {
        try { Dp @("select disk $n", "select partition $($old.PartitionNumber)", 'delete partition override') } catch { Write-Host 'could not remove the initial partition' }
    }
    try { [void](New-Partition -DiskNumber $n -Offset 32768 -Size (16 * $MiB) -GptType '{ebd0a0a2-b9e5-4433-87c0-68b6b72699c7}') }
    catch { Write-Host "sector 64 start refused ($($_.Exception.Message)); using the default start"; [void](New-Partition -DiskNumber $n -Size (16 * $MiB) -GptType '{ebd0a0a2-b9e5-4433-87c0-68b6b72699c7}') }
    Dp @("select disk $n", 'create partition efi size=260', 'format quick fs=fat32 label=System',
         'create partition msr size=16', 'create partition primary', 'format quick fs=ntfs label=Windows', 'assign')
    $win = Get-Partition -DiskNumber $n | Sort-Object Offset | Select-Object -Last 1
    $L = [string]$win.DriveLetter
    $wp = $win.PartitionNumber
    Write-Host "Windows partition $wp is ${L}:  table: $(Table $n)"
    Check ($L -match '^[A-Z]$') 'the test volume has a drive letter'
    Check ((Get-Partition -DiskNumber $n | Sort-Object Offset | Select-Object -First 1).Size -eq 16 * $MiB) 'firmware partition is first'

    # A file whose content must survive.
    $probe = "${L}:\probe.bin"
    $bytes = New-Object byte[] (8 * $MiB); (New-Object Random 7).NextBytes($bytes)
    [IO.File]::WriteAllBytes($probe, $bytes)
    $h0 = (Get-FileHash -LiteralPath $probe -Algorithm SHA256).Hash

    # 1. -Check changes nothing.
    $t0 = Table $n
    $rc = Tool @('-Check', '-SizeGB', '8', '-DriveLetter', $L)
    Check ($rc -eq 0) "-Check on a healthy layout exits 0 (got $rc)"
    Check ((Table $n) -eq $t0) '-Check left the partition table alone'

    # 2. Size below the minimum is refused.
    $rc = Tool @('-SizeGB', '4', '-Yes', '-DriveLetter', $L)
    Check ($rc -eq 3) "4 GB is refused with 3 (got $rc)"
    Check ((Table $n) -eq $t0) 'refusal left the table alone'

    # 3. Encrypted, dirty, battery: refused, nothing changed.
    foreach ($c in @(@('encrypted', 12), @('dirty', 13), @('battery', 15))) {
        $rc = Tool @('-SizeGB', '8', '-Yes', '-DriveLetter', $L, '-Simulate', $c[0])
        Check ($rc -eq $c[1]) "$($c[0]) volume is refused with $($c[1]) (got $rc)"
        Check ((Table $n) -eq $t0) "$($c[0]): table untouched"
    }

    # 4. The shrink itself, first: the later cases leave files that Windows
    # cannot move near the end of the volume (seen in CI: 16.7 GB shrinkable
    # before them, 2.8 GB after), and the script then rightly refuses with 16.
    $o0 = Others $n $wp
    $rc = Tool @('-SizeGB', '8', '-Yes', '-DriveLetter', $L)
    Check ($rc -eq 0) "shrink by 8 GB exits 0 (got $rc)"
    Check ((Others $n $wp) -eq $o0) 'firmware, EFI and MSR partitions are byte for byte where they were'
    $p = Get-Partition -DiskNumber $n -PartitionNumber $wp
    $tail = (Get-Disk -Number $n).Size - ($p.Offset + $p.Size)
    Check ($tail -ge 8 * $GiB) "at least 8 GB free at the end (have $([math]::Round($tail / $MiB)) MiB)"
    Check ($tail -lt 8 * $GiB + 64 * $MiB) 'and not much more than asked'
    Check ((Get-Partition -DiskNumber $n | Sort-Object Offset | Select-Object -Last 1).PartitionNumber -eq $wp) 'Windows is still the last partition'
    Check ((Get-FileHash -LiteralPath $probe -Algorithm SHA256).Hash -eq $h0) 'file content survived'
    Check ((Get-Volume -DriveLetter $L).HealthStatus -eq 'Healthy') 'volume is healthy'
    $v = Get-Volume -DriveLetter $L
    Check ([math]::Abs($v.Size - $p.Size) -lt 16 * $MiB) 'file system size follows the partition'

    # 5. Again: nothing to do, nothing changed.
    $t2 = Table $n
    $rc = Tool @('-SizeGB', '8', '-Yes', '-DriveLetter', $L)
    Check ($rc -eq 0) "second run exits 0 (got $rc)"
    Check ((Table $n) -eq $t2) 'second run changed nothing'

    # 6. Asking for more grows the free space to that amount.
    $rc = Tool @('-SizeGB', '10', '-Yes', '-DriveLetter', $L)
    Check ($rc -eq 0) "10 GB after 8 GB exits 0 (got $rc)"
    $p = Get-Partition -DiskNumber $n -PartitionNumber $wp
    Check (((Get-Disk -Number $n).Size - ($p.Offset + $p.Size)) -ge 10 * $GiB) '10 GB free at the end'
    Check ((Get-FileHash -LiteralPath $probe -Algorithm SHA256).Hash -eq $h0) 'file content survived the second shrink'
    # 7. Full volume: refused with 11, also when part of the space is there already.
    $tf = Table $n
    $free = (Get-Volume -DriveLetter $L).SizeRemaining
    $fill = [int64]($free - 6 * $GiB)
    & fsutil.exe file createnew "${L}:\fill.bin" $fill | Out-Null
    $rc = Tool @('-SizeGB', '16', '-Yes', '-DriveLetter', $L)
    Check ($rc -eq 11) "full volume is refused with 11 (got $rc)"
    Check ((Table $n) -eq $tf) 'full volume: table untouched'
    Remove-Item -LiteralPath "${L}:\fill.bin" -Force

    # 8. Recovery partition behind Windows: refused with 20 without -MoveRecovery.
    $o0 = Others $n $wp   # the volume is smaller now
    $size0 = (Get-Partition -DiskNumber $n -PartitionNumber $wp).Size
    Resize-Partition -DiskNumber $n -PartitionNumber $wp -Size ($size0 - 600 * $MiB)
    $rec = New-Partition -DiskNumber $n -UseMaximumSize -GptType '{de94bba4-06d1-4d40-a16a-bfd50179d6ac}'
    $t1 = Table $n
    $rc = Tool @('-SizeGB', '8', '-Yes', '-DriveLetter', $L)
    Check ($rc -eq 20) "Recovery partition last is refused with 20 (got $rc)"
    Check ((Table $n) -eq $t1) 'Recovery last: table untouched'
    Remove-Partition -DiskNumber $n -PartitionNumber $rec.PartitionNumber -Confirm:$false
    Resize-Partition -DiskNumber $n -PartitionNumber $wp -Size $size0
    Check ((Others $n $wp) -eq $o0) 'test put the layout back'

} catch {
    $script:fail++
    Write-Host ('FAIL test aborted: ' + $_.Exception.Message)
    Write-Host $_.ScriptStackTrace
} finally {
    try { Dp @("select vdisk file=`"$vhd`"", 'detach vdisk') } catch { Write-Host 'detach failed' }
    Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue
}
if ($script:fail) { Write-Host "$($script:fail) check(s) failed"; exit 1 }
Write-Host 'all checks pass'
exit 0
