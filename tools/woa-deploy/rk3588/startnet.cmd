@echo off
rem ---------------------------------------------------------------------------
rem startnet.cmd of the RK3588 WinPE stick (build-stick.ps1 puts it into
rem boot.wim): starts WinPE, writes a report of the hardware onto the stick and
rem runs the installer, deploy-rk3588.cmd.
rem
rem Without a keyboard: put a file AUTODEPLOY.txt beside deploy-rk3588.cmd on
rem the stick, with the edition's index and the kind of disk in its first line,
rem for example "6 nvme" (nvme, sd or emmc). It then installs WITHOUT ASKING
rem and renames the file to AUTODEPLOY.done.
rem
rem Copyright (c) 2026 Ga Hing Woo ^<gahing@gahingwoo.com^>
rem SPDX-License-Identifier: GPL-2.0-only
rem ---------------------------------------------------------------------------
setlocal enabledelayedexpansion
echo Starting. This takes about a minute.
wpeinit

rem The stick may come up a little later than WinPE.
set D=
set TRIES=0
:again
for %%d in (C D E F G H I J K L M N O P Q R S T U V W Y Z) do (
  if not defined D if exist "%%d:\woa-deploy\deploy-rk3588.cmd" set D=%%d:\woa-deploy
)
if not defined D if %TRIES% LSS 20 (
  set /a TRIES+=1
  ping -n 3 127.0.0.1 >nul
  goto :again
)
if not defined D (
  echo The stick is not there. Put it into another USB port ^(a USB 3 one, if
  echo there is one^) and restart the board.
  goto :done
)

rem What Windows makes of this board: for a bug report.
set R=%D%\report
mkdir "%R%" 2>nul
echo %DATE% %TIME% > "%R%\time.txt"
pnputil /enum-devices > "%R%\devices.txt" 2>&1
pnputil /enum-devices /problem > "%R%\problems.txt" 2>&1
reg query HKLM\SYSTEM\CurrentControlSet\Enum\ACPI /s > "%R%\acpi.txt" 2>&1
reg query HKLM\SYSTEM\CurrentControlSet\Enum\PCI /s > "%R%\pci.txt" 2>&1
reg query HKLM\HARDWARE\DESCRIPTION\System /s > "%R%\board.txt" 2>&1
"%D%\woadisk.exe" list > "%R%\disks.txt" 2>&1

if exist "%D%\AUTODEPLOY.txt" (
  set WOA_DEPLOY_INDEX=
  set WOA_DEPLOY_TARGET=
  for /f "usebackq tokens=1,2" %%a in ("%D%\AUTODEPLOY.txt") do if not defined WOA_DEPLOY_INDEX (
    set WOA_DEPLOY_INDEX=%%a
    set WOA_DEPLOY_TARGET=%%b
  )
  if defined WOA_DEPLOY_TARGET (
    set WOA_DEPLOY_CONFIRM=ERASE
    call "%D%\deploy-rk3588.cmd"
    if not errorlevel 1 ren "%D%\AUTODEPLOY.txt" AUTODEPLOY.done
  ) else (
    echo AUTODEPLOY.txt is not complete: put for example "6 nvme" into its first line.
  )
  goto :ready
)
call "%D%\deploy-rk3588.cmd"
:ready
echo.
echo To run the installer again:  %D%\deploy-rk3588.cmd
echo To switch the board off:     wpeutil shutdown
:done
endlocal
