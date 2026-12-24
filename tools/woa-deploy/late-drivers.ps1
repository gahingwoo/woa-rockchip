# late-drivers.ps1 - install the drivers that are not needed to boot, after
# the first sign-in, one package after the other, the GPU last.
#
# soc-drivers.cmd adds only the boot set (boot-set.tsv) to the offline
# Windows and copies every other package to C:\woa-late\drivers\<package>,
# with their order in C:\woa-late\order.txt. This script installs them. It
# runs as SYSTEM at every sign-in (task woa-late-drivers, made by
# SetupComplete.cmd; Maskrom Studio's woa-firstboot may call it instead) and
# does nothing while the first setup pages are still up.
#
# Before a package starts, <package>.started is written to state\ and flushed
# to the disk. If the machine goes down during that package, the mark is
# still there at the next start: the package is then removed from the driver
# store, marked <package>.skipped, named in late-drivers.log and in
# "Drivers not installed.txt" on the desktop, and the rest goes on.
#
#   late-drivers.ps1 [-Root C:\woa-late] [-Force] [-SettleSeconds 15]
#
# -Force: run even when setup looks unfinished (tests, or by hand).
# WOA_LATE_FAKE: a .ps1 run in place of pnputil with the package folder as
# its argument; its exit code is the result. CI uses it (tests\late-drivers.ps1).
# Exit 0: nothing left to do or all installed. 1: a package failed or was
# skipped. 2: setup not finished, nothing done. 3: restart needed.
#
# Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
# SPDX-License-Identifier: GPL-2.0-only
param(
    [string]$Root = (Join-Path $env:SystemDrive 'woa-late'),
    [switch]$Force,
    [int]$SettleSeconds = 15
)
$ErrorActionPreference = 'Stop'
$drivers = Join-Path $Root 'drivers'
$state = Join-Path $Root 'state'
$log = Join-Path $Root 'late-drivers.log'
# These go last, in this order: a display driver that takes the machine down
# must not keep storage extras, audio or the network from being installed.
$last = @('malivop', 'maliwddm')

function Log([string]$s) {
    $line = '{0} {1}' -f (Get-Date -Format 'yyyy-MM-dd HH:mm:ss'), $s
    Add-Content -Path $log -Value $line -Encoding UTF8
    Write-Host $s
}

# A mark that is on the disk before the next line runs.
function Set-Mark([string]$name, [string]$kind, [string]$text) {
    $p = Join-Path $state "$name.$kind"
    $fs = [IO.File]::Open($p, [IO.FileMode]::Create, [IO.FileAccess]::Write)
    try {
        $b = [Text.Encoding]::UTF8.GetBytes($text)
        $fs.Write($b, 0, $b.Length)
        $fs.Flush($true)
    } finally { $fs.Dispose() }
}
function Test-Mark([string]$name, [string]$kind) { Test-Path (Join-Path $state "$name.$kind") }

function Test-SetupRunning {
    try {
        $k = Get-ItemProperty 'HKLM:\SYSTEM\Setup' -ErrorAction Stop
        if ($k.OOBEInProgress -or $k.SystemSetupInProgress) { return $true }
    } catch { return $false }
    # The setup pages run as defaultuser0.
    try {
        $u = (Get-CimInstance Win32_ComputerSystem -ErrorAction Stop).UserName
        if ($u -match 'defaultuser\d*$') { return $true }
    } catch { }
    return $false
}

# The packages are test-signed. pnputil refuses a publisher it does not know
# when nobody can answer its question, so the signer of each catalog goes
# into Root and TrustedPublisher first.
function Add-Signer([string]$dir) {
    foreach ($cat in Get-ChildItem $dir -Recurse -Filter *.cat -ErrorAction SilentlyContinue) {
        try {
            $c = (Get-AuthenticodeSignature $cat.FullName).SignerCertificate
            if (-not $c) { continue }
            foreach ($s in 'Root', 'TrustedPublisher') {
                $st = New-Object Security.Cryptography.X509Certificates.X509Store($s, 'LocalMachine')
                $st.Open('ReadWrite'); $st.Add($c); $st.Close()
            }
        } catch { Log "  certificate of $($cat.Name): $($_.Exception.Message)" }
    }
}

function Install-Package([string]$dir) {
    if ($env:WOA_LATE_FAKE) {
        & $env:WOA_LATE_FAKE $dir | Out-Null
        return $LASTEXITCODE
    }
    Add-Signer $dir
    $out = & pnputil.exe /add-driver (Join-Path $dir '*.inf') /subdirs /install 2>&1
    $rc = $LASTEXITCODE
    $out | ForEach-Object { Add-Content -Path $log -Value "    $_" -Encoding UTF8 }
    return $rc
}

# Take a package that brought the machine down out of the driver store, so
# that its device falls back to what it had before.
function Remove-Package([string]$dir) {
    if ($env:WOA_LATE_FAKE) { return }
    try {
        $infs = @(Get-ChildItem $dir -Recurse -Filter *.inf | ForEach-Object { $_.Name.ToLower() })
        foreach ($d in Get-WindowsDriver -Online -ErrorAction Stop) {
            if ($infs -contains ([IO.Path]::GetFileName($d.OriginalFileName)).ToLower()) {
                & pnputil.exe /delete-driver $d.Driver /uninstall /force 2>&1 |
                    ForEach-Object { Add-Content -Path $log -Value "    $_" -Encoding UTF8 }
            }
        }
    } catch { Log "  could not remove it: $($_.Exception.Message)" }
}

function Show-Skipped([string[]]$names) {
    $text = @(
        'These drivers were not installed, because the board went down or the installation failed:'
        '这些驱动没有装上（安装时板子死机，或者安装失败）：'
        ''
    ) + ($names | ForEach-Object { "  $_" }) + @(
        ''
        "Log: $log"
        'To try again: delete the folder state in C:\woa-late and sign in again.'
        '想再试一次：删除 C:\woa-late 里的 state 文件夹，然后重新登录。'
    )
    try {
        $desk = Join-Path $env:PUBLIC 'Desktop'
        if (Test-Path $desk) { Set-Content -Path (Join-Path $desk 'Drivers not installed.txt') -Value $text -Encoding UTF8 }
    } catch { }
    try {
        $m = Join-Path $env:SystemRoot 'System32\msg.exe'
        if (Test-Path $m) { & $m '*' '/time:600' ("Drivers not installed / 没有装上的驱动: " + ($names -join ', ') + ". See 'Drivers not installed.txt' on the desktop.") 2>$null | Out-Null }
    } catch { }
}

if (-not (Test-Path $drivers)) { exit 0 }
if (-not $Force -and (Test-SetupRunning)) { exit 2 }
New-Item -ItemType Directory -Force -Path $state | Out-Null

# The order: order.txt as far as it goes, then folders it does not name,
# then the display packages.
$have = @(Get-ChildItem $drivers -Directory | ForEach-Object { $_.Name })
$order = @()
$of = Join-Path $Root 'order.txt'
if (Test-Path $of) { $order = @(Get-Content $of | ForEach-Object { $_.Trim() } | Where-Object { $_ -and ($have -contains $_) }) }
$order += @($have | Sort-Object | Where-Object { $order -notcontains $_ })
$order = @($order | Select-Object -Unique)
$order = @($order | Where-Object { $last -notcontains $_ }) + @($last | Where-Object { $order -contains $_ })

$todo = @($order | Where-Object { -not (Test-Mark $_ 'done') -and -not (Test-Mark $_ 'skipped') -and -not (Test-Mark $_ 'failed') })
$crashed = @($todo | Where-Object { Test-Mark $_ 'started' })
if (-not $todo.Count) { exit 0 }

Log "late-drivers: $($todo.Count) package(s) to do"
$restart = $false
foreach ($n in $todo) {
    $dir = Join-Path $drivers $n
    if ($crashed -contains $n) {
        Log "SKIPPED $n : the board went down while this package was being installed. Removing it."
        Remove-Package $dir
        Set-Mark $n 'skipped' 'the board went down during the installation'
        Remove-Item (Join-Path $state "$n.started") -Force -ErrorAction SilentlyContinue
        continue
    }
    Set-Mark $n 'started' (Get-Date -Format o)
    Log "installing $n"
    $rc = 1
    try { $rc = Install-Package $dir } catch { Log "  $($_.Exception.Message)" }
    # 3010 and 1641: installed, restart needed. 259: nothing in it matched a
    # device of this board, which is not an error.
    if ($rc -eq 0 -or $rc -eq 259 -or $rc -eq 3010 -or $rc -eq 1641) {
        if ($rc -eq 3010 -or $rc -eq 1641) { $restart = $true }
        # The device starts with the new driver now. Keep the mark for a
        # moment: a driver that dies does so in its first seconds.
        if ($SettleSeconds -gt 0) { Start-Sleep -Seconds $SettleSeconds }
        Set-Mark $n 'done' "pnputil $rc"
        Log "  done ($rc)"
    } else {
        Set-Mark $n 'failed' "pnputil $rc"
        Log "FAILED $n : pnputil ended with $rc"
    }
    Remove-Item (Join-Path $state "$n.started") -Force -ErrorAction SilentlyContinue
}

$bad = @($order | Where-Object { (Test-Mark $_ 'skipped') -or (Test-Mark $_ 'failed') })
if ($bad.Count) {
    Log ("not installed: " + ($bad -join ', '))
    Show-Skipped $bad
    exit 1
}
Log 'all packages installed'
if ($restart) { Log 'restart needed'; exit 3 }
exit 0
