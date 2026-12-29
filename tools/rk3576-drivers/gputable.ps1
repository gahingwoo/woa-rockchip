# gputable.ps1 - the ACPI table with the GPU, for a board whose firmware does
# not describe one: install.cmd /online rk3588 /gputable, or rk3576. Dot-sourced
# by install-online.ps1 and uninstall-online.ps1; does nothing by itself.
#
# Windows loads System32\acpitabl.dat at its start as one more SSDT, when test
# signing is on. The package has one table for each SoC (acpi\*.aml, sources in
# tools/gpu-table). A table powers the GPU at fixed addresses of its SoC, so
# before it is written (Get-GtProblems):
#   - it must be that SoC. What the firmware calls the board or the processor
#     says nothing on a firmware nobody here knows. Two facts Windows itself
#     runs on do: the type of every core, which the processor reports, and the
#     address of the interrupt controller in the MADT. Unread is refused too;
#   - no present device may use the registers, whatever its hardware ID:
#     what Windows gave the devices, and what the firmware asks for those
#     without a driver (LogConf\BootConfig);
#   - an acpitabl.dat that is not ours stays, and so does the refusal;
#   - hibernation must be off: after it the GPU has no power and nothing asks
#     the table again.
# %ProgramData%\RK3576\gputable\installed.json records the SHA-256 of what was
# written; /uninstall removes the file only when it still has it.
#
# Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
# SPDX-License-Identifier: GPL-2.0-only

$GtDir = Join-Path $env:ProgramData 'RK3576\gputable'
$GtFile = Join-Path $GtDir 'installed.json'
# Cores: MIDR part numbers (D03 Cortex-A53, D05 A55, D08 A72, D0B A76). Gicd:
# mainline rk3588-base.dtsi and rk3576.dtsi, interrupt-controller. Uses: the
# registers the table's devices have.
$GtSoc = @{
    'rk3588' = @{ Cores = 'D05 D05 D05 D05 D0B D0B D0B D0B'; Gicd = 0xFE600000L; Aml = 'acpi\rk3588-gpu.aml'
        Uses = @(, @(0xFB000000L, 0x200000L)) }
    'rk3576' = @{ Cores = 'D03 D03 D03 D03 D08 D08 D08 D08'; Gicd = 0x2A701000L; Aml = 'acpi\rk3576-gpu.aml'
        Uses = @(@(0x27800000L, 0x20000L), @(0x27D00000L, 0x3000L), @(0x27D05000L, 0x1000L)) }
}

# Is this device from the table? Its devices have _UID 9.
function Test-GtDevice([string]$id) { return $id -match '^ACPI\\RKCP74(02|03|10)\\9$' }

function Get-GtHash([string]$path) {
    if (-not (Test-Path -LiteralPath $path)) { return $null }
    return (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash
}

# The part number of each core, sorted, from "ARMv8 (64-bit) Family 8 Model D0B ...".
function Get-GtCores {
    $p = @(Get-ChildItem 'HKLM:\HARDWARE\DESCRIPTION\System\CentralProcessor' | ForEach-Object {
        if ("$($_.GetValue('Identifier'))" -match '\bModel ([0-9A-Fa-f]+)') { $Matches[1].ToUpperInvariant() } else { '?' }
    } | Sort-Object)
    return ($p -join ' ')
}

# The GIC distributor's address in a MADT (ACPI 6.5, 5.2.12.15: structure type
# 0xC, the address at 8), 0 without one.
function Read-GtGicd([byte[]]$madt) {
    for ($at = 44; $at + 16 -le $madt.Length -and $madt[$at + 1] -ge 2; $at += $madt[$at + 1]) {
        if ($madt[$at] -eq 0xC) { return [BitConverter]::ToInt64($madt, $at + 8) }
    }
    return 0L
}
function Get-GtGicd {
    if (-not ('Rk3576.Fw' -as [type])) {
        Add-Type -Namespace Rk3576 -Name Fw -MemberDefinition '[DllImport("kernel32.dll", SetLastError = true)] public static extern uint GetSystemFirmwareTable(uint provider, uint id, byte[] buf, uint len);'
    }
    # 'ACPI', and "APIC" as it stands in the table
    $n = [Rk3576.Fw]::GetSystemFirmwareTable(0x41435049, 0x43495041, $null, 0)
    if ($n -eq 0) { return 0L }
    $b = New-Object byte[] $n
    if ([Rk3576.Fw]::GetSystemFirmwareTable(0x41435049, 0x43495041, $b, $n) -ne $n) { return 0L }
    return (Read-GtGicd $b)
}

# The memory of a CM_RESOURCE_LIST as reg.exe prints it: Start and Length each.
# 20 bytes before the descriptors, 20 bytes each; type 3 is memory.
function Read-GtResources([string]$hex) {
    if ($hex.Length -lt 40) { return }
    $b = New-Object byte[] ([Math]::Floor($hex.Length / 2))
    for ($i = 0; $i -lt $b.Length; $i++) { $b[$i] = [Convert]::ToByte($hex.Substring(2 * $i, 2), 16) }
    $n = [BitConverter]::ToUInt32($b, 16)
    for ($k = 0; $k -lt $n -and 40 + 20 * $k -le $b.Length; $k++) {
        $at = 20 + 20 * $k
        if ($b[$at] -eq 3) { [pscustomobject]@{ Start = [BitConverter]::ToInt64($b, $at + 4); Length = [long][BitConverter]::ToUInt32($b, $at + 12) } }
    }
}

# Every present device with its memory: Id, Start, Length.
function Get-GtUses([string]$regExe) {
    $present = @{}
    foreach ($d in Get-PnpDevice -PresentOnly) { $present[$d.InstanceId.ToUpperInvariant()] = $true }
    $end = @{}
    foreach ($m in Get-CimInstance Win32_DeviceMemoryAddress) { $end["$($m.StartingAddress)"] = [long]$m.EndingAddress }
    foreach ($r in Get-CimInstance Win32_PnPAllocatedResource) {
        if ($r.Antecedent.CimClass.CimClassName -ne 'Win32_DeviceMemoryAddress') { continue }
        $s = [long]$r.Antecedent.StartingAddress
        [pscustomobject]@{ Id = "$($r.Dependent.DeviceID)"; Start = $s; Length = [Math]::Max(1L, $end["$s"] - $s + 1) }
    }
    $id = ''
    foreach ($l in & $regExe query 'HKLM\SYSTEM\CurrentControlSet\Enum\ACPI' /s /v BootConfig) {
        if ($l -match '\\Enum\\(ACPI\\[^\\]+\\[^\\]+)\\LogConf$') { $id = $Matches[1] }
        elseif ($id -and $l -match '^\s+BootConfig\s+REG_\w+\s+([0-9A-Fa-f]+)\s*$' -and $present[$id.ToUpperInvariant()]) {
            foreach ($m in Read-GtResources $Matches[1]) { [pscustomobject]@{ Id = $id; Start = $m.Start; Length = $m.Length } }
        }
    }
}

# The facts for Get-GtProblems, of this Windows. Null is "could not be read".
function Get-GtSystem([string]$sys) {
    $f = @{ Cores = ''; Gicd = 0L; Uses = $null; Table = Get-GtHash (Join-Path $sys 'acpitabl.dat'); Hibernation = $true }
    try { $f.Cores = Get-GtCores } catch { }
    try { $f.Gicd = Get-GtGicd } catch { }
    try { $f.Uses = @(Get-GtUses (Join-Path $sys 'reg.exe')) } catch { }
    $f.Hibernation = [bool]@(Get-ChildItem -LiteralPath "$env:SystemDrive\" -Force -Filter hiberfil.sys -ErrorAction SilentlyContinue).Count
    return [pscustomobject]$f
}

# What stops the table, each with what to do about it. $s: the SoC's line in
# $GtSoc; $ours: the hashes a file of ours can have.
function Get-GtProblems([string]$board, $s, $facts, [string[]]$ours) {
    $soc = $board.ToUpperInvariant()
    if (-not $facts.Cores -or $facts.Cores -match '\?' -or -not $facts.Gicd) {
        "Windows does not say which chip this is (cores: $(if ($facts.Cores) { $facts.Cores } else { 'unknown' })), so the GPU table is not used: it writes to fixed addresses of the $soc."
    } elseif ($facts.Cores -ne $s.Cores -or [long]$facts.Gicd -ne $s.Gicd) {
        "This is no $soc (cores $($facts.Cores), interrupt controller at 0x$('{0:X}' -f [long]$facts.Gicd)), so its GPU table is not for this board."
    }
    if ($null -eq $facts.Uses) { 'Windows does not say which device uses which registers, so the GPU table is not used.' }
    foreach ($u in @($facts.Uses | Where-Object { $_ -and -not (Test-GtDevice $_.Id) })) {
        $hit = @($s.Uses | Where-Object { [long]$u.Start -lt $_[0] + $_[1] -and [long]$u.Start + [long]$u.Length -gt $_[0] })
        if ($hit.Count) { "The device $($u.Id) already uses the registers of the table (0x$('{0:X}' -f $hit[0][0])). Two devices must not share them, so the GPU table is not for this firmware."; break }
    }
    if ($facts.Table -and $ours -notcontains $facts.Table) {
        "There is a $env:SystemRoot\System32\acpitabl.dat that is not from this package. It stays as it is, and Windows loads only one such file."
    }
    if ($facts.Hibernation) {
        "Hibernation is on. After it the GPU has no power, and Windows would stop. Turn it off, then run this again:`r`n      powercfg /h off"
    }
}

# Trusted only when an administrator or SYSTEM owns the folder. $null without.
function Read-GtRecord {
    if (-not (Test-Path -LiteralPath $GtFile)) { return $null }
    if ((Get-Item -LiteralPath $GtDir -Force).Attributes -band [IO.FileAttributes]::ReparsePoint) { return $null }
    if (@('S-1-5-18', 'S-1-5-32-544') -notcontains (Get-Acl -LiteralPath $GtDir).GetOwner([Security.Principal.SecurityIdentifier]).Value) { return $null }
    return (Get-Content -LiteralPath $GtFile -Raw | ConvertFrom-Json)
}

# May this acpitabl.dat be removed? 'gone', 'ours' or 'foreign'.
function Get-GtFate([string]$recorded, [string]$now) {
    if (-not $now) { return 'gone' }
    if ($recorded -and $now -ieq $recorded) { return 'ours' }
    return 'foreign'
}
