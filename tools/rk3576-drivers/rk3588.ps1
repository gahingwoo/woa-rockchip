# rk3588.ps1 - what install-online.ps1 -Board rk3588 and uninstall-online.ps1
# share. Dot-sourced by both; does nothing by itself. -Board rk3576 uses the
# checks too (Get-GenericProblems), and none of the rest.
#
# rk3588 is any RK3588 or RK3588S board, so unlike the other board ids
# nothing is known about its firmware or what else is installed. Before it
# changes anything the install checks (Get-GenericProblems):
#   - ARM64, Windows 11, administrator, Secure Boot off, test signing on in
#     the running Windows (it prints the command, it never runs it);
#   - the firmware describes the GPU (ACPI\RKCP7410 is present);
#   - no other GPU driver is on that device.
# And it records what it adds, so that install.cmd /uninstall rk3588 removes
# that and nothing else: %ProgramData%\RK3576\rk3588\installed.json, in a
# folder only administrators can write to.
#   packages  the oemNN.inf names pnputil gave, with the INF's SHA-256: a
#             package that was in the DriverStore before is not recorded,
#             and a number that belongs to another INF by then is not removed
#   certs     the certificates that were not in the store before
#   files     System32 files as they were before (mali_csffw.bin,
#             OpenCL.dll), with a copy of the ones that existed
#   preemption  GraphicsDrivers\Scheduler EnablePreemption before
#             maliwddm.inf sets it to 0
#   folders   the log folders in %SystemRoot%\Temp
#
# Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
# SPDX-License-Identifier: GPL-2.0-only

$R88State = Join-Path $env:ProgramData 'RK3576\rk3588'
$R88File = Join-Path $R88State 'installed.json'
$R88Guide = 'https://github.com/gahingwoo/wddm-mali/blob/main/docs/RK3588-OTHER-BOARDS.md'
$R88Gpu = 'ACPI\RKCP7410'
# The two board ids that stand for any board of a SoC: the first build its
# drivers are for, its GPU, and what to do when the firmware has none.
$Generic = @{
    'rk3588' = @{ Soc = 'RK3588'; From = 22000; Gpu = $R88Gpu
        NoGpu = "Use an edk2-rk3588 build with the GPU switched on for your board, with `"Config Table Mode`" set to ACPI or Both in its setup: $R88Guide" }
    'rk3576' = @{ Soc = 'RK3576'; From = 19041; Gpu = 'ACPI\RKCP7402'
        NoGpu = 'These drivers need firmware built from edk2-rk3576, with ACPI and the GPU switched on in its setup: https://github.com/gahingwoo/edk2-rk3576' }
}
$R88Scheduler = 'HKLM:\SYSTEM\CurrentControlSet\Control\GraphicsDrivers\Scheduler'
# The devices of each driver and the services that are ours. A device with
# another driver keeps it: the install stops for the GPU and leaves the
# driver out for the others.
$R88Devices = @{
    'maliwddm'   = @{ Ids = @('ACPI\RKCP7410'); What = 'GPU' }
    'vdpu383'    = @{ Ids = @('ACPI\RKCP0381', 'ACPI\RKCP0981'); What = 'video decoder' }
    'rknpumcdm'  = @{ Ids = @('ACPI\RKCP3588'); What = 'NPU' }
    'rknpu-kmdf' = @{ Ids = @('ACPI\RKCP3588'); What = 'NPU' }
    'rkcp0d20-ehci' = @{ Ids = @('ACPI\RKCP0D20'); What = 'USB 2.0 host' }
    'rkohci'     = @{ Ids = @('ACPI\RKCP0D21'); What = 'USB 1.1 host' }
}
# Not usbehci, the service of rkcp0d20-ehci: worproject's driver has the same
# name. Test-R88Ours tells them apart by the INF.
$R88Services = @('maliwddm', 'vdpu383', 'rknpumcdm', 'rknpu', 'rkohci', 'BasicDisplay')

# Is the driver of this device ours? $dev: Service and Inf; $names: the
# oemNN.inf names a run before this one recorded.
function Test-R88Ours($dev, [string[]]$names) {
    (-not $dev.Service) -or ($R88Services -contains $dev.Service) -or ($dev.Inf -and $names -contains $dev.Inf)
}

# Test signing in the running Windows: NtQuerySystemInformation,
# SystemCodeIntegrityInformation (103), CODEINTEGRITY_OPTION_TESTSIGN (2).
# Not bcdedit: its Yes and No are translated, and it shows the next boot.
# When the call is refused (the x86 PowerShell of Windows 10 on Arm may not
# get it), the options the loader started this Windows with say the same.
function Test-R88TestSigning {
    try { return Get-R88CiOption } catch { }
    $o = Get-ItemProperty 'HKLM:\SYSTEM\CurrentControlSet\Control' -Name SystemStartOptions -ErrorAction SilentlyContinue
    return [bool]($o -and $o.SystemStartOptions -match '(^|\s)TESTSIGNING(\s|$)')
}
function Get-R88CiOption {
    if (-not ('Rk3576.Ci' -as [type])) {
        Add-Type -Namespace Rk3576 -Name Ci -MemberDefinition '[DllImport("ntdll.dll")] public static extern int NtQuerySystemInformation(int cls, uint[] buf, int len, out int ret);'
    }
    $buf = [uint32[]]@(8, 0)
    $ret = 0
    $r = [Rk3576.Ci]::NtQuerySystemInformation(103, $buf, 8, [ref]$ret)
    if ($r -ne 0) { throw ('SystemCodeIntegrityInformation: 0x{0:x8}' -f $r) }
    return [bool]($buf[1] -band 2)
}

# The facts the checks need, of this Windows. A test hands in made-up ones.
function Get-R88System {
    $env64 = Get-ItemProperty 'HKLM:\SYSTEM\CurrentControlSet\Control\Session Manager\Environment'
    $sb = Get-ItemProperty 'HKLM:\SYSTEM\CurrentControlSet\Control\SecureBoot\State' -ErrorAction SilentlyContinue
    $me = New-Object Security.Principal.WindowsPrincipal ([Security.Principal.WindowsIdentity]::GetCurrent())
    [pscustomobject]@{
        Arch        = $env64.PROCESSOR_ARCHITECTURE
        Admin       = $me.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
        SecureBoot  = [bool]($sb -and $sb.UEFISecureBootEnabled -eq 1)
        TestSigning = Test-R88TestSigning
    }
}

# A text with a short name for programs (Code), which never changes.
function New-Problem([string]$code, [string]$text) { $text | Add-Member -NotePropertyName Code -NotePropertyValue $code -PassThru }

# The last line for a program that ran this with /window: what became of it.
# state   done (restart Windows), restart (restart, then run the same again),
#         refused (nothing was changed), failed (/uninstall takes out what is in)
# codes   why, the names of New-Problem; parts: what the table has
function Get-ResultLine([string]$board, [string]$state, [string[]]$codes, [string[]]$parts) {
    $o = [ordered]@{ format = 1; board = $board; state = $state; codes = @($codes | Where-Object { $_ }); table = @($parts | Where-Object { $_ }) }
    '##result ' + (ConvertTo-Json -InputObject $o -Compress)
}

# What stops the install, each with what to do about it; empty when nothing.
# $g: the board id's line in $Generic; $gpu: its present GPU device (Id,
# Service, Inf) or $null; $table: the GPU comes with gputable.ps1, so none has
# to be there; $offer: the package has a table for this chip.
function Get-GenericProblems($g, $facts, [int]$build, $gpu, [bool]$table = $false, [bool]$offer = $false) {
    if ($facts.Arch -ne 'ARM64') { return @(New-Problem 'not_arm64' "This Windows is $($facts.Arch), not ARM64: these drivers are for an $($g.Soc) board.") }
    $p = @()
    if (-not $facts.Admin) { $p += New-Problem 'not_admin' 'Not an administrator. Open the command prompt with "Run as administrator".' }
    if ($build -lt $g.From) { $p += New-Problem 'windows_old' "Windows build ${build}: the $($g.Soc) GPU driver needs $(if ($g.From -ge 22000) { 'Windows 11' } else { "build $($g.From) or later" })." }
    if ($facts.SecureBoot) { $p += New-Problem 'secure_boot' 'Secure Boot is on, so Windows refuses test-signed drivers. Turn it off in the firmware setup, then run this again.' }
    if (-not $facts.TestSigning) {
        $p += New-Problem 'test_signing' ("Test signing is off, so Windows refuses these drivers. Turn it on and restart, then run this again:`r`n" +
              "      bcdedit /set testsigning on`r`n      shutdown /r /t 0")
    }
    if (-not $gpu) {
        if (-not $table) {
            $t = "The firmware does not describe the GPU (no device $($g.Gpu)), so the driver has nothing to start on. $($g.NoGpu)"
            if ($offer) {
                $t += "`r`n    When there is no such firmware for your board, Windows can get the GPU from a table of this package (README.md, `"A firmware without the GPU`"):`r`n" +
                          "      install.cmd /online $($g.Soc.ToLowerInvariant()) /gputable"
            }
            $p += New-Problem 'no_gpu' $t
        }
    } elseif ($gpu.Service -and $R88Services -notcontains $gpu.Service) {
        $p += New-Problem 'other_gpu_driver' ("The GPU already has another driver ($($gpu.Service), $($gpu.Inf)). Remove it and restart, then run this again:`r`n" +
              "      pnputil /delete-driver $($gpu.Inf) /uninstall`r`n      shutdown /r /t 0")
    }
    return $p
}

# What maliwddm's trace of its last start says about the GPU temperature.
# $trace: the values under Device Parameters\maliwddm, $null before the
# first start; $clk: GpuClkR88 when set. The driver keeps the firmware's
# clock by itself without a temperature, but obeys an explicit GpuClkR88
# (wddm-mali r88dvfs_calc.h, MwR88StartMhz).
function Get-R88TempNote($trace, $clk, [string]$gpuId) {
    $t = $null
    foreach ($n in 'GpuClkR88TempValid', 'TsadcMapped') {
        if ($null -eq $t -and $trace -and $trace.PSObject.Properties[$n]) { $t = [int]$trace.$n }
    }
    $key = "HKLM\SYSTEM\CurrentControlSet\Enum\$gpuId\Device Parameters"
    if ($null -eq $t) {
        'GPU temperature: known once the driver has started. Without one (firmware that does not start the TSADC) the driver keeps the firmware''s GPU clock; the check after the restart tells you.'
    } elseif ($t) {
        'GPU temperature: available.'
    } else {
        'GPU temperature: NOT available, the firmware does not start the temperature sensor (TSADC). The driver keeps the firmware''s GPU clock (300 MHz with edk2-rk3588) instead of 750 MHz.'
    }
    if ($null -ne $clk -and [int]$clk -eq 0) {
        "GpuClkR88 is 0: the GPU stays at the firmware's clock. This driver no longer needs that; to let it choose: reg delete `"$key`" /v GpuClkR88 /f"
    } elseif ($null -ne $clk -and $t -ne 1) {
        "GpuClkR88 is ${clk}: the driver sets that clock even without a temperature to protect the GPU. To let it choose: reg delete `"$key`" /v GpuClkR88 /f"
    }
}

# The folder is trusted only when an administrator or SYSTEM owns it: a user
# can create folders in %ProgramData%.
function Test-R88State {
    if (-not (Test-Path -LiteralPath $R88State)) { return $false }
    if ((Get-Item -LiteralPath $R88State -Force).Attributes -band [IO.FileAttributes]::ReparsePoint) { return $false }
    $o = (Get-Acl -LiteralPath $R88State).GetOwner([Security.Principal.SecurityIdentifier]).Value
    return (@('S-1-5-18', 'S-1-5-32-544') -contains $o)
}

function Read-R88Record {
    $r = [ordered]@{ format = 1; board = 'rk3588'; package = ''; packages = @(); certs = @(); files = @(); preemption = $null; folders = @() }
    if (-not (Test-R88State) -or -not (Test-Path -LiteralPath $R88File)) { return $r }
    $j = Get-Content -LiteralPath $R88File -Raw | ConvertFrom-Json
    if ($j.format -ne 1) { throw "$R88File has format $($j.format): made by a newer package, use its install.cmd." }
    $r.package = "$($j.package)"
    foreach ($k in 'packages', 'certs', 'files', 'folders') { $r[$k] = @($j.$k | Where-Object { $_ }) }
    $r.preemption = $j.preemption
    return $r
}

function Save-R88Record($r) {
    $tmp = "$R88File.new"
    ConvertTo-Json -InputObject $r -Depth 5 | Out-File -FilePath $tmp -Encoding utf8
    Move-Item -LiteralPath $tmp -Destination $R88File -Force
}

function Get-R88Hash([string]$path) {
    if (-not (Test-Path -LiteralPath $path)) { return $null }
    return (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash
}

# The oemNN.inf names whose INF is the one with this hash: Windows keeps an
# unchanged copy of each staged INF in %SystemRoot%\INF. pnputil's own
# output is translated.
function Find-R88Oem([string]$hash) {
    @(Get-ChildItem -LiteralPath (Join-Path $env:SystemRoot 'INF') -Filter 'oem*.inf' -ErrorAction SilentlyContinue |
        Where-Object { (Get-R88Hash $_.FullName) -eq $hash } | ForEach-Object { $_.Name })
}

# EnablePreemption now, $null when the value is not there.
function Get-R88Preemption {
    $v = Get-ItemProperty -LiteralPath $R88Scheduler -Name EnablePreemption -ErrorAction SilentlyContinue
    if ($v) { return [int]$v.EnablePreemption }
    return $null
}
