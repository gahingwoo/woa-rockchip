# rockchip-firmware-update.ps1 - update the board's UEFI firmware from Windows.
#
#   rockchip-firmware-update.cmd                 newest release, asks before it writes
#   ... -Check                                   only look, write nothing
#   ... -File x.img -Sums SHA256SUMS.txt         a file you have (.img or .img.gz)
#   ... -Lang zh | en      -OtherFirmware
#
# This script finds the files and looks at BitLocker. The program beside it
# checks them, checks the eMMC, asks, saves the old firmware and writes.
#
# SPDX-License-Identifier: GPL-2.0-only
param(
    [string]$File,
    [string]$Sums,
    [switch]$Check,
    [string]$Lang,
    [switch]$OtherFirmware
)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$zh = if ($Lang) { $Lang -like 'zh*' } else { (Get-UICulture).Name -like 'zh*' }
function T([string]$en, [string]$cn) { if ($zh) { $cn } else { $en } }
function Stop-Here([string]$en, [string]$cn) {
    Write-Host (T $en $cn)
    Write-Host (T 'Nothing was written.' '没有写入任何内容。')
    exit 1
}
$langArgs = @('--lang', $(if ($zh) { 'zh' } else { 'en' }))
$exe = Join-Path $PSScriptRoot 'rockchip-firmware-update.exe'
if (-not (Test-Path -LiteralPath $exe)) { Stop-Here 'rockchip-firmware-update.exe is missing: unpack the whole folder.' '缺少 rockchip-firmware-update.exe：请解压整个文件夹。' }

$me = New-Object Security.Principal.WindowsPrincipal ([Security.Principal.WindowsIdentity]::GetCurrent())
if (-not $me.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    Stop-Here 'Run this as administrator: start rockchip-firmware-update.cmd.' '需要管理员权限：请运行 rockchip-firmware-update.cmd。'
}

$info = @{}
foreach ($l in (& $exe --identify)) { $k, $v = "$l" -split '=', 2; if ($k) { $info[$k] = $v } }
if (-not $info['repo']) {          # no board of ours, or the ROCK 4D: the program says which
    & $exe @langArgs --file none
    exit 1
}

# A key that BitLocker keeps in a TPM is bound to the firmware.
$tpm = $null
try {
    $tpm = Get-BitLockerVolume -MountPoint $env:SystemDrive -ErrorAction Stop |
        Where-Object { "$($_.ProtectionStatus)" -eq 'On' -and ("$($_.KeyProtector.KeyProtectorType)" -match 'Tpm') }
} catch { $tpm = $null }           # an edition without BitLocker
if ($tpm -and -not $Check) {
    Write-Host '  Suspend-BitLocker -MountPoint $env:SystemDrive -RebootCount 1'
    Stop-Here 'BitLocker protects this Windows with a key bound to the firmware. Keep your recovery key at hand, run the line above in PowerShell as administrator, then start again.' 'BitLocker 的密钥和固件绑定。请先备好恢复密钥，在管理员 PowerShell 里运行上面这一行，再重新开始。'
}

# Administrators only: the saved firmware holds the UEFI settings.
$dir = Join-Path $env:ProgramData 'rockchip-firmware-update'
New-Item -ItemType Directory -Force -Path $dir | Out-Null
& icacls.exe $dir /inheritance:r /grant:r '*S-1-5-32-544:(OI)(CI)F' '*S-1-5-18:(OI)(CI)F' | Out-Null
if ($LASTEXITCODE -ne 0) { Stop-Here "The rights of $dir could not be set." "无法设置 $dir 的权限。" }
$new = Join-Path $dir 'new'
if (Test-Path -LiteralPath $new) { Remove-Item -LiteralPath $new -Recurse -Force }
New-Item -ItemType Directory -Path $new | Out-Null

$features = $null
if ($File) {
    if (-not $Sums) { $Sums = Join-Path (Split-Path -Parent (Resolve-Path -LiteralPath $File)) 'SHA256SUMS.txt' }
    foreach ($f in $File, $Sums) { if (-not (Test-Path -LiteralPath $f)) { Stop-Here "Not found: $f" "找不到：$f" } }
    $File = (Resolve-Path -LiteralPath $File).ProviderPath
    $Sums = (Resolve-Path -LiteralPath $Sums).ProviderPath
} else {
    [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
    try {
        $list = Join-Path $new 'releases.json'
        Invoke-WebRequest -UseBasicParsing -Uri "https://api.github.com/repos/$($info['repo'])/releases?per_page=30" -OutFile $list
        $rel = @{}
        foreach ($l in (& $exe @langArgs --pick $list)) { $k, $v = "$l" -split '=', 2; $rel[$k] = $v }
        if (-not $rel['image']) { Stop-Here 'No release for this board was found.' '没有找到这块板子的固件发布。' }
        Write-Host "$(T 'Newest release' '最新发布'): $($rel['tag'])  https://github.com/$($info['repo'])/releases"
        Write-Host (T 'Downloading ...' '正在下载……')
        $File = Join-Path $new ($rel['image'] -split '/')[-1]
        $Sums = Join-Path $new 'SHA256SUMS.txt'
        Invoke-WebRequest -UseBasicParsing -Uri $rel['image'] -OutFile $File
        Invoke-WebRequest -UseBasicParsing -Uri $rel['sums'] -OutFile $Sums
        if ($rel['features']) {
            $features = Join-Path $new 'FEATURES.json'
            Invoke-WebRequest -UseBasicParsing -Uri $rel['features'] -OutFile $features
        }
    } catch {
        Write-Host $_.Exception.Message
        Stop-Here 'The download failed. Check the network and the clock, or download the files on another computer and use -File.' '下载失败。请检查网络和系统时间，或在别的电脑上下载后用 -File 指定。'
    }
}

$image = $File
if ($File -like '*.gz') {
    $image = Join-Path $new ([IO.Path]::GetFileNameWithoutExtension($File))
    $in = [IO.File]::OpenRead($File)
    try {
        $gz = New-Object IO.Compression.GZipStream ($in, [IO.Compression.CompressionMode]::Decompress)
        $out = [IO.File]::Create($image)
        try { $gz.CopyTo($out) } finally { $out.Dispose(); $gz.Dispose() }
    } catch { Stop-Here 'The file cannot be unpacked, it is damaged.' '无法解压，文件已损坏。' } finally { $in.Dispose() }
}

$a = $langArgs + @('--file', $image, '--asset', $File, '--sums', $Sums, '--backup', (Join-Path $dir "old-firmware-$(Get-Date -Format yyyyMMdd-HHmmss).img"))
if ($features) { $a += @('--features', $features) }
if ($Check) { $a += '--check' }
if ($OtherFirmware) { $a += '--other-firmware' }
& $exe @a
$rc = $LASTEXITCODE
if ($rc -ne 3) { Remove-Item -LiteralPath $new -Recurse -Force -ErrorAction SilentlyContinue }
exit $rc
