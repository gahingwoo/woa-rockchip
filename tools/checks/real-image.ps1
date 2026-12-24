# real-image.ps1 - did install.cmd put every driver of a board into a real
# Windows image, so that Windows would take it?
#
#   real-image.ps1 -Image C:\img -Package C:\p\rk3576-drivers -Board tspi4m
#
# Run it after install.cmd C:\img\ <board>. For every line of board-ids.tsv
# for the board and the image's build it looks into the driver database, which
# Windows keeps twice: in the DRIVERS hive, and in SYSTEM for what is needed at
# boot. Fails when no driver of ours is listed for an ID, when a package is
# missing in the image's driver store, or when rk3xnvme is in but stornvme is
# still listed in one of the two.
#
# SPDX-License-Identifier: GPL-2.0-only
param([Parameter(Mandatory)] [string]$Image, [Parameter(Mandatory)] [string]$Package,
      [Parameter(Mandatory)] [string]$Board, [string]$Ids = "$PSScriptRoot\..\rk3576-drivers\board-ids.tsv")
$ErrorActionPreference = 'Stop'
$config = Join-Path $Image 'Windows\System32\config'
$script:bad = 0
function Bad($t) { $script:bad++; Write-Host "::error::$Board, build ${build}: $t" }
function LoadHive($hive) {
    & reg.exe load HKLM\RKIMG (Join-Path $config $hive) | Out-Null
    if ($LASTEXITCODE) { throw "reg load $hive" }
}
function UnloadHive {
    [gc]::Collect(); [gc]::WaitForPendingFinalizers()
    & reg.exe unload HKLM\RKIMG | Out-Null
    if ($LASTEXITCODE) { throw 'reg unload' }
}

LoadHive SOFTWARE
$build = [int](Get-ItemProperty 'HKLM:\RKIMG\Microsoft\Windows NT\CurrentVersion').CurrentBuildNumber
UnloadHive

# What install.cmd had to add for this build, and what the image has.
$dirs = @(Get-Content (Join-Path $Package "boards\$Board-builds.txt") | ForEach-Object {
    $f = $_ -split "`t"
    if ($f.Count -eq 3 -and $build -ge [int]$f[1] -and $build -le [int]$f[2]) { $f[0] }
})
if (-not $dirs) { throw "no driver for $Board on build $build" }
$infs = @($dirs | ForEach-Object { Get-ChildItem (Join-Path $Package "drivers\$_") -Recurse -Filter *.inf } | ForEach-Object Name | Sort-Object -Unique)
$store = @(Get-ChildItem (Join-Path $Image 'Windows\System32\DriverStore\FileRepository') -Directory | ForEach-Object Name)
foreach ($i in $infs) {
    $d = @($store -like "$($i.ToLower())_*")
    if (-not $d) { Bad "$i is not in the image's driver store" }
}

# ID -> INF names, from both databases.
$rows = @(Get-Content $Ids | Where-Object { $_ -match '\S' -and $_ -notmatch '^#' } | ForEach-Object {
    $f = $_ -split '\s+'
    $lo, $hi = if ($f[2] -eq 'RK3576') { 19041, 22631 } else { $r = $f[2] -split '-'; [int]$r[0], $(if ($r[1]) { [int]$r[1] } else { 99999 }) }
    if (($f[0] -split ',') -contains $Board -and $build -ge $lo -and $build -le $hi) { [pscustomobject]@{ Id = $f[1]; Dirs = $f[3] } }
})
if (-not $rows) { throw "board-ids.tsv has no line for $Board on build $build" }
$found = @{}
foreach ($h in 'DRIVERS', 'SYSTEM') {
    LoadHive $h
    foreach ($id in @($rows.Id) + 'PCI\CC_010802') {
        $k = Get-Item -LiteralPath "HKLM:\RKIMG\DriverDatabase\DeviceIds\$id" -ErrorAction SilentlyContinue
        $names = @(if ($k) { $k.GetValueNames() | Where-Object { $_ -like '*.inf' }; $k.Close() })
        foreach ($n in $names) { $found[$id] = @($found[$id]) + "${h}:$n" }
    }
    $k = $null
    UnloadHive
}
foreach ($r in $rows) {
    $f = @($found[$r.Id] | Where-Object { $_ })
    Write-Host ("{0,-30} {1,-22} {2}" -f $r.Id, $r.Dirs, ($f -join ' '))
    if (-not ($f -like '*:oem*.inf')) { Bad "$($r.Id): no driver of ours in the driver database, $($r.Dirs) should be" }
}
if (@($dirs -like 'rk3xnvme*') -and @($found['PCI\CC_010802'] -like '*:stornvme.inf')) {
    Bad "stornvme.inf is still listed for NVMe: $($found['PCI\CC_010802'] -join ' ')"
}
Write-Host "$Board, build ${build}: $($infs.Count) INFs, $($rows.Count) IDs, $script:bad problems"
exit [int]($script:bad -gt 0)
