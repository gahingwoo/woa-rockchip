# chip.ps1 - is this computer the board that was named? Dot-sourced by
# install-online.ps1; does nothing by itself.
#
# Several of our drivers have hardware IDs that exist on more than one
# Rockchip chip, with other registers behind them, so the drivers of a wrong
# board must not get into Windows. What the firmware calls the board or the
# processor is only a text. Two facts are not:
#   - the type of every core: the part number of MIDR_EL1, which the core
#     itself reports (D03 Cortex-A53, D05 A55, D08 A72, D0B A76);
#   - the address of the interrupt controller in the firmware's MADT. Windows
#     itself runs on it, so a wrong one does not start.
# Either one that does not fit stops the install; so does a computer that
# gives neither. The number of cores does not count, a firmware can leave some
# out. Boards with the same chip cannot be told apart by this.
#
# Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
# SPDX-License-Identifier: GPL-2.0-only

# Gicd: mainline rk356x-base.dtsi, rk3576.dtsi, rk3588-base.dtsi.
$Chips = @{
    'RK3566' = @{ Cores = @('D05'); Gicd = 0xFD400000L }
    'RK3576' = @{ Cores = @('D03', 'D08'); Gicd = 0x2A701000L }
    'RK3588' = @{ Cores = @('D05', 'D0B'); Gicd = 0xFE600000L }
}
$BoardChip = @{ 'tspi1m' = 'RK3566'; 'tspi3m' = 'RK3576'; 'cm5io' = 'RK3576'; 'rock4d' = 'RK3576'; 'rk3576' = 'RK3576'; 'tspi4m' = 'RK3588'; 'rk3588' = 'RK3588' }

# The part number of each core, sorted, from "ARMv8 (64-bit) Family 8 Model
# D0B Revision 400"; "?" for a core that says something else.
function Get-ChipCores {
    $p = @(Get-ChildItem 'HKLM:\HARDWARE\DESCRIPTION\System\CentralProcessor' | ForEach-Object {
        if ("$($_.GetValue('Identifier'))" -match '^ARM.*\bModel (D[0-9A-Fa-f]{2})\b') { $Matches[1].ToUpperInvariant() } else { '?' }
    } | Sort-Object)
    return ($p -join ' ')
}

# The GIC distributor's address in a MADT (ACPI 6.5, 5.2.12.15: structure type
# 0xC, the address at 8), 0 without one.
function Read-MadtGicd([byte[]]$madt) {
    for ($at = 44; $at + 16 -le $madt.Length -and $madt[$at + 1] -ge 2; $at += $madt[$at + 1]) {
        if ($madt[$at] -eq 0xC) { return [BitConverter]::ToInt64($madt, $at + 8) }
    }
    return 0L
}
function Get-ChipGicd {
    if (-not ('Rk3576.Fw' -as [type])) {
        Add-Type -Namespace Rk3576 -Name Fw -MemberDefinition '[DllImport("kernel32.dll", SetLastError = true)] public static extern uint GetSystemFirmwareTable(uint provider, uint id, byte[] buf, uint len);'
    }
    # 'ACPI', and "APIC" as it stands in the table
    $n = [Rk3576.Fw]::GetSystemFirmwareTable(0x41435049, 0x43495041, $null, 0)
    if ($n -eq 0) { return 0L }
    $b = New-Object byte[] $n
    if ([Rk3576.Fw]::GetSystemFirmwareTable(0x41435049, 0x43495041, $b, $n) -ne $n) { return 0L }
    return (Read-MadtGicd $b)
}

# Cores: "" and Gicd: 0 are "could not be read".
function Get-ChipFacts {
    $f = @{ Cores = ''; Gicd = 0L }
    try { $f.Cores = Get-ChipCores } catch { }
    try { $f.Gicd = Get-ChipGicd } catch { }
    return [pscustomobject]$f
}

# Why the drivers of this board must not go into this computer, or nothing.
function Get-ChipProblem([string]$board, $facts) {
    $chip = $BoardChip[$board]
    $want = $Chips[$chip]
    $cores = @("$($facts.Cores)" -split ' ' | Where-Object { $_ })
    $read = $cores.Count -and $cores -notcontains '?'
    $gicd = [long]$facts.Gicd
    $seen = "cores: $(if ($read) { $facts.Cores } else { 'unknown' }); interrupt controller: $(if ($gicd) { '0x{0:X}' -f $gicd } else { 'unknown' })"
    if (-not $read -and -not $gicd) { return "Windows does not say that this computer has an $chip ($seen), and the drivers of $board are only for that chip." }
    if (($read -and @($cores | Where-Object { $want.Cores -notcontains $_ }).Count) -or ($gicd -and $gicd -ne $want.Gicd)) {
        return "This computer has no $chip ($seen), and the drivers of $board are only for that chip. Use the name of your own board."
    }
}
