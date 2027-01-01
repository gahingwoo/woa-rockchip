# test_online.ps1 - the follow-up check of install.cmd /online against
# made-up devices, on any Windows (CI: a windows-2022 runner). Changes
# nothing on the machine: install-online.ps1 runs with -Plan -FakeDevices,
# verify-bound.ps1 with -Simulate.
#
#   test_online.ps1 [-Package <rk3576-drivers folder>] [-Live]
#
# Without -Package it makes a small package from the scripts next to it,
# with one made-up INF per driver it needs. With it (the real package) the
# same checks run against the real INFs.
#
# 1. Plan with seven fake devices: a GPU on an older maliwddm, an SAI bus
#    with no driver and a second SAI bus that is not present (old driver)
#    and the Ethernet adapter on an old driver are marked; the SD host and
#    the absent SDIO host (dwcmshc) on old drivers and a codec on a newer
#    one are not. expected.json names the four marked ones with the DriverVer of their
#    package INF, the absent one as absent.
# 1b. The dwcmshc service (2026-11-30, CM5-IO: its ImagePath stayed on the
#    old package): with a fake ImagePath in an older package of the same
#    INF and a fake DriverStore, the plan points it at the new package's
#    copy of dwcmshc.sys (found by hash, not a decoy folder) and
#    expected.json lists it; an old INF that differs beyond DriverVer, or a
#    newer one, leaves it alone.
# 2. The 2026-11-27 case: after the restart the GPU is still on the old
#    package. verify-bound.ps1 re-marks the GPU and nothing else (not the
#    SD host or the Ethernet adapter, even when expected.json names them),
#    and with a user signed in tells them instead of restarting.
# 3. The same at the next boot: the retry is spent, it gives up and
#    removes its task.
# 4. Everything bound (one device on a newer package than expected): removes
#    its task, marks nothing.
# 5. Nobody signed in: restarts by itself.
# 10. Board rk3588 (any RK3588 board): each check that stops the install
#    says what to do, with made-up facts (-FakeSystem); another driver on
#    the NPU leaves ours out; the GPU temperature line; the boot check's
#    word about a missing temperature.
# 10b. Board rk3576 (any other RK3576 board): the same checks with its own GPU
#    and Windows 10, and then a plan like that of a board with a name; a
#    device with somebody else's driver keeps it.
# 10a. The chip: each board id on its own chip goes on, on another chip and on
#    a computer that is no Rockchip board it stops.
# 10c. The GPU table (-GpuTable): each reason not to write it, with made-up
#    facts, and the two boards that are ready for it; what /uninstall does with
#    the file; the reader of BootConfig; and what the boot
#    check says about where the GPU came from.
# 7. The 2026-11-29 case: an audio device marked under one instance ID is
#    absent after the restart, and the two audio devices are present under
#    other IDs, one on the new package and one on the old. The check finds
#    both through expected.json's "match" list and re-marks the old one.
# 8. The dwcmshc service is back on the old image at the boot check: it
#    says so and logs a warning, and marks nothing for it.
# 9. The audio devices an older package left behind (2026-11-30, both
#    boards: "Microphone (4- Rockchip I2S Audio (WDM))"). The plan names the
#    non-present CSAUDIO\RK&CLTR instance a present one replaced on its SAI
#    and the present one under an old-style ID, and expected.json asks the
#    boot check for the clean-up. The boot check removes the non-present
#    instances that were replaced and their non-present endpoints, nothing
#    present, not a non-present endpoint of a present device and not an
#    instance on a SAI with no present one, and gives the two present
#    devices the endpoint name numbers 0 and 1; on a clean board it does
#    nothing.
# 11. A clock behind the certificates (2026-12-24, TaishanPi 4M): the plan
#    says so; with a made-up clock, a time server's answer is enough, without
#    one the clock goes to one minute after the certificate, a clock that is
#    right is not touched, and one that cannot be set stops the install.
#    An SD host that Windows reports as without a driver (code 28) is marked.
# 12. The Ethernet adapter after the restart: still on the old driver it is
#    marked again; without a driver, or stopped on the new one, the boot
#    check goes back to the old package; a disabled one is left alone.
# 13. A storage host whose INF changed (2026-12-24, TaishanPi 4M, Windows on
#    NVMe, rk3xnvme11 1.15.48.2): FeatureScore and texts do not stop the new
#    image, a number under Parameters is written first, another ID, an
#    interrupt setting or Parameters\Device stop it. undo-storage.cmd.
# 14. The same DriverVer on another file: said, not called up to date.
# 15. Driver dates in the time zone of the machine, and with -Live in one
#    west and one east of UTC too: a driver of the package's own day is up to
#    date, for the plan and for the boot check.
# 6. -Live only, for a throwaway machine (CI): CHANGES IT. Sets up the
#    follow-up check with install-online.ps1's own functions in
#    %ProgramData%\RK3576\drivers for one present device made to look stale
#    and one absent device, checks the folder's ACL and the task, runs the
#    task as SYSTEM twice: the first run sets the device's reinstall bit and
#    leaves a sign-in notice (the runner's account counts as signed in),
#    the second gives up and removes both tasks. Before that, a made-up
#    kernel service (disabled, never started) gets a new ImagePath through
#    mark-reinstall.ps1 as SYSTEM (images.txt), and the boot check reads it
#    back with sc qc; after the ImagePath is set back, it reports it.
#    verify-bound.ps1's Set-NameIndex writes the endpoint name number on
#    that device and Get-PnpDeviceProperty reads it back.
#
# Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
# SPDX-License-Identifier: GPL-2.0-only

param([string]$Package, [switch]$Live)
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$tmp = Join-Path ([IO.Path]::GetTempPath()) ('rk3576-online-test-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
New-Item -ItemType Directory -Path $tmp | Out-Null
$fails = 0
function Check([bool]$ok, [string]$what) {
    if ($ok) { Write-Host "ok    $what" } else { Write-Host "FAIL  $what"; $script:fails++ }
}
function Write-Json($o, [string]$path) { ConvertTo-Json -InputObject $o -Depth 6 | Out-File -FilePath $path -Encoding utf8 }

$GPU = 'ACPI\RKCP7402\0'
$SAI = 'ACPI\RKCP3004\0'
$SD = 'ACPI\RKCPFE2C\0'
$ETH = 'ACPI\RKCP6543\0'
$CODEC = 'ACPI\RKCP8388\0'
$SAI1 = 'ACPI\RKCP3004\1'
$SDIO = 'ACPI\RKCPFE2D\0'

if ($Package) {
    $pkg = (Resolve-Path $Package).Path
    $board = 'tspi3m'
} else {
    $pkg = Join-Path $tmp 'pkg'
    $board = 'test'
    New-Item -ItemType Directory -Path (Join-Path $pkg 'boards') | Out-Null
    foreach ($f in 'install-online.ps1', 'mark-reinstall.ps1', 'verify-bound.ps1', 'rk3588.ps1', 'gputable.ps1', 'chip.ps1') { Copy-Item (Join-Path $here $f) $pkg }
    'ci-test' | Out-File (Join-Path $pkg 'VERSION.txt') -Encoding ascii
    $infs = [ordered]@{
        'maliwddm'   = @('ACPI\RKCP7402', '11/27/2026,7.11.32.717')
        'dwcmshc'    = @('ACPI\RKCPFE2C, ACPI\RKCPFE2D', '11/27/2026,1.0.40.0')
        'dwc_eqos'   = @('ACPI\RKCP6543', '11/27/2026,1.0.40.0')
        'rk3xi2sbus' = @('ACPI\RKCP3004', '11/27/2026,1.0.40.0')
        'es8323'     = @('ACPI\RKCP8388', '11/27/2026,1.0.40.0')
        'csaudiork3x' = @('CSAUDIO\RK&CLTR', '11/27/2026,1.0.0.6')
    }
    # board rk3588 (step 10), not in the made-up board's list
    $r88Infs = [ordered]@{
        'vdpu383'    = @('ACPI\RKCP0383, ACPI\RKCP0381, ACPI\RKCP0981', '11/27/2026,1.0.40.0')
        'rknpumcdm'  = @('ACPI\RKCP3588', '11/27/2026,1.0.40.0')
        'rknpu-kmdf' = @('ACPI\RKCP3588', '11/27/2026,1.0.40.0')
        'rkcp0d20-ehci' = @('ACPI\RKCP0D20', '11/27/2026,1.0.40.0')
        'rkohci'     = @('ACPI\RKCP0D21', '11/27/2026,1.0.40.0')
    }
    $infs['maliwddm'][0] = 'ACPI\RKCP7402, ACPI\RKCP7410'
    $boardDirs = @($infs.Keys)
    foreach ($d in $r88Infs.Keys) { $infs[$d] = $r88Infs[$d] }
    "maliwddm`t0`t99999", "vdpu383`t0`t99999", "rknpumcdm`t26100`t99999", "rknpu-kmdf`t0`t26099", "rkcp0d20-ehci`t26100`t99999", "rkohci`t0`t99999" | Out-File (Join-Path $pkg 'boards\rk3588-builds.txt') -Encoding ascii
    'maliwddm', 'vdpu383', 'rknpu-kmdf', 'rkohci' | Out-File (Join-Path $pkg 'boards\rk3588.txt') -Encoding ascii
    foreach ($d in $infs.Keys) {
        $dir = Join-Path $pkg "drivers\$d"
        New-Item -ItemType Directory -Path $dir | Out-Null
        @('[Version]', "DriverVer = $($infs[$d][1]) ; stamped", '[Manufacturer]', '%M% = Models, NTarm64',
          '[Models.NTarm64]', "%D% = Inst, $($infs[$d][0])",
          '[Inst.Services]', 'AddService = %Svc%, 2, Svc_Inst', '[Svc_Inst]', "ServiceBinary = %13%\$d.sys",
          '[Strings]', "Svc = `"$d`"") | Out-File (Join-Path $dir "$d.inf") -Encoding ascii
        "binary of $d" | Out-File (Join-Path $dir "$d.sys") -Encoding ascii
    }
    $boardDirs | Out-File (Join-Path $pkg "boards\$board.txt") -Encoding ascii
    $boardDirs | ForEach-Object { "$_`t0`t99999" } | Out-File (Join-Path $pkg 'boards\rk3576-builds.txt') -Encoding ascii
    $boardDirs | Out-File (Join-Path $pkg 'boards\rk3576.txt') -Encoding ascii
    foreach ($b in 'tspi1m', 'tspi3m', 'cm5io', 'rock4d', 'tspi4m') { $boardDirs | Out-File (Join-Path $pkg "boards\$b.txt") -Encoding ascii }
}

# 1. The plan.
$old = @{ Inf = 'oem71.inf'; Date = '2020-01-01'; Version = '1.0.0.0' }
$newerPkg = @{ Inf = 'oem22.inf'; Date = '2099-01-01'; Version = '9.0.0.0' }
$fake = @(
    @{ Id = $GPU; Name = 'GPU'; Ids = @('ACPI\RKCP7402', '*RKCP7402'); Driver = $old },
    @{ Id = $SAI; Name = 'SAI'; Ids = @('ACPI\RKCP3004'); Driver = $null },
    @{ Id = $SD; Name = 'SD'; Ids = @('ACPI\RKCPFE2C'); Driver = $old },
    @{ Id = $ETH; Name = 'Ethernet'; Ids = @('ACPI\RKCP6543'); Driver = $old },
    @{ Id = $CODEC; Name = 'Codec'; Ids = @('ACPI\RKCP8388'); Driver = @{ Inf = 'oem9.inf'; Date = '2099-01-01'; Version = '9.0.0.0' } },
    @{ Id = $SAI1; Name = 'SAI 1'; Ids = @('ACPI\RKCP3004'); Present = $false; Driver = $old },
    @{ Id = $SDIO; Name = 'SDIO'; Ids = @('ACPI\RKCPFE2D'); Present = $false; Driver = $old },
    # Audio children on a newer package (not marked): a present one under
    # the SAI's base, the old one it replaced with an endpoint, and a
    # present one under an old-style ID on another SAI.
    @{ Id = 'CSAUDIO\RK&CLTR\27D50000'; Name = 'Audio'; Ids = @('CSAUDIO\RK&CLTR'); Parent = $SAI; Driver = $newerPkg },
    @{ Id = 'CSAUDIO\RK&CLTR\0'; Name = 'Audio'; Ids = @('CSAUDIO\RK&CLTR'); Present = $false; Parent = $SAI; Driver = $newerPkg },
    @{ Id = 'SWD\MMDEVAPI\{0.0.0.00000000}.{11111111-2222-3333-4444-555555555555}'; Name = 'Digital Output (2- Audio)'; Ids = @('MMDEVAPI\AudioEndpoints'); Present = $false; Parent = 'CSAUDIO\RK&CLTR\0'; Driver = $null },
    @{ Id = 'CSAUDIO\RK&CLTR\3&2186130&0&0'; Name = 'Audio'; Ids = @('CSAUDIO\RK&CLTR'); Parent = 'ACPI\RKCP3004\2'; Driver = $newerPkg }
)
Write-Json $fake (Join-Path $tmp 'fake.json')
$expPath = Join-Path $tmp 'expected.json'

# The dwcmshc service: its ImagePath in an older package of the same INF,
# and a DriverStore with the new package's copy and a decoy.
$mshc = @(Get-ChildItem (Join-Path $pkg 'drivers\dwcmshc') -Filter *.inf)[0]
$mshcSys = Join-Path $mshc.DirectoryName 'dwcmshc.sys'
$store = Join-Path $tmp 'store'
$newDir = Join-Path $store "$($mshc.Name)_arm64_1111222233334444"
$decoy = Join-Path $store "$($mshc.Name)_arm64_5555666677778888"
foreach ($dd in $newDir, $decoy) { New-Item -ItemType Directory -Path $dd | Out-Null; Copy-Item $mshc.FullName $dd }
Copy-Item $mshcSys $newDir
'another build' | Out-File (Join-Path $decoy 'dwcmshc.sys') -Encoding ascii
$newPath = Join-Path $newDir 'dwcmshc.sys'
$oldDir = Join-Path $tmp "oldstore\$($mshc.Name)_arm64_0000000000000000"
New-Item -ItemType Directory -Path $oldDir | Out-Null
$oldPath = Join-Path $oldDir 'dwcmshc.sys'
'the old build' | Out-File $oldPath -Encoding ascii
function Write-OldInf([string]$driverVer, [string[]]$extra = @()) {
    $l = @(Get-Content -LiteralPath $mshc.FullName) -replace '^(\s*DriverVer\s*=).*$', "`$1 $driverVer"
    @($l) + $extra | Set-Content -LiteralPath (Join-Path $oldDir $mshc.Name) -Encoding Unicode
}
Write-Json @{ dwcmshc = $oldPath } (Join-Path $tmp 'services.json')
function Invoke-Plan([string]$out) {
    # -Build: the Windows 11 drivers whatever the runner is (windows-2022 is
    # build 20348, which would take the Windows 10 ones).
    $r = & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $pkg 'install-online.ps1') -Board $board -Plan `
        -FakeDevices (Join-Path $tmp 'fake.json') -FakeServices (Join-Path $tmp 'services.json') -FakeStore $store -ExpectedOut $out -Build 22631
    $script:prc = $LASTEXITCODE
    $r | ForEach-Object { Write-Host "  | $_" }
    $r
}

Write-OldInf '11/25/2020,1.0.1.0'
$o = Invoke-Plan $expPath
$rc = $prc
Check ($rc -eq 0) "plan exits 0 (got $rc)"
Check ([bool]($o | Where-Object { $_ -like '4 device(s) would be marked for reinstall (1 of them not present)*' })) 'plan marks 4 devices, 1 not present'
Check ([bool]($o | Where-Object { $_ -like "    $ETH *: marked for reinstall" })) 'the Ethernet adapter on an old driver is marked'
Check ([bool]($o | Where-Object { $_ -like 'Drivers that stay as they are: none*' })) 'the last line: nothing stays old'
Check ([bool]($o | Where-Object { $_ -like "    $SAI1 *not present*: marked for reinstall (not present:*" })) 'the absent SAI bus is marked'
Check ([bool]($o | Where-Object { $_ -like "    $SDIO *not present*: not marked (SD/SDIO host*" })) 'the absent SDIO host is not marked'
Check ([bool]($o | Where-Object { $_ -like 'Follow-up check (would be set up): *rk3576-drivers-verify*' })) 'plan prints the follow-up line'
$exp = Get-Content -LiteralPath $expPath -Raw | ConvertFrom-Json
$ids = @($exp.devices | ForEach-Object { $_.id } | Sort-Object)
$want = (@($SAI, $GPU, $SAI1, $ETH) | Sort-Object) -join ' '
$eb = $exp.devices | Where-Object { $_.id -eq $ETH }
Check ($eb.fallback.old -eq 'oem71.inf' -and $eb.fallback.new) "expected.json has the old Ethernet package to go back to ($($eb.fallback | ConvertTo-Json -Compress))"
Check (-not ($exp.devices | Where-Object { $_.id -eq $GPU }).PSObject.Properties['fallback']) 'and none for the GPU'
Check (($ids -join ' ') -eq $want) "expected.json names the GPU, Ethernet and the two SAI buses only (got $($ids -join ' '))"
$a1 = $exp.devices | Where-Object { $_.id -eq $SAI1 }
Check ($a1.absent -eq $true) 'expected.json says the second SAI bus was absent'
Check (-not ($exp.devices | Where-Object { $_.id -eq $SAI }).PSObject.Properties['absent']) 'the present SAI bus is not called absent'

Write-Host '--- 1b. the dwcmshc service image'
Check ([bool]($o | Where-Object { $_ -like "dwcmshc: service dwcmshc: would point ImagePath at the new package's dwcmshc.sys: $newPath (now $oldPath,*" })) 'plan points dwcmshc at the new package copy'
Check ([bool]($o | Where-Object { $_ -like '1 service(s) would be pointed*' })) 'plan counts 1 service'
$sv = @($exp.services)
Check ($sv.Count -eq 1 -and $sv[0].service -eq 'dwcmshc' -and $sv[0].image -eq $newPath -and $sv[0].previous -eq $oldPath) "expected.json lists the dwcmshc image ($($sv | ConvertTo-Json -Compress))"
Write-OldInf '11/25/2020,1.0.1.0' @('[Extra]', 'Changed = 1')
$o2 = Invoke-Plan (Join-Path $tmp 'expected2.json')
Check ([bool]($o2 | Where-Object { $_ -like "dwcmshc: service dwcmshc: left on $oldPath*the new INF installs something else (?extra?*" })) 'an INF that installs something else: left alone'
Check ([bool]($o2 | Where-Object { $_ -like 'Drivers that stay as they are: dwcmshc (on 1.0.1.0:*' })) 'the last line names it'
Check ([bool]($o2 | Where-Object { $_ -like '0 service(s) would be pointed*' })) 'and nothing pointed'
Check (@((Get-Content (Join-Path $tmp 'expected2.json') -Raw | ConvertFrom-Json).services).Count -eq 0) 'expected.json lists no service then'
Write-OldInf '01/01/2099,9.0.0.0'
$o3 = Invoke-Plan (Join-Path $tmp 'expected3.json')
Check ([bool]($o3 | Where-Object { $_ -like 'dwcmshc: service dwcmshc: up to date*' })) 'a newer package at ImagePath: up to date'
Write-OldInf '11/25/2020,1.0.1.0'
$mdirs = @($exp.match | ForEach-Object { $_.dir })
Check ($mdirs -contains 'csaudiork3x' -and $mdirs -contains 'rk3xi2sbus') "expected.json lists the staged INFs to match ($($mdirs -join ' '))"
Check (-not ($mdirs -contains 'dwcmshc')) 'expected.json does not list the SD host INF to match'
$g = $exp.devices | Where-Object { $_.id -eq $GPU }
$line = $o | Where-Object { $_ -like 'maliwddm: would stage *' } | Select-Object -First 1
Check ($g.dir -eq 'maliwddm' -and $line -like "*$($g.inf) (*") "the GPU expects maliwddm's INF ($($g.inf))"
$dv = ([DateTime]$g.date).ToString('MM/dd/yyyy') + ',' + $g.version
Check ($line -like "*($dv;*") "the GPU expects its package DriverVer ($dv; $line)"

# 2 to 5. The boot check, simulated.
$stDir = Join-Path $tmp 'state'
function Reset-State([int]$retries) {
    if (Test-Path $stDir) { Remove-Item -Recurse -Force $stDir }
    New-Item -ItemType Directory -Path $stDir | Out-Null
    Copy-Item (Join-Path $pkg 'verify-bound.ps1') $stDir
    Copy-Item (Join-Path $pkg 'mark-reinstall.ps1') $stDir
    # expected.json naming the SD host as well: the boot check must not
    # mark it whatever it says.
    $e = Get-Content -LiteralPath $expPath -Raw | ConvertFrom-Json
    $e.devices = @($e.devices) + @(
        [pscustomobject]@{ id = $SD; name = 'SD'; dir = 'dwcmshc'; inf = 'dwcmshc.inf'; date = '2026-11-27'; version = '1.0.40.0' })
    Write-Json $e (Join-Path $stDir 'expected.json')
    "{ `"retries`": $retries, `"max`": 1 }" | Out-File (Join-Path $stDir 'state.json') -Encoding ascii
}
function Invoke-Verify($gpuBound, [string[]]$owners, $services = @{ dwcmshc = $newPath }, $pnp = $null, $ethBound = $null) {
    $x = $exp.devices | Where-Object { $_.id -eq $ETH }
    if ($null -eq $ethBound) { $ethBound = @{ inf = 'oem90.inf'; date = $x.date; version = $x.version; problem = 0 } }
    $s = $exp.devices | Where-Object { $_.id -eq $SAI }
    $devs = [ordered]@{}
    $devs[$GPU] = $gpuBound
    $devs[$SAI] = @{ inf = 'oem90.inf'; date = $s.date; version = $s.version; problem = 0 }
    $devs[$SD] = @{ inf = 'oem3.inf'; date = '2020-01-01'; version = '1.0.0.0'; problem = 0 }
    $devs[$ETH] = $ethBound
    $sj = @{ devices = $devs; owners = $owners; services = $services }
    if ($null -ne $pnp) { $sj['pnp'] = $pnp }
    Write-Json $sj (Join-Path $tmp 'sim.json')
    $r = & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $stDir 'verify-bound.ps1') -Simulate (Join-Path $tmp 'sim.json')
    $script:vrc = $LASTEXITCODE
    $r | ForEach-Object { Write-Host "  | $_" }
    $r
}
function Has($out, [string]$pat) { [bool]($out | Where-Object { $_ -like $pat }) }
$stale = @{ inf = 'oem71.inf'; date = '2026-11-27'; version = '5.59.40.53'; problem = 0 }
$user = @('S-1-5-18', 'S-1-5-90-0-1', 'S-1-5-21-111-222-333-1001')
$nobody = @('S-1-5-18', 'S-1-5-19', 'S-1-5-20', 'S-1-5-90-0-1', 'S-1-5-96-0-0')

Write-Host '--- 2. the GPU kept its old package, a user is signed in'
Reset-State 0
$r = Invoke-Verify $stale $user
Check ($vrc -eq 0) "exits 0 (got $vrc)"
Check (Has $r "WOULD mark for reinstall: $GPU") 're-marks the GPU'
$rt = @(Get-Content (Join-Path $stDir 'reinstall.txt') | Where-Object { $_.Trim() })
Check (($rt -join ' ') -eq $GPU) "reinstall.txt is the GPU only (got $($rt -join ' '))"
Check (Has $r "$SD (dwcmshc):*not re-marked") 'the SD host is not re-marked'
Check (Has $r "$ETH (dwc_eqos): done*") 'the Ethernet adapter is done'
Check (Has $r "$SAI (rk3xi2sbus): done*") 'the SAI bus is done'
Check (Has $r "$SAI1 (rk3xi2sbus): absent, marked at the install; still absent*") 'the absent SAI bus is reported as absent and marked'
Check (Has $r "service dwcmshc (dwcmshc): done, BINARY_PATH_NAME $newPath, from the*") 'the dwcmshc service is on the new image'
Check (Has $r 'WOULD register task rk3576-drivers-restart-notice*') 'tells the user at sign-in'
Check (Has $r 'WOULD tell the signed-in users now') 'tells the signed-in user now'
Check (-not (Has $r 'WOULD restart*')) 'does not restart'
Check (-not (Has $r 'WOULD delete task rk3576-drivers-verify')) 'keeps its task'
Check ([int](Get-Content (Join-Path $stDir 'state.json') -Raw | ConvertFrom-Json).retries -eq 1) 'counts the retry'

Write-Host '--- 3. the next boot, still not bound'
$r = Invoke-Verify $stale $user
Check (Has $r 'giving up:*') 'gives up'
Check (-not (Has $r 'WOULD mark*')) 'marks nothing'
Check (Has $r 'WOULD delete task rk3576-drivers-verify') 'removes its task'
Check (Has $r 'WOULD delete task rk3576-drivers-restart-notice') 'removes the sign-in notice'

Write-Host '--- 4. everything bound, the GPU on a newer package than expected'
Reset-State 0
# A day after the package's own date: a fixed date stops being newer once the package is built later
# (every run from 2026-11-29 on failed here, so the rolling release kept an 11-28 package).
$newer = @{ inf = 'oem99.inf'; date = ([DateTime]$g.date).AddDays(1).ToString('yyyy-MM-dd'); version = $g.version; problem = 0 }
$r = Invoke-Verify $newer $user
Check (Has $r 'every device took its new driver') 'all done'
Check (-not (Has $r 'WOULD mark*')) 'marks nothing'
Check (Has $r 'WOULD delete task rk3576-drivers-verify') 'removes its task'

Write-Host '--- 4b. everything bound, the GPU does not start'
Reset-State 0
$broken = $newer.Clone(); $broken.problem = 31
$r = Invoke-Verify $broken $user
Check (Has $r '*this does not start:*(error 31)*') 'says what does not start'
Check (Has $r 'WOULD tell the signed-in users what does not start') 'tells the user'
Check (-not (Has $r 'WOULD mark*')) 'marks nothing'
Check (Has $r 'WOULD delete task rk3576-drivers-verify') 'removes its task'
foreach ($p in 14, 22) { Reset-State 0; $broken.problem = $p; $r = Invoke-Verify $broken $user; Check (-not (Has $r '*this does not start:*')) "problem $p is no failure" }

Write-Host '--- 5. the GPU kept its old package, nobody signed in'
Reset-State 0
$r = Invoke-Verify $stale $nobody
Check (Has $r "WOULD mark for reinstall: $GPU") 're-marks the GPU'
Check (Has $r 'WOULD restart in 60 seconds') 'restarts by itself'
Check (-not (Has $r 'WOULD register task rk3576-drivers-restart-notice*')) 'no sign-in notice'

Write-Host '--- 7. the audio devices came back under other instance IDs, one on its old package'
Reset-State 0
$am = @($exp.match | Where-Object { $_.dir -eq 'csaudiork3x' })[0]
$AUD0 = 'CSAUDIO\RK&CLTR\0'
$AUDA = 'CSAUDIO\RK&CLTR\27D40000'
$AUDB = 'CSAUDIO\RK&CLTR\27D50000'
$e = Get-Content -LiteralPath (Join-Path $stDir 'expected.json') -Raw | ConvertFrom-Json
$e.devices = @($e.devices) + @([pscustomobject]@{ id = $AUD0; name = 'Audio'; dir = 'csaudiork3x'; inf = $am.inf; date = $am.date; version = $am.version })
Write-Json $e (Join-Path $stDir 'expected.json')
$s = $exp.devices | Where-Object { $_.id -eq $SAI }
$devs = [ordered]@{}
$devs[$GPU] = @{ inf = 'oem99.inf'; date = $g.date; version = $g.version; problem = 0 }
$devs[$SAI] = @{ inf = 'oem90.inf'; date = $s.date; version = $s.version; problem = 0; ids = @('ACPI\RKCP3004') }
$devs[$AUDA] = @{ inf = 'oem91.inf'; date = $am.date; version = $am.version; problem = 0; ids = @('CSAUDIO\RK&CLTR') }
$devs[$AUDB] = @{ inf = 'oem44.inf'; date = '2026-11-20'; version = '1.0.0.5'; problem = 0; ids = @('CSAUDIO\RK&CLTR') }
$devs[$SD] = @{ inf = 'oem3.inf'; date = '2020-01-01'; version = '1.0.0.0'; problem = 0; ids = @('ACPI\RKCPFE2C') }
Write-Json @{ devices = $devs; owners = $user } (Join-Path $tmp 'sim.json')
$r = & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $stDir 'verify-bound.ps1') -Simulate (Join-Path $tmp 'sim.json')
$r | ForEach-Object { Write-Host "  | $_" }
Check (Has $r "$AUD0 (csaudiork3x): absent*") 'the marked audio ID is absent'
Check (Has $r '2 other present device(s) matched*') 'finds the two audio devices by ID, nothing else'
Check (Has $r "$AUDA (csaudiork3x): done*") 'the audio device on the new package is done'
Check (Has $r "$AUDB (csaudiork3x):*NOT BOUND") 'the audio device on the old package is not bound'
Check (Has $r "WOULD mark for reinstall: $AUDB") 're-marks it'
$rt = @(Get-Content (Join-Path $stDir 'reinstall.txt') | Where-Object { $_.Trim() })
Check (($rt -join ' ') -eq $AUDB) "reinstall.txt is that audio device only (got $($rt -join ' '))"
Check (-not (Has $r 'every device took its new driver')) 'does not say every device took its new driver'

Write-Host '--- 8. the dwcmshc service is back on the old image'
Reset-State 0
$r = Invoke-Verify $newer $user @{ dwcmshc = $oldPath }
Check (Has $r "service dwcmshc (dwcmshc): BINARY_PATH_NAME is $oldPath, wants $newPath*") 'says the service is on the old image'
Check (Has $r 'WOULD log event (WARNING):*service(s) dwcmshc*') 'logs a warning'
Check (-not (Has $r 'WOULD mark*')) 'marks nothing'
$r = Invoke-Verify $newer $user @{}
Check (Has $r 'service dwcmshc (dwcmshc): not installed*') 'a missing service is reported'

Write-Host '--- 8b. sc qc doubles \SystemRoot\ on a boot-start driver'
# CM5-IO, Windows 11 23H2: dwcsdhc (BOOT_START) with ImagePath
# \SystemRoot\System32\DriverStore\... showed BINARY_PATH_NAME
# \SystemRoot\\SystemRoot\System32\..., on the image it was pointed at.
Reset-State 0
$rel = 'System32\DriverStore\FileRepository\dwcmshc.inf_arm64_1111222233334444\dwcmshc.sys'
$e = Get-Content -LiteralPath (Join-Path $stDir 'expected.json') -Raw | ConvertFrom-Json
foreach ($x in @($e.services)) { $x.image = "\SystemRoot\$rel" }
Write-Json $e (Join-Path $stDir 'expected.json')
foreach ($shown in "\SystemRoot\\SystemRoot\$rel", "\SystemRoot\$rel", $rel, "$env:SystemRoot\$rel") {
    $r = Invoke-Verify $newer $user @{ dwcmshc = $shown }
    Check (Has $r "service dwcmshc (dwcmshc): done, BINARY_PATH_NAME $shown, from the*") "BINARY_PATH_NAME $shown is the image it was pointed at"
    Check (-not (Has $r 'WOULD log event (WARNING):*service(s)*')) "and no warning for $shown"
}
$r = Invoke-Verify $newer $user @{ dwcmshc = "\SystemRoot\\SystemRoot\$($rel -replace '1111222233334444', '0000000000000000')" }
Check (Has $r 'service dwcmshc (dwcmshc): BINARY_PATH_NAME is *wants*') 'another package folder is still reported'

Write-Host '--- 9. the audio devices an older package left behind'
Check ([bool]($o | Where-Object { $_ -like 'audio: CSAUDIO\RK&CLTR\0 is not present, CSAUDIO\RK&CLTR\27D50000 replaced it on ACPI\RKCP3004\0: the boot check removes it and its 1 non-present endpoint(s)*' })) 'the plan names the replaced audio instance and its endpoint'
Check ([bool]($o | Where-Object { $_ -like 'audio: CSAUDIO\RK&CLTR\3&2186130&0&0 has an instance ID from before*' })) 'the plan names the present one under an old-style ID'
Check (-not ($o | Where-Object { $_ -like 'audio: CSAUDIO\RK&CLTR\27D50000*' })) 'the plan leaves the new one alone'
Check ($exp.audio -eq $true) 'expected.json asks for the audio clean-up'
Check ([bool]($o | Where-Object { $_ -like 'Follow-up check (would be set up): *removes the audio devices an older package left behind*' })) 'the follow-up line says so'
$A = 'CSAUDIO\RK&CLTR\'
$E = 'SWD\MMDEVAPI\{0.0.0.00000000}.'
$pnp = @(
    @{ id = "${A}2A610000"; present = $true; parent = $SAI1; index = 3 },
    @{ id = "${A}27D50000"; present = $true; parent = $SAI; index = 4 },
    @{ id = "${A}3&2186130&0&0"; present = $false; parent = $SAI1; index = 0 },
    @{ id = "${A}3&1FED4802&0&0"; present = $false; parent = $SAI; index = 2 },
    @{ id = "${A}9"; present = $false; parent = 'ACPI\RKCP3004\7' },
    @{ id = "${E}{0AA977BC}"; present = $false; parent = "${A}3&2186130&0&0" },
    @{ id = "${E}{5186EC7A}"; present = $false; parent = "${A}3&1fed4802&0&0" },
    @{ id = "${E}{12C42CAA}"; present = $false; parent = "${A}2A610000" },
    @{ id = "${E}{B0C61678}"; present = $false; parent = 'USB\VID_2C7C&PID_0125&MI_05\6&3679e751&0&0005' },
    @{ id = "${E}{11444085}"; present = $true; parent = "${A}27D50000"; name = 'Digital Output (5- Rockchip I2S Audio (WDM))' }
)
Reset-State 0
$r = Invoke-Verify $newer $user @{ dwcmshc = $newPath } $pnp
foreach ($x in "${E}{0AA977BC}", "${E}{5186EC7A}", "${A}3&2186130&0&0", "${A}3&1FED4802&0&0") {
    Check (Has $r "WOULD remove-device $x (not present,*") "removes $x"
}
foreach ($x in "${A}2A610000", "${A}27D50000", "${A}9", "${E}{12C42CAA}", "${E}{B0C61678}", "${E}{11444085}") {
    Check (-not (Has $r "WOULD remove-device $x *")) "does not remove $x"
}
Check (@($r | Where-Object { $_ -like 'WOULD remove-device *' }).Count -eq 4) 'removes four devices, no more'
Check (Has $r "WOULD set the endpoint name number of ${A}2A610000 from 3 to 0 *") 'the microphone SAI gets number 0'
Check (Has $r "WOULD set the endpoint name number of ${A}27D50000 from 4 to 1 *") 'the HDMI SAI gets number 1'
Check (Has $r "audio: endpoint Digital Output (5- Rockchip I2S Audio (WDM)) *") 'logs the present endpoint names'
Check (Has $r 'every device took its new driver') 'the driver check is unaffected'
$clean = @(
    @{ id = "${A}2A610000"; present = $true; parent = $SAI1; index = 0 },
    @{ id = "${A}27D50000"; present = $true; parent = $SAI; index = 1 },
    @{ id = "${E}{12C42CAA}"; present = $false; parent = "${A}2A610000" }
)
Reset-State 0
$r = Invoke-Verify $newer $user @{ dwcmshc = $newPath } $clean
Check (Has $r 'audio: 2 present, 0 not present; 0 left behind*') 'a clean board: nothing left behind'
Check (-not (Has $r 'WOULD remove-device*') -and -not (Has $r 'WOULD set the endpoint name number*')) 'and nothing changed'

Write-Host '--- 10. any other RK3588 board'
$G610 = 'ACPI\RKCP7410\0'
$NPU = 'ACPI\RKCP3588\0'
$good = @{ Arch = 'ARM64'; Admin = $true; SecureBoot = $false; TestSigning = $true; Cores = 'D05 D05 D05 D05 D0B D0B D0B D0B'; Gicd = 0xFE600000L }
$gpuDev = @{ Id = $G610; Name = 'GPU'; Ids = @('ACPI\RKCP7410'); Driver = $null; Service = '' }
$npuDev = @{ Id = $NPU; Name = 'NPU'; Ids = @('ACPI\RKCP3588'); Driver = $null; Service = '' }
function Invoke-R88($facts, $devs, [int]$build = 26300, [string]$out = '', [string]$id = 'rk3588', [string[]]$more = @()) {
    Write-Json $facts (Join-Path $tmp 'sys.json')
    Write-Json @($devs) (Join-Path $tmp 'r88dev.json')
    $a = @('-Board', $id, '-Plan', '-Build', $build, '-FakeSystem', (Join-Path $tmp 'sys.json'), '-FakeDevices', (Join-Path $tmp 'r88dev.json'))
    if ($out) { $a += '-ExpectedOut', $out }
    $a += $more
    $r = & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $pkg 'install-online.ps1') @a
    $script:prc = $LASTEXITCODE
    $r | ForEach-Object { Write-Host "  | $_" }
    $r
}
function With($h, [string]$k, $v) { $n = $h.Clone(); $n[$k] = $v; $n }
$r88Exp = Join-Path $tmp 'expected-r88.json'
$r = Invoke-R88 $good @($gpuDev, $npuDev) 26300 $r88Exp
Check ($prc -eq 0) "a board that is ready: exits 0 (got $prc)"
Check (-not (Has $r 'Would stop:*')) 'and nothing stops it'
Check (Has $r "    $G610 *: marked for reinstall") 'the GPU is marked'
Check (Has $r "    $NPU *: marked for reinstall") 'the NPU is marked'
Check ((Has $r 'rknpumcdm: would stage *') -and -not (Has $r 'rknpu-kmdf: would stage *')) 'one NPU driver, of the build'
Check (Has $r 'vdpu383: the firmware does not describe the video decoder*') 'says the video decoder is not described'
Check (Has $r 'maliwddm: would run install-gpu-firmware.ps1 *') 'fetches the GPU firmware'
Check (Has $r 'GPU temperature: known once the driver has started.*') 'the temperature is not known yet'
$r = Invoke-R88 $good @($gpuDev, $npuDev) 22631
Check ((Has $r 'rknpu-kmdf: would stage *') -and -not (Has $r 'rknpumcdm: would stage *')) 'below 24H2: the other NPU driver'
$r = Invoke-R88 (With $good 'Arch' 'AMD64') @($gpuDev)
Check (Has $r 'Would stop: This Windows is AMD64*') 'not ARM64: stops'
$r = Invoke-R88 (With $good 'Admin' $false) @($gpuDev)
Check (Has $r 'Would stop: Not an administrator*') 'not an administrator: stops'
$r = Invoke-R88 (With $good 'SecureBoot' $true) @($gpuDev)
Check (Has $r 'Would stop: Secure Boot is on*') 'Secure Boot on: stops'
$r = Invoke-R88 (With $good 'TestSigning' $false) @($gpuDev)
Check ((Has $r 'Would stop: Test signing is off*') -and (Has $r '*bcdedit /set testsigning on*')) 'test signing off: stops with the command'
$r = Invoke-R88 $good @($npuDev)
Check (Has $r 'Would stop: The firmware does not describe the GPU*RK3588-OTHER-BOARDS*') 'no GPU device: stops and points to the guide'
$r = Invoke-R88 $good @($gpuDev) 19045
Check (Has $r 'Would stop: Windows build 19045*') 'Windows 10: stops'
$foreign = @{ Inf = 'oem5.inf'; Date = '2020-01-01'; Version = '1.0.0.0' }
$r = Invoke-R88 $good @((With (With $gpuDev 'Service' 'othergpu') 'Driver' $foreign))
Check ((Has $r 'Would stop: The GPU already has another driver (othergpu, oem5.inf)*') -and (Has $r '*pnputil /delete-driver oem5.inf /uninstall*')) 'another GPU driver: stops'
$r = Invoke-R88 $good @($gpuDev, (With (With $npuDev 'Service' 'othernpu') 'Driver' $foreign))
Check ((Has $r 'rknpumcdm: left out, the NPU already has another driver (othernpu, oem5.inf)*') -and -not (Has $r 'rknpumcdm: would stage *') -and -not (Has $r 'Would stop:*')) 'another NPU driver: ours is left out, the rest goes on'
# The USB 2.0 hosts: ours where nothing drives them, left out next to
# worproject's driver, whose service is usbehci as well.
$ehciDev = @{ Id = 'ACPI\RKCP0D20\0'; Name = 'EHCI'; Ids = @('ACPI\RKCP0D20'); Driver = $null; Service = '' }
$ohciDev = @{ Id = 'ACPI\RKCP0D21\0'; Name = 'OHCI'; Ids = @('ACPI\RKCP0D21'); Driver = $null; Service = '' }
$r = Invoke-R88 $good @($gpuDev, $ehciDev, $ohciDev)
Check ((Has $r 'rkcp0d20-ehci: would stage *') -and (Has $r '    ACPI\RKCP0D20\0 *: marked for reinstall')) 'USB 2.0 host without a driver: ours, marked'
Check ((Has $r 'rkohci: would stage *') -and (Has $r '    ACPI\RKCP0D21\0 *: marked for reinstall')) 'USB 1.1 host: ours, marked'
$r = Invoke-R88 $good @($gpuDev, (With (With $ehciDev 'Service' 'usbehci') 'Driver' $foreign), $ohciDev)
Check ((Has $r 'rkcp0d20-ehci: left out, the USB 2.0 host already has another driver (usbehci, oem5.inf)*') -and -not (Has $r 'rkcp0d20-ehci: would stage *') -and (Has $r 'rkohci: would stage *')) "worproject's USB 2.0 driver stays, the USB 1.1 one goes in"
# The same on a board of its own (tspi4m).
'rkcp0d20-ehci', 'rkohci' | Out-File (Join-Path $pkg 'boards\ehci.txt') -Encoding ascii
foreach ($theirs in $true, $false) {
    $d = With (With $ehciDev 'Service' 'usbehci') 'Driver' $foreign
    if ($theirs) { $d = With $d 'InfText' 'ServiceBinary = %12%\usbehci_nointerlocked.sys' }
    Write-Json @($d, $ohciDev) (Join-Path $tmp 'ehci.json')
    $r = & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $pkg 'install-online.ps1') -Board ehci -Plan -Build 26300 -FakeDevices (Join-Path $tmp 'ehci.json')
    $r | ForEach-Object { Write-Host "  | $_" }
    Check ((Has $r 'rkcp0d20-ehci: would stage *') -ne $theirs -and (Has $r 'rkohci: would stage *')) "a board of its own, worproject's USB 2.0 driver there: $theirs"
}
$r = Invoke-R88 $good @($gpuDev, $ehciDev, $ohciDev) 22631
Check (-not (Has $r 'rkcp0d20-ehci: would stage *') -and (Has $r 'rkohci: would stage *')) 'below 24H2: no USB 2.0 driver'
. (Join-Path $pkg 'rk3588.ps1')
$usb = [pscustomobject]@{ Service = 'usbehci'; Inf = 'oem5.inf' }
Check ((Test-R88Ours $usb @('oem4.inf', 'oem5.inf')) -and -not (Test-R88Ours $usb @('oem4.inf')) -and -not (Test-R88Ours $usb @())) 'a second run knows its own usbehci by the INF'
$ours = With (With $gpuDev 'Service' 'maliwddm') 'Driver' $foreign
$r = Invoke-R88 (With $good 'Trace' @{ GpuClkR88TempValid = 0; GpuClkR88NoTemp = 1; TsadcMapped = 0 }) @($ours)
Check ((Has $r 'GPU temperature: NOT available*') -and -not (Has $r 'Would stop:*')) 'our older driver ran without a temperature: says so'
$r = Invoke-R88 (With (With $good 'Trace' @{ GpuClkR88TempValid = 1; TsadcMapped = 1 }) 'GpuClkR88' 0) @($ours)
Check ((Has $r 'GPU temperature: available.') -and (Has $r 'GpuClkR88 is 0:*reg delete*')) 'a GpuClkR88 of 0 left from the old guide is named'
$r = Invoke-R88 (With (With $good 'Trace' @{ GpuClkR88TempValid = 0; TsadcMapped = 0 }) 'GpuClkR88' 750) @($ours)
Check (Has $r 'GpuClkR88 is 750:*even without a temperature*') 'a clock set by hand without a temperature is named'

$xe = Get-Content -LiteralPath $r88Exp -Raw | ConvertFrom-Json
$xg = $xe.devices | Where-Object { $_.id -eq $G610 }
Check ($xe.board -eq 'rk3588' -and $xg.dir -eq 'maliwddm') 'expected.json is for rk3588'
foreach ($case in @(@{ t = @{ GpuClkR88TempValid = 0; GpuClkR88NoTemp = 1 }; want = 'GPU temperature: *stays at the clock the firmware set*'; tell = $true },
                    @{ t = @{ GpuClkR88TempValid = 1 }; want = 'GPU temperature: available'; tell = $false },
                    @{ t = $null; want = 'GPU temperature: maliwddm has not said*'; tell = $false })) {
    Reset-State 0
    Copy-Item -LiteralPath $r88Exp -Destination (Join-Path $stDir 'expected.json') -Force
    $devs = @{}
    foreach ($d in $xe.devices) { $devs[$d.id] = @{ inf = 'oem90.inf'; date = $d.date; version = $d.version; problem = 0 } }
    Write-Json @{ devices = $devs; owners = $user; trace = $case.t } (Join-Path $tmp 'sim.json')
    $r = & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $stDir 'verify-bound.ps1') -Simulate (Join-Path $tmp 'sim.json')
    $r | ForEach-Object { Write-Host "  | $_" }
    Check (Has $r $case.want) "the boot check says: $($case.want)"
    Check ((Has $r 'WOULD tell the signed-in users about the GPU temperature') -eq $case.tell) "and $(if ($case.tell) { 'tells' } else { 'does not bother' }) the user"
    Check (Has $r 'WOULD delete task rk3576-drivers-verify') 'and removes its task'
}

Write-Host '--- 10a. the board has to have the chip'
$chip = @{
    RK3566 = @{ Cores = 'D05 D05 D05 D05'; Gicd = 0xFD400000L }
    RK3576 = @{ Cores = 'D03 D03 D03 D03 D08 D08 D08 D08'; Gicd = 0x2A701000L }
    RK3588 = @{ Cores = 'D05 D05 D05 D05 D0B D0B D0B D0B'; Gicd = 0xFE600000L }
}
. (Join-Path $pkg 'chip.ps1')
$bad = @()
foreach ($b in $BoardChip.Keys) {
    foreach ($c in $chip.Keys) {
        $m = Get-ChipProblem $b ([pscustomobject]$chip[$c])
        if ([bool]$m -eq ($BoardChip[$b] -eq $c)) { $bad += "$b on $c" }
    }
}
Check (-not $bad.Count) "each of the $($BoardChip.Count) board ids goes on its own chip only ($($bad -join ', '))"
foreach ($c in @(
    @{ what = 'a PC'; f = @{ Cores = '? ? ? ?'; Gicd = 0 }; no = $true },
    @{ what = 'nothing could be read'; f = @{ Cores = ''; Gicd = 0 }; no = $true },
    @{ what = 'another ARM computer'; f = @{ Cores = 'D41 D41 D4B D4B'; Gicd = 0x17A00000L }; no = $true },
    @{ what = 'the same cores, another interrupt controller'; f = @{ Cores = 'D03 D03 D08 D08'; Gicd = 0x51A00000L }; no = $true },
    @{ what = 'the interrupt controller, other cores'; f = @{ Cores = 'D05 D0B'; Gicd = 0x2A701000L }; no = $true },
    @{ what = 'an RK3576 with only its small cores on'; f = @{ Cores = 'D03 D03 D03 D03'; Gicd = 0x2A701000L }; no = $false },
    @{ what = 'only the interrupt controller could be read'; f = @{ Cores = '?'; Gicd = 0x2A701000L }; no = $false },
    @{ what = 'only the cores could be read'; f = @{ Cores = 'D03 D08'; Gicd = 0 }; no = $false })) {
    Check ([bool](Get-ChipProblem 'cm5io' ([pscustomobject]$c.f)) -eq $c.no) "cm5io, $($c.what): $(if ($c.no) { 'stops' } else { 'goes on' })"
}
foreach ($c in @(@('tspi3m', 'RK3588', 'RK3576'), @('tspi4m', 'RK3576', 'RK3588'), @('rk3576', 'RK3588', 'RK3576'), @('rk3588', 'RK3576', 'RK3588'), @('tspi1m', 'RK3588', 'RK3566'), @('tspi3m', 'RK3576', $null))) {
    $f = @{ Arch = 'ARM64'; Admin = $true; SecureBoot = $false; TestSigning = $true } + $chip[$c[1]]
    $r = Invoke-R88 $f @($npuDev) 22631 '' $c[0]
    if ($c[2]) { Check (Has $r "Would stop: This computer has no $($c[2]), and the drivers of $($c[0]) are only for that chip: use the name of your own board. (cores: D0*; interrupt controller: 0x*)") "$($c[0]) on an $($c[1]): stops" }
    else { Check (-not (Has $r 'Would stop:*')) "$($c[0]) on an $($c[1]): goes on" }
}
# A MADT with a CPU interface (type 0xB, 80 bytes) before the distributor.
$madt = New-Object byte[] 148
$madt[44] = 0xB; $madt[45] = 80; $madt[124] = 0xC; $madt[125] = 24
[BitConverter]::GetBytes(0xFE600000L).CopyTo($madt, 132)
Check ((Read-MadtGicd $madt) -eq 0xFE600000L -and (Read-MadtGicd (New-Object byte[] 60)) -eq 0) 'reads the interrupt controller from a MADT'

Write-Host '--- 10b. any other RK3576 board'
$good88 = $good
$good = With (With $good 'Cores' $chip.RK3576.Cores) 'Gicd' $chip.RK3576.Gicd
$g52 = @{ Id = $GPU; Name = 'GPU'; Ids = @('ACPI\RKCP7402'); Driver = $null; Service = '' }
$sdDev = @{ Id = $SD; Name = 'SD'; Ids = @('ACPI\RKCPFE2C'); Driver = $null; Service = ''; Problem = 'CM_PROB_NONE' }
$ethDev = @{ Id = $ETH; Name = 'Ethernet'; Ids = @('ACPI\RKCP6543'); Driver = $null; Service = '' }
$r76Exp = Join-Path $tmp 'expected-r76.json'
$r = Invoke-R88 $good @($g52, $sdDev, $ethDev) 22631 $r76Exp 'rk3576'
Check ($prc -eq 0 -and -not (Has $r 'Would stop:*')) "a board that is ready: nothing stops it (exit $prc)"
Check ((Has $r "    $GPU *: marked for reinstall") -and (Has $r "    $ETH *: marked for reinstall")) 'the GPU and the Ethernet adapter are marked'
Check (Has $r "    $SD *not marked (SD/SDIO host*") 'the SD host is staged only'
Check (-not (Has $r '*GPU temperature*') -and -not (Has $r '*install-gpu-firmware*') -and -not (Has $r '*install-firmware.ps1*')) 'nothing of the RK3588, and no firmware to fetch'
Check ((Get-Content -LiteralPath $r76Exp -Raw | ConvertFrom-Json).board -eq 'rk3576') 'expected.json is for rk3576'
$r = Invoke-R88 $good @($g52) 19045 '' 'rk3576'
Check (-not (Has $r 'Would stop:*')) 'Windows 10: goes on'
$r = Invoke-R88 $good @($g52) 18363 '' 'rk3576'
Check (Has $r 'Would stop: Windows build 18363*19041*') 'before 19041: stops'
$r = Invoke-R88 $good @($gpuDev) 22631 '' 'rk3576'
Check (Has $r 'Would stop: The firmware does not describe the GPU (no device ACPI\RKCP7402)*edk2-rk3576*') 'an RK3588: stops'
$r = Invoke-R88 $good @($g52) 22631
Check (Has $r 'Would stop: The firmware does not describe the GPU (no device ACPI\RKCP7410)*') 'and rk3588 stops on an RK3576'
$r = Invoke-R88 (With (With $good 'TestSigning' $false) 'SecureBoot' $true) @($g52) 22631 '' 'rk3576'
Check ((Has $r 'Would stop: Secure Boot is on*') -and (Has $r 'Would stop: Test signing is off*')) 'Secure Boot on and test signing off: both are named'
$theirs = @{ Id = $CODEC; Name = 'Codec'; Ids = @('ACPI\RKCP8388'); Driver = $foreign; Service = 'othercodec' }
$ourOld = With (With $ethDev 'Driver' $foreign) 'Service' 'dwc_eqos'
$r = Invoke-R88 $good @($g52, $theirs, $ourOld) 22631 '' 'rk3576'
Check ((Has $r "es8323: left out, $CODEC already has another driver (othercodec, oem5.inf).") -and -not (Has $r 'es8323: would stage *')) "somebody else's driver stays"
Check (Has $r "    $ETH *: marked for reinstall") 'an older one of ours is updated'
$good = $good88

Write-Host '--- 10c. the GPU table'
. (Join-Path $pkg 'gputable.ps1')
# The tables of the package are put aside for made-up ones: first none, then
# one for the RK3576 and every combination of the RK3588's two parts.
$acpi = Join-Path $pkg 'acpi'
if (Test-Path $acpi) { Move-Item $acpi "$acpi.away" }
New-Item -ItemType Directory -Path $acpi | Out-Null
foreach ($c in @(@('rk3588', 'RK3588', 'RKCP7410'), @('rk3576', 'RK3576', 'RKCP7402'))) {
    $sys = $good + @{ Uses = @(); Table = $null; Hibernation = $false }
    $sys.Cores = $chip[$c[1]].Cores; $sys.Gicd = $chip[$c[1]].Gicd
    $r = Invoke-R88 $sys @($npuDev) 22631 '' $c[0] @('-GpuTable')
    Check ($prc -eq 2 -and (Has $r "This package has no GPU table for the $($c[1])*")) "no table for the $($c[1]): refused"
    $r = Invoke-R88 $sys @($npuDev) 22631 '' $c[0]
    Check ((Has $r "Would stop: The firmware does not describe the GPU (no device ACPI\$($c[2]))*") -and -not (Has $r '*/gputable*')) 'and not offered'
}
foreach ($n in 'rk3576-gpu', 'rk3588-gpu', 'rk3588-video', 'rk3588-gpu-video') { "made up: $n" | Out-File (Join-Path $acpi "$n.aml") -Encoding ascii }
$uses = @(@{ Id = 'ACPI\RKCP0D40\0'; Start = 0xFE2E0000L; Length = 0x10000 }, @{ Id = 'ACPI\PNP0D10\0'; Start = 0x23000000L; Length = 0x400000 })
$is88 = $good + @{ Uses = $uses; Table = $null; Hibernation = $false }
$is76 = With (With $is88 'Cores' $chip.RK3576.Cores) 'Gicd' $chip.RK3576.Gicd
function Invoke-Gt($facts, $devs, [string]$id = 'rk3588', [string]$out = '', [string[]]$more = @()) { Invoke-R88 $facts $devs 22631 $out $id (@('-GpuTable') + $more) }
$gtExp = Join-Path $tmp 'expected-gt.json'
$r = Invoke-Gt $is88 @($npuDev) 'rk3588' $gtExp
Check ((Has $r 'The GPU stays near 297 MHz *') -and (Has $r '*resets the board*Fit a heatsink.') -and (Has $r 'Keep hibernation and fast startup off*') -and (Has $r '*acpitabl.dat on the drive of Windows.')) 'says first what the table does not do'
Check ($prc -eq 0 -and -not (Has $r 'Would stop:*')) "an RK3588 without a GPU in its firmware: nothing stops it (exit $prc)"
Check ((Has $r 'GPU table: would copy acpi\rk3588-gpu-video.aml to System32\acpitabl.dat.') -and (Has $r 'maliwddm: would stage *') -and (Has $r 'Follow-up check (would be set up)*')) 'the driver and the table, and the check after the restart'
Check ((@((Get-Content -LiteralPath $gtExp -Raw | ConvertFrom-Json).gputable) -join ',') -eq 'gpu,video') 'expected.json says what the table has'
$vdec = @{ Id = 'ACPI\RKCP0381\0'; Name = 'Video'; Ids = @('ACPI\RKCP0381'); Driver = $null; Service = '' }
foreach ($c in @(@{ d = @($ethDev); no = ''; want = 'rk3588-gpu-video' }, @{ d = @($ethDev); no = 'video,'; want = 'rk3588-gpu' }, @{ d = @($ethDev); no = 'gpu'; want = 'rk3588-video' },
                 @{ d = @($gpuDev); no = ''; want = 'rk3588-video' }, @{ d = @($vdec); no = ''; want = 'rk3588-gpu' })) {
    $m = @(if ($c.no) { '-Without', $c.no })
    $r = Invoke-Gt $is88 $c.d 'rk3588' '' $m
    Check (-not (Has $r 'Would stop:*') -and (Has $r "GPU table: would copy acpi\$($c.want).aml *")) "firmware with $(@($c.d | ForEach-Object { $_.Name }) -join ', '), without '$($c.no)': $($c.want)"
}
foreach ($m in 'gpu,video', 'sound', 'npu') { $r = Invoke-Gt $is88 @($ethDev) 'rk3588' '' @('-Without', $m); Check ($prc -eq 2 -and -not (Has $r 'GPU table: would*')) "without '$m': refused" }
$r = Invoke-Gt $is76 @($sdDev) 'rk3576'
Check (-not (Has $r 'Would stop:*') -and (Has $r 'GPU table: would copy acpi\rk3576-gpu.aml *')) 'an RK3576 without a GPU in its firmware: the same with its table'
$r = Invoke-R88 $is88 @($npuDev) 22631
Check ((Has $r 'Would stop: The firmware does not describe the GPU*') -and (Has $r '*install.cmd /online rk3588 /gputable*') -and -not (Has $r 'GPU table: would*')) 'without the switch it stops, names the switch and writes nothing'
$ourHash = Get-GtHash (Join-Path $pkg 'acpi\rk3588-gpu.aml')
$hub = @{ Id = 'ACPI\XYZ0001\0'; Start = 0xFB1FF000L; Length = 0x1000 }
foreach ($c in @(
    @{ what = 'an RK3576 is no RK3588'; f = $is76; want = 'This computer has no RK3588,*(cores: D03*0x2A701000)' },
    @{ what = 'the same cores with another interrupt controller'; f = (With $is88 'Gicd' 0x12340000L); want = 'This computer has no RK3588,*' },
    @{ what = 'two cores less'; f = (With $is88 'Cores' 'D05 D05 D05 D05 D0B D0B'); want = 'It is not certain that this is an RK3588 with all its cores *' },
    @{ what = 'cores that were not read'; f = (With $is88 'Cores' ''); want = 'It is not certain *' },
    @{ what = 'one core that was not read'; f = (With $is88 'Cores' '? D05 D05 D05 D0B D0B D0B D0B'); want = 'It is not certain *' },
    @{ what = 'no interrupt controller in the MADT'; f = (With $is88 'Gicd' 0); want = 'It is not certain *' },
    @{ what = 'registers that were not read'; f = (With $is88 'Uses' $null); want = 'Windows does not say which device uses which registers*' },
    @{ what = 'another device on the GPU, whatever its name'; f = (With $is88 'Uses' ($uses + $hub)); want = 'The device ACPI\XYZ0001\0 already uses the registers*0xFB000000*' },
    @{ what = 'an acpitabl.dat of others'; f = (With $is88 'Table' 'AB12'); want = 'There is a *acpitabl.dat that is not from this package*' },
    @{ what = 'hibernation'; f = (With $is88 'Hibernation' $true); want = 'Hibernation is on*powercfg /h off*run this again.' },
    @{ what = 'test signing off'; f = (With $is88 'TestSigning' $false); want = 'Test signing is off*' },
    @{ what = 'Secure Boot'; f = (With $is88 'SecureBoot' $true); want = 'Secure Boot is on*' })) {
    $r = Invoke-Gt $c.f @($npuDev)
    Check ((Has $r "Would stop: $($c.want)") -and @($r | Where-Object { $_ -like 'Would stop:*' }).Count -eq 1) "refused: $($c.what)"
}
$r = Invoke-Gt (With $is76 'Uses' @(@{ Id = 'ACPI\XYZ0002\0'; Start = 0x27D00000L; Length = 0x3000 })) @($sdDev) 'rk3576'
Check (Has $r 'Would stop: The device ACPI\XYZ0002\0 already uses the registers*0x27D00000*') 'refused: another device on the display controller of the RK3576'
$r = Invoke-Gt $is88 @($gpuDev, $vdec)
Check (Has $r 'Would stop: The firmware describes all of this already (gpu, video)*') 'refused: the firmware has everything'
$r = Invoke-Gt $is76 @($g52) 'rk3576'
Check (Has $r 'Would stop: The firmware describes all of this already (gpu)*') 'refused: the firmware of an RK3576 has a GPU'
$r = Invoke-Gt (With $is88 'Uses' @(@{ Id = 'ACPI\XYZ0003\0'; Start = 0xFDC40000L; Length = 0x1000 })) @($ethDev) 'rk3588' '' @('-Without', 'video')
Check (-not (Has $r 'Would stop:*')) 'a device on the registers of a part that is left out does not matter'
$gt9 = With $gpuDev 'Id' 'ACPI\RKCP7410\9'
$r = Invoke-Gt (With (With $is88 'Table' $ourHash) 'Uses' ($uses + @{ Id = 'ACPI\RKCP7410\9'; Start = 0xFB000000L; Length = 0x200000 })) @($gt9)
Check (-not (Has $r 'Would stop:*') -and (Has $r 'The GPU comes from the table of this package*')) 'a second run with our table in place goes on'
$r = Invoke-Gt $is88 @($npuDev) $board
Check ($prc -eq 2) 'a board with a name has no such switch'
Check ((Get-GtFate 'AA' 'aa') -eq 'ours' -and (Get-GtFate 'AA' 'BB') -eq 'foreign' -and (Get-GtFate '' 'BB') -eq 'foreign' -and (Get-GtFate 'AA' $null) -eq 'gone') 'only the recorded file is removed'
# One interrupt and one memory range of 2 MiB at 0xFB000000.
$hex = '01000000' + '0F000000' + '00000000' + '01000100' + '02000000' + '02000000' + '7C0000007C000000FF00000000000000' + '03000000' + '000000FB000000000000200000000000'
$m = @(Read-GtResources $hex)
Check ($m.Count -eq 1 -and $m[0].Start -eq 0xFB000000L -and $m[0].Length -eq 0x200000) 'reads the memory of a BootConfig'
foreach ($c in @(@{ d = @('ACPI\RKCP7410\9'); t = @('gpu'); want = 'GPU: from the table *'; tell = $false }, @{ d = @('ACPI\RKCP7410\0'); t = @('gpu'); want = 'GPU: from the firmware, *may stay'; tell = $false },
                 @{ d = @('ACPI\RKCP7410\0'); t = @(); want = 'GPU: from the firmware, ACPI\RKCP7410\0'; tell = $false }, @{ d = @(); t = @(); want = 'GPU: none, neither *'; tell = $false },
                 @{ d = @(); t = @('gpu'); want = 'The GPU table is in Windows, but this is not there: GPU.*'; tell = $true },
                 @{ d = @('ACPI\RKCP7410\9', 'ACPI\RKCP0381\9'); t = @('gpu', 'video'); want = 'The GPU table is in Windows, but this is not there: AV1 decoder.*'; tell = $true })) {
    Reset-State 0
    Write-Json ([ordered]@{ package = 'x'; board = 'rk3588'; created = 'now'; gputable = $c.t; devices = @(); match = @(); services = @(); audio = $false }) (Join-Path $stDir 'expected.json')
    $devs = @{}
    foreach ($d in $c.d) { $devs[$d] = @{ inf = 'oem90.inf'; date = '2026-12-01'; version = '1.0.0.0'; problem = 0 } }
    Write-Json @{ devices = $devs; owners = $user } (Join-Path $tmp 'sim.json')
    $r = & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $stDir 'verify-bound.ps1') -Simulate (Join-Path $tmp 'sim.json')
    $r | ForEach-Object { Write-Host "  | $_" }
    Check ((Has $r $c.want) -and (Has $r 'WOULD tell the signed-in users about the GPU table') -eq $c.tell -and (Has $r 'WOULD delete task rk3576-drivers-verify')) "the boot check says: $($c.want)"
}

Write-Host '--- 10d. asked by a program: /window and /keep'
function Get-Said($r) { $l = @($r | Where-Object { $_ -like '##result *' }); if ($l.Count -eq 1) { $l[0].Substring(9) | ConvertFrom-Json } }
$rec = @{ format = 1; board = 'rk3588'; package = 'x'; hash = $ourHash; parts = @('gpu') }
$placed = (With (With $is88 'Table' $ourHash) 'Record' $rec)
foreach ($c in @(
    @{ what = 'another chip'; f = $is76; code = 'wrong_chip' },
    @{ what = 'cores that were not read'; f = (With $is88 'Cores' ''); code = 'chip_unsure' },
    @{ what = 'registers that were not read'; f = (With $is88 'Uses' $null); code = 'registers_unknown' },
    @{ what = 'a device on the registers'; f = (With $is88 'Uses' ($uses + $hub)); code = 'registers_used' },
    @{ what = 'a table of others'; f = (With $is88 'Table' 'AB12'); code = 'other_table' },
    @{ what = 'a table of others and hibernation'; f = (With (With $is88 'Table' 'AB12') 'Hibernation' $true); code = 'other_table,hibernation' },
    @{ what = 'Secure Boot, whatever test signing is'; f = (With (With $is88 'SecureBoot' $true) 'TestSigning' $false); code = 'secure_boot,test_signing' })) {
    $r = Invoke-Gt $c.f @($npuDev) 'rk3588' '' @('-Window'); $s = Get-Said $r
    Check ($s -and $s.state -eq 'refused' -and ($s.codes -join ',') -eq $c.code -and -not (Has $r 'Would turn*')) "$($c.what): refused, $($s.codes -join ',')"
}
$r = Invoke-R88 $is88 @($npuDev) 22631 '' 'rk3588' @('-Window'); $s = Get-Said $r
Check ($s.state -eq 'refused' -and ($s.codes -join ',') -eq 'no_gpu') 'no GPU and no table: no_gpu'
$r = Invoke-Gt (With $is88 'Hibernation' $true) @($npuDev) 'rk3588' '' @('-Window')
Check ((Has $r 'Would turn hibernation and fast startup off*') -and -not (Has $r 'Would stop:*') -and (Has $r 'GPU table: would copy*')) 'hibernation: is turned off, and it goes on'
$r = Invoke-Gt (With (With $is88 'Hibernation' $true) 'TestSigning' $false) @($npuDev) 'rk3588' '' @('-Window'); $s = Get-Said $r
Check ((Has $r 'Would turn test signing on*') -and $s.state -eq 'restart' -and -not (Has $r '*would stage*')) 'test signing off: is turned on, and nothing more before the restart'
$r = Invoke-Gt $is88 @($npuDev)
Check (-not (Has $r '##result*')) 'without /window there is no line for programs'
$gt9v = With $vdec 'Id' 'ACPI\RKCP0381\9'
foreach ($c in @(
    @{ what = 'no table before: none now'; f = $is88; d = @($gpuDev); want = '' },
    @{ what = 'our table: stays, with the part it had'; f = $placed; d = @($gt9); want = 'rk3588-gpu' },
    @{ what = 'a record without parts: by the devices'; f = (With $placed 'Record' @{ format = 1; board = 'rk3588'; package = 'x'; hash = $ourHash }); d = @($gt9, $gt9v); want = 'rk3588-gpu-video' },
    @{ what = 'the file is another one by now: not ours'; f = (With $is88 'Record' $rec); d = @($gpuDev); want = '' },
    @{ what = 'the firmware has a GPU by now'; f = $placed; d = @($gpuDev); want = '' })) {
    $r = Invoke-R88 $c.f $c.d 22631 '' 'rk3588' @('-Keep', '-Window')
    Check (-not (Has $r 'Would stop:*') -and $(if ($c.want) { Has $r "GPU table: would copy acpi\$($c.want).aml *" } else { -not (Has $r 'GPU table: would*') })) "/keep, $($c.what)"
}
$r = Invoke-R88 $good @($gpuDev) 22631 '' $board @('-Window')
Check ($prc -eq 2) 'a board with a name has neither'

Remove-Item -Recurse $acpi
if (Test-Path "$acpi.away") { Move-Item "$acpi.away" $acpi }

Write-Host '--- 11. a clock behind the certificates, an SD host without a driver'
$src = Join-Path $pkg 'install-online.ps1'
$ast = [System.Management.Automation.Language.Parser]::ParseFile($src, [ref]$null, [ref]$null)
# The log is there, empty, a second before its text: not "did not run".
foreach ($f in $ast.FindAll({ $args[0] -is [System.Management.Automation.Language.FunctionDefinitionAst] -and $args[0].Name -eq 'Wait-MarkLog' }, $true)) { Invoke-Expression $f.Extent.Text }
$wl = Join-Path ([IO.Path]::GetTempPath()) ('marklog-' + [guid]::NewGuid().ToString('N') + '.log')
New-Item -ItemType File -Path $wl | Out-Null
$job = Start-Job { param($p) Start-Sleep -Seconds 1; 'mark-reinstall' | Out-File $p -Encoding ascii; Start-Sleep -Seconds 1; 'done' | Out-File $p -Append -Encoding ascii } -ArgumentList $wl
$l = @(Wait-MarkLog $wl 60)
Check ($l.Count -eq 2 -and $l[-1] -eq 'done') 'an empty or half written log is waited for'
$job | Wait-Job | Remove-Job
Clear-Content $wl
Check ($null -eq (Wait-MarkLog $wl 1)) 'a log that stays empty counts as not run'
Remove-Item $wl
Check ($null -eq (Wait-MarkLog $wl 1)) 'and so does none'

foreach ($f in $ast.FindAll({ $args[0] -is [System.Management.Automation.Language.FunctionDefinitionAst] -and $args[0].Name -eq 'Repair-Clock' }, $true)) { Invoke-Expression $f.Extent.Text }
function Say([string]$t) { $script:said += $t; Write-Host "  | $t" }
$from = New-Object DateTime 2026, 12, 23, 9, 30, 0, ([DateTimeKind]::Utc)
$server = $from.AddDays(1)
foreach ($c in @(
    @{ what = 'a clock that is right is not touched'; days = 1; answer = $true; canSet = $true; ok = $true; asked = 0; set = 0; end = $from.AddDays(1) },
    @{ what = 'six days behind, a time server answers'; days = -6; answer = $true; canSet = $true; ok = $true; asked = 1; set = 0; end = $server },
    @{ what = 'six days behind, no answer: one minute after the signing'; days = -6; answer = $false; canSet = $true; ok = $true; asked = 1; set = 1; end = $from.AddMinutes(1) },
    @{ what = 'six days behind and the clock cannot be set'; days = -6; answer = $false; canSet = $false; ok = $false; asked = 1; set = 1; end = $from.AddDays(-6) })) {
    $script:clock = $from.AddDays($c.days); $script:asked = 0; $script:sets = 0; $script:said = @()
    $ok = Repair-Clock $from { $script:clock } `
        { $script:asked++; if ($c.answer) { $script:clock = $server } else { throw 'no answer' } } `
        { param($to) $script:sets++; if (-not $c.canSet) { throw 'not allowed' }; $script:clock = $to }
    Check ($ok -is [bool] -and $ok -eq $c.ok -and $asked -eq $c.asked -and $sets -eq $c.set -and $clock -eq $c.end) "$($c.what) ($ok, asked $asked, set $sets, $($clock.ToString('s')))"
}
if (Test-Path (Join-Path $pkg 'certs\*.cer')) {
    foreach ($c in @(@('2020-01-01T00:00:00Z', $true), @('2099-01-01T00:00:00Z', $false))) {
        $r = & powershell -NoProfile -ExecutionPolicy Bypass -File $src -Board $board -Plan -FakeDevices (Join-Path $tmp 'fake.json') -Build 22631 -FakeNow $c[0]
        Check (($LASTEXITCODE -eq 0) -and ([bool]($r | Where-Object { $_ -like 'The clock is behind the signing of these drivers*' }) -eq $c[1])) "plan at $($c[0]): $(if ($c[1]) { 'says' } else { 'says nothing' })"
    }
}
$bare = @(
    @{ Id = $SD; Name = 'SD'; Ids = @('ACPI\RKCPFE2C'); Driver = $null; Problem = 'CM_PROB_FAILED_INSTALL' },
    @{ Id = $SDIO; Name = 'SDIO'; Ids = @('ACPI\RKCPFE2D'); Driver = $null; Problem = 'CM_PROB_NONE' })
Write-Json $bare (Join-Path $tmp 'bare.json')
$r = & powershell -NoProfile -ExecutionPolicy Bypass -File $src -Board $board -Plan -FakeDevices (Join-Path $tmp 'bare.json') -FakeServices (Join-Path $tmp 'services.json') -FakeStore $store -Build 22631
Check ([bool]($r | Where-Object { $_ -like "    $SD *no driver*: marked for reinstall" })) 'an SD host without a driver (code 28) is marked'
Check ([bool]($r | Where-Object { $_ -like "    $SDIO *not marked (SD/SDIO host*" })) 'one that Windows does not report so is not'

Write-Host '--- 12. the Ethernet adapter after the restart'
$x = $exp.devices | Where-Object { $_.id -eq $ETH }
foreach ($c in @(
    @{ what = 'still on the old driver: marked again'; d = @{ inf = 'oem71.inf'; date = '2020-01-01'; version = '1.0.0.0'; problem = 0 }; back = $false; mark = $true },
    @{ what = 'no driver: back to the old package'; d = @{ inf = $null; date = $null; version = $null; problem = 28 }; back = $true; mark = $false },
    @{ what = 'stopped on the new driver: back to the old package'; d = @{ inf = 'oem90.inf'; date = $x.date; version = $x.version; problem = 10 }; back = $true; mark = $false },
    @{ what = 'disabled by the user: left alone'; d = @{ inf = 'oem90.inf'; date = $x.date; version = $x.version; problem = 22 }; back = $false; mark = $false })) {
    Reset-State 0
    $r = Invoke-Verify $newer $user @{ dwcmshc = $newPath } $null $c.d
    Check ((Has $r 'WOULD go back: pnputil /delete-driver*') -eq $c.back -and (Has $r "WOULD mark for reinstall: $ETH") -eq $c.mark) $c.what
    if ($c.back) { Check ((Has $r 'every device but the network adapter (dwc_eqos)*') -and (Has $r 'WOULD log event (WARNING):*network adapter did not start*')) '  and says so' }
}

Write-Host '--- 13. a storage host whose INF changed'
foreach ($f in $ast.FindAll({ $args[0] -is [System.Management.Automation.Language.FunctionDefinitionAst] -and $args[0].Name -in 'Remove-InfComment', 'Get-InfBody', 'Get-InfChange', 'Get-UndoScript' }, $true)) { Invoke-Expression $f.Extent.Text }
$inf = @('[Version]', 'DriverVer = 12/23/2026,1.15.48.2', '[Manufacturer]', '%P% = M,NTARM64.10.0...22000', '[M.NTARM64.10.0...22000]', '%D% = I,PCI\CC_010802',
         '[I.NT]', 'CopyFiles = C', '[C]', 'n.sys', '[I.NT.HW]', 'AddReg = H', '[H]', 'HKR, Interrupt Management\MessageSignaledInterruptProperties, MSISupported, 0x00010001, 1',
         '[I.NT.Services]', 'AddService = n,2,S', '[S]', 'StartType = 0 ; boot', 'ServiceBinary = %13%\n.sys', 'AddReg = R',
         '[R]', 'HKR, Parameters, IoTimeoutValue, 0x00010001, 30', '[Strings]', 'D = "NVMe"') -join "`n"
$fa = Join-Path $tmp 'a.inf'; $fb = Join-Path $tmp 'b.inf'
$inf | Out-File $fa -Encoding ascii
function Try-Inf([string]$from, [string]$to) {
    if (-not $inf.Contains($from)) { throw "the test INF has no $from" }
    $inf.Replace($from, $to) | Out-File $fb -Encoding Unicode
    Get-InfChange $fa $fb 'n'
}
$c = Try-Inf '1.15.48.2' '2.0.0.0'
Check (-not $c.Stop -and -not $c.Values.Count) 'DriverVer only: goes'
$c = Try-Inf 'CopyFiles = C' "CopyFiles = C`nFeatureScore = 80 ; before stornvme"
Check (-not $c.Stop -and -not $c.Values.Count) 'FeatureScore added (1.15.48.2 to now): goes'
$c = Try-Inf '"NVMe"' '"NVMe controller"'
Check (-not $c.Stop) 'another text: goes'
$c = Try-Inf 'IoTimeoutValue, 0x00010001, 30' "IoTimeoutValue, 0x00010001, 60`nHKR, Parameters\Queue, Depth, 0x00010003, 0xFFFFFFFF"
Check (-not $c.Stop -and $c.Values.Count -eq 2 -and $c.Values[0].Name -eq 'IoTimeoutValue' -and $c.Values[0].Value -eq 60 -and -not $c.Values[0].Keep -and
       $c.Values[1].Key -eq 'Parameters\Queue' -and $c.Values[1].Value -eq 4294967295 -and $c.Values[1].Keep) 'numbers under Parameters: go, and are written'
foreach ($t in @(@('MSISupported, 0x00010001, 1', 'MSISupported, 0x00010001, 0', 'an interrupt setting'), @('PCI\CC_010802', 'PCI\CC_010803', 'another ID'),
                 @('StartType = 0', 'StartType = 3', 'another start type'), @('Parameters, IoTimeoutValue', 'Parameters\Device, ReadOnly', "the user's Parameters\Device"),
                 @("`nn.sys", "`nn.sys`nm.sys", 'another file'), @('0x00010001, 30', '0x00000000, "30"', 'a text value'))) {
    $c = Try-Inf $t[0] $t[1]
    Check ([bool]$c.Stop) "$($t[2]): stays ($($c.Stop))"
}
$real = Join-Path $pkg 'drivers\rk3xnvme11\rk3xnvme11.inf'
if (Test-Path $real) {
    @(Get-Content $real) -notmatch '^\s*FeatureScore' -replace '^(\s*DriverVer\s*=).*$', '$1 12/23/2026,1.15.48.2' | Out-File $fa -Encoding ascii
    $c = Get-InfChange $fa $real 'rk3xnvme11'
    Check (-not $c.Stop -and -not $c.Values.Count) "the real rk3xnvme11.inf over 1.15.48.2: goes ($($c.Stop))"
}
$u = Get-UndoScript @([pscustomobject]@{ Service = 'n'; Previous = '\SystemRoot\x%y\n.sys' }) @([pscustomobject]@{ Service = 'n'; Key = 'Parameters'; Name = 'A'; Previous = $null }, [pscustomobject]@{ Service = 'n'; Key = 'Parameters'; Name = 'B'; Previous = 5 })
Check ((Has $u 'reg add "%S%\n" /v ImagePath /t REG_EXPAND_SZ /d "\SystemRoot\x%%y\n.sys" /f*') -and (Has $u 'reg delete "%S%\n\Parameters" /v "A" /f*') -and (Has $u 'reg add "%S%\n\Parameters" /v "B" /t REG_DWORD /d 5 /f*')) 'undo-storage.cmd puts the image and the numbers back'

Write-Host '--- 14. the same DriverVer on another file'
$gi = @(Get-ChildItem (Join-Path $pkg 'drivers\maliwddm') -Filter *.inf)[0]
$gl = $o | Where-Object { $_ -like 'maliwddm: would stage *' } | Select-Object -First 1
if ($gl -match '\((\d\d/\d\d/\d{4}),([\d.]+);') {
    $same = @{ Inf = 'oem71.inf'; Date = [DateTime]::ParseExact($Matches[1], 'MM/dd/yyyy', [Globalization.CultureInfo]::InvariantCulture).ToString('yyyy-MM-dd'); Version = $Matches[2] }
    Write-Json @(@{ Id = $GPU; Name = 'GPU'; Ids = @('ACPI\RKCP7402'); Driver = $same }) (Join-Path $tmp 'same.json')
    $gs = @(Get-ChildItem $gi.DirectoryName -Filter maliwddm.sys)[0].FullName
    foreach ($c in @(@($oldPath, $true), @($gs, $false))) {
        Write-Json @{ maliwddm = $c[0] } (Join-Path $tmp 'same-svc.json')
        $r = & powershell -NoProfile -ExecutionPolicy Bypass -File $src -Board $board -Plan -FakeDevices (Join-Path $tmp 'same.json') -FakeServices (Join-Path $tmp 'same-svc.json') -FakeStore $store -Build 22631
        Check ((Has $r 'Drivers that stay as they are:*maliwddm (another build with the same version*') -eq $c[1]) $(if ($c[1]) { 'another file: named in the last line' } else { 'the same file: up to date' })
    }
} else { Check $false "no DriverVer in: $gl" }

# Windows gives a driver date as midnight UTC in local time ("...Z" cast to
# a DateTime is the same). The scripts run in processes of their own, which
# see a zone that was just set.
function Test-Zone {
    [TimeZoneInfo]::ClearCachedData()
    $z = [TimeZoneInfo]::Local.Id
    Write-Host "--- 15. driver dates, time zone $z ($([TimeZoneInfo]::Local.BaseUtcOffset))"
    foreach ($f in 'install-online.ps1', 'verify-bound.ps1') {
        $a = [System.Management.Automation.Language.Parser]::ParseFile((Join-Path $pkg $f), [ref]$null, [ref]$null)
        foreach ($x in $a.FindAll({ $args[0] -is [System.Management.Automation.Language.FunctionDefinitionAst] -and $args[0].Name -eq 'Get-DriverDay' }, $true)) { Invoke-Expression $x.Extent.Text }
        $got = @([DateTime]'2026-12-23T00:00:00Z', [DateTime]'2026-06-23T00:00:00Z', '2026-12-23', (New-Object DateTime 2026, 12, 23)) | ForEach-Object { (Get-DriverDay $_).ToString('yyyy-MM-dd') }
        Check (($got -join ' ') -eq '2026-12-23 2026-06-23 2026-12-23 2026-12-23' -and $null -eq (Get-DriverDay $null)) "${f}: the day of the INF ($($got -join ' '))"
    }
    $utc = @{ Inf = 'oem71.inf'; Date = "$($same.Date)T00:00:00Z"; Version = $same.Version }
    Write-Json @(@{ Id = $GPU; Name = 'GPU'; Ids = @('ACPI\RKCP7402'); Driver = $utc }) (Join-Path $tmp 'zone.json')
    $r = & powershell -NoProfile -ExecutionPolicy Bypass -File $src -Board $board -Plan -FakeDevices (Join-Path $tmp 'zone.json') -Build 22631
    Check (Has $r "    $GPU *: up to date") 'the plan: a device on the package is up to date'
    Reset-State 0
    $x = $exp.devices | Where-Object { $_.id -eq $ETH }
    $r = Invoke-Verify @{ inf = 'oem99.inf'; date = "$($g.date)T00:00:00Z"; version = $g.version; problem = 0 } $user @{ dwcmshc = $newPath } $null `
        @{ inf = 'oem90.inf'; date = "$($x.date)T00:00:00Z"; version = $x.version; problem = 0 }
    Check ((Has $r "$GPU (maliwddm): done*") -and (Has $r "$ETH (dwc_eqos): done*") -and -not (Has $r 'WOULD mark*')) 'the boot check: both are done, nothing is marked'
}
Test-Zone

function Invoke-Live {
    $here = $pkg
    $src = Join-Path $pkg 'install-online.ps1'
    $tok = $null; $err = $null
    $ast = [System.Management.Automation.Language.Parser]::ParseFile($src, [ref]$tok, [ref]$err)
    $want = 'Test-Newer', 'Get-Expected', 'Set-AdminOnly', 'Register-Followup', 'Native', 'Invoke-MarkTask', 'Get-ServiceImage', 'Get-ServiceValue', 'Get-UndoScript'
    foreach ($f in $ast.FindAll({ $args[0] -is [System.Management.Automation.Language.FunctionDefinitionAst] }, $true)) {
        if ($want -contains $f.Name) { Invoke-Expression $f.Extent.Text }
    }
    $Sys = Join-Path $env:SystemRoot 'System32'
    $FakeServices = $null
    $FakeStore = $null
    $state = Join-Path $env:ProgramData 'RK3576\drivers'
    $VerifyTask = 'rk3576-drivers-verify'
    $pkgVer = 'live-test'
    $Board = 'test'
    $dev = Get-PnpDevice -PresentOnly | Where-Object {
        $_.InstanceId -like 'ROOT\*' -and (Get-PnpDeviceProperty -InstanceId $_.InstanceId -KeyName DEVPKEY_Device_DriverInfPath -ErrorAction SilentlyContinue).Data
    } | Select-Object -First 1
    Check ([bool]$dev) "a present device with a driver ($($dev.InstanceId))"
    $absent = 'ACPI\RKCP9999\0'
    $mark = New-Object System.Collections.ArrayList
    [void]$mark.Add($dev.InstanceId); [void]$mark.Add($absent)
    $expect = @{}
    $expect[$dev.InstanceId] = [pscustomobject]@{ Id = $dev.InstanceId; Name = 'stale'; Dir = 'livetest'; Inf = 'livetest.inf'; Date = (Get-Date '2099-01-01'); Version = [version]'1.0.0.0' }
    $expect[$absent] = [pscustomobject]@{ Id = $absent; Name = 'absent'; Dir = 'livetest'; Inf = 'livetest.inf'; Date = (Get-Date '2099-01-01'); Version = [version]'1.0.0.0' }
    $script:absent = @{}
    $script:absent[$absent] = $true

    # A service image set as SYSTEM through images.txt, as install-online.ps1 does.
    $svc = 'rk3576-livetest'
    $lw = Join-Path $env:SystemRoot ('Temp\rk3576-livetest-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
    New-Item -ItemType Directory -Path (Join-Path $lw 'store') | Out-Null
    $oldImg = Join-Path $lw 'old.sys'
    $newImg = Join-Path $lw 'store\rk3576-livetest.sys'
    'new' | Out-File $newImg -Encoding ascii
    & sc.exe create $svc type= kernel start= disabled binPath= $oldImg | Out-Host
    Check ($LASTEXITCODE -eq 0) "made the service $svc"
    # sc stores a drive path as \??\C:\...: compare against what it stored.
    $oldStored = Get-ServiceImage $svc
    Copy-Item (Join-Path $pkg 'mark-reinstall.ps1') $lw
    "$svc`t$newImg" | Out-File (Join-Path $lw 'images.txt') -Encoding ascii
    "$svc`tParameters\PnpInterface`t5`t1", "$svc`tParameters`tBig`t4294967295" | Out-File (Join-Path $lw 'values.txt') -Encoding ascii
    $ml = Invoke-MarkTask $lw
    $ml | ForEach-Object { Write-Host "  | $_" }
    Check ([bool]($ml | Where-Object { $_ -like "$svc  ImagePath $oldStored -> $newImg" })) 'mark-reinstall.ps1 set the ImagePath as SYSTEM'
    Check ((Get-ServiceImage $svc) -eq $newImg) 'Get-ServiceImage reads it back'
    $Plan = $false
    Check ((Get-ServiceValue $svc 'Parameters\PnpInterface' '5') -eq 1 -and (Get-ServiceValue $svc 'Parameters' 'Big') -eq 4294967295) 'and set the two numbers of values.txt'
    # undo-storage.cmd on a stand-in Windows made of this service's key
    $uw = Join-Path $lw 'w'
    New-Item -ItemType Directory -Path "$uw\Windows\System32\config" | Out-Null
    & reg.exe add 'HKLM\SOFTWARE\rkundo\Select' /v Current /t REG_DWORD /d 2 /f | Out-Null
    & reg.exe copy "HKLM\SYSTEM\CurrentControlSet\Services\$svc" "HKLM\SOFTWARE\rkundo\ControlSet002\Services\$svc" /s /f | Out-Null
    & reg.exe save HKLM\SOFTWARE\rkundo "$uw\Windows\System32\config\SYSTEM" /y | Out-Null
    & reg.exe delete HKLM\SOFTWARE\rkundo /f | Out-Null
    Get-UndoScript @([pscustomobject]@{ Service = $svc; Previous = $oldStored }) @(
        [pscustomobject]@{ Service = $svc; Key = 'Parameters'; Name = 'Big'; Previous = $null },
        [pscustomobject]@{ Service = $svc; Key = 'Parameters\PnpInterface'; Name = '5'; Previous = 7 }) | Out-File (Join-Path $lw 'undo-storage.cmd') -Encoding ascii
    & cmd.exe /c "$lw\undo-storage.cmd $uw" | Out-Host
    Check ($LASTEXITCODE -eq 0) "undo-storage.cmd exits 0 ($LASTEXITCODE)"
    & reg.exe load HKLM\RKCHK "$uw\Windows\System32\config\SYSTEM" | Out-Null
    $q = (& reg.exe query "HKLM\RKCHK\ControlSet002\Services\$svc" /s) -join "`n"
    & reg.exe unload HKLM\RKCHK | Out-Null
    Check ($q.Contains($oldStored) -and -not $q.Contains($newImg) -and $q -match '(?m)^\s+5\s+REG_DWORD\s+0x7\s*$' -and $q -notmatch 'Big') 'the hive has the old image and the old numbers'
    $kind = (Get-Item -LiteralPath "HKLM:\SYSTEM\CurrentControlSet\Services\$svc").GetValueKind('ImagePath')
    Check ($kind -eq 'ExpandString') "it is REG_EXPAND_SZ ($kind)"
    $script:svcExpect = @([ordered]@{ service = $svc; dir = 'livetest'; inf = 'livetest.inf'; image = $newImg; previous = $oldImg; date = '2099-01-01'; version = '1.0.0.0' })
    Register-Followup
    $le = Get-Content -LiteralPath (Join-Path $state 'expected.json') -Raw | ConvertFrom-Json
    Check ((@($le.services).Count -eq 1) -and ($le.devices | Where-Object { $_.id -eq $absent }).absent) 'expected.json has the service and the absent device'

    $acl = Get-Acl -LiteralPath $state
    $sids = @($acl.Access | ForEach-Object { $_.IdentityReference.Translate([System.Security.Principal.SecurityIdentifier]).Value } | Sort-Object -Unique)
    Check ($acl.AreAccessRulesProtected) 'the folder does not inherit'
    Check (($sids -join ' ') -eq 'S-1-5-18 S-1-5-32-544 S-1-5-32-545') "the folder grants SYSTEM, Administrators, Users only (got $($sids -join ' '))"
    $users = @($acl.Access | Where-Object { $_.IdentityReference.Translate([System.Security.Principal.SecurityIdentifier]).Value -eq 'S-1-5-32-545' })
    Check (-not ($users | Where-Object { $_.FileSystemRights -band [System.Security.AccessControl.FileSystemRights]'WriteData, AppendData, Delete' })) 'Users may not write'
    Check ($acl.GetOwner([System.Security.Principal.SecurityIdentifier]).Value -eq 'S-1-5-32-544') 'Administrators own it'
    foreach ($f in 'verify-bound.ps1', 'mark-reinstall.ps1', 'expected.json', 'state.json') { Check (Test-Path (Join-Path $state $f)) "$f is in it" }
    $t = Get-ScheduledTask -TaskName $VerifyTask
    Check ($t.Principal.UserId -match 'SYSTEM') "the task runs as SYSTEM ($($t.Principal.UserId))"
    Check ($t.Triggers[0].CimClass.CimClassName -eq 'MSFT_TaskBootTrigger' -and $t.Triggers[0].Delay -eq 'PT2M') "it starts 2 minutes after boot ($($t.Triggers[0].CimClass.CimClassName) $($t.Triggers[0].Delay))"

    function Start-Verify {
        $l = Join-Path $state 'verify-bound.log'
        $before = if (Test-Path $l) { @(Get-Content $l).Count } else { 0 }
        Start-ScheduledTask -TaskName $VerifyTask
        for ($n = 0; $n -lt 300; $n++) {
            Start-Sleep -Seconds 2
            if ((Test-Path $l) -and @(Get-Content $l).Count -gt $before -and (Get-ScheduledTask -TaskName $VerifyTask -ErrorAction SilentlyContinue).State -ne 'Running') { break }
        }
        $r = @(Get-Content $l | Select-Object -Skip $before)
        $r | ForEach-Object { Write-Host "  | $_" }
        $r
    }
    Write-Host '--- 6a. live, first boot check'
    $r = Start-Verify
    Check (Has $r "$($dev.InstanceId) (livetest):*NOT BOUND") 'the stale device is not bound'
    Check (Has $r "$absent (livetest): absent, marked at the install*") 'the absent device is skipped, said to be marked'
    Check (Has $r "service $svc (livetest): done, BINARY_PATH_NAME $newImg, from the*") 'sc qc shows the new image'
    Check (Has $r "  $($dev.InstanceId)  ConfigFlags*") 'mark-reinstall.ps1 ran as SYSTEM'
    $cf = [int](Get-ItemProperty -LiteralPath "HKLM:\SYSTEM\CurrentControlSet\Enum\$($dev.InstanceId)" -Name ConfigFlags).ConfigFlags
    Check ([bool]($cf -band 0x20)) ('the reinstall bit is set (0x{0:x8})' -f $cf)
    Check (Has $r 'a user is signed in*') 'the runner account counts as signed in'
    Check (-not (Has $r '*failed:*')) 'no step failed'
    $nt = Get-ScheduledTask -TaskName 'rk3576-drivers-restart-notice' -ErrorAction SilentlyContinue
    Check ($nt -and $nt.Principal.GroupId -match 'S-1-5-32-545|Users') "the sign-in notice is for Users ($($nt.Principal.GroupId))"
    Check ([bool](Get-ScheduledTask -TaskName $VerifyTask -ErrorAction SilentlyContinue)) 'the task stays for the next boot'
    $ev = Get-EventLog -LogName Application -Source 'RK3576-drivers' -Newest 1 -ErrorAction SilentlyContinue
    Check ($ev -and $ev.Message -like '*marked again*') 'the Application log has it'
    Write-Host '--- 6b. live, second boot check, the service set back'
    & sc.exe config $svc binPath= $oldImg | Out-Host
    $r = Start-Verify
    Check (Has $r "service $svc (livetest): BINARY_PATH_NAME is $oldStored, wants $newImg*") 'reports the service off its image'
    Check (Has $r 'giving up:*') 'gives up'
    Check (-not (Get-ScheduledTask -TaskName $VerifyTask -ErrorAction SilentlyContinue)) 'the task is gone'
    Check (-not (Get-ScheduledTask -TaskName 'rk3576-drivers-restart-notice' -ErrorAction SilentlyContinue)) 'the sign-in notice is gone'
    & sc.exe delete $svc | Out-Null
    Remove-Item -Recurse -Force $lw -ErrorAction SilentlyContinue

    $zone = (& tzutil.exe /g)
    try {
        foreach ($z in 'Pacific Standard Time', 'China Standard Time') {
            & tzutil.exe /s $z
            Check ((& tzutil.exe /g) -eq $z) "the time zone is $z"
            Test-Zone
        }
    } finally { & tzutil.exe /s $zone; [TimeZoneInfo]::ClearCachedData() }

    Write-Host '--- 6c. live, the endpoint name number'
    $vb = [System.Management.Automation.Language.Parser]::ParseFile((Join-Path $pkg 'verify-bound.ps1'), [ref]$tok, [ref]$err)
    foreach ($f in $vb.FindAll({ $args[0] -is [System.Management.Automation.Language.FunctionDefinitionAst] }, $true)) {
        if ($f.Name -eq 'Set-NameIndex') { Invoke-Expression $f.Extent.Text }
    }
    $nk = '{B3F8FA53-0004-438E-9003-51A46E139BFC} 7'
    foreach ($v in 5, 0) {
        Set-NameIndex $dev.InstanceId $v
        $p = Get-PnpDeviceProperty -InstanceId $dev.InstanceId -KeyName $nk
        Check ($p.Type -eq 'UInt32' -and [int]$p.Data -eq $v) "Set-NameIndex $v on $($dev.InstanceId) reads back ($($p.Type) $($p.Data))"
    }
}
if ($Live) { Invoke-Live }

Remove-Item -Recurse -Force $tmp
if ($fails) { Write-Host "$fails check(s) failed."; exit 1 }
Write-Host 'all checks passed'
exit 0
