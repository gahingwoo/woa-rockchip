# SPDX-License-Identifier: GPL-2.0-only
# test-opacity.ps1 -Exe <rk-monitor.exe> [-Pictures <folder>]: the running
# compact view follows WidgetOpacity. Its alpha is measured on the screen, over
# a white and over a black window. For CI only: it changes the user's settings.
param([Parameter(Mandatory = $true)][string]$Exe, [string]$Pictures = 'opacity')
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Windows.Forms, System.Drawing
Add-Type -Namespace Win -Name Api -MemberDefinition @'
[DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr FindWindowW(string c, string t);
[DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, int[] r);
[DllImport("user32.dll")] public static extern bool SetProcessDpiAwarenessContext(IntPtr c);
'@
[Win.Api]::SetProcessDpiAwarenessContext([IntPtr]-4) | Out-Null
New-Item -ItemType Directory -Force $Pictures | Out-Null
$key = 'HKCU:\Software\RK3576\Monitor'
New-Item $key -Force | Out-Null
Set-ItemProperty $key WidgetPlace 1 -Type DWord         # on top: over the window below
$theme = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Themes\Personalize'
New-Item $theme -Force -ErrorAction SilentlyContinue | Out-Null
Set-ItemProperty $theme AppsUseLightTheme 0 -Type DWord

$form = New-Object System.Windows.Forms.Form -Property @{ FormBorderStyle = 'None'; WindowState = 'Maximized'; ShowInTaskbar = $false }
$form.Show()
$p = Start-Process -FilePath $Exe -PassThru
function Wait-Ms([int]$ms) {
    $until = [DateTime]::Now.AddMilliseconds($ms)
    while ([DateTime]::Now -lt $until) { [System.Windows.Forms.Application]::DoEvents(); Start-Sleep -Milliseconds 30 }
}
function Get-View([string]$back) {
    $form.BackColor = [System.Drawing.Color]::$back
    Wait-Ms 400
    $r = New-Object int[] 4
    [Win.Api]::GetWindowRect($h, $r) | Out-Null
    $b = New-Object System.Drawing.Bitmap ($r[2] - $r[0]), ($r[3] - $r[1])
    $g = [System.Drawing.Graphics]::FromImage($b)
    $g.CopyFromScreen($r[0], $r[1], 0, 0, $b.Size, [System.Drawing.CopyPixelOperation]'SourceCopy, CaptureBlt')
    $g.Dispose()
    $b
}
try {
    for ($n = 0; $n -lt 30; $n++) { Wait-Ms 500; $h = [Win.Api]::FindWindowW('Rk3576MonitorWidget', $null); if ($h -ne [IntPtr]::Zero) { break } }
    if ($h -eq [IntPtr]::Zero) { throw 'no compact view' }
    # setting (none: the default), percent on the screen
    foreach ($t in @($null, 72), @(100, 100), @(60, 60), @(20, 20), @(5, 20), @(400, 100), @($null, 72)) {
        if ($null -eq $t[0]) { Remove-ItemProperty $key WidgetOpacity -ErrorAction SilentlyContinue }
        else { Set-ItemProperty $key WidgetOpacity $t[0] -Type DWord }
        Wait-Ms 2500                                    # it looks once a second
        $white = Get-View White
        $black = Get-View Black
        $name = if ($null -eq $t[0]) { 'default' } else { $t[0] }
        $white.Save((Join-Path $Pictures "opacity-$name-white.png"))
        $black.Save((Join-Path $Pictures "opacity-$name-black.png"))
        # an empty place at the top, and how much of the rest is opaque: the text
        $x = [int]($white.Width / 2)
        $is = 100 * (1 - ($white.GetPixel($x, 4).G - $black.GetPixel($x, 4).G) / 255)
        $opaque = 0
        for ($y = 8; $y -lt $white.Height - 8; $y++) {
            for ($i = 8; $i -lt $white.Width - 8; $i++) { if ($white.GetPixel($i, $y).G - $black.GetPixel($i, $y).G -le 3) { $opaque++ } }
        }
        Write-Host ("WidgetOpacity {0}: {1:0.0} % on the screen, {2} opaque pixels" -f $name, $is, $opaque)
        if ([Math]::Abs($is - $t[1]) -gt 1.5) { throw "WidgetOpacity $name`: $is %, not $($t[1])" }
        if ($opaque -lt 100) { throw "WidgetOpacity $name`: the text is not opaque" }
        $white.Dispose(); $black.Dispose()
    }
    if ($p.HasExited) { throw 'rk-monitor ended' }
} finally {
    Stop-Process -InputObject $p -Force -ErrorAction SilentlyContinue
    $form.Close()
    Remove-Item $key -Recurse -Force
}
