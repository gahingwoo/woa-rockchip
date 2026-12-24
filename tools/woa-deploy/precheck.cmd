@echo off
rem ---------------------------------------------------------------------------
rem precheck.cmd - the last deployment step: look at the new Windows before
rem its first start, and make a crash at that start leave evidence.
rem
rem   precheck.cmd W: S: RK3576 [log]
rem     W:   the new Windows volume      S:  the EFI system partition
rem
rem Exit code: 0 the board may restart, 2 blocked (do not restart; the reason
rem is on the screen in English and Chinese), 1 the check could not run.
rem
rem Only cmd, reg, bcdedit, fsutil and find: the WinPE of a Windows ISO has no
rem PowerShell and no WMI. The rules are in woa-precheck.exe (precheck\,
rem one C file, the same code CI runs on Linux), precheck-services.tsv
rem and boot-set.tsv.
rem ---------------------------------------------------------------------------
setlocal
set HERE=%~dp0
set W=%~1
set S=%~2
set SOC=%~3
set LOG=%~4
if "%SOC%"=="" (
  echo usage: precheck.cmd W: S: RK3566^|RK3576^|RK3588 [log]
  exit /b 1
)
if "%LOG%"=="" set LOG=nul
set BCD=%S%\EFI\Microsoft\Boot\BCD

call :evidence

rem A volume that was not closed cleanly makes the first start run chkdsk,
rem or fail. The sentence fsutil prints is translated, so this only warns.
fsutil dirty query %W% 2>nul | find /i "NOT" >nul
if errorlevel 1 echo warn	VOLUME-DIRTY	%W%	%W% may be marked dirty; if the first start runs a disk check, let it finish.

if not exist "%HERE%woa-precheck.exe" (
  echo woa-precheck.exe is not on this medium: the new Windows was not checked.
  exit /b 1
)
if not exist %W%\Windows\Logs mkdir %W%\Windows\Logs
"%HERE%woa-precheck.exe" --windows %W%\Windows --bcd %BCD% --services "%HERE%precheck-services.tsv" --boot-set "%HERE%boot-set.tsv" --soc %SOC% --out %W%\Windows\Logs\woa-precheck.txt
set RC=%errorlevel%
if not "%LOG%"=="nul" type %W%\Windows\Logs\woa-precheck.txt >> "%LOG%" 2>nul
if "%RC%"=="0" exit /b 0
if "%RC%"=="2" exit /b 2
exit /b 1

:evidence
rem For the first starts only: a small dump, the blue screen stays (no
rem automatic restart) and shows its four parameters, and no automatic
rem repair that would hide the stop code behind a loop. The RunOnce below
rem puts it back at the first sign-in of an administrator.
reg load HKLM\WOACHK %W%\Windows\System32\config\SYSTEM >> "%LOG%" 2>&1 || exit /b 0
set CS=1
for /f "tokens=3" %%a in ('reg query HKLM\WOACHK\Select /v Current 2^>nul ^| find "REG_DWORD"') do set /a CS=%%a
set CC=HKLM\WOACHK\ControlSet00%CS%\Control\CrashControl
reg add %CC% /v CrashDumpEnabled /t REG_DWORD /d 3 /f >> "%LOG%" 2>&1
reg add %CC% /v MinidumpDir /t REG_EXPAND_SZ /d "%%SystemRoot%%\Minidump" /f >> "%LOG%" 2>&1
rem An unattended install (autodeploy.cmd) needs a Windows that crashed to
rem restart, or the board never comes back to WinPE: the screen does not stay.
if not defined WOA_STATE_DIR reg add %CC% /v AutoReboot /t REG_DWORD /d 0 /f >> "%LOG%" 2>&1
reg add %CC% /v DisplayParameters /t REG_DWORD /d 1 /f >> "%LOG%" 2>&1
reg unload HKLM\WOACHK >> "%LOG%" 2>&1
if exist %BCD% (
  bcdedit /store %BCD% /set {default} bootstatuspolicy IgnoreAllFailures >> "%LOG%" 2>&1
  bcdedit /store %BCD% /set {default} recoveryenabled No >> "%LOG%" 2>&1
)
if not exist %W%\Windows\Setup\Scripts mkdir %W%\Windows\Setup\Scripts
> %W%\Windows\Setup\Scripts\woa-firststart-done.cmd (
  echo @echo off
  echo rem Written by precheck.cmd: Windows started and somebody signed in, so
  echo rem the first-start crash settings go back to what Windows ships.
  echo reg add HKLM\SYSTEM\CurrentControlSet\Control\CrashControl /v AutoReboot /t REG_DWORD /d 1 /f
  echo reg add HKLM\SYSTEM\CurrentControlSet\Control\CrashControl /v CrashDumpEnabled /t REG_DWORD /d 7 /f
  echo bcdedit /deletevalue {current} bootstatuspolicy
  echo bcdedit /set {current} recoveryenabled Yes
)
reg load HKLM\WOACHK %W%\Windows\System32\config\SOFTWARE >> "%LOG%" 2>&1 || exit /b 0
reg add HKLM\WOACHK\Microsoft\Windows\CurrentVersion\RunOnce /v WoaFirstStartDone /t REG_SZ /d "cmd /c %%SystemRoot%%\Setup\Scripts\woa-firststart-done.cmd" /f >> "%LOG%" 2>&1
reg unload HKLM\WOACHK >> "%LOG%" 2>&1
exit /b 0
