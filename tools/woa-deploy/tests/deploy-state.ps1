# deploy-state.cmd under every cut point: whatever instant the process dies
# in a write, the next load reads a complete state, either the old or the new
# one, and three runs with no progress stop the install.
# Run: powershell -NoProfile -ExecutionPolicy Bypass -File deploy-state.ps1
$ErrorActionPreference = 'Stop'
$cmd = Join-Path (Split-Path $PSScriptRoot -Parent) 'deploy-state.cmd'
$dir = Join-Path ([IO.Path]::GetTempPath()) ("woa-state-" + [Guid]::NewGuid().ToString('N'))
$fail = 0

function Run([string]$verbs, [string]$cut = '') {
  # $verbs: "start;begin 1;done 1" run in one cmd, then the state is printed.
  $env:WOA_STATE_DIR = $dir
  $env:WOA_STATE_CUT = $cut
  $line = ($verbs -split ';' | ForEach-Object { "call `"$cmd`" $_" }) -join ' & '
  $out = cmd /d /v:on /c "$line & echo RC=!errorlevel!& call `"$cmd`" load & set ST_" 2>&1
  $env:WOA_STATE_CUT = ''
  return ($out -join "`n")
}
function Load() {
  $env:WOA_STATE_DIR = $dir
  $h = @{}
  (cmd /d /c "call `"$cmd`" load & set ST_") | ForEach-Object {
    if ($_ -match '^ST_(\w+)=(.*)$') { $h[$Matches[1]] = $Matches[2] }
  }
  return $h
}
function Check([string]$what, [bool]$ok) {
  if ($ok) { Write-Host "ok   $what" } else { Write-Host "FAIL $what"; $script:fail++ }
}
function Fresh() { if (Test-Path $dir) { Remove-Item -Recurse -Force $dir }; New-Item -ItemType Directory $dir | Out-Null }

# 1. plain sequence
Fresh
Run 'start;begin 1;done 1;begin 2' | Out-Null
$s = Load
Check 'sequence: far=2 step=2 runs=1 done=1' ($s.FAR -eq '2' -and $s.STEP -eq '2' -and $s.RUNS -eq '1' -and $s.DONE -eq '1')

# 2. every cut point of a write: the state read afterwards is the old one
#    (far=2) or the new one (far=3), complete, never anything else
foreach ($cut in 1..5) {
  Fresh
  Run 'start;begin 1;done 1;begin 2' | Out-Null
  Run 'begin 3' "$cut" | Out-Null
  $s = Load
  $old = ($s.FAR -eq '2' -and $s.STEP -eq '2')
  $new = ($s.FAR -eq '3' -and $s.STEP -eq '3')
  Check "cut $cut in a write: old or new state, got far=$($s.FAR) step=$($s.STEP)" ($old -or $new)
  Check "cut $cut: runs and done survive (runs=$($s.RUNS) done=$($s.DONE))" ($s.RUNS -eq '1' -and $s.DONE -eq '1')
  # and the next write after the cut works
  Run 'begin 3;done 3' | Out-Null
  $s = Load
  Check "cut $cut: the write after it lands (far=$($s.FAR) done=$($s.DONE))" ($s.FAR -eq '3' -and $s.DONE -eq '3')
}

# 3. a cut in the very first write: a fresh state, not a broken one
foreach ($cut in 1..5) {
  Fresh
  Run 'start' "$cut" | Out-Null
  $s = Load
  Check "first write cut $cut: runs is 0 or 1 (got $($s.RUNS))" ($s.RUNS -eq '0' -or $s.RUNS -eq '1')
}

# 4. three runs that die in step 2, the fourth is refused
Fresh
1..3 | ForEach-Object { Run 'start;begin 1;done 1;begin 2' | Out-Null }
$out = Run 'start'
Check 'fourth run at the same step is refused with exit 3' ($out -match 'RC=3')
$s = Load
Check 'the refused run does not count on (runs stays 3)' ($s.RUNS -eq '3')

# 5. progress resets the count: two dead runs in step 2, then step 3 begins
Fresh
1..2 | ForEach-Object { Run 'start;begin 1;done 1;begin 2' | Out-Null }
Run 'start;begin 1;done 1;begin 2;done 2;begin 3' | Out-Null
$s = Load
Check "progress to step 3 sets runs back to 1 (got $($s.RUNS))" ($s.RUNS -eq '1' -and $s.FAR -eq '3')

# 6. first starts of Windows: three, then back to WinPE
Fresh
$rc = @(); 1..4 | ForEach-Object { $rc += [bool]((Run 'boot') -match 'RC=3') }
Check 'the fourth start of Windows without a desktop is refused' ((-not $rc[0]) -and (-not $rc[2]) -and $rc[3])

# 7. reset
Run 'reset' | Out-Null
$s = Load
Check 'reset: fresh state' ($s.FAR -eq '0' -and $s.RUNS -eq '0' -and $s.BOOTS -eq '0')

Remove-Item -Recurse -Force $dir
if ($fail) { Write-Host "$fail check(s) failed"; exit 1 }
Write-Host 'deploy-state: all checks passed'
exit 0
