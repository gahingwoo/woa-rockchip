@echo off
rem ---------------------------------------------------------------------------
rem autodeploy.cmd - run deploy-windows.cmd with no keyboard, and go on by
rem itself after a power cut or a reset.
rem
rem It runs only when woa-deploy\AUTODEPLOY.txt exists on the stick; its first
rem line is the install.wim index. collect.cmd calls it after the collection.
rem
rem The state is in woa-deploy\state.txt (deploy-state.cmd). On every start of
rem this WinPE:
rem   - a Windows on any volume that has reached the desktop once
rem     (\Windows\woa-desktop-reached.txt, left by its first sign-in) is never
rem     erased: AUTODEPLOY.txt becomes AUTODEPLOY.done and nothing else happens;
rem   - an install that was cut is started again from the first step. After 3
rem     runs that got no further than the one before, it stops, says why, and
rem     waits for RETRY;
rem   - an install that finished (step 6 begun) but whose Windows came back
rem     here instead of reaching the desktop is started up to 3 times, then
rem     installed once more with WOA_DEPLOY_MINDRIVERS=1, then it stops.
rem AUTODEPLOY.txt stays until the desktop was reached, so WinPE and the image
rem stay usable until then.
rem ---------------------------------------------------------------------------
setlocal enabledelayedexpansion
set HERE=%~dp0
set FLAG=%HERE%AUTODEPLOY.txt
if not exist "%FLAG%" exit /b 0
set WOA_DEPLOY_INDEX=
set /p WOA_DEPLOY_INDEX=<"%FLAG%"
if not defined WOA_DEPLOY_INDEX (
  echo AUTODEPLOY.txt is empty: put the install.wim index on its first line.
  exit /b 1
)
set WOA_STATE_DIR=%HERE:~0,-1%
set LOG=%HERE%deploy.log

rem Never erase a Windows that has reached the desktop.
for %%d in (C D E F G H I J K L M N O P Q R S T U V W Y Z) do (
  if exist "%%d:\Windows\woa-desktop-reached.txt" (
    echo %DATE% %TIME% desktop mark on %%d:, nothing to do >> "%LOG%"
    del /q "%HERE%AUTODEPLOY.done" "%HERE%state-redeployed.txt" 2>nul
    ren "%FLAG%" AUTODEPLOY.done
    call "%HERE%deploy-state.cmd" reset
    call "%HERE%deploy-screen.cmd" kept
    exit /b 0
  )
)

call "%HERE%deploy-state.cmd" load
if %ST_FAR% GEQ 6 goto :firststart

:install
rem The second install uses the small driver set, also when it was cut and
rem this WinPE started again.
if exist "%HERE%state-redeployed.txt" set WOA_DEPLOY_MINDRIVERS=1
call "%HERE%deploy-state.cmd" start
if errorlevel 3 goto :stop
set WOA_DEPLOY_CONFIRM=ERASE
rem A run before this one in the same WinPE session may have left S: and W:.
> "%TEMP%\unl.txt" (
  echo select volume S
  echo remove letter=S
  echo select volume W
  echo remove letter=W
)
if exist S:\ diskpart /s "%TEMP%\unl.txt" >nul 2>&1
if exist W:\ diskpart /s "%TEMP%\unl.txt" >nul 2>&1
echo %DATE% %TIME% run !ST_RUNS!, furthest step so far !ST_FAR! >> "%LOG%"
call "%HERE%deploy-windows.cmd"
if errorlevel 2 (
  rem 2 = precheck.cmd blocked the first start. The same image would be
  rem blocked again, so it is not installed again: stop and say why.
  call "%HERE%deploy-state.cmd" load
  goto :stopscreen
)
if errorlevel 1 (
  echo deploy-windows.cmd failed; AUTODEPLOY.txt kept. See the log.
  rem A failure that is not a power cut would fail the same way at once:
  rem count it and try again, at most WOA_STATE_MAX times in all.
  ping -n 11 127.0.0.1 >nul
  goto :install
)
rem Step 5, the check of the installed Windows, already ran: it is the last
rem thing deploy-windows.cmd does (precheck.cmd; exit 2 = blocked, above).
call "%HERE%deploy-state.cmd" begin 5
call "%HERE%deploy-state.cmd" done 5
call "%HERE%deploy-state.cmd" begin 6

:firststart
rem Windows is installed and checked. This WinPE stays the first boot entry;
rem Windows is started through a one-time boot sequence, so a Windows that
rem does not come up brings the board back here.
call "%HERE%deploy-state.cmd" boot
if errorlevel 3 goto :again
call "%HERE%deploy-screen.cmd" step 6 "Start !ST_BOOTS! of 3. It takes a few minutes and restarts once."
echo %DATE% %TIME% first start !ST_BOOTS! >> "%LOG%"
bcdedit /set {fwbootmgr} bootsequence {bootmgr} >> "%LOG%" 2>&1
if errorlevel 1 (
  rem No one-time boot on this firmware: do not loop. Windows is on the disk.
  call "%HERE%deploy-state.cmd" reason "could not set the one-time boot to Windows"
  echo Windows is installed. Take the stick out and restart; if Windows does
  echo not start, choose "Windows Boot Manager" in the firmware's boot menu.
  exit /b 0
)
if defined WOA_DEPLOY_NOREBOOT exit /b 0
ping -n 6 127.0.0.1 >nul
wpeutil reboot
exit /b 0

:again
rem Windows did not reach the desktop in 3 starts. Install once more with the
rem small driver set only; a second time is not tried.
if exist "%HERE%state-redeployed.txt" (
  call "%HERE%deploy-state.cmd" reason "Windows did not reach the desktop, also after a second install"
  call "%HERE%deploy-state.cmd" load
  goto :stopscreen
)
echo %DATE% %TIME% second install, small driver set >> "%LOG%"
echo 1 > "%HERE%state-redeployed.txt"
call "%HERE%deploy-state.cmd" reset
set WOA_DEPLOY_MINDRIVERS=1
goto :install

:stop
:stopscreen
if not defined ST_REASON set ST_REASON=the power was cut or the step failed, see the log
call "%HERE%deploy-screen.cmd" stop !ST_STEP! "!ST_REASON!" "%LOG%"
echo %DATE% %TIME% stopped at step !ST_STEP!: !ST_REASON! >> "%LOG%"
if defined WOA_DEPLOY_NOREBOOT exit /b 3
set ANS=
set /p ANS=RETRY ^>
if /i "!ANS!"=="RETRY" (
  del /q "%HERE%state-redeployed.txt" 2>nul
  call "%HERE%deploy-state.cmd" reset
  goto :install
)
exit /b 3
