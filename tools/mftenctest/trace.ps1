# Which registry keys Media Foundation reads while it looks for the encoders
# of each adapter. Run as administrator, after "mftenctest register" or
# "mftenctest match". Prints the interesting keys; all of them, in order, go
# to registry.txt.
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
$logger = 'NT Kernel Logger'
$dir = Join-Path $env:TEMP 'mftenctest-trace'
New-Item -ItemType Directory -Force $dir | Out-Null
& logman start $logger -p 'Windows Kernel Trace' '(process,registry)' -o "$dir\k.etl" -bs 1024 -nb 64 256 -ets | Out-Null
if ($LASTEXITCODE -ne 0) { throw "logman: $LASTEXITCODE" }
try {
    $p = Start-Process .\mftenctest.exe find -PassThru -WindowStyle Hidden
    $id = $p.Id
    $p.WaitForExit(30000) | Out-Null
} finally {
    & logman stop $logger -ets | Out-Null
}
& tracerpt "$dir\k.etl" -of CSV -o "$dir\k.csv" -y | Out-Null
$mine = '0x{0:X4}' -f $id
$keys = foreach ($line in [IO.File]::ReadLines("$dir\k.csv")) {
    if ($line -notmatch '^\s*Registry,\s*(\w+)') { continue }
    $what = $Matches[1]
    if ($line -notmatch "(?i),\s*0x0*$('{0:X}' -f $id)\s*,") { continue }
    if ($line -match '"([^"]+)"') { "$what  $($Matches[1])" }
}
$keys | Set-Content registry.txt
"process $mine, $(@($keys).Count) registry events, in $PSScriptRoot\registry.txt"
$keys | Where-Object { $_ -match 'MediaFoundation|Media Foundation|HardwareMFT|4d36e968|VEN_|\\Enum\\|DeviceClasses|6a0b3f52' } |
    Select-Object -Unique
Remove-Item -Recurse -Force $dir
