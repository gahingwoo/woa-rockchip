# install-firmware.ps1 - fetch the RTL8852B Bluetooth patch for rtkbtusb and
# put it where the driver looks for it, \SystemRoot\System32\drivers\rtl_bt.
#
# The files are Realtek's, from linux-firmware (rtl_bt/rtl8852bu_fw.bin and
# rtl_bt/rtl8761bu_config.bin, which linux-firmware links as
# rtl8852bu_config.bin; LICENCE.rtlwifi-firmware.txt: redistribution in
# binary form without modification). They are not part of this repository:
# this script downloads them on the machine it runs on, from a pinned
# linux-firmware commit, refuses a file whose SHA-256 differs, and puts the
# licence next to them.
#
#   -Dir PATH    copy the files from PATH instead (no download; the hashes
#                are still checked). rtl8852bu_config.bin may be there under
#                either name.
#   -WindowsDir W:\Windows   an offline Windows (the driver package's
#                install.cmd W:\ tspi4m); default: this Windows
#
# Run as administrator. Exits 0 when all files are in place. The patch is
# loaded the next time the radio starts (restart, or disable and enable it).
#
# Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
# SPDX-License-Identifier: GPL-2.0-only

param([string]$Dir = '', [string]$WindowsDir = '')

$ErrorActionPreference = 'Stop'

$commit = 'e19d3541fba68f468f3de861fe10ab191c730e88'
$base   = "https://gitlab.com/kernel-firmware/linux-firmware/-/raw/$commit"
# installed name = source path in linux-firmware, SHA-256
$files  = @(
    # epatch v2 ("RTBTCore"), fw version 0x013528ff, ROM versions 0, 1 and 3
    @{ Name = 'rtl8852bu_fw.bin'; Src = 'rtl_bt/rtl8852bu_fw.bin'; Alt = '';
       Sha = 'cab2be475f16080a8ac79f054f39b4bac1f95495b04a60a65d2986b9708f50fd' }
    # 6 bytes; linux-firmware: Link rtl_bt/rtl8852bu_config.bin -> rtl8761bu_config.bin
    @{ Name = 'rtl8852bu_config.bin'; Src = 'rtl_bt/rtl8761bu_config.bin'; Alt = 'rtl8761bu_config.bin';
       Sha = '6c28a3f07c6a30ed208c4b64862a23f02b7d93543ea980edd24df16bab45095f' }
    @{ Name = 'LICENCE.rtlwifi-firmware.txt'; Src = 'LICENSES/LICENCE.rtlwifi-firmware.txt'; Alt = '';
       Sha = 'a61351665b4f264f6c631364f85b907d8f8f41f8b369533ef4021765f9f3b62e' }
)

if (-not $WindowsDir) { $WindowsDir = $env:SystemRoot }
$dest = Join-Path $WindowsDir 'System32\drivers\rtl_bt'
New-Item -ItemType Directory -Force -Path $dest | Out-Null

$ok = $true
foreach ($f in $files) {
    $name = $f.Name
    $want = $f.Sha
    $target = Join-Path $dest $name
    if ((Test-Path $target) -and ((Get-FileHash $target -Algorithm SHA256).Hash -eq $want)) {
        Write-Host "$name already in place"
        continue
    }
    $tmp = "$target.part"
    try {
        if ($Dir) {
            $src = Join-Path $Dir $name
            if (-not (Test-Path $src) -and $f.Alt) { $src = Join-Path $Dir $f.Alt }
            Copy-Item $src $tmp -Force
        } else {
            [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
            Invoke-WebRequest -UseBasicParsing -Uri "$base/$($f.Src)" -OutFile $tmp
        }
    } catch {
        Write-Host "${name}: not fetched ($($_.Exception.Message))"
        Remove-Item $tmp -Force -ErrorAction SilentlyContinue
        $ok = $false
        continue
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
