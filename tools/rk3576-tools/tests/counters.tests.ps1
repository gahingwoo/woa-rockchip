# counters.tests.ps1 - rk3576-counters.cmd starts PowerShell only when there
# is something to register. For the CI runner (administrator, no RK3576
# driver): it makes stand-in registry values and takes them out again.
#
# Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
# SPDX-License-Identifier: GPL-2.0-only
$ErrorActionPreference = 'Stop'
$cmd = (Resolve-Path (Join-Path $PSScriptRoot '..\setup\rk3576-counters.cmd')).Path
$state = 'HKLM:\SOFTWARE\RK3576\Counters'
$svc = 'HKLM:\SYSTEM\CurrentControlSet\Services\maliwddm'
$old = 'HKLM:\SOFTWARE\WOW6432Node\RK3576'
$dir = Join-Path $env:SystemRoot 'System32\DriverStore\FileRepository\maliwddm.inf_test (1)'
$script:bad = 0
function Check([string]$what, [int]$want) {
    & $env:ComSpec /d /c "`"`"$cmd`" /check`"" | Out-Null
    $ok = $LASTEXITCODE -eq $want
    if (-not $ok) { $script:bad++ }
    Write-Host "$(if ($ok) { 'ok  ' } else { 'FAIL' }) $what (exit $LASTEXITCODE, want $want)"
}
if ((Test-Path $svc) -or (Test-Path 'HKLM:\SOFTWARE\RK3576')) { throw 'the RK3576 tools or maliwddm are installed here' }
$guid = @(Get-ChildItem 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Perflib\_V2Providers')[0].PSChildName
try {
    Check 'no driver, nothing registered' 0
    New-Item $svc -Force | Out-Null
    New-ItemProperty $svc -Name ImagePath -PropertyType ExpandString -Value '\SystemRoot\System32\DriverStore\FileRepository\maliwddm.inf_test (1)\maliwddm.sys' | Out-Null
    Check 'a driver without a manifest' 0
    New-Item -ItemType Directory -Force $dir | Out-Null
    Set-Content (Join-Path $dir 'maliwddm.man') '<x/>'
    Check 'a manifest never registered' 1
    New-Item $state -Force | Out-Null
    New-ItemProperty $state -Name maliwddm -Value (Join-Path $dir 'maliwddm.man') | Out-Null
    New-ItemProperty $state -Name maliwddmGuid -Value $guid | Out-Null
    Check 'registered, and the provider is there' 0
    Set-ItemProperty $state -Name maliwddmGuid -Value '{00000000-1111-2222-3333-444444444444}'
    Check 'the registration is gone' 1
    Set-ItemProperty $state -Name maliwddmGuid -Value $guid
    Set-ItemProperty $state -Name maliwddm -Value 'C:\old\maliwddm.man'
    Check 'the driver moved' 1
    Remove-Item $svc -Recurse -Force
    Check 'the driver of a registration is gone' 1
    Remove-Item $state -Recurse -Force
    Check 'clean again' 0
    New-Item "$old\Counters" -Force | Out-Null
    Check 'a state in WOW6432Node' 1
} finally {
    foreach ($k in $svc, 'HKLM:\SOFTWARE\RK3576', $old) { Remove-Item $k -Recurse -Force -ErrorAction SilentlyContinue }
    Remove-Item -LiteralPath $dir -Recurse -Force -ErrorAction SilentlyContinue
}
if ($script:bad) { Write-Host "$($script:bad) failed"; exit 1 }
exit 0
