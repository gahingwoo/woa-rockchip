# Sleep, hibernation and Modern Standby on the Rockchip boards: what Windows
# offers and why, and switches for a test. Changes nothing without a switch.
# Run from an administrator PowerShell. Background: docs/dev/power-states.md
#
#   power-states.ps1                       show the state
#   power-states.ps1 -Hibernate On         hibernation on, Fast Startup stays off
#   power-states.ps1 -Hibernate Off
#   power-states.ps1 -ModernStandby Off    override the firmware's S0 idle flag
#   power-states.ps1 -ModernStandby Default
#
# Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
# SPDX-License-Identifier: GPL-2.0-only
param(
    [ValidateSet('On', 'Off')] [string]$Hibernate,
    [ValidateSet('Off', 'Default')] [string]$ModernStandby
)
$ErrorActionPreference = 'Stop'

$power = 'HKLM:\SYSTEM\CurrentControlSet\Control\Power'
$sm = 'HKLM:\SYSTEM\CurrentControlSet\Control\Session Manager'
$emmc = 'HKLM:\SYSTEM\CurrentControlSet\Services\dwcsdhc\Parameters'

function Get-Value($Path, $Name) {
    $k = Get-ItemProperty -Path $Path -Name $Name -ErrorAction SilentlyContinue
    if ($null -eq $k) { return $null }
    return $k.$Name
}

# The FADT as Windows got it: the FACS address and the flags.
Add-Type -Namespace Rk -Name Firmware -MemberDefinition @'
[DllImport("kernel32.dll", SetLastError = true)]
public static extern uint GetSystemFirmwareTable(uint provider, uint table, byte[] buffer, uint size);
'@
function Get-Fadt {
    $acpi = [uint32]0x41435049   # 'ACPI'
    $facp = [uint32]0x50434146   # "FACP" as stored in memory
    $size = [Rk.Firmware]::GetSystemFirmwareTable($acpi, $facp, $null, 0)
    if ($size -lt 116) { return $null }
    $b = New-Object byte[] $size
    [void][Rk.Firmware]::GetSystemFirmwareTable($acpi, $facp, $b, $size)
    [pscustomobject]@{
        Facs     = [BitConverter]::ToUInt32($b, 36)
        HwReduced = [bool]([BitConverter]::ToUInt32($b, 112) -band 0x100000)
        S0Idle    = [bool]([BitConverter]::ToUInt32($b, 112) -band 0x200000)
    }
}

# The service of the controller the Windows disk hangs on.
function Get-BootStorage {
    $disk = Get-Partition -DriveLetter $env:SystemDrive[0] | Get-Disk
    $id = (Get-CimInstance Win32_DiskDrive -Filter "Index=$($disk.Number)").PNPDeviceID
    for ($i = 0; $i -lt 4 -and $id; $i++) {
        $svc = (Get-PnpDeviceProperty -InstanceId $id -KeyName DEVPKEY_Device_Service -ErrorAction SilentlyContinue).Data
        if ($svc -match '^(dwcsdhc|dwcmshc|rk3xnvme|stornvme|storahci|USBSTOR|UASPStor)') { return $svc }
        $id = (Get-PnpDeviceProperty -InstanceId $id -KeyName DEVPKEY_Device_Parent -ErrorAction SilentlyContinue).Data
    }
    return 'unknown'
}

$fadt = Get-Fadt
$storage = Get-BootStorage

if ($Hibernate -eq 'On') {
    $skip = [int](Get-Value $sm 'PowerSimulateHiberBugcheck') -band 0x40
    if ($null -eq $fadt) { throw 'No FADT read: cannot tell whether hibernation is safe here.' }
    if ($fadt.Facs -eq 0 -and -not $skip) {
        throw 'This firmware has no FACS and the workaround is not set: Windows would read physical address 0 and stop with a WHEA error. Turn on "Hibernation" in the firmware setup, or import drivers\whea_shutdown_fix.'
    }
    if ($storage -eq 'dwcmshc') {
        throw 'Windows runs from an SD card: the SD driver cannot write the hibernation file (it cannot set the card clock there).'
    }
    if ($storage -notmatch '^(dwcsdhc|rk3xnvme)') {
        throw "The disk is on '$storage': not a driver this script knows for hibernation."
    }
    if ($storage -eq 'dwcsdhc') {
        # The same second copy of the driver writes crash dumps and the
        # hibernation file; it refuses both unless this is 1.
        New-Item -Path $emmc -Force:$false -ErrorAction SilentlyContinue | Out-Null
        Set-ItemProperty -Path $emmc -Name CrashDump -Type DWord -Value 1
    }
    Set-ItemProperty -Path "$sm\Power" -Name HiberbootEnabled -Type DWord -Value 0
    & powercfg.exe /hibernate on
    if ($LASTEXITCODE -ne 0) { throw "powercfg /hibernate on failed ($LASTEXITCODE)" }
    'Hibernation on, Fast Startup off. Restart once before the first "shutdown /h".'
} elseif ($Hibernate -eq 'Off') {
    & powercfg.exe /hibernate off
    if ($LASTEXITCODE -ne 0) { throw "powercfg /hibernate off failed ($LASTEXITCODE)" }
    'Hibernation off. Crash dumps from the eMMC (CrashDump) are left as they are.'
}

if ($ModernStandby -eq 'Off') {
    Set-ItemProperty -Path $power -Name PlatformAoAcOverride -Type DWord -Value 0
    'Modern Standby off after a restart.'
} elseif ($ModernStandby -eq 'Default') {
    Remove-ItemProperty -Path $power -Name PlatformAoAcOverride -ErrorAction SilentlyContinue
    'Modern Standby as the firmware says, after a restart.'
}

[pscustomobject]@{
    'FACS address (0: none)'        = if ($fadt) { '0x{0:X8}' -f $fadt.Facs } else { 'not read' }
    'FADT S0 idle flag'             = if ($fadt) { $fadt.S0Idle } else { 'not read' }
    'PlatformAoAcOverride'          = Get-Value $power 'PlatformAoAcOverride'
    'HibernateEnabled'              = Get-Value $power 'HibernateEnabled'
    'HiberbootEnabled'              = Get-Value "$sm\Power" 'HiberbootEnabled'
    'PowerSimulateHiberBugcheck'    = Get-Value $sm 'PowerSimulateHiberBugcheck'
    'Windows disk controller'       = $storage
    'dwcsdhc CrashDump'             = Get-Value $emmc 'CrashDump'
} | Format-List
& powercfg.exe /a
