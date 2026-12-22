<#
.SYNOPSIS
  Join a Wi-Fi network a few times with the driver's join log on, and say
  where each WPA2 handshake stopped.

  Run as administrator. The network must already be saved in Windows. Keep
  Ethernet connected. The output has no network name, address or key.

    .\hs5g-log.ps1 -Network <saved network> [-Attempts 3] [-Out log.txt]
    .\hs5g-log.ps1 -AltMac 1     second, locally administered address (0: back);
                                 restarts the Wi-Fi adapter
    .\hs5g-log.ps1 -Off          log off, own address again
    .\hs5g-log.ps1 -File x.bin   decode a saved Hs5gData value

  SPDX-License-Identifier: GPL-2.0-only
#>
param([string]$Network, [int]$Attempts = 3, [string]$Out, [int]$AltMac = -1, [switch]$Off, [string]$File)
$ErrorActionPreference = 'Stop'

function Say($Text) {
    Write-Output $Text
    if ($Out) { Add-Content -Path $Out -Value $Text -Encoding Ascii }
}

# Hs5gData (bwl.h, bwl_hs_log): the records after number $After, oldest first.
function Get-Records([byte[]]$B, [uint32]$After) {
    if ($null -eq $B -or $B.Length -lt 16) { return }
    $size = [BitConverter]::ToUInt32($B, 4)
    $slots = [BitConverter]::ToUInt32($B, 8)
    $seq = [BitConverter]::ToUInt32($B, 12)
    if ([BitConverter]::ToUInt32($B, 0) -ne 0x31473548 -or $size -ne 40 -or $B.Length -lt 16 + 40 * $slots) {
        throw 'Hs5gData: not a join log this script knows'
    }
    $first = [uint32]$After
    if ($seq -gt $slots -and $first -lt $seq - $slots) { $first = $seq - $slots }
    for ($n = $first; $n -lt $seq; $n++) {
        $o = 16 + 40 * ($n % $slots)
        $v = foreach ($i in 0..7) { [BitConverter]::ToUInt32($B, $o + 8 + 4 * $i) }
        [pscustomobject]@{ N = $n; Us = [BitConverter]::ToUInt32($B, $o); What = [string][char]$B[$o + 4]
                           Sub = [int]$B[$o + 5]; Cs = [BitConverter]::ToUInt16($B, $o + 6); V = [uint32[]]$v }
    }
}

# Later minus earlier, 32-bit counters that may wrap.
function Diff([uint32]$A, [uint32]$B) { ([int64]$B - [int64]$A + 4294967296) % 4294967296 }

function Show-Record($R, [uint32]$T0) {
    $v = $R.V
    $ms = '{0,8:n1} ms  ' -f ((Diff $T0 $R.Us) / 1000)
    $text = switch -CaseSensitive ($R.What) {
        'J' { 'join, channel {0}, chanspec {1:x4}, credit {2} flow {3:x2}' -f $v[0], $R.Cs, ($v[1] -band 255), ($v[1] -shr 8) }
        'A' { 'associated' }
        'E' { 'event {0} status {1} reason {2} flags {3:x}' -f $v[0], $v[1], $v[2], $v[3] }
        'R' { 'from AP: key info {0:x4} replay {1} data {2}{3}, credit {4} flow {5:x2}' -f $v[0], $v[1], $v[2],
              $(if ($v[3]) { ' same nonce' }), ($v[4] -band 255), ($v[4] -shr 8) }
        'T' { 'to AP:   key info {0:x4} replay {1} data {2} rsn {3}, {4:n1} ms after the last one, credit {5} flow {6:x2}, queued {7}, waited {8}' -f
              $v[0], $v[1], $v[2], @('DIFFERS', 'same', '-')[$v[3]], ($v[5] / 1000), ($v[4] -band 255), ($v[4] -shr 8), $v[6], $v[7] }
        'C' { if ($R.Sub -band 128) { 'counters not read (version {0})' -f $v[0] } else {
              'counters {0} chanspec {1:x4}: txframe {2} txctl {3} txmulti {4} txfrmsnt {5} rxackucast {6} txchanrej {7} txnoack {8} txretrans {9}' -f
              $R.Sub, $R.Cs, $v[0], $v[1], $v[2], $v[3], $v[4], $v[5], $v[6], $v[7] } }
        'I' { 'radio: chanspec {0:x4} country {1}{2}/{3} channel info {4:x} pm {5} mpc {6} roam_off {7} rssi {8}' -f $R.Cs,
              [char]($v[0] -band 255), [char]($v[0] -shr 8), $v[1], $v[2], $v[3], $v[4], $v[5],
              [BitConverter]::ToInt32([BitConverter]::GetBytes($v[6]), 0) }
        'S' { 'scan started, link {0}' -f $v[0] }
        's' { 'scan ended, status {0}' -f $v[0] }
        'K' { '{0} key set, result {1}' -f $(if ($R.Sub) { 'pairwise' } else { 'group' }), $v[0] }
        'D' { 'disconnect by us, reason {0}' -f $v[0] }
        default { 'record {0}' -f $R.What }
    }
    $ms + $text
}

# One attempt (the records from one J on) to one line.
function Get-Verdict($Recs) {
    $r = @($Recs)
    if (@($r | Where-Object { $_.What -ceq 'K' -and $_.Sub -eq 1 -and $_.V[0] -eq 0 }).Count) { return 'JOINED: the handshake finished.' }
    if (!@($r | Where-Object { $_.What -ceq 'A' }).Count) { return 'NOT ASSOCIATED: it stopped before the handshake.' }
    if (!@($r | Where-Object { $_.What -ceq 'R' }).Count) { return 'NO MESSAGE 1: associated, but the AP sent nothing.' }
    # message 2: pairwise and MIC set, secure not set
    $m2 = @(0..($r.Count - 1) | Where-Object { $r[$_].What -ceq 'T' -and ($r[$_].V[0] -band 0x308) -eq 0x108 })
    if (!$m2.Count) { return 'NO MESSAGE 2: Windows or the driver sent no answer (see "waited" and credit).' }
    $acked = 0; $sent = 0; $measured = 0; $noack = 0; $rej = 0; $late = 0; $bad = 0; $other = 0
    foreach ($i in $m2) {
        if ($r[$i].V[3] -ne 1) { $bad++ }
        if ($r[$i].V[5] -gt 500000) { $late++ }
        $prev = @($r[0..$i] | Where-Object { $_.What -ceq 'R' })
        if (!$prev.Count -or $prev[-1].V[1] -ne $r[$i].V[1]) { $other++ }
        $a = @($r[0..$i] | Where-Object { $_.What -ceq 'C' -and $_.Sub -lt 128 })
        $b = $null
        for ($k = $i + 1; $k -lt $r.Count -and !($r[$k].What -ceq 'T'); $k++) { if ($r[$k].What -ceq 'C' -and $r[$k].Sub -lt 128) { $b = $r[$k] } }
        if (!$a.Count -or $null -eq $b) { continue }
        $a = $a[-1]; $measured++
        # acknowledged unicast frames without the management frames
        $mgmt = (Diff $a.V[1] $b.V[1]) - (Diff $a.V[2] $b.V[2])
        if ((Diff $a.V[4] $b.V[4]) - $mgmt -ge 1) { $acked++ }
        if ((Diff $a.V[3] $b.V[3]) - (Diff $a.V[2] $b.V[2]) - $mgmt -ge 1) { $sent++ }
        $noack += Diff $a.V[6] $b.V[6]
        $rej += Diff $a.V[5] $b.V[5]
    }
    $m1 = @($r | Where-Object { $_.What -ceq 'R' -and ($_.V[0] -band 0x108) -eq 8 }).Count
    $f = "message 1 x$m1, message 2 x$($m2.Count): $measured measured, $sent sent, $acked acknowledged, txnoack $noack, txchanrej $rej"
    if ($bad) { return "WRONG RSN in message 2 ($bad). $f" }
    if ($other) { return "WRONG REPLAY COUNTER in message 2 ($other). $f" }
    if ($late) { return "LATE: message 2 took over 500 ms ($late). $f" }
    if (!$measured) { return "NOT MEASURED: no counters. $f" }
    if ($acked -eq $measured) { return "AP REFUSED IT: the AP acknowledged message 2 and did not go on. $f" }
    if ($noack) { return "NO ACK: message 2 went out and the AP did not acknowledge it. $f" }
    if (!$sent) { return "HELD: the firmware did not send message 2. $f" }
    "MIXED. $f"
}

function Show-Attempts($Recs) {
    $part = @()
    foreach ($x in @($Recs) + $null) {
        # the counters just before a join belong to it
        if ($null -eq $x -or ($x.What -ceq 'C' -and ($x.Sub -band 127) -eq 0)) {
            if (@($part | Where-Object { $_.What -ceq 'J' }).Count) {
                foreach ($p in $part) { Say (Show-Record $p $part[0].Us) }
                Say ('==> ' + (Get-Verdict $part))
                Say ''
            }
            $part = @()
        }
        if ($null -ne $x) { $part += $x }
    }
}

if ($File) {
    Show-Attempts (Get-Records ([IO.File]::ReadAllBytes((Resolve-Path $File).ProviderPath)) 0)
    return
}

$dev = @(Get-PnpDevice -PresentOnly | Where-Object InstanceId -match '^SD\\VID_02D0&PID_[0-9A-F]{4}&FN_1\\')
if ($dev.Count -ne 1) { throw 'No Broadcom SDIO Wi-Fi adapter' }
$key = "HKLM:\SYSTEM\CurrentControlSet\Enum\$($dev[0].InstanceId)\Device Parameters"

if ($Off -or $AltMac -ge 0) {
    if ($Off) { Set-ItemProperty $key Hs5gLog 0 -Type DWord; $AltMac = 0 }
    $was = (Get-ItemProperty $key).Hs5gAltMac
    Set-ItemProperty $key Hs5gAltMac ([int]($AltMac -ne 0)) -Type DWord
    if ([int]$was -ne [int]($AltMac -ne 0)) {
        Disable-PnpDevice $dev[0].InstanceId -Confirm:$false
        Start-Sleep 2
        Enable-PnpDevice $dev[0].InstanceId -Confirm:$false
        Start-Sleep 10
    }
    Say "second address: $([int]($AltMac -ne 0)), adapter: $((Get-PnpDevice $dev[0].InstanceId).Status)"
    return
}
if (!$Network) { throw 'Give -Network, -AltMac, -Off or -File' }

function Get-Seq { $d = (Get-ItemProperty $key).Hs5gData; if ($d) { [BitConverter]::ToUInt32($d, 12) } else { [uint32]0 } }

Set-ItemProperty $key Hs5gLog 1 -Type DWord
foreach ($n in 1..$Attempts) {
    netsh wlan disconnect | Out-Null
    Start-Sleep 7                   # the driver writes its records every 5 s
    $from = Get-Seq
    netsh wlan connect name="$Network" | Out-Null
    if ($LASTEXITCODE) { throw 'netsh could not start the connection: is the network saved and in range?' }
    Start-Sleep 20
    $d = (Get-ItemProperty $key).Hs5gData
    Say "===== attempt $n, $(Get-Date -Format 'HH:mm:ss'), second address $([int](Get-ItemProperty $key).Hs5gAltMac)"
    # a restarted driver counts from 0 again
    if ($d -and [BitConverter]::ToUInt32($d, 12) -lt $from) { $from = 0 }
    if ($d) { Show-Attempts (Get-Records $d $from) } else { Say 'no log: is this driver build the one with Hs5gLog?' }
}
