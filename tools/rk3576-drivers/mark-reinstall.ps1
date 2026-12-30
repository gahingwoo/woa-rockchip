# mark-reinstall.ps1 - run as SYSTEM by install-online.ps1 (a one-shot
# scheduled task): sets bit 0x20 (CONFIGFLAG_REINSTALL) in ConfigFlags of
# each device instance listed in reinstall.txt next to this script, one
# instance ID per line (for example ACPI\RKCP3004\0). At the next boot PnP
# installs those devices from the driver store. With unmap.txt next to this
# script (lines "<device id key> <inf>", for example
# "PCI\CC_010802 stornvme.inf"), it first deletes value <inf> under
# DriverDatabase\DeviceIds\<device id key> in HKLM\SYSTEM and HKLM\DRIVERS
# (Windows has a database in each, NVMe in either), so Plug and Play
# no longer offers that INF for the ID (rk3xnvme, see
# rk3xnvme README). With images.txt next to this script (lines
# "<service><TAB><ImagePath>"), it sets each service's ImagePath
# (REG_EXPAND_SZ, the 64-bit registry view) to that path: install-online.ps1
# points the storage hosts' services at the image of the package it just
# staged. With values.txt (lines "<service><TAB><Parameters key><TAB><name>
# <TAB><number>") it first writes those DWORDs under the service, the ones
# the new INF sets; if that fails, the ImagePath stays. Nothing else is
# changed.
# Log: mark-reinstall.log next to this script.
#
# Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
# SPDX-License-Identifier: GPL-2.0-only

$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$log = Join-Path $here 'mark-reinstall.log'
$out = @("mark-reinstall $(Get-Date -Format s) as $([Environment]::UserName)")
try {
    $um = Join-Path $here 'unmap.txt'
    if (Test-Path -LiteralPath $um) {
        foreach ($l in Get-Content -LiteralPath $um) {
            $f = @($l.Trim() -split '\s+')
            if ($f.Count -ne 2) { continue }
            foreach ($h in 'SYSTEM', 'DRIVERS') {
                $k = "HKLM:\$h\DriverDatabase\DeviceIds\$($f[0])"
                if ((Test-Path -LiteralPath $k) -and (Get-ItemProperty -LiteralPath $k -Name $f[1] -ErrorAction SilentlyContinue)) {
                    Remove-ItemProperty -LiteralPath $k -Name $f[1]
                    $out += "$($f[0])  $($f[1]) removed from the DriverDatabase in HKLM\$h"
                } else {
                    $out += "$($f[0])  no $($f[1]) in the DriverDatabase in HKLM\$h"
                }
            }
        }
    }
    $vl = Join-Path $here 'values.txt'
    if (Test-Path -LiteralPath $vl) {
        foreach ($l in Get-Content -LiteralPath $vl) {
            $f = @($l -split "`t")
            if ($f.Count -ne 4) { continue }
            if ($f[0] -notmatch '^[\w-]+$' -or $f[1] -notmatch '^Parameters(\\|$)') { throw "values.txt: $l" }
            $k = "HKLM:\SYSTEM\CurrentControlSet\Services\$($f[0])"
            if (-not (Test-Path -LiteralPath $k)) { throw "no service $($f[0])" }
            $k = "$k\$($f[1])"
            if (-not (Test-Path -LiteralPath $k)) { New-Item -Path $k -Force | Out-Null }
            # Set-ItemProperty takes a DWORD as a signed number
            Set-ItemProperty -LiteralPath $k -Name $f[2] -Type DWord -Value ([BitConverter]::ToInt32([BitConverter]::GetBytes([uint32]$f[3]), 0))
            $out += "$($f[0])  $($f[1])\$($f[2]) = $($f[3])"
        }
    }
    $il = Join-Path $here 'images.txt'
    if (Test-Path -LiteralPath $il) {
        $base = [Microsoft.Win32.RegistryKey]::OpenBaseKey([Microsoft.Win32.RegistryHive]::LocalMachine, [Microsoft.Win32.RegistryView]::Registry64)
        foreach ($l in Get-Content -LiteralPath $il) {
            $f = @($l -split "`t", 2)
            if ($f.Count -ne 2 -or -not $f[0].Trim() -or -not $f[1].Trim()) { continue }
            $svc = $f[0].Trim()
            $k = $base.OpenSubKey("SYSTEM\CurrentControlSet\Services\$svc", $true)
            if (-not $k) { $out += "$svc  no such service"; continue }
            try {
                $old = $k.GetValue('ImagePath', $null, [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
                $k.SetValue('ImagePath', $f[1].Trim(), [Microsoft.Win32.RegistryValueKind]::ExpandString)
                $out += "$svc  ImagePath $old -> $($k.GetValue('ImagePath', $null, [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames))"
            } finally { $k.Close() }
        }
        $base.Close()
    }
    $ids = @()
    $rl = Join-Path $here 'reinstall.txt'
    if (Test-Path -LiteralPath $rl) { $ids = @(Get-Content -LiteralPath $rl | ForEach-Object { $_.Trim() } | Where-Object { $_ }) }
    foreach ($id in $ids) {
        $k = "HKLM:\SYSTEM\CurrentControlSet\Enum\$id"
        if (-not (Test-Path -LiteralPath $k)) { $out += "$id  not present"; continue }
        $p = Get-ItemProperty -LiteralPath $k
        $old = 0
        if ($p.PSObject.Properties['ConfigFlags']) { $old = [int]$p.ConfigFlags }
        Set-ItemProperty -LiteralPath $k -Name ConfigFlags -Value ($old -bor 0x20) -Type DWord
        $new = (Get-ItemProperty -LiteralPath $k -Name ConfigFlags).ConfigFlags
        $out += ("{0}  ConfigFlags 0x{1:x8} -> 0x{2:x8}" -f $id, $old, $new)
    }
    $out += 'done'
} catch {
    $out += "FAILED: $_"
}
# Whole at once: install-online.ps1 waits for this name and reads it.
$out | Out-File -FilePath "$log.new" -Encoding ascii
Move-Item -LiteralPath "$log.new" -Destination $log -Force
