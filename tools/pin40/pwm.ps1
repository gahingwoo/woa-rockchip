<#
.SYNOPSIS
  List the PWM pins of the 40-pin header, and drive one, through
  Windows.Devices.Pwm.

.DESCRIPTION
  Needs the firmware option "40-pin PWM" on and the rkpwm driver. Names are
  the ones in docs/pin40.md (PWM14, PWM1_CH1, ...). The output runs for
  -Seconds and goes off when the script ends.

  Run it in Windows PowerShell 5.1 (powershell.exe): PowerShell 7 cannot
  load WinRT types.

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File pwm.ps1
  powershell -ExecutionPolicy Bypass -File pwm.ps1 -Name PWM14 -Hz 1000 -Duty 25 -Seconds 10
  powershell -ExecutionPolicy Bypass -File pwm.ps1 -Name PWM14 -Hz 50 -Duty 7.5

  Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
  SPDX-License-Identifier: GPL-2.0-only
#>
param(
    [string]$Name = '',
    [double]$Hz = 1000,
    [ValidateRange(0, 100)][double]$Duty = 50,
    [int]$Seconds = 5,
    [switch]$ActiveLow
)

$ErrorActionPreference = 'Stop'

if ($PSVersionTable.PSEdition -eq 'Core') {
    throw 'Run this in Windows PowerShell 5.1 (powershell.exe); PowerShell 7 cannot load WinRT types.'
}

Add-Type -AssemblyName System.Runtime.WindowsRuntime
$null = [Windows.Devices.Pwm.PwmController, Windows.Devices, ContentType = WindowsRuntime]
$null = [Windows.Devices.Enumeration.DeviceInformation, Windows.Devices, ContentType = WindowsRuntime]

$asTask = [System.WindowsRuntimeSystemExtensions].GetMethods() | Where-Object {
    $_.Name -eq 'AsTask' -and $_.GetParameters().Count -eq 1 -and
    $_.GetParameters()[0].ParameterType.Name -eq 'IAsyncOperation`1'
} | Select-Object -First 1

function Await($op, [Type]$type) {
    $t = $asTask.MakeGenericMethod($type).Invoke($null, @($op))
    $null = $t.Wait(-1)
    $t.Result
}

# The name is the interface's SchematicName property, set by rkpwm.
$nameKey = '{026e516e-b814-414b-83cd-856d6fef4822} 9'
$props = New-Object 'System.Collections.Generic.List[string]'
$props.Add($nameKey)
$all = @(Await ([Windows.Devices.Enumeration.DeviceInformation]::FindAllAsync(
            [Windows.Devices.Pwm.PwmController]::GetDeviceSelector(), $props)) `
        ([Windows.Devices.Enumeration.DeviceInformationCollection]))
if ($all.Count -eq 0) {
    throw ('No PWM for applications. Is "40-pin PWM" on in the firmware, and is ' +
           '"Rockchip PWM (40-pin header)" started in Device Manager? See docs/pin40.md.')
}

function PwmName($info) {
    foreach ($p in $info.Properties) {
        if ($p.Key -eq $nameKey -and $p.Value) { return [string]$p.Value }
    }
    $info.Id
}

if (-not $Name) {
    'PWM pins:'
    $all | ForEach-Object { '  ' + (PwmName $_) }
    return
}

$info = $all | Where-Object { (PwmName $_) -eq $Name } | Select-Object -First 1
if ($null -eq $info) {
    throw "No PWM named $Name. PWM pins: $(@($all | ForEach-Object { PwmName $_ }) -join ', ')"
}
$ctl = Await ([Windows.Devices.Pwm.PwmController]::FromIdAsync($info.Id)) ([Windows.Devices.Pwm.PwmController])
if ($null -eq $ctl) {
    throw "Could not open $Name (in use by another program?)"
}
if ($Hz -lt $ctl.MinFrequency -or $Hz -gt $ctl.MaxFrequency) {
    throw "$Hz Hz is outside $($ctl.MinFrequency) to $($ctl.MaxFrequency) Hz"
}
$actual = $ctl.SetDesiredFrequency($Hz)
$pin = $ctl.OpenPin(0)
try {
    if ($ActiveLow) {
        $pin.Polarity = [Windows.Devices.Pwm.PwmPulsePolarity]::ActiveLow
    }
    $pin.SetActiveDutyCyclePercentage($Duty / 100)
    $pin.Start()
    '{0}: {1:n3} Hz, {2} % for {3} s' -f $Name, $actual, $Duty, $Seconds
    Start-Sleep -Seconds $Seconds
    $pin.Stop()
} finally {
    $pin.Dispose()
}
