# SPDX-License-Identifier: GPL-2.0-only
# sha256range.exe against Windows' own Get-FileHash, on a file and on a raw virtual disk: the right bytes, one
# byte flipped at the start, in the middle and at the end, a range that is empty, one past the end, wrong arguments.
# Run as administrator (the virtual disk):  test.ps1 <sha256range.exe>
param([Parameter(Mandatory)][string]$Exe)
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false
$dir = Join-Path $env:TEMP "sha256range-$PID"
New-Item -ItemType Directory -Force $dir | Out-Null
$failed = 0
function Check($ok, $what) { Write-Host "$(if ($ok) { 'PASS' } else { 'FAIL' }): $what"; if (-not $ok) { $script:failed++ } }
function Run { $out = & $Exe @args 2>$null; return [pscustomobject]@{ Code = $LASTEXITCODE; Out = "$out" } }

# 24 MiB and 512 bytes, so that the last read is a short one.
$len = 24MB + 512
$at = 8MB
$data = [byte[]]::new($len)
[Random]::new(7).NextBytes($data)
$part = Join-Path $dir 'part.bin'
[IO.File]::WriteAllBytes($part, $data)
$sha = (Get-FileHash $part -Algorithm SHA256).Hash

$file = Join-Path $dir 'whole.bin'
$w = [IO.File]::Create($file); $w.SetLength(64MB); $w.Position = $at; $w.Write($data, 0, $len); $w.Close()
$vhd = Join-Path $dir 'disk.vhd'
$dp = Join-Path $dir 'dp.txt'
"create vdisk file=`"$vhd`" maximum=64 type=fixed`nattach vdisk" | Set-Content $dp -Encoding ascii
diskpart /s $dp | Out-Null
try {
  $n = (Get-DiskImage $vhd).Number
  $disk = "\\.\PhysicalDrive$n"
  function Put($path, [long]$pos, [byte[]]$bytes) {
    $f = [IO.FileStream]::new([Microsoft.Win32.SafeHandles.SafeFileHandle]([IO.File]::OpenHandle($path, 'Open', 'ReadWrite', 'ReadWrite')), 'ReadWrite', 1)
    $f.Position = $pos; $f.Write($bytes, 0, $bytes.Length); $f.Flush($true); $f.Close()
  }
  Put $disk $at $data
  foreach ($p in $file, $disk) {
    $r = Run $p $at $len $sha
    Check ($r.Code -eq 0 -and $r.Out -match "^sha256=$sha bytes=$len empty=0 ") "$p, the bytes as they were written: $($r.Out)"
    Check ((Run $p $at $len).Code -eq 0) 'without a SHA-256 to compare: 0'
    foreach ($o in 0, 13000000, ($len - 1)) {
      # Whole sectors, as a disk takes them.
      $from = $o - $o % 512
      $s = [byte[]]$data[$from..($from + 511)]
      $s[$o % 512] = $s[$o % 512] -bxor 1
      Put $p ($at + $from) $s
      Check ((Run $p $at $len $sha).Code -eq 1) "one bit flipped in byte ${o}: 1"
      Put $p ($at + $from) ([byte[]]$data[$from..($from + 511)])
    }
    Check ((Run $p $at $len $sha).Code -eq 0) 'and put back: 0'
    # In brackets: PowerShell hands a bare 40MB on as text.
    $r = Run $p (40MB) (8MB) $sha
    Check ($r.Code -eq 1 -and $r.Out -match 'empty=1') "an empty range: 1, and said ($($r.Out))"
    $r = Run $p (60MB) (8MB) $sha
    Check ($r.Code -eq 2 -and $r.Out -match '^(cannot read|only) ') "past the end: 2 ($($r.Out))"
  }
} finally {
  "select vdisk file=`"$vhd`"`ndetach vdisk" | Set-Content $dp -Encoding ascii
  diskpart /s $dp | Out-Null
}
Check ((Run (Join-Path $dir 'none') 0 512).Code -eq 2) 'no such file: 2'
Check ((Run $file 1 512).Code -eq 2) 'not on a sector: 2'
Check ((Run $file 0 512 'abc').Code -eq 2) 'not a SHA-256: 2'
Check ((Run $file).Code -eq 2) 'too few arguments: 2'
Remove-Item $dir -Recurse -Force
if ($failed) { Write-Host "$failed check(s) failed"; exit 1 }
Write-Host 'all checks passed'
exit 0
