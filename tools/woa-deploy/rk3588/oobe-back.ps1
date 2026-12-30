# oobe-back.ps1 - takes back what oobe-updates.cmd set for the first setup of
# Windows, once somebody is at the desktop. The task rockchip-oobe-back runs it
# as SYSTEM at each sign-in, also at the one of the setup's own account, and is
# gone afterwards.
#
# Only the noted values go, and only while they are what was written.
# -Now and -Software are for the test: no waiting, another key.
#
# Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
# SPDX-License-Identifier: GPL-2.0-only
param([switch]$Now, [string]$Software = 'HKLM:\SOFTWARE')
$ErrorActionPreference = 'Stop'

function Test-Desktop {
    $s = Get-ItemProperty 'HKLM:\SYSTEM\Setup'
    if ($s.SystemSetupInProgress -eq 1 -or $s.OOBEInProgress -eq 1) { return $false }
    # The setup pages run as defaultuser0; nobody is at the desktop then.
    $u = "$((Get-CimInstance Win32_ComputerSystem).UserName)"
    return ($u -and $u -notlike '*\defaultuser*' -and [bool](Get-Process explorer -ErrorAction SilentlyContinue))
}
if (-not $Now) {
    # Not yet: the next sign-in runs this again.
    for ($i = 0; -not (Test-Desktop); $i++) { if ($i -ge 72) { exit 0 }; Start-Sleep -Seconds 10 }
}

$note = "$Software\Rockchip\Installer\OobeUpdates"
if (Test-Path $note) {
    $k = Get-Item $note
    foreach ($id in $k.GetValueNames()) {
        $key, $name = $id -split '\|', 2
        $path = "$Software\$key"
        if (-not $name -or -not (Test-Path $path)) { continue }
        $v = (Get-Item $path).GetValue($name, $null)
        # Another value by now is somebody else's.
        if ($null -ne $v -and "$v" -eq "$($k.GetValue($id))") { Remove-ItemProperty -Path $path -Name $name }
        if ($key -match '\\TestHooks$|^Policies\\') {
            $p = Get-Item $path
            if (-not $p.ValueCount -and -not $p.SubKeyCount) { Remove-Item $path }
        }
    }
    Remove-Item $note -Recurse
}
if (-not $Now) {
    & "$env:SystemRoot\System32\schtasks.exe" /delete /tn rockchip-oobe-back /f | Out-Null
    Remove-Item -LiteralPath $MyInvocation.MyCommand.Path -Force
}
exit 0
