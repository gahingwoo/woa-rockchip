# install-firmware.ps1 - fetch the RTL8852B firmware for rtw8852be and put
# it where the driver looks for it, \SystemRoot\System32\drivers\rtw89.
#
# The files are Realtek's, from linux-firmware (rtw89/rtw8852b_fw-2.bin and
# rtw8852b_fw-1.bin, LICENCE.rtlwifi-firmware.txt: redistribution in binary
# form without modification). They are not part of this repository: this
# script takes them from a USB stick or another drive (its root or a folder
# "rtw89"), else downloads them on the machine it runs on, from a pinned
# linux-firmware commit (gitlab.com, then git.kernel.org), and refuses a file
# whose SHA-256 differs.
#
#   -Dir PATH    copy rtw8852b_fw-2.bin / -1.bin from PATH instead (no
#                download; the hashes are still checked)
#   -LocalDir PATH   look in PATH and PATH\rtw89 instead of on the drives;
#                "none": downloads only
#   -WindowsDir W:\Windows   an offline Windows (the driver package's
#                install.cmd W:\ tspi4m); default: this Windows
#
# Run as administrator. Exits 0 when both files are in place.
#
# Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
# SPDX-License-Identifier: GPL-2.0-only

param([string]$Dir = '', [string]$WindowsDir = '', [string]$LocalDir = '')

$ErrorActionPreference = 'Stop'

# >>> firmware sources: the same lines in drivers/net/bcmwlsdio and
# drivers/net/rtw8852be install-firmware.ps1 (each is copied alone onto a
# board); tools/wifi-fix/test_wifi_fix.ps1 fails when they differ.
#
# A file comes from the first place that has it with the pinned SHA-256: a
# folder (-LocalDir) or a stick, then each address in turn. Short timeouts,
# because a blocked server (GitHub in China) often takes the connection and
# never answers; a server that did not answer is not asked again in this run.
$DeadHosts = @{}

# The drives' roots and the folder $Sub on them; not the drive Windows is on.
function Get-LocalFolders([string] $LocalDir, [string] $Sub) {
    if ($LocalDir -eq 'none') { return }
    $roots = if ($LocalDir) { @($LocalDir) } else {
        @([IO.DriveInfo]::GetDrives() | Where-Object {
            ($_.DriveType -eq 'Removable' -or $_.DriveType -eq 'Fixed') -and $_.IsReady -and
            $_.Name -ne [IO.Path]::GetPathRoot([Environment]::SystemDirectory) } | ForEach-Object { $_.Name })
    }
    foreach ($r in $roots) { $r; Join-Path $r $Sub }
}

function Get-Download([string] $Url, [string] $Path, [int] $Seconds) {
    $req = [Net.HttpWebRequest][Net.WebRequest]::Create($Url)
    $req.Timeout = 10000
    $req.ReadWriteTimeout = 10000
    $req.UserAgent = 'install-firmware'
    $clock = [Diagnostics.Stopwatch]::StartNew()
    $res = $req.GetResponse()
    try {
        $in = $res.GetResponseStream()
        $out = [IO.File]::Create($Path)
        try {
            $buf = New-Object byte[] 65536
            while (($n = $in.Read($buf, 0, $buf.Length)) -gt 0) {
                $out.Write($buf, 0, $n)
                if ($out.Length -gt 16MB) { throw 'the answer is too large' }
                if ($clock.Elapsed.TotalSeconds -gt $Seconds) { throw "not finished after $Seconds s" }
            }
        } finally { $out.Close() }
    } finally { $res.Close() }
}

# $true when the file is in $Folder afterwards. It is checked where it will
# stay, under another name, and only then takes its place.
function Install-FirmwareFile($File, [string] $Folder, [string] $LocalDir, [string] $Sub) {
    $target = Join-Path $Folder $File.Name
    $part = "$target.part"
    $take = {
        $got = (Get-FileHash -Algorithm SHA256 -LiteralPath $part).Hash
        if ($got -eq $File.Sha256) { Move-Item -LiteralPath $part -Destination $target -Force; return $true }
        Write-Host "$($File.Name) from $from does not match: SHA-256 $got; not used"
        return $false
    }
    try {
        foreach ($d in @(Get-LocalFolders $LocalDir $Sub)) {
            $from = Join-Path $d $File.Name
            if (-not (Test-Path -LiteralPath $from -PathType Leaf)) { continue }
            try {
                Copy-Item -LiteralPath $from -Destination $part -Force
                if (& $take) { Write-Host "Installed $($File.Name) from $d (SHA-256 ok)"; return $true }
            } catch { Write-Host "$from could not be copied: $($_.Exception.Message)" }
        }
        for ($i = 0; $i -lt $File.Urls.Count; $i++) {
            $from = $File.Urls[$i]
            $server = ([uri]$from).Authority
            if ($DeadHosts[$server]) { continue }
            Write-Host "Downloading $from"
            try {
                Get-Download $from $part $(if ($i -lt $File.Urls.Count - 1) { 45 } else { 120 })
                if (& $take) { Write-Host "Installed $($File.Name) (SHA-256 ok)"; return $true }
            } catch {
                $e = $_.Exception
                while ($e.InnerException) { if ($e -is [Net.WebException]) { break }; $e = $e.InnerException }
                Write-Host "Not from ${server}: $($e.Message)"
                # An answer (404) says the server is there; anything else, that it is out of reach.
                if (-not ($e -is [Net.WebException] -and $e.Response)) { $DeadHosts[$server] = $true }
            }
        }
        return $false
    } finally { Remove-Item -LiteralPath $part -Force -ErrorAction SilentlyContinue }
}

# The real System32. An x86 PowerShell (what Windows 10 on Arm starts by
# default, over SSH too) sees SysWOW64 there: the files would land where the
# ARM64 driver never looks (bcmwlwdi on the CM5-IO, 2026-11-29: open failed
# 0xC000003A). Sysnative is the real one for a 32-bit process. No redirection
# applies to another Windows (-WindowsDir).
function Get-RealSystem32([string] $WindowsDir) {
    if ($WindowsDir) { return (Join-Path $WindowsDir 'System32') }
    $native = Join-Path $env:SystemRoot 'Sysnative'
    if (-not [Environment]::Is64BitProcess -and (Test-Path -LiteralPath $native)) { return $native }
    return (Join-Path $env:SystemRoot 'System32')
}
# <<< firmware sources

$commit = 'e19d3541fba68f468f3de861fe10ab191c730e88'
$base   = "https://gitlab.com/kernel-firmware/linux-firmware/-/raw/$commit/rtw89"
$files  = [ordered]@{
    # 0.29.29.19, with the BB/RF/TX power elements the driver needs
    'rtw8852b_fw-2.bin' = '0b8b054e2e4ac0a5643bb13ad4618d0f1f369a02720602afb9ff0c8ec987aaba'
    # 0.29.29.15, no elements (fallback only)
    'rtw8852b_fw-1.bin' = '5b68415e3bfe72715d63a70703d4471b04b5475b8ff69cfdc8cdf48233cd5d3a'
}

$plain = "https://git.kernel.org/pub/scm/linux/kernel/git/firmware/linux-firmware.git/plain/rtw89"
$dest = Join-Path (Get-RealSystem32 $WindowsDir) 'drivers\rtw89'
New-Item -ItemType Directory -Force -Path $dest | Out-Null
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12

$ok = $true
foreach ($name in $files.Keys) {
    $target = Join-Path $dest $name
    if ((Test-Path $target) -and ((Get-FileHash $target -Algorithm SHA256).Hash -eq $files[$name])) {
        Write-Host "$name already in place"
        continue
    }
    $f = @{ Name = $name; Sha256 = $files[$name]; Urls = @("$base/$name", "$plain/${name}?id=$commit") }
    if ($Dir) { $f.Urls = @(); $LocalDir = $Dir }
    if (-not (Install-FirmwareFile $f $dest $LocalDir 'rtw89')) {
        Write-Host "$name not installed. It belongs in $dest"
        $ok = $false
    }
}
if (-not $ok) { exit 1 }
exit 0
