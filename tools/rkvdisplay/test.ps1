<#
  test.ps1 - checks the virtual display on a running Windows, over SSH too.

    powershell -ExecutionPolicy Bypass -File test.ps1 [-Rounds 10] [-Out DIR] [-KeepOn] [-NoDesktop]

  Needs an administrator and the driver installed (rkvdisplay install). What
  has to run on the desktop goes through a scheduled task of the user who is
  signed in at the console; without one those checks are skipped. Puts the
  settings it found back at the end, or leaves the display on with -KeepOn.
  Exit code: the number of failed checks. -FakeHeadless (for CI) disables the
  real monitors' devices for a moment.

  SPDX-License-Identifier: GPL-2.0-only
#>
param([int]$Rounds = 10, [string]$Out = "$env:ProgramData\rkvdisplay-test", [switch]$KeepOn, [switch]$NoDesktop, [switch]$FakeHeadless,
      [int]$MinFps = 0)
$ErrorActionPreference = 'Continue'
$exe = Join-Path $PSScriptRoot 'rkvdisplay.exe'
$script:bad = 0
New-Item -ItemType Directory -Force $Out | Out-Null

function Check([string]$what, [bool]$ok, [string]$more = '') {
    if (-not $ok) { $script:bad++ }
    Write-Host ('{0} {1} {2}' -f $(if ($ok) { 'PASS' } else { 'FAIL' }), $what, $more)
}
function Vd { $o = & $exe @args 2>&1 | Out-String; $script:rc = $LASTEXITCODE; $o }

# On the desktop: directly if this is a session with one, else with a task.
$user = (Get-CimInstance Win32_ComputerSystem).UserName
$here = (Get-Process -Id $PID).SessionId
function Desk([string[]]$what, [switch]$NoWait) {
    $f = Join-Path $Out ('desk-{0}.txt' -f $what[0])
    Remove-Item $f, "$f.rc" -ErrorAction SilentlyContinue
    $cmd = '""{0}" {1} > "{2}" 2>&1 & call echo %^errorlevel% > "{2}.rc""' -f $exe, ($what -join ' '), $f
    if ($here -ne 0) {
        Start-Process cmd.exe -ArgumentList "/c $cmd" -WindowStyle Hidden
    } else {
        $a = New-ScheduledTaskAction -Execute 'conhost.exe' -Argument "--headless cmd.exe /c $cmd"
        $p = New-ScheduledTaskPrincipal -UserId $user -LogonType Interactive -RunLevel Highest
        $s = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries
        Register-ScheduledTask -TaskName "rkvdisplay-$($what[0])" -Action $a -Principal $p -Settings $s -Force | Out-Null
        Start-ScheduledTask -TaskName "rkvdisplay-$($what[0])"
    }
    if ($NoWait) { return }
    for ($i = 0; $i -lt 100 -and -not (Test-Path "$f.rc"); $i++) { Start-Sleep -Milliseconds 200 }
    Start-Sleep -Milliseconds 200
    $script:rc = if (Test-Path "$f.rc") { [int](Get-Content "$f.rc" -Raw).Trim() } else { -1 }
    (Get-Content $f -Raw -ErrorAction SilentlyContinue)
}

$was = Vd status
if ($rc -ne 0) { Write-Host $was; Write-Host 'FAIL no driver'; exit 1 }
$dev = Get-PnpDevice -Class Display -ErrorAction SilentlyContinue | Where-Object { $_.HardwareID -contains 'ROOT\RKVDISPLAY' }
Check 'the device runs' ($dev.Status -eq 'OK') "$($dev.InstanceId) $($dev.Status) $($dev.Problem)"
Check 'the adapter runs' ($was -match 'adapter 0x00000000')
Get-PnpDevice -Class Display, Monitor -PresentOnly -ErrorAction SilentlyContinue |
    ForEach-Object { Write-Host "  $($_.Class): $($_.FriendlyName) [$($_.InstanceId)]" }

$t = Vd on 1920x1080
Write-Host $t
$s = Vd status
Check 'on, 1920x1080' ($s -match 'Virtual monitor: connected' -and $s -match 'Picture: 1920x1080')
if ($s -match 'Drawn on: (.*)') { Write-Host "  $($Matches[0].Trim())" }

# "Desktop:" lines are there when this session itself sees the desktop
$desktop = -not $NoDesktop -and ($user -or $here -ne 0)
if ($desktop) {
    $m = Desk 'main', 'real'
    Write-Host "  main real: $m"
    if (($m -as [string]) -match 'Main display|Already') { Check 'a real display is the main one' ($rc -eq 0) }
    else { Write-Host '  no real display on the desktop' }
    Desk 'play', '12' -NoWait
    Start-Sleep 4
    $s = Vd status
    $fps = if ($s -match '(\d+) frames in the last second') { [int]$Matches[1] } else { 0 }
    Check "pictures arrive" ($fps -gt [Math]::Max(0, $MinFps - 1)) "$fps a second"
    $g = Desk 'grab', "$Out\virtual.bmp"
    # the bar's window alone is a tenth of it
    $lit = if ("$g" -match '(\d+)% of it not black') { [int]$Matches[1] } else { 0 }
    Check 'the picture can be read' ($rc -eq 0 -and $lit -ge 5) "$g".Trim()
    Start-Sleep 9
    Write-Host "  play: $(Get-Content (Join-Path $Out 'desk-play.txt') -Raw -ErrorAction SilentlyContinue)"
    Vd status | Write-Host
} else { Write-Host 'SKIP desktop checks: nobody is signed in' }

$t = Vd on 2560x1440
$s = Vd status
Check 'on, 2560x1440' ($s -match 'Picture: 2560x1440') ($t.Trim() -replace '\s+', ' ')

$lost = 0
for ($i = 1; $i -le $Rounds; $i++) {
    Vd off | Out-Null; if ($rc) { $lost++ }
    Vd on | Out-Null; if ($rc) { $lost++ }
}
$s = Vd status
Check "off and on, $Rounds rounds" ($lost -eq 0 -and $s -match 'Picture: 2560x1440') "$lost lost"

# A restart of the device: the setting comes back (at most 10 s for a real monitor first).
Disable-PnpDevice -InstanceId $dev.InstanceId -Confirm:$false
Start-Sleep 1
Enable-PnpDevice -InstanceId $dev.InstanceId -Confirm:$false
Start-Sleep 14
$s = Vd status
Check 'on again after a restart of the device' ($s -match 'Virtual monitor: connected')

# auto follows the real monitors
Vd auto | Out-Null
Start-Sleep 6
$s = Vd status
$real = if ($s -match 'Real monitors: (\d+)') { [int]$Matches[1] } else { -1 }
$want = if ($real -eq 0) { 'Virtual monitor: connected' } else { 'Virtual monitor: not connected' }
Check "auto with $real real monitor(s)" ($real -ge 0 -and $s -match $want)

if ($FakeHeadless) {
    $mon = @(Get-PnpDevice -Class Monitor -PresentOnly | Where-Object { $_.InstanceId -notlike 'DISPLAY\RKV*' })
    $mon | Disable-PnpDevice -Confirm:$false
    Start-Sleep 6
    $s = Vd status
    Check 'auto, the real monitor goes' ($s -match 'Real monitors: 0' -and $s -match 'Virtual monitor: connected' -and $s -match 'Picture: 2560x1440')
    $mon | Enable-PnpDevice -Confirm:$false
    Start-Sleep 5
    $s = Vd status
    Check 'auto, it comes back' ($s -match 'Real monitors: [1-9]' -and $s -match 'Virtual monitor: not connected')
}

$s = Vd status
Check 'no errors' ($s -match 'errors: 0') ([regex]::Match($s, 'Frames:.*').Value.Trim())
Write-Host $s

Vd off | Out-Null
$s = Vd status
Check 'off' ($s -match 'Virtual monitor: not connected')
if ($KeepOn) { Vd on 1920x1080 | Out-Null }
elseif ($was -match 'Setting: (off|on|auto)[^,]*, (\d+x\d+)' -and $Matches[1] -ne 'off') { Vd $Matches[1] $Matches[2] | Out-Null }
Get-ScheduledTask -TaskName 'rkvdisplay-*' -ErrorAction SilentlyContinue | Unregister-ScheduledTask -Confirm:$false
Write-Host "$bad failed"
exit $bad
