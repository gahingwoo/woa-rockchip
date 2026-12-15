@echo off
rem ---------------------------------------------------------------------------
rem autodeploy.cmd - run deploy-windows.cmd with no keyboard.
rem
rem For a board where the keyboard and the stick cannot both be plugged in
rem (TaishanPi 4M: one Type-A port works under WinPE). It runs only when
rem woa-deploy\AUTODEPLOY.txt exists on the stick; its first line is the
rem install.wim index. On success the file is renamed AUTODEPLOY.done, so a
rem later boot from the same stick does not install again.
rem
rem collect.cmd calls it after the collection. Usage by hand: autodeploy.cmd
rem ---------------------------------------------------------------------------
setlocal
set HERE=%~dp0
set FLAG=%HERE%AUTODEPLOY.txt
if not exist "%FLAG%" exit /b 0
set WOA_DEPLOY_INDEX=
set /p WOA_DEPLOY_INDEX=<"%FLAG%"
if not defined WOA_DEPLOY_INDEX (
  echo AUTODEPLOY.txt is empty: put the install.wim index on its first line.
  exit /b 1
)
set WOA_DEPLOY_CONFIRM=ERASE
echo Automatic install: index %WOA_DEPLOY_INDEX%, eMMC will be erased.
call "%HERE%deploy-windows.cmd"
if errorlevel 1 (
  echo deploy-windows.cmd failed; AUTODEPLOY.txt kept. See the log.
  exit /b 1
)
ren "%FLAG%" AUTODEPLOY.done
echo Done. AUTODEPLOY.txt renamed to AUTODEPLOY.done.
exit /b 0
