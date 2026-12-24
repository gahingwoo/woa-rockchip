# registry.ps1 -Kit <folder> - for a Windows CI runner: let DISM add the
# storage drivers of kit.json to the WinPE of each Windows release, and keep
# what it wrote into the SYSTEM hive as <folder>\registry\<release>\<driver>.json
# (driver-registry.py). Maskrom Studio writes the same into the user's own
# boot.wim, on systems without DISM.
#
# SPDX-License-Identifier: GPL-2.0-only
param([Parameter(Mandatory)][string]$Kit)
$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot
$kitJson = Get-Content "$here\kit.json" -Raw | ConvertFrom-Json
$from = @{ win10 = '19045'; win11 = '22631'; '24h2' = '26100' }

# DISM services only images that are not newer than itself: the ADK's, not the system's.
$dism = Get-ChildItem 'C:\Program Files (x86)\Windows Kits' -Recurse -Filter dism.exe -ErrorAction SilentlyContinue |
        Where-Object { $_.FullName -match '\\amd64\\' } |
        Sort-Object { [version]$_.VersionInfo.ProductVersion.Split('-')[0] } | Select-Object -Last 1
if (-not $dism) { throw 'no ADK dism.exe' }
Write-Host "$($dism.FullName) $($dism.VersionInfo.ProductVersion)"

function Dism([string[]]$a) {
  & $dism.FullName /English @a | Where-Object { $_ -and $_ -notmatch '%' } | Write-Host
  if ($LASTEXITCODE) { throw "dism $($a[0]): $LASTEXITCODE" }
}
# A hive that DISM had open may still have changes in its log: loading it once puts them in.
function Save-Hive([string]$hive, [string]$to) {
  reg load HKLM\KITHIVE $hive | Out-Null
  if ($LASTEXITCODE) { throw "reg load $hive" }
  [gc]::Collect()
  reg unload HKLM\KITHIVE | Out-Null
  if ($LASTEXITCODE) { throw "reg unload $hive" }
  Copy-Item $hive $to -Force
}

$w = Join-Path $env:RUNNER_TEMP 'kit-registry'
foreach ($r in $kitJson.registry) {
  Write-Host "== $($r.dir) ($($from[$r.dir]))"
  if (Test-Path $w) { Remove-Item $w -Recurse -Force }
  New-Item -ItemType Directory -Force -Path "$w\m" | Out-Null
  python "$here\fetch-pe.py" $from[$r.dir] "$w\pe.esd"
  if ($LASTEXITCODE) { throw 'fetch-pe.py' }
  Dism '/Export-Image', "/SourceImageFile:$w\pe.esd", '/SourceIndex:2', "/DestinationImageFile:$w\pe.wim", '/Compress:fast'
  Remove-Item "$w\pe.esd"
  Dism '/Mount-Image', "/ImageFile:$w\pe.wim", '/Index:1', "/MountDir:$w\m"
  try {
    $system = "$w\m\Windows\System32\config\SYSTEM"
    Dism "/Image:$w\m", '/Get-Drivers'
    Save-Hive $system "$w\before"
    foreach ($d in $kitJson.offline) {
      if ($d.builds[0] -gt $r.builds[1] -or $d.builds[1] -lt $r.builds[0]) { continue }
      Dism "/Image:$w\m", '/Add-Driver', "/Driver:$Kit\$($d.from -replace '/', '\')\$($d.dir).inf", '/ForceUnsigned'
    }
    Save-Hive $system "$w\after"
  } finally { & $dism.FullName /English /Unmount-Image "/MountDir:$w\m" /Discard | Select-Object -Last 1 }
  python "$here\driver-registry.py" "$w\before" "$w\after" "$Kit\registry\$($r.dir)"
  if ($LASTEXITCODE) { throw "driver-registry.py: $($r.dir)" }
}
Remove-Item $w -Recurse -Force
