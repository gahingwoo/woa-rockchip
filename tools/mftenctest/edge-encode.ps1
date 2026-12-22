# edge-encode.ps1 - does Edge use the hardware H.264 encoder?
#
# Opens edge-encode.html in Edge with a profile of its own (your Edge is not
# touched), prints what the page found and saves the last recording. The page
# is served from this script, on this computer only.
#
#   powershell -ExecutionPolicy Bypass -File edge-encode.ps1 [-Headless] [-Out edge.h264]
#
# Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
# SPDX-License-Identifier: MIT
param(
    [switch]$Headless,
    [string]$Out = 'edge.h264',
    [string]$Browser = '',
    [string[]]$Extra = @(),         # more switches for the browser
    [int]$Seconds = 90
)
$ErrorActionPreference = 'Stop'

if (-not $Browser) {
    $Browser = @("${env:ProgramFiles(x86)}\Microsoft\Edge\Application\msedge.exe",
                 "$env:ProgramFiles\Microsoft\Edge\Application\msedge.exe") |
               Where-Object { Test-Path $_ } | Select-Object -First 1
}
if (-not $Browser) { throw 'Edge not found; give -Browser' }
$page = [IO.File]::ReadAllBytes((Join-Path $PSScriptRoot 'edge-encode.html'))
$Out = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Out)
$userData = Join-Path $env:TEMP ("rkenctest-" + [Guid]::NewGuid())
$url = "http://localhost:$(Get-Random -Minimum 20000 -Maximum 40000)/"
$web = New-Object Net.HttpListener
$web.Prefixes.Add($url)
$web.Start()

$list = @("--user-data-dir=`"$userData`"", '--no-first-run', '--no-default-browser-check', '--disable-sync') + $Extra
if ($Headless) { $list += '--headless=new' }
$browserProcess = $null
$result = $null
try {
    $browserProcess = Start-Process $Browser -ArgumentList ($list + $url) -PassThru
    $end = (Get-Date).AddSeconds($Seconds)
    while (-not $result) {
        $wait = $web.BeginGetContext($null, $null)
        $left = [int]($end - (Get-Date)).TotalMilliseconds
        if ($left -le 0 -or -not $wait.AsyncWaitHandle.WaitOne($left)) { break }
        $c = $web.EndGetContext($wait)
        $path = $c.Request.Url.AbsolutePath
        if ($c.Request.HttpMethod -eq 'POST') {
            $m = New-Object IO.MemoryStream
            $c.Request.InputStream.CopyTo($m)
            if ($path -eq '/stream') { [IO.File]::WriteAllBytes($Out, $m.ToArray()); Write-Host "saved $Out, $($m.Length) bytes" }
            if ($path -eq '/result') { $result = [Text.Encoding]::UTF8.GetString($m.ToArray()) }
        } elseif ($path -eq '/') {
            $c.Response.ContentType = 'text/html; charset=utf-8'
            $c.Response.OutputStream.Write($page, 0, $page.Length)
        } else {
            $c.Response.StatusCode = 404
        }
        $c.Response.Close()
    }
} finally {
    $web.Close()
    Get-CimInstance Win32_Process -Filter "Name='$(Split-Path $Browser -Leaf)'" |
        Where-Object { $_.CommandLine -and $_.CommandLine.Contains($userData) } |
        ForEach-Object { Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }
    Start-Sleep 1
    Remove-Item $userData -Recurse -Force -ErrorAction SilentlyContinue
}
if (-not $result) { Write-Host "FAIL: no answer from the page in $Seconds seconds"; exit 1 }
$result
