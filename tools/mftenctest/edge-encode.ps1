# edge-encode.ps1 - does Edge use the hardware H.264 encoder, and if not, why?
#
# Starts Edge several times, each time with a new profile and so with a GPU
# process of its own (your Edge is not touched), and opens edge-encode.html,
# which this script serves on this computer only. The passes:
#
#   default      as a user starts it
#   blocklist    --ignore-gpu-blocklist: Edge's list of GPUs does not count
#   thirdparty   --allow-third-party-modules: the sandboxed GPU process may
#                load DLLs that Microsoft did not sign
#   nosandbox    --disable-gpu-sandbox: the GPU process has all rights
#
# The last two are for diagnosis only. For each pass a folder in edge-out has
# the page's answers (page.txt), edge://gpu (gpu-page.txt), the same data for
# programs (gpu-info.json), the GPU process (gpu-process.txt), Edge's log
# (edge.log) and the recording, if any (edge.h264).
#
#   powershell -ExecutionPolicy Bypass -File edge-encode.ps1 [-Pass default,thirdparty]
#
# Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
# SPDX-License-Identifier: GPL-2.0-or-later
param(
    [switch]$Headless,
    [string]$OutDir = 'edge-out',
    [string]$Browser = '',
    [string[]]$Pass = @('default', 'blocklist', 'thirdparty', 'nosandbox'),
    [string[]]$Extra = @(),         # more switches for the browser
    [int]$Seconds = 60              # for each pass
)
$ErrorActionPreference = 'Stop'
$Pass = $Pass -split ','            # powershell -File gives one string

$switches = @{
    default    = @()
    blocklist  = @('--ignore-gpu-blocklist')
    thirdparty = @('--allow-third-party-modules')
    nosandbox  = @('--disable-gpu-sandbox')
}
foreach ($p in $Pass) { if (-not $switches.ContainsKey($p)) { throw "no pass named $p" } }
if (-not $Browser) {
    $Browser = @("${env:ProgramFiles(x86)}\Microsoft\Edge\Application\msedge.exe",
                 "$env:ProgramFiles\Microsoft\Edge\Application\msedge.exe") |
               Where-Object { Test-Path $_ } | Select-Object -First 1
}
if (-not $Browser) { throw 'Edge not found; give -Browser' }
$html = [IO.File]::ReadAllBytes((Join-Path $PSScriptRoot 'edge-encode.html'))
$OutDir = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutDir)
$logDir = Join-Path "$env:ProgramData" 'rkenctest'
$dll = 'rkenctestmft.dll'

# --- one command to the browser over its DevTools port
function Invoke-DevTools([string]$Socket, [string]$Method, [hashtable]$Params = @{}, [int]$Timeout = 30000) {
    $ws = New-Object Net.WebSockets.ClientWebSocket
    $stop = New-Object Threading.CancellationTokenSource $Timeout
    try {
        [void]$ws.ConnectAsync([Uri]$Socket, $stop.Token).GetAwaiter().GetResult()
        $send = [Text.Encoding]::UTF8.GetBytes((@{ id = 1; method = $Method; params = $Params } | ConvertTo-Json -Depth 5 -Compress))
        [void]$ws.SendAsync([ArraySegment[byte]]::new([byte[]]$send), 'Text', $true, $stop.Token).GetAwaiter().GetResult()
        $buffer = New-Object byte[] 65536
        while ($true) {
            $m = New-Object IO.MemoryStream
            do {
                $r = $ws.ReceiveAsync([ArraySegment[byte]]::new($buffer), $stop.Token).GetAwaiter().GetResult()
                $m.Write($buffer, 0, $r.Count)
            } until ($r.EndOfMessage)
            $answer = [Text.Encoding]::UTF8.GetString($m.ToArray()) | ConvertFrom-Json
            if ($answer.id -eq 1) {
                if ($answer.error) { throw "$Method`: $($answer.error.message)" }
                return $answer.result
            }
        }
    } finally { $ws.Dispose() }
}

# --- which DLLs a process may load: GetProcessMitigationPolicy
function Get-SignaturePolicy([int]$Id) {
    if (-not ('RkEnc.Native' -as [type])) {
        Add-Type -Namespace RkEnc -Name Native -MemberDefinition @'
[DllImport("kernel32.dll", SetLastError = true)]
public static extern IntPtr OpenProcess(uint access, bool inherit, int id);
[DllImport("kernel32.dll", SetLastError = true)]
public static extern bool GetProcessMitigationPolicy(IntPtr process, int policy, out uint flags, UIntPtr size);
[DllImport("kernel32.dll")]
public static extern bool CloseHandle(IntPtr handle);
'@
    }
    $h = [RkEnc.Native]::OpenProcess(0x400, $false, $Id)        # PROCESS_QUERY_INFORMATION
    if ($h -eq [IntPtr]::Zero) { return 'unknown (cannot open the process)' }
    try {
        [uint32]$flags = 0
        # 8 is ProcessSignaturePolicy
        if (-not [RkEnc.Native]::GetProcessMitigationPolicy($h, 8, [ref]$flags, [UIntPtr][uint32]4)) { return 'unknown' }
        if ($flags -band 1) { return 'only signed by Microsoft' }
        if ($flags -band 4) { return 'only signed by Microsoft, its Store or WHQL' }
        return 'any'
    } finally { [void][RkEnc.Native]::CloseHandle($h) }
}

# All text of a page, with the parts in shadow roots.
$pageText = @'
(() => {
  const out = [];
  const walk = n => {
    if (n.nodeType === 3) { const t = n.nodeValue.trim(); if (t) out.push(t + ' '); return; }
    if (/^(STYLE|SCRIPT|TEMPLATE)$/i.test(n.nodeName)) return;
    if (n.shadowRoot) walk(n.shadowRoot);
    n.childNodes.forEach(walk);
    if (/^(TR|LI|H[1-6]|P|DIV)$/i.test(n.nodeName)) out.push('\n');
  };
  walk(document);
  return out.join('').replace(/\n{2,}/g, '\n');
})()
'@

function Invoke-Pass([string]$Name) {
    $dir = Join-Path $OutDir $Name
    Remove-Item $dir -Recurse -Force -ErrorAction SilentlyContinue
    New-Item -ItemType Directory -Force $dir | Out-Null
    $userData = Join-Path ([IO.Path]::GetTempPath()) ('rkenctest-' + [Guid]::NewGuid())
    $url = "http://localhost:$(Get-Random -Minimum 20000 -Maximum 40000)/"
    $s = [pscustomobject]@{ Pass = $Name; Page = 'no answer'; Encode = '?'; Profiles = '?'; Dlls = '?'; Loaded = '?'; Refused = '?' }
    $web = New-Object Net.HttpListener
    $web.Prefixes.Add($url)
    $web.Start()
    $list = @("--user-data-dir=`"$userData`"", '--no-first-run', '--no-default-browser-check', '--disable-sync',
              '--remote-debugging-port=0', '--enable-logging', "--log-file=`"$(Join-Path $dir 'edge.log')`"", '--v=0',
              '--vmodule="*/media/gpu/*=3,*/media/base/win/*=3,*/gpu/ipc/service/*=2,*/gpu/config/*=2,*/content/gpu/*=2,*/content/browser/gpu/*=2"') +
            $switches[$Name] + $Extra
    if ($Headless) { $list += '--headless=new' }
    $begin = Get-Date
    $result = $null
    $browserProcess = $null
    Write-Host "== $Name $($switches[$Name])"
    try {
        $browserProcess = Start-Process $Browser -ArgumentList ($list + $url) -PassThru
        $end = $begin.AddSeconds($Seconds)
        $wait = $null
        while (-not $result) {
            $wait = $web.BeginGetContext($null, $null)
            $left = [int]($end - (Get-Date)).TotalMilliseconds
            if ($left -le 0 -or -not $wait.AsyncWaitHandle.WaitOne($left)) { break }
            $c = $web.EndGetContext($wait)
            $path = $c.Request.Url.AbsolutePath
            if ($c.Request.HttpMethod -eq 'POST') {
                $m = New-Object IO.MemoryStream
                $c.Request.InputStream.CopyTo($m)
                if ($path -eq '/stream') { [IO.File]::WriteAllBytes((Join-Path $dir 'edge.h264'), $m.ToArray()) }
                if ($path -eq '/result') { $result = [Text.Encoding]::UTF8.GetString($m.ToArray()) }
            } elseif ($path -eq '/') {
                $c.Response.ContentType = 'text/html; charset=utf-8'
                $c.Response.OutputStream.Write($html, 0, $html.Length)
            } else {
                $c.Response.StatusCode = 404
            }
            $c.Response.Close()
        }
        if ($result) {
            $result | Set-Content (Join-Path $dir 'page.txt')
            $result | Write-Host
            $s.Page = '{0} of 6 supported' -f ([regex]::Matches($result, 'prefer-hardware: SUPPORTED').Count)
        }
        # What Edge itself knows. A failure here does not hide the rest.
        $gpuId = 0
        try {
            $port, $path = Get-Content (Join-Path $userData 'DevToolsActivePort')
            $info = Invoke-DevTools "ws://127.0.0.1:$port$path" 'SystemInfo.getInfo'
            $info | ConvertTo-Json -Depth 10 | Set-Content (Join-Path $dir 'gpu-info.json')
            $s.Encode = "$($info.gpu.featureStatus.video_encode)"
            $s.Profiles = "$(@($info.gpu.videoEncoding).Count)"
            Write-Host "GL renderer: $($info.gpu.auxAttributes.glRenderer)"
            Write-Host "video_encode: $($s.Encode), encode profiles from the GPU process: $($s.Profiles)"
            foreach ($v in $info.gpu.videoEncoding) {
                Write-Host "  $($v.profile) up to $($v.maxResolution.width)x$($v.maxResolution.height)"
            }
            $all = (Invoke-DevTools "ws://127.0.0.1:$port$path" 'SystemInfo.getProcessInfo').processInfo
            $gpuId = [int]($all | Where-Object { $_.type -eq 'GPU' } | Select-Object -First 1).id
            $tab = Invoke-RestMethod -Method Put "http://127.0.0.1:$port/json/new?chrome://gpu"
            $text = ''
            for ($n = 0; $n -lt 15 -and $text -notmatch 'Video Acceleration'; $n++) {
                Start-Sleep 1
                $text = (Invoke-DevTools $tab.webSocketDebuggerUrl 'Runtime.evaluate' @{ expression = $pageText; returnByValue = $true }).result.value
            }
            $text | Set-Content (Join-Path $dir 'gpu-page.txt')
        } catch { Write-Host "edge://gpu: $_" }
        try {
            if ($gpuId) {
                $s.Dlls = Get-SignaturePolicy $gpuId
                $modules = @((Get-Process -Id $gpuId).Modules | ForEach-Object { $_.FileName })
                @("GPU process $gpuId, may load: $($s.Dlls)", '',
                  (Get-CimInstance Win32_Process -Filter "ProcessId=$gpuId").CommandLine, '') + $modules |
                    Set-Content (Join-Path $dir 'gpu-process.txt')
                Write-Host "GPU process $gpuId may load DLLs: $($s.Dlls). $($modules.Count) loaded, $dll among them: $([bool]($modules -match $dll))"
            }
        } catch { Write-Host "GPU process: $_" }
        # The encoder writes a log in every process that asks it for its class.
        $logs = @(Get-ChildItem $logDir -Filter 'msedge*.log' -ErrorAction SilentlyContinue | Where-Object { $_.LastWriteTime -ge $begin })
        $s.Loaded = if ($logs) { 'yes' } else { 'no' }
        foreach ($l in $logs) { Copy-Item $l.FullName $dir; Write-Host "encoder log $($l.Name):"; Get-Content $l.FullName | Select-Object -First 40 | Write-Host }
    } finally {
        $web.Close()
        # taskkill /T also ends the GPU process, which keeps the DLL in use
        if ($browserProcess -and $env:SystemRoot) { cmd /c "taskkill /F /T /PID $($browserProcess.Id) >nul 2>&1" }
        elseif ($browserProcess) { $browserProcess.Kill($true) }
        if ($env:SystemRoot) {
            Get-CimInstance Win32_Process -Filter "Name='$(Split-Path $Browser -Leaf)'" |
                Where-Object { $_.CommandLine -and $_.CommandLine.Contains($userData) } |
                ForEach-Object { Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }
        }
        Start-Sleep 1
        Remove-Item $userData -Recurse -Force -ErrorAction SilentlyContinue
    }
    # Windows says so when it keeps a DLL out of a process.
    $s.Refused = 'no'
    foreach ($name in 'Microsoft-Windows-CodeIntegrity/Operational', 'Microsoft-Windows-Security-Mitigations/KernelMode',
                      'Microsoft-Windows-Security-Mitigations/UserMode') {
        try {
            $hits = @(Get-WinEvent -FilterHashtable @{ LogName = $name; StartTime = $begin } -ErrorAction Stop |
                      Where-Object { $_.ToXml() -match [regex]::Escape($dll) })
        } catch {
            if ($_.FullyQualifiedErrorId -notmatch 'NoMatchingEventsFound') {
                Write-Host "$name`: $($_.Exception.Message)"
                if ($s.Refused -eq 'no') { $s.Refused = '?' }
            }
            continue
        }
        foreach ($h in $hits) { "$($h.TimeCreated.ToString('o')) $name $($h.Id) $($h.Message)" | Add-Content (Join-Path $dir 'refused.txt') }
        if ($hits) { $s.Refused = 'YES'; Write-Host "$name event $($hits[0].Id): $($hits[0].Message)" }
    }
    $s
}

$table = @(foreach ($p in $Pass) { Invoke-Pass $p })
Write-Host ''
Write-Host 'Page: what WebCodecs answered. Encode: the state of the feature in Edge. Profiles: what the GPU'
Write-Host 'process reported. Dlls: what it may load. Loaded: did it load the test encoder. Refused: did'
Write-Host 'Windows log that it kept the test encoder out ("?": no right to read that log).'
$text = $table | Format-Table -AutoSize | Out-String -Width 200
Write-Host $text
$text | Set-Content (Join-Path $OutDir 'summary.txt')

$by = @{}
foreach ($t in $table) { $by[$t.Pass] = $t }
function Works($n) { $by[$n] -and $by[$n].Page -match '^[1-9]' }
$verdict =
    if (Works 'default') { 'Edge offers hardware H.264 encoding as it is. "Loaded" tells whether it is the test encoder.' }
    elseif (Works 'blocklist') { "Edge's GPU blocklist turns hardware encoding off." }
    elseif (Works 'thirdparty') { 'The GPU process refuses the encoder because Microsoft did not sign it.' }
    elseif (Works 'nosandbox') { 'The sandbox of the GPU process stops the encoder, and not only by the signature rule.' }
    elseif ($by['default'] -and $by['default'].Encode -notmatch '^(enabled|\?)') { "Edge has hardware encoding turned off (video_encode: $($by['default'].Encode)), so it never asks for an encoder." }
    elseif (@($table | Where-Object { $_.Loaded -eq 'yes' })) { 'Edge loaded the encoder and then turned it down. See the encoder log.' }
    else { 'No pass loaded the encoder. The sandbox is not the cause if "nosandbox" ran. See edge.log and gpu-page.txt.' }
Write-Host "Verdict: $verdict"
"Verdict: $verdict" | Add-Content (Join-Path $OutDir 'summary.txt')
