# gputable.ps1 - the ACPI table with the GPU, for a board whose firmware does
# not describe one: install.cmd /online rk3588 /gputable, or rk3576. Dot-sourced
# by install-online.ps1 and uninstall-online.ps1; does nothing by itself.
#
# Windows loads System32\acpitabl.dat at its start as one more SSDT, when test
# signing is on. The package has one table for each SoC (acpi\*.aml, sources in
# tools/gpu-table). A table powers the GPU at fixed addresses of its SoC, so
# before it is written (Get-GtProblems):
#   - it must be that SoC, for certain. chip.ps1 has compared the cores and the
#     interrupt controller already; here both have to be known, and all eight
#     cores to be there: a chip sold with fewer may have no working GPU;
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
# Cores: as chip.ps1 reads them. Parts: what a table can have, each a source of
# its own (tools/gpu-table) with a guard of its own; the package has one file
# for every combination, acpi\<chip>-<part>-<part>.aml in this order. Ids: the
# devices of the part. Uses: their registers.
$GtSoc = @{
    'rk3588' = @{ Cores = 'D05 D05 D05 D05 D0B D0B D0B D0B'; Parts = [ordered]@{
        gpu   = @{ Ids = @('RKCP7410'); Uses = @(, @(0xFB000000L, 0x200000L)) }
        video = @{ Ids = @('RKCP0381', 'RKCP0981')
            Uses = @(@(0xFDC38000L, 0x1000L), @(0xFDC40000L, 0x1000L), @(0xFF001000L, 0xEF000L), @(0xFDC70000L, 0x800L), @(0xFDCA0000L, 0x600L)) }
    } }
    'rk3576' = @{ Cores = 'D03 D03 D03 D03 D08 D08 D08 D08'; Parts = [ordered]@{
        gpu   = @{ Ids = @('RKCP7402', 'RKCP7403'); Uses = @(@(0x27800000L, 0x20000L), @(0x27D00000L, 0x3000L), @(0x27D05000L, 0x1000L)) } } }
}

# The parts this package has a table for.
function Get-GtParts([string]$package, [string]$board) {
    foreach ($p in $GtSoc[$board].Parts.Keys) { if (Test-Path -LiteralPath (Join-Path $package "acpi\$board-$p.aml")) { $p } }
}

# Is this device from the table? Its devices have _UID 9.
function Test-GtDevice([string]$id) { return $id -match '^ACPI\\RKCP(7402|7403|7410|0381|0981)\\9$' }

function Get-GtHash([string]$path) {
    if (-not (Test-Path -LiteralPath $path)) { return $null }
    return (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash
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
    $c = Get-ChipFacts
    $f.Cores = $c.Cores; $f.Gicd = $c.Gicd
    try { $f.Uses = @(Get-GtUses (Join-Path $sys 'reg.exe')) } catch { }
    $f.Hibernation = [bool]@(Get-ChildItem -LiteralPath "$env:SystemDrive\" -Force -Filter hiberfil.sys -ErrorAction SilentlyContinue).Count
    return [pscustomobject]$f
}

# What to know before it goes in.
function Get-GtWarning([string]$board, [string[]]$parts) {
    "Windows will get this from a table of the package, because the firmware has none: $($parts -join ', '). Firmware that has it is still the better way."
    if ($parts -contains 'gpu') {
        if ($board -eq 'rk3588') { 'The GPU stays near 297 MHz when the firmware runs no temperature sensor, which is so with the edk2-rk3588 releases. The desktop is fast enough with that, games are not.' }
        'Nothing in the table resets the board when the chip gets too hot. Fit a heatsink.'
    }
    'Keep hibernation and fast startup off (powercfg /h off) as long as the table is there.'
    'When Windows does not start afterwards: in the command prompt of Automatic Repair delete Windows\System32\acpitabl.dat on the drive of Windows.'
}

# What stops the table, each with what to do about it. $parts: the ones that go
# in; $ours: the hashes a file of ours can have; $chipFits: chip.ps1 had
# nothing against it.
function Get-GtProblems([string]$board, [string[]]$parts, $facts, [string[]]$ours, [bool]$chipFits) {
    $uses = @(foreach ($p in $parts) { foreach ($u in $GtSoc[$board].Parts[$p].Uses) { [pscustomobject]@{ Start = $u[0]; Length = $u[1] } } })
    if ($chipFits -and ($facts.Cores -ne $GtSoc[$board].Cores -or -not $facts.Gicd)) {
        New-Problem 'chip_unsure' "It is not certain that this is an $($board.ToUpperInvariant()) with all its cores (cores: $(if ($facts.Cores) { $facts.Cores } else { 'unknown' }); interrupt controller: $(if ($facts.Gicd) { 'known' } else { 'unknown' })), and the GPU table writes to fixed addresses of that chip."
    }
    if ($null -eq $facts.Uses) { New-Problem 'registers_unknown' 'Windows does not say which device uses which registers, so the GPU table is not used.' }
    foreach ($u in @($facts.Uses | Where-Object { $_ -and -not (Test-GtDevice $_.Id) })) {
        $hit = @($uses | Where-Object { [long]$u.Start -lt $_.Start + $_.Length -and [long]$u.Start + [long]$u.Length -gt $_.Start })
        if ($hit.Count) { New-Problem 'registers_used' "The device $($u.Id) already uses the registers of the table (0x$('{0:X}' -f $hit[0].Start)). Two devices must not share them, so the GPU table is not for this firmware."; break }
    }
    if ($facts.Table -and $ours -notcontains $facts.Table) {
        New-Problem 'other_table' "There is a $env:SystemRoot\System32\acpitabl.dat that is not from this package. It stays as it is, and Windows loads only one such file."
    }
    if ($facts.Hibernation) {
        New-Problem 'hibernation' 'Hibernation is on, and after it the GPU of the table would have no power: run "powercfg /h off" as administrator, then run this again.'
    }
}

# Trusted only when an administrator or SYSTEM owns the folder. $null without.
function Read-GtRecord {
    if (-not (Test-Path -LiteralPath $GtFile)) { return $null }
    if ((Get-Item -LiteralPath $GtDir -Force).Attributes -band [IO.FileAttributes]::ReparsePoint) { return $null }
    if (@('S-1-5-18', 'S-1-5-32-544') -notcontains (Get-Acl -LiteralPath $GtDir).GetOwner([Security.Principal.SecurityIdentifier]).Value) { return $null }
    return (Get-Content -LiteralPath $GtFile -Raw | ConvertFrom-Json)
}

# For install.cmd /keep: the parts of the table of ours that is in place, none
# without one. A record from before 0.9.5 does not name them: then what
# Windows has of its devices.
function Get-GtKept($rec, [string]$now, [string]$board, [string[]]$devices) {
    if (-not $rec -or $rec.board -ne $board -or (Get-GtFate $rec.hash $now) -ne 'ours') { return }
    if ($rec.PSObject.Properties['parts'] -and @($rec.parts).Count) { return @($rec.parts) }
    foreach ($p in $GtSoc[$board].Parts.Keys) {
        if (@($GtSoc[$board].Parts[$p].Ids | Where-Object { $devices -contains "ACPI\$_\9" }).Count) { $p }
    }
}

# May this acpitabl.dat be removed? 'gone', 'ours' or 'foreign'.
function Get-GtFate([string]$recorded, [string]$now) {
    if (-not $now) { return 'gone' }
    if ($recorded -and $now -ieq $recorded) { return 'ours' }
    return 'foreign'
}
