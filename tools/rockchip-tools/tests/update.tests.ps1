# update.tests.ps1 - an installation of 0.8.0 or 0.8.1 (all of it called
# RK3576) moves to Rockchip Tools: updated twice, then uninstalled; and the
# first boot of an offline install that Maskrom Studio 0.4 made.
#
#   powershell -NoProfile -ExecutionPolicy Bypass -File update.tests.ps1
#       -New <the bundle: install.cmd, files\...>
#       -Old <a bundle of the old version: install.cmd, RK3576\...>
#
# For the CI runner (administrator, nothing of ours installed). It installs
# the old bundle for real, adds what Maskrom Studio 0.4 and a user leave, and
# looks at the machine after each step.
#
# Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
# SPDX-License-Identifier: GPL-2.0-only

param([Parameter(Mandatory)][string]$New, [Parameter(Mandatory)][string]$Old)

$ErrorActionPreference = 'Stop'
$New = (Resolve-Path $New).Path
$Old = (Resolve-Path $Old).Path
$dir     = Join-Path $env:ProgramFiles 'Rockchip Tools'
$oldDir  = Join-Path $env:ProgramFiles 'RK3576'
$menus   = Join-Path $env:ProgramData 'Microsoft\Windows\Start Menu\Programs'
$desk    = [Environment]::GetFolderPath('CommonDesktopDirectory')
$run     = 'Software\Microsoft\Windows\CurrentVersion\Run'
$appr    = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Explorer\StartupApproved\Run'
$arp     = 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\RK3576Tools'
$zhTools = -join [char[]](0x5DE5, 0x5177)
$zhMon   = -join [char[]](0x76D1, 0x89C6, 0x5668)
$sh      = New-Object -ComObject WScript.Shell
if ((Test-Path $dir) -or (Test-Path $oldDir) -or (Test-Path 'HKLM:\SOFTWARE\RK3576')) { throw 'the Rockchip Tools are installed here' }

$script:bad = 0
function Check([string]$what, $ok, $detail = '') {
    if (-not $ok) { $script:bad++ }
    Write-Host "$(if ($ok) { 'ok  ' } else { 'FAIL' }) $what$(if (-not $ok) { "  [$detail]" })"
}
function RunValue([string]$hive, [string]$name) { (Get-Item "${hive}:\$run").GetValue($name, $null, 'DoNotExpandEnvironmentNames') }
function Task([string]$path, [string]$name) { Get-ScheduledTask -TaskPath $path -TaskName $name -ErrorAction SilentlyContinue }
function MachinePath { (Get-Item 'HKLM:\SYSTEM\CurrentControlSet\Control\Session Manager\Environment').GetValue('Path', '', 'DoNotExpandEnvironmentNames') }
function Monitors { @(Get-Process -Name rk-monitor -ErrorAction SilentlyContinue) }
# WScript.Shell takes only names of the system's code page: by a plain name
$plain = Join-Path $env:TEMP 'update-tests.lnk'
function Lnk([string]$file, [string]$target) { $s = $sh.CreateShortcut($plain); $s.TargetPath = $target; $s.Save(); Move-Item -LiteralPath $plain -Destination $file -Force }
function LnkTarget([string]$file) { Copy-Item -LiteralPath $file -Destination $plain -Force; $sh.CreateShortcut($plain).TargetPath }
function LogTail { Get-ChildItem "$env:ProgramData\Rockchip Tools", "$env:ProgramData\RK3576" -Filter *.log -ErrorAction SilentlyContinue | ForEach-Object { "--- $($_.FullName)"; Get-Content $_.FullName -Tail 60 } | Out-Host }
function Install([string]$bundle) {
    & (Join-Path $bundle 'install.cmd') /quiet /nostart | Out-Host
    if ($LASTEXITCODE -ne 0) { LogTail; throw "install.cmd of $bundle exited $LASTEXITCODE" }
}

# What nobody should see any more.
function Check-NoOldNames([string]$when) {
    $f = @()
    foreach ($p in "$env:ProgramData\RK3576", "$oldDir.old", "$menus\RK3576", "$menus\Rockchip", "$desk\RK3576 Tools", "$desk\RK3576 $zhTools", "$desk\RK3588 Tools") { if (Test-Path -LiteralPath $p) { $f += $p } }
    foreach ($h in 'HKLM', 'HKCU') { if (RunValue $h 'RK3576 Monitor') { $f += "$h Run" } }
    if (Get-ScheduledTask -TaskPath '\RK3576\' -ErrorAction SilentlyContinue) { $f += 'tasks in \RK3576\' }
    if (Get-ScheduledTask -TaskName 'WoA RK3576 time sync' -ErrorAction SilentlyContinue) { $f += 'the time sync task' }
    if ((MachinePath) -match 'RK3576') { $f += 'Path' }
    Check "${when}: nothing is left under the old names" ($f.Count -eq 0) ($f -join ', ')
}

function Check-Installed([string]$when) {
    Check "${when}: the files" ((Test-Path "$dir\rk-monitor.exe") -and (Test-Path "$dir\npu\bin\charsiu.cmd"))
    $l = Get-Item -LiteralPath $oldDir -Force -ErrorAction SilentlyContinue
    Check "${when}: the old path is a junction to them" ($l -and $l.LinkType -eq 'Junction' -and (@($l.Target)[0] -eq $dir)) "$($l.LinkType) $($l.Target)"
    $v = & "$oldDir\npu\bin\charsiu.cmd" --version
    Check "${when}: a script with the old path still runs" ($LASTEXITCODE -eq 0 -and "$v" -match '^charsiu ') "$v"
    $u = Get-ItemProperty $arp
    Check "${when}: Settings, Apps" ($u.DisplayName -ceq 'Rockchip Tools' -and $u.UninstallString -eq "`"$dir\setup\uninstall.cmd`"" -and $u.InstallLocation -eq $dir) "$($u.DisplayName) $($u.UninstallString)"
    Check "${when}: tasks" ((Task '\Rockchip Tools\' 'Rockchip Monitor') -and (Task '\Rockchip Tools\' 'Performance counters'))
    Check "${when}: Path has the new entry once" (@((MachinePath) -split ';' | Where-Object { $_ -eq (Join-Path $env:ProgramFiles 'Rockchip Tools\npu\bin') }).Count -eq 1) (MachinePath)
    $s = "$menus\Rockchip Tools\Rockchip Monitor.lnk"
    Check "${when}: Start menu" ((Test-Path $s) -and $sh.CreateShortcut($s).TargetPath -eq "$dir\rk-monitor.exe")
}

function Check-Removed([string]$when) {
    $f = @()
    foreach ($p in $dir, $oldDir, "$env:ProgramData\Rockchip Tools", "$menus\Rockchip Tools", 'HKLM:\SOFTWARE\RK3576', 'HKCU:\Software\RK3576', $arp) { if (Test-Path -LiteralPath $p) { $f += $p } }
    foreach ($h in 'HKLM', 'HKCU') { if (RunValue $h 'Rockchip Monitor') { $f += "$h Run" } }
    if (Get-ScheduledTask -TaskPath '\Rockchip Tools\' -ErrorAction SilentlyContinue) { $f += 'tasks' }
    if ((MachinePath) -match 'Rockchip Tools') { $f += 'Path' }
    Check "${when}: everything is gone" ($f.Count -eq 0) ($f -join ', ')
    Check-NoOldNames $when
}

# Four minutes, then the processes that are there, and the end of this one.
$watch = "Start-Sleep 240; 'FAIL four minutes are over; the processes:'; Get-CimInstance Win32_Process | Sort-Object CreationDate | " +
         "Select-Object -Last 25 | ForEach-Object { ' {0} (parent {1}) {2} {3}' -f `$_.ProcessId, `$_.ParentProcessId, `$_.Name, `$_.CommandLine }; " +
         "taskkill.exe /f /t /pid $PID"
$dog = Start-Process powershell.exe -ArgumentList '-NoProfile', '-EncodedCommand', ([Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes($watch))) -NoNewWindow -PassThru

try {
    # ---- the old version, as a board has it -----------------------------------
    Install $Old
    if (-not (Test-Path "$oldDir\rk-monitor.exe") -or -not (Task '\RK3576\' 'RK3576 Monitor')) { throw 'the old bundle did not install: the test proves nothing' }
    schtasks.exe /create /f /tn 'WoA RK3576 time sync' /sc onstart /delay 0001:00 /ru SYSTEM /tr "$env:WINDIR\System32\w32tm.exe /resync /force" | Out-Null
    New-Item -ItemType Directory -Force "$desk\RK3576 Tools", "$desk\RK3576 $zhTools", "$desk\RK3588 Tools" | Out-Null
    Lnk "$desk\RK3576 Tools\RK3576 Monitor.lnk" "$oldDir\rk-monitor.exe"
    Lnk "$desk\RK3576 Tools\Self-test.lnk" "$env:WINDIR\System32\notepad.exe"
    Lnk "$desk\RK3576 $zhTools\RK3576 $zhMon.lnk" "$oldDir\rk-monitor.exe"
    Set-Content "$desk\RK3588 Tools\User guide.url" '[InternetShortcut]'
    New-Item 'HKCU:\Software\RK3576\Monitor' -Force | Out-Null
    New-ItemProperty 'HKCU:\Software\RK3576\Monitor' -Name WidgetX -Value 5 -PropertyType DWord -Force | Out-Null
    New-ItemProperty 'HKLM:\SOFTWARE\RK3576\Monitor' -Name Widget -Value 0 -PropertyType DWord -Force | Out-Null
    Start-Process "$oldDir\rk-monitor.exe" -ArgumentList '--autostart'
    Start-Sleep 5
    Check 'the old monitor runs' ((Monitors).Count -eq 1) (Monitors).Count
    # only now: the bundle has today's rk-monitor, which renames the entry at its start
    New-ItemProperty "HKCU:\$run" -Name 'RK3576 Monitor' -Value "`"$oldDir\rk-monitor.exe`" --autostart" -Force | Out-Null
    if (-not (Test-Path $appr)) { New-Item $appr -Force | Out-Null }
    New-ItemProperty $appr -Name 'RK3576 Monitor' -PropertyType Binary -Value ([byte[]](3, 0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8)) -Force | Out-Null

    # ---- the update, while a console stands in the old folder -------------------
    $hold = Start-Process $env:ComSpec -ArgumentList '/d /k' -WorkingDirectory "$oldDir\npu" -WindowStyle Hidden -PassThru
    Start-Sleep 2
    Install $New
    Check 'held: the old monitor was stopped' ((Monitors).Count -eq 0) (Monitors).Count
    Check 'held: the old path still has its files' (Test-Path "$oldDir\npu\bin\charsiu.cmd")
    Check 'held: a task moves the rest at the next start' (Task '\RK3576\' 'Move to Rockchip Tools')
    Check 'held: no old monitor task' (-not (Task '\RK3576\' 'RK3576 Monitor'))
    Stop-Process -Id $hold.Id -Force
    Start-Sleep 2
    Start-ScheduledTask -TaskPath '\RK3576\' -TaskName 'Move to Rockchip Tools'
    for ($i = 0; $i -lt 60 -and (Task '\RK3576\' 'Move to Rockchip Tools'); $i++) { Start-Sleep 1 }
    Start-Sleep 2

    # the per-user Run entry moves when the monitor starts
    Start-Process "$dir\rk-monitor.exe" -ArgumentList '--autostart'
    Start-Sleep 5
    Start-Process "$oldDir\rk-monitor.exe" -ArgumentList '--autostart'
    Start-Sleep 3
    Check 'started by both paths: one monitor' ((Monitors).Count -eq 1) (Monitors).Count
    Check 'the user''s Run entry has the new name and path' ((RunValue HKCU 'Rockchip Monitor') -eq "`"$dir\rk-monitor.exe`" --autostart") (RunValue HKCU 'Rockchip Monitor')
    $a = (Get-Item $appr).GetValue('Rockchip Monitor')
    Check 'and is still switched off in Windows'' startup settings' ($a -and $a[0] -eq 3 -and -not (Get-Item $appr).GetValue('RK3576 Monitor'))
    Check-NoOldNames 'updated'
    Check-Installed 'updated'
    Check 'updated: the user''s settings' ((Get-ItemProperty 'HKCU:\Software\RK3576\Monitor').WidgetX -eq 5)
    Check 'updated: the machine''s settings' ((Get-ItemProperty 'HKLM:\SOFTWARE\RK3576\Monitor').Widget -eq 0)
    $t = Get-ScheduledTask -TaskPath '\' -TaskName 'WoA time sync' -ErrorAction SilentlyContinue
    Check 'updated: WoA time sync does what it did' ($t -and $t.Actions[0].Execute -like '*w32tm.exe' -and $t.Principal.UserId -match 'SYSTEM|S-1-5-18' -and $t.Triggers[0].Delay -eq 'PT1M') ($t | Out-String)
    $l = "$desk\Rockchip Tools\Rockchip Monitor.lnk"
    Check 'updated: the desktop folder' ((Test-Path $l) -and (Test-Path "$desk\Rockchip Tools\Self-test.lnk") -and (Test-Path "$desk\Rockchip Tools\User guide.url") -and -not (Test-Path "$desk\Rockchip Tools\RK3576 Monitor.lnk"))
    Check 'updated: its monitor shortcut' ($sh.CreateShortcut($l).TargetPath -eq "$dir\rk-monitor.exe") $sh.CreateShortcut($l).TargetPath
    $z = "$desk\Rockchip $zhTools\Rockchip $zhMon.lnk"
    Check 'updated: the Chinese desktop folder' ((Test-Path -LiteralPath $z) -and (LnkTarget $z) -eq "$dir\rk-monitor.exe")
    Check 'updated: the old logs are kept' (@(Get-ChildItem "$env:ProgramData\Rockchip Tools" -Filter '*setup.log').Count -ge 1)

    # ---- again, with the task switched off by an administrator -------------------
    Disable-ScheduledTask -TaskPath '\Rockchip Tools\' -TaskName 'Rockchip Monitor' | Out-Null
    Install $New
    Check 'again: the monitor was stopped' ((Monitors).Count -eq 0) (Monitors).Count
    Check-NoOldNames 'again'
    Check-Installed 'again'
    Check 'again: a logon task that was off stays off' ((Task '\Rockchip Tools\' 'Rockchip Monitor').State -eq 'Disabled')
    Check 'again: the user''s settings' ((Get-ItemProperty 'HKCU:\Software\RK3576\Monitor').WidgetX -eq 5)

    # ---- uninstalled through the old path, as an old bundle's uninstall.cmd does --
    & "$oldDir\setup\uninstall.cmd" /quiet | Out-Host
    Check-Removed 'uninstalled'
    Check 'uninstalled: the rest of the desktop folder stays' ((Test-Path "$desk\Rockchip Tools\Self-test.lnk") -and -not (Test-Path $l))

    # ---- the first boot of an offline install by Maskrom Studio 0.4 ---------------
    # its first-boot script takes the step for done when \RK3576\ has a task
    # (on what is left of a failed uninstall the lines below would write through
    # the junction, and firstboot.cmd would call itself for ever)
    if ((Test-Path $dir) -or (Test-Path $oldDir)) { throw 'not uninstalled: no first boot to test' }
    $scripts = Join-Path $env:WINDIR 'Setup\Scripts'
    $mk = Join-Path $scripts 'woa-firstboot.ps1'
    New-Item -ItemType Directory -Force $scripts | Out-Null
    Set-Content $mk "[bool](Get-ScheduledTask -TaskPath '\RK3576\' -ErrorAction SilentlyContinue)"
    Copy-Item "$New\files" $dir -Recurse
    New-Item -ItemType Directory -Force "$oldDir\setup" | Out-Null
    Set-Content "$oldDir\setup\firstboot.cmd" '@"%ProgramFiles%\Rockchip Tools\setup\firstboot.cmd"' -Encoding ascii
    New-ItemProperty "HKLM:\$run" -Name 'Rockchip Monitor' -Value 'x' -Force | Out-Null
    $o = & $env:ComSpec /d /c "call `"%ProgramFiles%\RK3576\setup\firstboot.cmd`" & echo back"
    Check 'first boot by the old path comes back to its caller' ("$o" -match 'back$') "$o"
    Check-Installed 'first boot'
    Check 'first boot: no Run entry' (-not (RunValue HKLM 'Rockchip Monitor'))
    Check 'first boot: Maskrom Studio 0.4 sees the step done' (Get-ScheduledTask -TaskPath '\RK3576\' -ErrorAction SilentlyContinue)
    New-Item -ItemType Directory -Force "$desk\RK3576 Tools" | Out-Null       # its next step
    Start-ScheduledTask -TaskPath '\RK3576\' -TaskName 'Move to Rockchip Tools'
    for ($i = 0; $i -lt 60 -and (Task '\RK3576\' 'Move to Rockchip Tools'); $i++) { Start-Sleep 1 }
    Start-Sleep 2
    Check-NoOldNames 'the start after it'
    & "$dir\setup\uninstall.cmd" /quiet | Out-Host
    Check-Removed 'uninstalled after a first boot'
} finally {
    Stop-Process -Id $dog.Id -Force -ErrorAction SilentlyContinue
    if ($script:bad) { LogTail }
    Unregister-ScheduledTask -TaskName 'WoA time sync', 'WoA RK3576 time sync' -Confirm:$false -ErrorAction SilentlyContinue
    Remove-Item "$desk\Rockchip Tools", "$desk\Rockchip $zhTools", "$env:WINDIR\Setup\Scripts\woa-firstboot.ps1" -Recurse -Force -ErrorAction SilentlyContinue
}
if ($script:bad) { Write-Host "$($script:bad) failed"; exit 1 }
Write-Host 'all passed'
exit 0
