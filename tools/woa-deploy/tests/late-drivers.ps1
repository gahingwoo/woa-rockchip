# tools/woa-deploy/late-drivers.ps1 with a stand-in for pnputil
# (WOA_LATE_FAKE): the order (GPU last), the mark before each package, a
# package that took the machine down is skipped at the next start and named,
# a failed one does not stop the rest, a second run does nothing, and
# boot-set.tsv is well formed. Windows PowerShell 5.1 or 7, any system.
$ErrorActionPreference = 'Stop'
$script = Join-Path (Join-Path $PSScriptRoot '..') 'late-drivers.ps1'
$tsv = Join-Path (Join-Path $PSScriptRoot '..') 'boot-set.tsv'
$fail = 0
function Check([bool]$ok, [string]$what) {
    if ($ok) { Write-Host "ok   $what" } else { Write-Host "FAIL $what"; $script:fail++ }
}
function New-Root([string[]]$pk, [string[]]$order) {
    $r = Join-Path ([IO.Path]::GetTempPath()) ("late-" + [guid]::NewGuid())
    foreach ($p in $pk) { New-Item -ItemType Directory -Force -Path (Join-Path (Join-Path $r 'drivers') $p) | Out-Null }
    Set-Content -Path (Join-Path $r 'order.txt') -Value $order
    $r
}
function Run([string]$root) {
    & $script -Root $root -Force -SettleSeconds 0 | Out-Null
    $LASTEXITCODE
}
$tmp = Join-Path ([IO.Path]::GetTempPath()) ("latefake-" + [guid]::NewGuid())
New-Item -ItemType Directory -Force -Path $tmp | Out-Null
$fake = Join-Path $tmp 'fake.ps1'
# The stand-in: writes down what it was asked and what marks it saw; fails
# for a folder named "bad".
Set-Content -Path $fake -Value @'
param($dir)
$n = Split-Path $dir -Leaf
$root = Split-Path (Split-Path $dir -Parent) -Parent
$mark = Test-Path (Join-Path (Join-Path $root 'state') "$n.started")
Add-Content -Path (Join-Path $root 'calls.txt') -Value "$n $mark"
if ($n -eq 'bad') { exit 5 }
if ($n -eq 'reboot') { exit 3010 }
exit 0
'@
$env:WOA_LATE_FAKE = $fake
try {
    # 1. order, marks, GPU last
    $r = New-Root @('maliwddm', 'malivop', 'es8323', 'rk3xspi', 'extra') @('rk3xspi', 'maliwddm', 'es8323', 'malivop')
    $rc = Run $r
    $calls = @(Get-Content (Join-Path $r 'calls.txt'))
    Check ($rc -eq 0) "all install: exit 0 (got $rc)"
    Check (($calls -join ';') -eq 'rk3xspi True;es8323 True;extra True;malivop True;maliwddm True') "order.txt first, unnamed next, GPU last, mark there before each: $($calls -join ';')"
    Check (@(Get-ChildItem (Join-Path $r 'state') -Filter *.done).Count -eq 5 -and -not (Get-ChildItem (Join-Path $r 'state') -Filter *.started)) 'five done marks, no started mark left'
    $rc = Run $r
    Check ($rc -eq 0 -and @(Get-Content (Join-Path $r 'calls.txt')).Count -eq 5) 'second run installs nothing'
    Remove-Item -Recurse -Force $r

    # 2. the machine went down during es8323: skipped, named, the rest goes on
    $r = New-Root @('a', 'es8323', 'maliwddm') @('a', 'es8323', 'maliwddm')
    New-Item -ItemType Directory -Force -Path (Join-Path $r 'state') | Out-Null
    Set-Content -Path (Join-Path (Join-Path $r 'state') 'a.done') -Value 'x'
    Set-Content -Path (Join-Path (Join-Path $r 'state') 'es8323.started') -Value 'x'
    $rc = Run $r
    $calls = @(Get-Content (Join-Path $r 'calls.txt'))
    $log = Get-Content (Join-Path $r 'late-drivers.log') -Raw
    Check ($rc -eq 1) "a skipped package: exit 1 (got $rc)"
    Check (($calls -join ';') -eq 'maliwddm True') "the crashed package is not tried again, the next one is: $($calls -join ';')"
    Check ((Test-Path (Join-Path (Join-Path $r 'state') 'es8323.skipped')) -and ($log -match 'SKIPPED es8323')) 'skipped mark and its name in the log'
    $rc = Run $r
    Check ($rc -eq 0 -and @(Get-Content (Join-Path $r 'calls.txt')).Count -eq 1) 'next start: nothing left, the skipped one stays skipped'
    Remove-Item -Recurse -Force $r

    # 3. a failed package does not stop the others; restart is reported
    $r = New-Root @('bad', 'good') @('bad', 'good')
    $rc = Run $r
    Check ($rc -eq 1 -and (Test-Path (Join-Path (Join-Path $r 'state') 'bad.failed')) -and (Test-Path (Join-Path (Join-Path $r 'state') 'good.done'))) "failed one marked, the other done (exit $rc)"
    Remove-Item -Recurse -Force $r
    $r = New-Root @('reboot') @('reboot')
    $rc = Run $r
    Check ($rc -eq 3) "restart needed: exit 3 (got $rc)"
    Remove-Item -Recurse -Force $r

    # 4. nothing copied: nothing to do
    $r = Join-Path $tmp 'empty'
    New-Item -ItemType Directory -Force -Path $r | Out-Null
    Check ((Run $r) -eq 0) 'no drivers folder: exit 0'

    # 5. boot-set.tsv
    $rows = @(Get-Content $tsv | Where-Object { $_ -and -not $_.StartsWith('#') } | ForEach-Object { , ($_ -split "`t") })
    $bad = @($rows | Where-Object {
        $_.Count -ne 6 -or $_[0] -notmatch '^(all|RK3566|RK3576|RK3588)$' -or
        $_[1] -notmatch '^(all|tspi1m|tspi3m|tspi4m|cm5io|rock4d)$' -or $_[2] -match '\s' -or
        $_[3] -notmatch '\.inf$' -or $_[4] -notmatch '^(winpe|offline|winpe,offline|after-sign-in)$' -or -not $_[5].Trim() })
    Check ($rows.Count -gt 5 -and -not $bad.Count) "boot-set.tsv: $($rows.Count) rows, six tab-separated columns each"
    $gpu = @($rows | Where-Object { $_[2] -match '^mali' -and $_[4] -ne 'after-sign-in' })
    Check (-not $gpu.Count) 'boot-set.tsv: the GPU is after-sign-in'
    # The builds of a package are in drivers.tsv: every package named here
    # must be a row there, or its build range is unknown.
    $dt = Join-Path (Join-Path (Join-Path $PSScriptRoot '..') '..') 'rk3576-drivers\drivers.tsv'
    $dt = $dt -replace '\\', [IO.Path]::DirectorySeparatorChar
    $dirs = @(Get-Content $dt | Where-Object { $_ -and -not $_.StartsWith('#') } | ForEach-Object { ($_ -split '\s+')[0] })
    $unknown = @($rows | ForEach-Object { $_[2] } | Select-Object -Unique | Where-Object { $dirs -notcontains $_ })
    Check (-not $unknown.Count) "boot-set.tsv: every package is a row of drivers.tsv ($($unknown -join ', '))"
    $emmc = @($rows | Where-Object { $_[2] -eq 'dwcsdhc' -and $_[0] -eq 'all' -and $_[4] -eq 'winpe,offline' })
    Check ($emmc.Count -eq 1) 'boot-set.tsv: the eMMC host is in WinPE and offline on every SoC'
} finally {
    $env:WOA_LATE_FAKE = $null
    Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue
}
if ($fail) { Write-Host "$fail check(s) failed"; exit 1 }
Write-Host 'late-drivers.ps1: all checks pass'
exit 0
