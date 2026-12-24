# tools/woa-deploy/soc-drivers.cmd, run by cmd.exe in its /plan mode on a
# made-up woa-drivers folder.
#  - The boot set: only the packages boot-set.tsv marks "offline" for the SoC
#    are added; the others are "late" (installed after the first sign-in).
#  - The RK3588 rule: dwcmshc, rk3xspi and csaudiork3x are left out there
#    (worproject's dwcmshc, rk3xi2sbus and csaudiork3x serve RKCPFE2C,
#    RKCP3003 and CSAUDIO\RK&CLTR), neither added nor late.
#  - WOA_ALL_DRIVERS=1, /all, or an unknown SoC: every package is added, as
#    before the boot set.
# CI runs this on a Windows runner (.github/workflows/ci.yml, deploy-size).
# Windows PowerShell 5.1 or 7.
$ErrorActionPreference = 'Stop'
$script = Join-Path $PSScriptRoot '..\soc-drivers.cmd'
$drv = Join-Path ([IO.Path]::GetTempPath()) ("socdrv-" + [guid]::NewGuid())
$names = 'dwcsdhc', 'dwcmshc', 'rk3xgpio', 'rk3xi2c', 'rk3xspi', 'pl330dma', 'dwc_eqos', 'csaudiork3x', 'rk3576-null', 'gt9271', 'maliwddm', 'malivop', 'rk3xnvme11', 'not-in-the-table'
foreach ($n in $names) { New-Item -ItemType Directory -Force -Path (Join-Path $drv $n) | Out-Null }
$skip88 = @('csaudiork3x', 'dwcmshc', 'rk3xspi')
$boot76 = @('dwc_eqos', 'dwcmshc', 'dwcsdhc', 'gt9271', 'rk3xgpio', 'rk3xi2c')
$boot88 = @('dwc_eqos', 'dwcsdhc', 'gt9271', 'rk3xgpio', 'rk3xi2c', 'rk3xnvme11')
$boot66 = @('dwc_eqos', 'dwcmshc', 'dwcsdhc', 'rk3xgpio', 'rk3xi2c')
$all = @($names | Sort-Object)
$cases = @(
    # processor name, switch, soc, set, skipped, added
    @('Rockchip RK3588',              '',     'RK3588', 'boot', $skip88, $boot88),
    @('Rockchip RK3588S',             '',     'RK3588', 'boot', $skip88, $boot88),
    @('rockchip rk3588 variant',      '',     'RK3588', 'boot', $skip88, $boot88),
    @('Rockchip RK3576',              '',     'other',  'boot', @(),     $boot76),
    @('Rockchip RK3566 (Cortex-A55)', '',     'other',  'boot', @(),     $boot66),
    @('',                             '',     'other',  'all',  @(),     $all),
    @('Some other processor',         '',     'other',  'all',  @(),     $all),
    @('Rockchip RK3576',              'env',  'other',  'all',  @(),     $all),
    @('Rockchip RK3576',              '/all', 'other',  'all',  @(),     $all),
    @('Rockchip RK3576',              'min',  'other',  'boot', @(),     $boot76),
    @('Rockchip RK3588',              '/all', 'RK3588', 'all',  $skip88, @($all | Where-Object { $skip88 -notcontains $_ }))
)
$fail = 0
try {
    foreach ($c in $cases) {
        # The name has spaces: through the environment, not cmd's quoting.
        $env:WOA_PLAN_CPU = $c[0]
        $env:WOA_ALL_DRIVERS = $null
        $sw = ''
        $env:WOA_DEPLOY_MINDRIVERS = $null
        # min: the old way asked for, and WOA_DEPLOY_MINDRIVERS over it.
        if ($c[1] -eq 'env') { $env:WOA_ALL_DRIVERS = '1' }
        elseif ($c[1] -eq 'min') { $env:WOA_ALL_DRIVERS = '1'; $env:WOA_DEPLOY_MINDRIVERS = '1' }
        elseif ($c[1]) { $sw = $c[1] + ' ' }
        $out = & cmd.exe /d /c "`"$script`" $sw/plan $drv" 2>&1
        $rc = $LASTEXITCODE
        $soc = ($out | Where-Object { $_ -match '^soc=' }) -replace '^soc=', ''
        $set = ($out | Where-Object { $_ -match '^set=' }) -replace '^set=', ''
        $skip = @($out | Where-Object { $_ -match '^skip ' } | ForEach-Object { ($_ -replace '^skip ', '').Trim() } | Sort-Object)
        $add = @($out | Where-Object { $_ -match '^add ' } | ForEach-Object { ($_ -replace '^add ', '').Trim() } | Sort-Object)
        $late = @($out | Where-Object { $_ -match '^late ' } | ForEach-Object { ($_ -replace '^late ', '').Trim() } | Sort-Object)
        $wantSkip = @($c[4] | Sort-Object)
        $wantAdd = @($c[5] | Sort-Object)
        $ok = ($rc -eq 0) -and ($soc -eq $c[2]) -and ($set -eq $c[3]) -and
              ((@($skip) -join ',') -eq (@($wantSkip) -join ',')) -and
              ((@($add) -join ',') -eq (@($wantAdd) -join ',')) -and
              (($add.Count + $skip.Count + $late.Count) -eq $names.Count) -and
              # The GPU never goes in before the first start, unless asked.
              (($c[3] -eq 'all') -or ($late -contains 'maliwddm'))
        $tag = if ($ok) { 'ok  ' } else { 'FAIL'; $fail++ }
        Write-Host ("{0} '{1}' {2}: soc={3} set={4} skip={5} add={6} late={7} rc={8}" -f $tag, $c[0], $c[1], $soc, $set, ($skip -join ','), ($add -join ','), ($late -join ','), $rc)
        if (-not $ok) { $out | Out-Host }
    }
} finally {
    $env:WOA_ALL_DRIVERS = $null
    $env:WOA_DEPLOY_MINDRIVERS = $null
    Remove-Item -Recurse -Force $drv
}
if ($fail) { Write-Host "$fail case(s) failed"; exit 1 }
Write-Host 'soc-drivers.cmd: all cases pass'
exit 0
