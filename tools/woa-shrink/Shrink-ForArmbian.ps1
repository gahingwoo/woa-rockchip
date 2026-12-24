# SPDX-License-Identifier: GPL-2.0-or-later
# Shrink-ForArmbian.ps1: make room for Armbian behind a running Windows.
# Windows PowerShell 5.1, Windows 10 19041+ and Windows 11, ARM64 and x64.
#
# Shrinks the Windows volume from the running system so that the free
# space lies in one piece at the END of the disk, where Maskrom Studio
# writes Armbian. Only the Windows partition is resized (and, with
# -MoveRecovery, a Recovery partition behind it is folded back into C:).
# The firmware range at the start of the disk and every other partition
# are compared before and after and must be identical.
#
#   -Check          look only, change nothing; exit code names the first blocker
#   -SizeGB N       free space wanted at the end of the disk (8..512, 16 advised)
#   -Yes            do not ask for confirmation
#   -MoveRecovery   a Recovery partition behind C: is folded into C:\Recovery
#   -PreparePagefile  switch the page file off for one reboot (state is saved)
#   -Restore        put back page file and hibernation from the saved state
#   -DriveLetter X  another NTFS volume than the system drive (tests)
#
# Exit codes: 0 done or nothing to do, 1 unexpected error, 2 not administrator,
# 3 cancelled or bad arguments, 10 layout not supported, 11 not enough space,
# 12 encrypted, 13 file system has errors, 14 restart pending, 15 on battery,
# 16 unmovable files (page file) block the shrink, 20 Recovery partition
# behind C: (needs -MoveRecovery), 30 shrink failed and undone,
# 31 verification failed and undone, 32 undo failed (see log).
[CmdletBinding()]
param(
    [switch]$Check,
    [int]$SizeGB = 0,
    [switch]$Yes,
    [switch]$MoveRecovery,
    [switch]$PreparePagefile,
    [switch]$Restore,
    [string]$DriveLetter = '',
    [string]$LogPath = '',
    [string]$Simulate = ''   # tests only: encrypted, dirty, battery, pending
)
$ErrorActionPreference = 'Stop'
$MiB = 1MB; $GiB = 1GB
$MinGB = 8; $KeepFreeGB = 4
$RecoveryType = '{de94bba4-06d1-4d40-a16a-bfd50179d6ac}'
$StateDir = Join-Path $env:ProgramData 'woa-shrink'
$StateFile = Join-Path $StateDir 'state.json'
$MmKey = 'HKLM:\SYSTEM\CurrentControlSet\Control\Session Manager\Memory Management'
$PwKey = 'HKLM:\SYSTEM\CurrentControlSet\Control\Power'

if (-not (Test-Path $StateDir)) { [void](New-Item -ItemType Directory -Path $StateDir -Force) }
if (-not $LogPath) { $LogPath = Join-Path $StateDir ('shrink-' + (Get-Date -Format 'yyyyMMdd-HHmmss') + '.log') }

function Log([string]$s) {
    Add-Content -LiteralPath $LogPath -Value ((Get-Date -Format 'HH:mm:ss') + ' ' + $s) -Encoding UTF8
}
function Say([string]$en, [string]$zh) {
    Write-Host $en
    if ($zh) { Write-Host $zh }
    Log $en
}
function Stop-With([int]$code, [string]$en, [string]$zh) {
    Say ("STOP ($code): " + $en) ("停止（$code）：" + $zh)
    Say "Log: $LogPath" "日志：$LogPath"
    exit $code
}

# Undo stack: every change pushes how to take it back, with a name.
$script:Undo = New-Object System.Collections.ArrayList
function Push-Undo([string]$name, [scriptblock]$action) {
    [void]$script:Undo.Add(@{ Name = $name; Action = $action })
}
function Invoke-Undo {
    $bad = 0
    for ($i = $script:Undo.Count - 1; $i -ge 0; $i--) {
        $u = $script:Undo[$i]
        try { & $u.Action; Say ("  undone: " + $u.Name) ("  已撤销：" + $u.Name) }
        catch { $bad++; Say ("  UNDO FAILED: " + $u.Name + ': ' + $_.Exception.Message) ("  撤销失败：" + $u.Name) }
    }
    $script:Undo.Clear()
    return $bad
}

function Get-Table([int]$diskNumber) {
    # Offset and size of every partition, in disk order.
    @(Get-Partition -DiskNumber $diskNumber | Sort-Object Offset | ForEach-Object {
        [pscustomobject]@{ Number = $_.PartitionNumber; Offset = [uint64]$_.Offset; Size = [uint64]$_.Size
                           Type = [string]$_.GptType; Letter = [string]$_.DriveLetter }
    })
}
function Format-Table2($t) {
    ($t | ForEach-Object { '#{0} off={1} size={2} type={3} {4}' -f $_.Number, $_.Offset, $_.Size, $_.Type, $_.Letter }) -join '; '
}
function Get-TailFree($disk, $table) {
    $last = $table[$table.Count - 1]
    $end = [uint64]$last.Offset + [uint64]$last.Size
    $usable = [uint64]$disk.Size - [uint64]$MiB      # backup GPT and alignment
    if ($usable -le $end) { return [uint64]0 }
    return [uint64]($usable - $end)
}
function Test-Dirty([string]$letter) {
    if ($Simulate -eq 'dirty') { return $true }
    # Win32_Volume, not fsutil: its text changes with the display language.
    $w = Get-CimInstance Win32_Volume -Filter ("DriveLetter='" + $letter + ":'")
    Log ('DirtyBitSet: ' + $w.DirtyBitSet)
    return [bool]$w.DirtyBitSet
}
function Test-Encrypted([string]$letter) {
    if ($Simulate -eq 'encrypted') { return $true }
    try {
        $v = Get-CimInstance -Namespace 'root\cimv2\Security\MicrosoftVolumeEncryption' -ClassName Win32_EncryptableVolume -Filter ("DriveLetter='" + $letter + ":'") -ErrorAction Stop
        if ($v) {
            Log ("BitLocker: ConversionStatus=" + $v.ConversionStatus + " ProtectionStatus=" + $v.ProtectionStatus)
            return ($v.ConversionStatus -ne 0)   # 0 = fully decrypted
        }
    } catch { Log ('BitLocker query not available: ' + $_.Exception.Message) }
    return $false
}
function Test-PendingRestart {
    if ($Simulate -eq 'pending') { return $true }
    return ((Test-Path 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Component Based Servicing\RebootPending') -or
            (Test-Path 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\WindowsUpdate\Auto Update\RebootRequired'))
}
function Test-OnBattery {
    if ($Simulate -eq 'battery') { return $true }
    $b = @(Get-CimInstance Win32_Battery -ErrorAction SilentlyContinue)
    foreach ($x in $b) { if ($x.BatteryStatus -eq 1) { return $true } }
    return $false
}
function Invoke-Tool([string]$exe, [string[]]$arguments) {
    # Native tool, output as text, exit code in $script:ToolRc. Error text on
    # stderr must not end the script (Windows PowerShell 5.1 with Stop).
    $ErrorActionPreference = 'Continue'
    $o = (& $exe @arguments 2>&1 | Out-String)
    $script:ToolRc = $LASTEXITCODE
    return $o
}
function Invoke-ChkdskScan([string]$letter) {
    $o = Invoke-Tool 'chkdsk.exe' @(($letter + ':'), '/scan')
    $rc = $script:ToolRc
    Log ("chkdsk /scan exit $rc`n" + $o)
    return $rc
}
function Get-WinReState {
    $o = Invoke-Tool 'reagentc.exe' @('/info')
    Log ('reagentc /info: ' + $o)
    return [pscustomobject]@{ Enabled = ($o -match 'harddisk\d+\\partition\d+'); Text = $o   # location is empty when disabled, the words are localized
                              Partition = $(if ($o -match 'harddisk(\d+)\\partition(\d+)') { [int]$Matches[2] } else { 0 })
                              Disk = $(if ($o -match 'harddisk(\d+)\\partition(\d+)') { [int]$Matches[1] } else { -1 }) }
}
function Save-State($o) { ($o | ConvertTo-Json) | Set-Content -LiteralPath $StateFile -Encoding UTF8 }
function Restore-State {
    # Put back what -PreparePagefile and the hibernation step changed.
    if (-not (Test-Path $StateFile)) { return $false }
    $s = Get-Content -LiteralPath $StateFile -Raw | ConvertFrom-Json
    if ($null -ne $s.PagingFiles) {
        Set-ItemProperty -Path $MmKey -Name PagingFiles -Type MultiString -Value ([string[]]@($s.PagingFiles))
        Say '  page file setting put back (active after the next restart)' '  页面文件设置已恢复（下次重启后生效）'
    }
    if ($s.Hibernate -eq 1) {
        [void](Invoke-Tool 'powercfg.exe' @('/hibernate', 'on'))
        Say '  hibernation switched on again' '  休眠已重新打开'
    }
    Remove-Item -LiteralPath $StateFile -Force
    return $true
}

# ---------------------------------------------------------------- start
Log ('start: ' + ($PSBoundParameters.GetEnumerator() | ForEach-Object { $_.Key + '=' + $_.Value }) -join ' ')
$admin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $admin) { Stop-With 2 'Run this from an administrator PowerShell.' '请在管理员 PowerShell 里运行。' }

if ($Restore) {
    if (Restore-State) { Say 'Restored.' '已恢复。' } else { Say 'Nothing to restore.' '没有要恢复的东西。' }
    exit 0
}

$sysLetter = $env:SystemDrive.Substring(0, 1).ToUpper()
if (-not $DriveLetter) { $DriveLetter = $sysLetter }
$DriveLetter = $DriveLetter.Substring(0, 1).ToUpper()
$isSystem = ($DriveLetter -eq $sysLetter)

try {
    $part = Get-Partition -DriveLetter $DriveLetter
    $disk = Get-Disk -Number $part.DiskNumber
    $vol = Get-Volume -DriveLetter $DriveLetter
} catch { Stop-With 10 ("Volume ${DriveLetter}: not found.") ("找不到 ${DriveLetter}: 卷。") }

$before = Get-Table $disk.Number
Say ("Disk $($disk.Number): $($disk.FriendlyName), $([math]::Round($disk.Size / $GiB, 1)) GB, $($disk.PartitionStyle)") ''
Log ('table before: ' + (Format-Table2 $before))
$before | ForEach-Object { Write-Host ('  partition {0}: start {1:N0} MiB, size {2:N0} MiB {3}' -f $_.Number, ($_.Offset / $MiB), ($_.Size / $MiB), $_.Letter) }

# ---------------------------------------------------------------- checks
$blockers = New-Object System.Collections.ArrayList
function Add-Blocker([int]$code, [string]$en, [string]$zh) {
    [void]$blockers.Add(@{ Code = $code; En = $en; Zh = $zh })
    Say ("  [blocker $code] " + $en) ("  [阻碍 $code] " + $zh)
}

if ($disk.PartitionStyle -ne 'GPT') { Add-Blocker 10 'The disk is not GPT.' '磁盘不是 GPT。' }
if ($vol.FileSystem -ne 'NTFS') { Add-Blocker 10 "The volume is $($vol.FileSystem), not NTFS." '卷不是 NTFS。' }

# What lies behind the Windows partition?
$behind = @($before | Where-Object { $_.Offset -gt $part.Offset })
$recovery = $null
if ($behind.Count -eq 1 -and $behind[0].Type -eq $RecoveryType) {
    $recovery = $behind[0]
    Say ("  Recovery partition $($recovery.Number) lies behind ${DriveLetter}: ($([math]::Round($recovery.Size / $MiB)) MiB).") "  ${DriveLetter}: 后面有恢复分区。"
    if (-not $MoveRecovery) {
        Add-Blocker 20 'Run again with -MoveRecovery: WinRE is moved into C:\Recovery and the partition is removed.' '加 -MoveRecovery 再运行：WinRE 会搬进 C:\Recovery，然后删掉这个分区。'
    } elseif (-not $isSystem) {
        Add-Blocker 20 '-MoveRecovery works only on the disk of the running Windows.' '-MoveRecovery 只能用在当前运行的 Windows 所在磁盘。'
    }
} elseif ($behind.Count -ge 1) {
    Add-Blocker 10 "There are $($behind.Count) partition(s) behind ${DriveLetter}: that this tool does not move." "${DriveLetter}: 后面还有别的分区，本工具不动它们。"
}

if (Test-Encrypted $DriveLetter) { Add-Blocker 12 'The volume is encrypted (BitLocker or device encryption). Switch it off and wait until decryption is finished: manage-bde -off C:' '卷已加密（BitLocker 或设备加密）。先关闭并等解密完成：manage-bde -off C:' }
if (Test-Dirty $DriveLetter) { Add-Blocker 13 'The volume is marked dirty. Restart Windows once so that it is checked.' '卷被标记为脏。请重启一次让 Windows 检查。' }
if ($isSystem -and (Test-PendingRestart)) { Add-Blocker 14 'A restart is pending (Windows Update). Restart first.' '有待完成的重启（Windows 更新）。请先重启。' }
if (Test-OnBattery) { Add-Blocker 15 'Running on battery. Connect power.' '正在用电池，请接电源。' }

$tailNow = Get-TailFree $disk $before
if ($recovery) { $tailNow = [uint64]$disk.Size - [uint64]$MiB - ([uint64]$part.Offset + [uint64]$part.Size) }
$sup = Get-PartitionSupportedSize -DriveLetter $DriveLetter
$maxShrink = [uint64]0
if ([uint64]$part.Size -gt [uint64]$sup.SizeMin) { $maxShrink = [uint64]$part.Size - [uint64]$sup.SizeMin }
$freeInVol = [uint64]$vol.SizeRemaining
Say ("  Free in ${DriveLetter}: $([math]::Round($freeInVol / $GiB, 1)) GB; largest possible shrink now: $([math]::Round($maxShrink / $GiB, 1)) GB; already free at the end of the disk: $([math]::Round($tailNow / $GiB, 1)) GB") `
    ("  ${DriveLetter}: 剩余 $([math]::Round($freeInVol / $GiB, 1)) GB；现在最多能缩 $([math]::Round($maxShrink / $GiB, 1)) GB；磁盘末尾已有空闲 $([math]::Round($tailNow / $GiB, 1)) GB")
$hiber = $false; $pageOn = $false
if ($isSystem) {
    $hiber = Test-Path -LiteralPath ($sysLetter + ':\hiberfil.sys')
    $pageOn = Test-Path -LiteralPath ($sysLetter + ':\pagefile.sys')
    Say ("  hibernation file: $hiber, page file: $pageOn") ("  休眠文件：$hiber，页面文件：$pageOn")
}

if (-not $Check -and $SizeGB -eq 0 -and $blockers.Count -eq 0) {
    Say "How many GB for Armbian? At least $MinGB, 16 recommended." "给 Armbian 留多少 GB？最少 $MinGB，建议 16。"
    $a = Read-Host 'GB'
    if ($a -notmatch '^\d{1,3}$') { Stop-With 3 'Not a number. Nothing was changed.' '不是数字。什么都没改。' }
    $SizeGB = [int]$a
}
if ($SizeGB -ne 0 -and ($SizeGB -lt $MinGB -or $SizeGB -gt 512)) { Stop-With 3 "Size must be $MinGB to 512 GB. Nothing was changed." "大小要在 $MinGB 到 512 GB 之间。什么都没改。" }

$need = [uint64]0
if ($SizeGB -gt 0) {
    $want = [uint64]$SizeGB * [uint64]$GiB
    if ($want -gt $tailNow) { $need = [uint64]([math]::Ceiling(($want - $tailNow) / $MiB)) * [uint64]$MiB }
    Say ("  Wanted: $SizeGB GB at the end; ${DriveLetter}: has to shrink by $([math]::Round($need / $MiB)) MiB.") ("  目标：末尾 $SizeGB GB；${DriveLetter}: 要缩小 $([math]::Round($need / $MiB)) MiB。")
    if ($need -gt 0) {
        if ($freeInVol -lt $need + [uint64]$KeepFreeGB * [uint64]$GiB) {
            Add-Blocker 11 "Not enough free space: Windows keeps $KeepFreeGB GB for itself. Free up space or ask for less." "空间不够：要给 Windows 自己留 $KeepFreeGB GB。请清理空间或少留一些。"
        } elseif ($maxShrink -lt $need) {
            # Free space is there, but something unmovable sits in the way.
            if ($isSystem -and $hiber) {
                Say '  Hibernation file is in the way: it is switched off for the shrink and put back afterwards.' '  休眠文件挡路：缩小时会先关掉，之后恢复。'
            } elseif ($isSystem -and $pageOn -and -not (Test-Path $StateFile)) {
                Add-Blocker 16 'Unmovable files (page file, restore points, NTFS metadata) are in the way. Run with -PreparePagefile, restart, run again.' '有不能移动的文件挡路（页面文件、还原点、NTFS 元数据）。加 -PreparePagefile 运行，重启，再运行一次。'
            } else {
                Add-Blocker 16 'Unmovable files are in the way (see event 259 of source Defrag in the Application log). Ask for less.' '有不能移动的文件挡路（看应用程序日志里来源 Defrag 的 259 事件）。请少留一些。'
            }
        }
    }
}

if ($Check) {
    if ($blockers.Count) { Say "Check: $($blockers.Count) blocker(s). Nothing was changed." "检查：有 $($blockers.Count) 个阻碍。什么都没改。"; Say "Log: $LogPath" ''; exit $blockers[0].Code }
    Say 'Check: nothing blocks the shrink. Nothing was changed.' '检查：没有阻碍。什么都没改。'
    Say "Log: $LogPath" ''
    exit 0
}

if ($PreparePagefile) {
    if (-not $isSystem) { Stop-With 3 '-PreparePagefile is for the system drive.' '-PreparePagefile 只用于系统盘。' }
    if (-not (Test-Path $StateFile)) {
        $cur = (Get-ItemProperty -Path $MmKey -Name PagingFiles).PagingFiles
        Save-State @{ PagingFiles = @($cur); Hibernate = 0 }
        Log ('saved PagingFiles: ' + ($cur -join '|'))
    }
    Set-ItemProperty -Path $MmKey -Name PagingFiles -Type MultiString -Value ([string[]]@(''))
    Say 'Page file is off from the next restart. Restart, then run this script again; it puts the page file back when it is done (or run -Restore).' '页面文件在下次重启后关闭。请重启，再运行本脚本；完成后会自动恢复（或者运行 -Restore）。'
    exit 16
}

if ($blockers.Count) { Stop-With $blockers[0].Code ($blockers[0].En + ' Nothing was changed.') ($blockers[0].Zh + ' 什么都没改。') }

if ($need -eq 0) {
    Say 'There is already enough free space at the end of the disk. Nothing to do.' '磁盘末尾的空闲空间已经够了，不用动。'
    if ($isSystem) { [void](Restore-State) }
    exit 0
}

if (-not $Yes) {
    Say "Shrink ${DriveLetter}: by $([math]::Round($need / $MiB)) MiB now? Type YES." "现在把 ${DriveLetter}: 缩小 $([math]::Round($need / $MiB)) MiB？输入 YES。"
    if ((Read-Host 'YES') -cne 'YES') { Stop-With 3 'Cancelled. Nothing was changed.' '已取消。什么都没改。' }
}

# ---------------------------------------------------------------- work
$step = 'start'
$exitCode = 30
try {
    $step = 'chkdsk scan'
    Say 'Step 1: checking the file system (chkdsk /scan) ...' '第 1 步：检查文件系统（chkdsk /scan）……'
    if ((Invoke-ChkdskScan $DriveLetter) -ne 0) {
        Stop-With 13 'chkdsk found problems. Run "chkdsk C: /f", restart, try again. Nothing was changed.' 'chkdsk 发现问题。运行 chkdsk C: /f，重启后再试。什么都没改。'
    }

    if ($isSystem -and $hiber) {
        $step = 'hibernation off'
        Say 'Step 2: switching hibernation off for the shrink ...' '第 2 步：临时关闭休眠……'
        if (Test-Path $StateFile) { $s = Get-Content -LiteralPath $StateFile -Raw | ConvertFrom-Json; Save-State @{ PagingFiles = $s.PagingFiles; Hibernate = 1 } }
        else { Save-State @{ PagingFiles = $null; Hibernate = 1 } }
        [void](Invoke-Tool 'powercfg.exe' @('/hibernate', 'off'))
        Push-Undo 'hibernation on again' { [void](Invoke-Tool 'powercfg.exe' @('/hibernate', 'on')) }
    }

    if ($recovery) {
        $step = 'WinRE into C:'
        Say 'Step 3: moving WinRE into the Windows volume (reagentc /disable) ...' '第 3 步：把 WinRE 搬进 Windows 卷（reagentc /disable）……'
        $re = Get-WinReState
        $wim = Join-Path $env:SystemRoot 'System32\Recovery\Winre.wim'
        if ($re.Enabled) {
            $o = Invoke-Tool 'reagentc.exe' @('/disable'); Log ("reagentc /disable: $o")
            if ($script:ToolRc -ne 0) { throw 'reagentc /disable failed' }
            Push-Undo 'WinRE enabled again (reagentc /enable)' { [void](Invoke-Tool 'reagentc.exe' @('/enable')) }
        }
        # The image must be in the Windows volume before the partition goes.
        if (-not (Test-Path -LiteralPath $wim) -or (Get-Item -LiteralPath $wim -Force).Length -lt 100MB) {
            throw 'Winre.wim is not in System32\Recovery after reagentc /disable; the Recovery partition is kept'
        }
        Log ('Winre.wim in C:, bytes ' + (Get-Item -LiteralPath $wim -Force).Length)
        $step = 'remove Recovery partition'
        Remove-Partition -DiskNumber $disk.Number -PartitionNumber $recovery.Number -Confirm:$false
        # From here on the old partition is gone; WinRE lives in C:.
        $before = @($before | Where-Object { $_.Number -ne $recovery.Number })
    }

    $step = 'shrink'
    $oldSize = [uint64]$part.Size
    $newSize = [uint64]([math]::Floor(($oldSize - $need) / $MiB)) * [uint64]$MiB
    $sup = Get-PartitionSupportedSize -DriveLetter $DriveLetter
    if ($newSize -lt [uint64]$sup.SizeMin) { $exitCode = 16; throw "Windows can shrink only to $([math]::Round($sup.SizeMin / $MiB)) MiB, wanted $([math]::Round($newSize / $MiB)) MiB (unmovable files)" }
    Say "Step 4: shrinking ${DriveLetter}: from $([math]::Round($oldSize / $MiB)) to $([math]::Round($newSize / $MiB)) MiB ..." "第 4 步：把 ${DriveLetter}: 从 $([math]::Round($oldSize / $MiB)) 缩到 $([math]::Round($newSize / $MiB)) MiB……"
    $dn = $disk.Number; $pn = $part.PartitionNumber
    Push-Undo "partition $pn grown back to its old size" ({ Resize-Partition -DiskNumber $dn -PartitionNumber $pn -Size $oldSize }.GetNewClosure())
    Resize-Partition -DiskNumber $disk.Number -PartitionNumber $part.PartitionNumber -Size $newSize

    $step = 'verify'; $exitCode = 31
    Say 'Step 5: verifying partition table and volume ...' '第 5 步：核对分区表和卷……'
    $after = Get-Table $disk.Number
    Log ('table after: ' + (Format-Table2 $after))
    if ($after.Count -ne $before.Count) { throw "partition count changed: $($before.Count) -> $($after.Count)" }
    for ($i = 0; $i -lt $before.Count; $i++) {
        $b = $before[$i]; $a = $after[$i]
        if ($a.Offset -ne $b.Offset -or $a.Type -ne $b.Type) { throw "partition $($b.Number) moved or changed type" }
        if ($b.Number -eq $part.PartitionNumber) {
            if ($a.Size -gt $newSize) { throw "partition $($b.Number) has size $($a.Size), wanted $newSize" }
        } elseif ($a.Size -ne $b.Size) { throw "partition $($b.Number) changed size" }
    }
    $tail = Get-TailFree (Get-Disk -Number $disk.Number) $after
    if ($tail + [uint64]$MiB -lt [uint64]$SizeGB * [uint64]$GiB) { throw "free space at the end is $([math]::Round($tail / $MiB)) MiB, less than wanted" }
    if (Test-Dirty $DriveLetter) { throw 'volume is dirty after the shrink' }
    $v2 = Get-Volume -DriveLetter $DriveLetter
    if ($v2.HealthStatus -ne 'Healthy') { throw "volume health is $($v2.HealthStatus)" }
    if ((Invoke-ChkdskScan $DriveLetter) -ne 0) { throw 'chkdsk /scan reports problems after the shrink' }
} catch {
    $msg = $_.Exception.Message
    Say ("FAILED at step '$step': $msg") ("在 [$step] 这一步失败：$msg")
    Say 'Undoing:' '正在撤销：'
    $bad = Invoke-Undo
    if ($isSystem) { try { [void](Restore-State) } catch { $bad++ } }
    if ($recovery -and $step -ne 'WinRE into C:') {
        Say '  The Recovery partition is not recreated; WinRE now starts from C:\Recovery (check: reagentc /info).' '  恢复分区不会重建；WinRE 现在从 C:\Recovery 启动（检查：reagentc /info）。'
    }
    if ($bad) { Stop-With 32 'Some undo steps failed. Read the log before doing anything else.' '有撤销步骤失败。先看日志再做别的。' }
    Stop-With $exitCode 'Everything this script changed was put back.' '本脚本改过的东西都已恢复。'
}

# ---------------------------------------------------------------- put back
$script:Undo.Clear()
$warn = 0
if ($recovery) {
    $o = Invoke-Tool 'reagentc.exe' @('/enable'); Log ("reagentc /enable: $o")
    $re = Get-WinReState
    if ($re.Enabled) { Say 'WinRE is enabled again, now inside C:\Recovery.' 'WinRE 已重新启用，现在在 C:\Recovery 里。' }
    else { $warn++; Say 'WARNING: WinRE is not enabled. Winre.wim is safe in C:\Windows\System32\Recovery; run "reagentc /enable".' '警告：WinRE 没启用。Winre.wim 还在 C:\Windows\System32\Recovery，运行 reagentc /enable。' }
}
if ($isSystem) { try { [void](Restore-State) } catch { $warn++; Say ('WARNING: could not put settings back: ' + $_.Exception.Message + '. Run -Restore.') '警告：设置没能恢复，请运行 -Restore。' } }

$tail = Get-TailFree (Get-Disk -Number $disk.Number) (Get-Table $disk.Number)
Say ("DONE: $([math]::Round($tail / $GiB, 2)) GB free at the end of disk $($disk.Number). Now add Armbian with Maskrom Studio.") ("完成：磁盘 $($disk.Number) 末尾有 $([math]::Round($tail / $GiB, 2)) GB 空闲。现在可以用 Maskrom Studio 加装 Armbian。")
Say "Log: $LogPath" "日志：$LogPath"
exit 0
