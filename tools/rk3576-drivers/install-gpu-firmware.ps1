# install-gpu-firmware.ps1 - fetch the Mali-G610 firmware maliwddm needs on
# the RK3588 (TaishanPi 4M and other boards) and put it in System32\drivers.
#
# The G610's command stream frontend runs Arm's firmware, mali_csffw.bin
# (arch10.8), from linux-firmware (arm/mali/arch10.8, LICENCE.mali_csffw).
# wddm-mali's package does not carry it, and neither does this one: this
# script downloads it from a pinned linux-firmware commit and refuses a file
# whose SHA-256 differs. The RK3576 and RK3566 Mali-G52 need no firmware.
#
#   -WindowsDir W:\Windows   an offline Windows (install.cmd W:\ tspi4m);
#                            default: this Windows
#   -Dir PATH                copy mali_csffw.bin from PATH instead (no
#                            download; the hash is still checked)
#
# Run as administrator. Exits 0 when the file is in place.
#
# Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
# SPDX-License-Identifier: GPL-2.0-only

param([string]$WindowsDir = '', [string]$Dir = '')

$ErrorActionPreference = 'Stop'

$commit = 'e19d3541fba68f468f3de861fe10ab191c730e88'
$name   = 'mali_csffw.bin'
$url    = "https://gitlab.com/kernel-firmware/linux-firmware/-/raw/$commit/arm/mali/arch10.8/$name"
# the file the TaishanPi 4M has run maliwddm with since 2026-12-15
$want   = 'a27847ea11f8efb3136340c3ba8aab413ae25145eeb4a7f64ff5edd829a2405b'

if (-not $WindowsDir) { $WindowsDir = $env:SystemRoot }
$dest = Join-Path $WindowsDir 'System32\drivers'
if (-not (Test-Path -LiteralPath $dest)) { Write-Host "no $dest"; exit 1 }
$target = Join-Path $dest $name
if ((Test-Path -LiteralPath $target) -and ((Get-FileHash -LiteralPath $target -Algorithm SHA256).Hash -eq $want)) {
    Write-Host "$name already in place"
    exit 0
}
$tmp = "$target.part"
try {
    if ($Dir) {
        Copy-Item -LiteralPath (Join-Path $Dir $name) $tmp -Force
    } else {
        [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
        Invoke-WebRequest -UseBasicParsing -Uri $url -OutFile $tmp
    }
} catch {
    Remove-Item -LiteralPath $tmp -Force -ErrorAction SilentlyContinue
    Write-Host "${name}: $($_.Exception.Message); not installed"
    exit 1
}
$got = (Get-FileHash -LiteralPath $tmp -Algorithm SHA256).Hash
if ($got -ne $want) {
    Remove-Item -LiteralPath $tmp -Force
    Write-Host "${name}: SHA-256 $got, expected $want; not installed"
    exit 1
}
Move-Item -LiteralPath $tmp $target -Force
Write-Host "$name installed in $dest"
exit 0
