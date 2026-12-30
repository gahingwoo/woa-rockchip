# rk3588-vdisk.ps1 - virtual disks and their raw bytes, for the tests of the
# RK3588 installer. Dot-sourced; as administrator.
#
# SPDX-License-Identifier: GPL-2.0-only
if (-not ('Rk.Raw' -as [type])) {
    Add-Type -Namespace Rk -Name Raw -MemberDefinition '[DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)] public static extern Microsoft.Win32.SafeHandles.SafeFileHandle CreateFileW(string n, uint a, uint s, IntPtr p, uint d, uint f, IntPtr t);'
}
function VDiskFile([string]$name) {
    $d = Get-PSDrive -PSProvider FileSystem | Where-Object { $_.Name -in 'C', 'D' } | Sort-Object Free -Descending | Select-Object -First 1
    "$($d.Name):\rkv-$name.vhdx"
}
# Makes and attaches one of $mb MB; its disk number.
function New-VDisk([string]$name, [int]$mb) {
    $f = VDiskFile $name
    "create vdisk file=$f maximum=$mb type=expandable", 'attach vdisk' | Set-Content -Encoding ascii C:\dpv.txt
    diskpart /s C:\dpv.txt | Out-Null
    if ($LASTEXITCODE) { throw "no virtual disk $f" }
    Start-Sleep 2
    $d = Get-Disk | Where-Object { $_.Location -eq $f }
    if (-not $d) { throw "$f is not attached" }
    if ($d.IsOffline) { Set-Disk -Number $d.Number -IsOffline $false }
    if ($d.IsReadOnly) { Set-Disk -Number $d.Number -IsReadOnly $false }
    return [int]$d.Number
}
function Remove-VDisk([string]$name) {
    $f = VDiskFile $name
    if (-not (Test-Path $f)) { return }
    "select vdisk file=$f", 'detach vdisk' | Set-Content -Encoding ascii C:\dpv.txt
    diskpart /s C:\dpv.txt | Out-Null
    Remove-Item $f -Force -ErrorAction SilentlyContinue
    $global:LASTEXITCODE = 0
}
function Open-Raw([int]$n, [bool]$write) {
    $h = [Rk.Raw]::CreateFileW("\\.\PhysicalDrive$n", $(if ($write) { 3221225472L } else { 2147483648L }), 3, [IntPtr]::Zero, 3, 0, [IntPtr]::Zero)
    if ($h.IsInvalid) { throw "disk $n cannot be opened" }
    New-Object IO.FileStream $h, $(if ($write) { 'ReadWrite' } else { 'Read' }), 1048576
}
function Read-Raw([int]$n, [long]$at, [int]$bytes) {
    $s = Open-Raw $n $false
    try {
        [void]$s.Seek($at, 'Begin')
        $b = New-Object byte[] $bytes
        $got = 0
        while ($got -lt $bytes) { $r = $s.Read($b, $got, $bytes - $got); if ($r -le 0) { throw 'short read' }; $got += $r }
        return , $b
    } finally { $s.Close() }
}
# $bytes is filled up to whole sectors.
function Write-Raw([int]$n, [long]$at, [byte[]]$bytes) {
    $b = New-Object byte[] ([int]([Math]::Ceiling($bytes.Length / 512) * 512))
    [Array]::Copy($bytes, $b, $bytes.Length)
    $s = Open-Raw $n $true
    try { [void]$s.Seek($at, 'Begin'); $s.Write($b, 0, $b.Length); $s.Flush() } finally { $s.Close() }
    Update-Disk -Number $n
    Start-Sleep 1
}
function Same-Bytes([byte[]]$a, [byte[]]$b, [int]$from, [int]$to) {
    $sha = [Security.Cryptography.SHA256]::Create()
    [BitConverter]::ToString($sha.ComputeHash($a, $from, $to - $from)) -eq [BitConverter]::ToString($sha.ComputeHash($b, $from, $to - $from))
}
