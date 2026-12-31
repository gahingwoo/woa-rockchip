# uninstall-online.ps1 - install.cmd /uninstall rk3588: remove what
# install.cmd /online rk3588 added to this Windows, and nothing else.
# /uninstall rk3576: only the GPU table of /gputable; the drivers stay.
#
#   uninstall-online.ps1 [-Board rk3588|rk3576] [-Window] [-Plan]
#
# 0. The GPU table (gputable.ps1): System32\acpitabl.dat goes when it still is
#    the file that was written, by its SHA-256; another file is left alone.
# Works from the record of that install (rk3588.ps1 says what is in it):
# 1. removes the after-restart check, if it is this board's;
# 2. removes the driver packages (pnputil /delete-driver /uninstall), the
#    GPU last because the screen may go dark; an oemNN.inf that is another
#    INF by now is left alone;
# 3. only when every package is gone: the services left behind,
#    EnablePreemption, mali_csffw.bin (or the one that was there before),
#    an OpenCL.dll that was there before, the certificates, the log folders
#    and the record.
# A package that does not go keeps the record: restart and run it again.
# Test signing is left as it is. -Plan prints what it would do.
#
# Exit: 0 done, 1 something is left, 2 no record. -Window adds the last line of
# rk3588.ps1's Get-ResultLine: state done, failed or refused (code no_record).
#
# Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
# SPDX-License-Identifier: GPL-2.0-only

param([string]$Board = 'rk3588', [switch]$Window, [switch]$Plan)
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
. (Join-Path $here 'rk3588.ps1')
. (Join-Path $here 'gputable.ps1')
$Sys = Join-Path $env:SystemRoot 'System32'
if (-not [Environment]::Is64BitProcess) {
    $n = Join-Path $env:SystemRoot 'Sysnative'
    if (Test-Path -LiteralPath $n) { $Sys = $n }
}
$left = 0
# Every way out goes through here.
function Leave([int]$code) {
    if ($Window) { Write-Host (Get-ResultLine $Board $(switch ($code) { 0 { 'done' } 1 { 'failed' } default { 'refused' } }) $(switch ($code) { 0 { '' } 1 { 'step_failed' } default { 'no_record' } }) @()) }
    exit $code
}
function Do-Step([string]$what, [scriptblock]$do) {
    if ($Plan) { Write-Host "Would $what"; return }
    try { & $do; Write-Host "Done: $what" } catch { Write-Host "FAILED: $what ($_)"; $script:left++ }
}

$me = New-Object Security.Principal.WindowsPrincipal ([Security.Principal.WindowsIdentity]::GetCurrent())
if (-not $me.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) { Write-Host 'Run this from an administrator command prompt.'; Leave 2 }

# 0. The GPU table.
$gt = Read-GtRecord
$gtDone = $gt -and $gt.board -eq $Board
if ($gtDone) {
    $at = Join-Path $Sys 'acpitabl.dat'
    switch (Get-GtFate $gt.hash (Get-GtHash $at)) {
        'ours' { Do-Step 'remove the GPU table, System32\acpitabl.dat' { Remove-Item -LiteralPath $at -Force } }
        'gone' { Write-Host 'The GPU table, System32\acpitabl.dat, is already gone.' }
        'foreign' { Write-Host 'System32\acpitabl.dat is another file now, left alone.' }
    }
    if (-not $left) { Do-Step 'remove its record' { Remove-Item -LiteralPath $GtDir -Recurse -Force } }
} elseif ($gt) { Write-Host "There is a GPU table for $($gt.board): install.cmd /uninstall $($gt.board) removes it." }
if ($Board -ne 'rk3588') {
    if (-not $gtDone) { Write-Host "There is no GPU table of install.cmd /online $Board /gputable on this Windows, so nothing was removed."; Leave 2 }
    if ($left) { Write-Host "$left step(s) failed. Run install.cmd /uninstall $Board again."; Leave 1 }
    if (-not $Plan) {
        $top = Split-Path -Parent $GtDir
        if (-not @(Get-ChildItem -LiteralPath $top -Force).Count) { Remove-Item -LiteralPath $top -Force }
        Write-Host 'Done. The drivers stay. Restart Windows now (shutdown /r /t 0): without a GPU in the firmware the picture comes back through Basic Display.'
    }
    Leave 0
}

if (-not (Test-R88State) -or -not (Test-Path -LiteralPath $R88File)) {
    if ($gtDone) { Leave $(if ($left) { 1 } else { 0 }) }
    Write-Host "There is no record of install.cmd /online rk3588 on this Windows ($R88File), so nothing was removed."
    Write-Host 'Drivers installed by hand: pnputil /enum-drivers lists them, pnputil /delete-driver oemNN.inf /uninstall removes one.'
    Leave 2
}
$rec = Read-R88Record
Write-Host "Removing the RK3588 drivers $($rec.package). The screen may go dark or flicker when the GPU driver stops; if it stays dark for two minutes, restart the board. Save your work first and restart as soon as this is done."
if (@($rec.packages | Where-Object { $_.dir -eq 'rkcp0d20-ehci' -or $_.dir -eq 'rkohci' }).Count) {
    Write-Host 'The USB 2.0 ports stop working with their drivers: keep the keyboard, the mouse and the network adapter on a USB 3 port.'
}

# 1. The after-restart check.
$chk = Join-Path $env:ProgramData 'RK3576\drivers'
$exp = Join-Path $chk 'expected.json'
if ((Test-Path -LiteralPath $exp) -and (Get-Content -LiteralPath $exp -Raw | ConvertFrom-Json).board -eq 'rk3588') {
    Do-Step 'remove the check after the restart' {
        foreach ($t in 'rk3576-drivers-verify', 'rk3576-drivers-restart-notice') { Unregister-ScheduledTask -TaskName $t -Confirm:$false -ErrorAction SilentlyContinue }
        Remove-Item -LiteralPath $chk -Recurse -Force
    }
}

# 2. The packages.
$stay = @()
$gone = @()
foreach ($p in @($rec.packages | Where-Object { $_.dir -ne 'maliwddm' }) + @($rec.packages | Where-Object { $_.dir -eq 'maliwddm' })) {
    $inf = Join-Path $env:SystemRoot "INF\$($p.name)"
    $h = Get-R88Hash $inf
    if (-not $h) { Write-Host "$($p.inf) ($($p.name)): already gone."; $gone += $p; continue }
    if ($h -ne $p.hash) { Write-Host "$($p.inf): $($p.name) is another driver now, left alone."; $gone += $p; continue }
    if ($Plan) { Write-Host "Would remove $($p.inf) ($($p.name))"; $gone += $p; continue }
    $o = & (Join-Path $Sys 'pnputil.exe') /delete-driver $p.name /uninstall
    $rc = $LASTEXITCODE
    if (Test-Path -LiteralPath $inf) {
        Write-Host "$($p.inf) ($($p.name)): not removed (pnputil exit $rc)."
        $o | ForEach-Object { Write-Host "    $_" }
        $stay += $p
    } else { Write-Host "Removed $($p.inf) ($($p.name))."; $gone += $p }
}
if ($stay.Count) {
    # What stays may need the firmware, the certificates and its settings.
    Write-Host "$($stay.Count) driver(s) not removed; the firmware file and the certificates stay with them. Restart Windows and run install.cmd /uninstall rk3588 again."
    Leave 1
}

# 3. The rest.
foreach ($p in $gone) {
    if (-not $p.service -or -not $p.image) { continue }
    $k = "HKLM:\SYSTEM\CurrentControlSet\Services\$($p.service)"
    if (-not (Test-Path -LiteralPath $k)) { continue }
    $img = (Get-Item -LiteralPath $k).GetValue('ImagePath', '', [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
    # Only while it still names the package that was removed.
    if ((Split-Path (Split-Path $img -Parent) -Leaf) -ine (Split-Path (Split-Path $p.image -Parent) -Leaf)) { continue }
    Do-Step "remove the service $($p.service)" {
        & (Join-Path $Sys 'sc.exe') delete $p.service | Out-Null
        if ($LASTEXITCODE -ne 0) { throw "sc delete: exit $LASTEXITCODE" }
    }
}
# maliwddm.inf sets it to 0. Another value by now is somebody else's.
if ($rec.preemption -and (Get-R88Preemption) -eq 0 -and $rec.preemption.before -ne 0) {
    $b = $rec.preemption.before
    if ($null -eq $b) { Do-Step 'remove EnablePreemption (it was not set before)' { Remove-ItemProperty -LiteralPath $R88Scheduler -Name EnablePreemption } }
    else { Do-Step "set EnablePreemption back to $b" { Set-ItemProperty -LiteralPath $R88Scheduler -Name EnablePreemption -Value $b -Type DWord } }
}
foreach ($f in $rec.files) {
    if (@('drivers\mali_csffw.bin', 'OpenCL.dll') -notcontains $f.name) { continue }
    $path = Join-Path $Sys $f.name
    $save = Join-Path $R88State (Split-Path $f.name -Leaf)
    $now = Get-R88Hash $path
    if ($f.before) {
        # Back only where ours replaced it or its removal took it along.
        if ($now -ne $f.before -and (-not $now -or $now -eq $f.installed) -and (Get-R88Hash $save) -eq $f.before) {
            Do-Step "put back the $($f.name) that was there before" { Copy-Item -LiteralPath $save -Destination $path -Force }
        }
    } elseif ($now -and $now -eq $f.installed) {
        Do-Step "delete System32\$($f.name)" { Remove-Item -LiteralPath $path -Force }
    }
}
foreach ($c in $rec.certs) {
    if (@('Root', 'TrustedPublisher') -notcontains $c.store -or $c.thumbprint -notmatch '^[0-9A-F]{40}$') { continue }
    $cp = "Cert:\LocalMachine\$($c.store)\$($c.thumbprint)"
    if (Test-Path -LiteralPath $cp) { Do-Step "remove the certificate $($c.name) from $($c.store)" { Remove-Item -LiteralPath $cp -Force } }
}
foreach ($f in $rec.folders) {
    if ($f -notmatch '^rk3576-drivers-[0-9a-f]{8}$') { continue }
    $d = Join-Path $env:SystemRoot "Temp\$f"
    if (Test-Path -LiteralPath $d) { Do-Step "remove the log folder $d" { Remove-Item -LiteralPath $d -Recurse -Force } }
}
if ($Plan) { Write-Host 'Plan only: nothing was changed.'; Leave 0 }
if ($left) { Write-Host "$left step(s) failed. Run install.cmd /uninstall rk3588 again."; Leave 1 }
Remove-Item -LiteralPath $R88State -Recurse -Force
$top = Split-Path -Parent $R88State
if (-not (Get-ChildItem -LiteralPath $top -Force)) { Remove-Item -LiteralPath $top -Force }
Write-Host 'Everything install.cmd /online rk3588 installed is removed. Restart Windows now (shutdown /r /t 0): the firmware''s picture comes back through Basic Display.'
Write-Host 'The graphics driver went away under the running desktop, so that shutdown can hang: if "Restarting" stays for more than ten minutes, press RESET or switch the power off and on.'
Write-Host 'Test signing is still on. Other test-signed drivers (worproject''s, for example) need it; without any: bcdedit /set testsigning off'
Leave 0
