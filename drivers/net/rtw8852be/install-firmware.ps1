# install-firmware.ps1 - fetch the RTL8852B firmware for rtw8852be and put
# it where the driver looks for it, \SystemRoot\System32\drivers\rtw89.
#
# The files are Realtek's, from linux-firmware (rtw89/rtw8852b_fw-2.bin and
# rtw8852b_fw-1.bin, LICENCE.rtlwifi-firmware.txt: redistribution in binary
# form without modification). They are not part of this repository: this
# script downloads them on the machine it runs on, from a pinned
# linux-firmware commit, and refuses a file whose SHA-256 differs.
#
#   -Dir PATH    copy rtw8852b_fw-2.bin / -1.bin from PATH instead (no
#                download; the hashes are still checked)
#   -WindowsDir W:\Windows   an offline Windows (the driver package's
#                install.cmd W:\ tspi4m); default: this Windows
#
# Run as administrator. Exits 0 when both files are in place.
#
# Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
# SPDX-License-Identifier: GPL-2.0-only

param([string]$Dir = '', [string]$WindowsDir = '')

$ErrorActionPreference = 'Stop'

$commit = 'e19d3541fba68f468f3de861fe10ab191c730e88'
$base   = "https://gitlab.com/kernel-firmware/linux-firmware/-/raw/$commit/rtw89"
$files  = [ordered]@{
    # 0.29.29.19, with the BB/RF/TX power elements the driver needs
    'rtw8852b_fw-2.bin' = '0b8b054e2e4ac0a5643bb13ad4618d0f1f369a02720602afb9ff0c8ec987aaba'
    # 0.29.29.15, no elements (fallback only)
    'rtw8852b_fw-1.bin' = '5b68415e3bfe72715d63a70703d4471b04b5475b8ff69cfdc8cdf48233cd5d3a'
}

if (-not $WindowsDir) { $WindowsDir = $env:SystemRoot }
$dest = Join-Path $WindowsDir 'System32\drivers\rtw89'
New-Item -ItemType Directory -Force -Path $dest | Out-Null

$ok = $true
foreach ($name in $files.Keys) {
    $want = $files[$name]
    $target = Join-Path $dest $name
    if ((Test-Path $target) -and ((Get-FileHash $target -Algorithm SHA256).Hash -eq $want)) {
        Write-Host "$name already in place"
        continue
    }
    $tmp = "$target.part"
    if ($Dir) {
        Copy-Item (Join-Path $Dir $name) $tmp -Force
    } else {
        [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
        Invoke-WebRequest -UseBasicParsing -Uri "$base/$name" -OutFile $tmp
    }
    $got = (Get-FileHash $tmp -Algorithm SHA256).Hash
    if ($got -ne $want) {
        Remove-Item $tmp -Force
        Write-Host "${name}: SHA-256 $got, expected $want; not installed"
        $ok = $false
        continue
    }
    Move-Item $tmp $target -Force
    Write-Host "$name installed"
}
if (-not $ok) { exit 1 }
exit 0
